// WP-2.2: the facade server object in loop-back: facade -> client-side link
// -> server-side link -> connector -> test simulation server (the standard
// automated bench, Part 2, 6.5). M-06 and M-07 meet only through the link.
#include <windows.h>
#include <tlhelp32.h>
#include <ocidl.h>
#include <olectl.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "../opcsim/opcsim_ids.h"
#include "codec/messages.h"
#include "core/text.h"
#include "codec/session.h"
#include "codec/tunnel_errors.h"
#include "connector/connector.h"
#include "discovery/discovery.h"
#include "facade/facade.h"
#include "link/link.h"
#include "link/mux.h"
#include "link/timer.h"
#include "opc/opc_da.h"
#include "opc/opc_error.h"
#include "security/identity.h"
#include "test_files.h"
#include "testrunner.h"
#include "transport/io_service.h"
#include "transport/tls.h"
#include "../link/fault_relay.h"

using Microsoft::WRL::ComPtr;
namespace codec = spancom::codec;
namespace msg = spancom::codec::msg;
namespace conn = spancom::connector;
namespace fac = spancom::facade;
namespace link = spancom::link;
namespace opc = spancom::opc;
namespace sec = spancom::security;
namespace transport = spancom::transport;

namespace {

int run_sim(const wchar_t* arg) {
    std::wstring cmd = L"\"" + std::wstring(SPANCOM_OPCSIM_PATH) + L"\" " + arg;
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        return -1;
    }
    CloseHandle(pi.hThread);
    WaitForSingleObject(pi.hProcess, 10000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    return static_cast<int>(code);
}

struct Bench {
    transport::WinsockScope winsock;
    transport::IoService io;
    link::TimerService timers;
    std::shared_ptr<const sec::NodeIdentity> server_id;
    std::shared_ptr<const sec::NodeIdentity> client_id;
    std::shared_ptr<link::Mux> server_mux;
    std::shared_ptr<link::Mux> client_mux;
    std::shared_ptr<link::Link> server_link;
    std::shared_ptr<link::Link> client_link;
    std::shared_ptr<conn::Connector> connector;
    std::shared_ptr<fac::Facade> facade;
    conn::ConnectorSettings connector_settings;  // supervision (WP-2.9)
    std::uint32_t facade_timeout_ms = 30000;      // the product default (Part 2, 5.6)
    // WP-2.8: the client dials through a relay that can cut the cable.
    bool use_relay = false;
    std::unique_ptr<spancom::test::FaultRelay> relay;
    std::int64_t server_clock_skew_ms = 0;  // TC-406
    // Review M-02: while above 0, the connector refuses that many OPENs
    // (as an exposure it cannot find), then accepts again.
    std::shared_ptr<std::atomic<int>> refuse_opens = std::make_shared<std::atomic<int>>(0);
    std::uint64_t buffer_bytes = 0;  // WP-3.3: the exposure's store-and-forward buffer

    static link::LinkSettings settings(const char* name, spancom::config::LinkMode mode) {
        link::LinkSettings s;
        s.name = name;
        s.node_id = name;
        s.mode = mode;
        s.keepalive_ms = 500;
        std::string why;
        spancom::net::AllowList::parse(std::vector<std::string>{"127.0.0.0/8", "::1"}, &s.allow, &why);
        return s;
    }

    bool start() {
        io.start(4);
        timers.start();
        auto a = sec::NodeIdentity::create("server-node");
        auto b = sec::NodeIdentity::create("client-node");
        if (!a.ok() || !b.ok()) return false;
        server_id = a.take();
        client_id = b.take();
        // Server side: connector serving "Plant.Sim".
        auto holder = std::make_shared<std::weak_ptr<conn::Connector>>();
        link::Mux::Handlers sh;
        sh.on_request = [holder](std::uint32_t c, std::uint16_t t, std::uint32_t id, const std::string& x) {
            if (auto p = holder->lock()) p->on_request(c, t, id, x);
        };
        sh.on_message = [holder](std::uint32_t c, std::uint16_t t, const std::string& x) {
            if (auto p = holder->lock()) p->on_message(c, t, x);
        };
        sh.on_link = [holder](bool u) {
            if (auto p = holder->lock()) p->on_link(u);
        };
        server_mux = link::Mux::create(timers, link::Mux::Settings(), sh);
        std::shared_ptr<std::atomic<int>> refuse = refuse_opens;
        const std::uint64_t buffer = buffer_bytes;
        connector = conn::Connector::create(std::make_shared<conn::MuxTransport>(server_mux),
                                            [refuse, buffer](const std::wstring& n, conn::Exposure* e) {
                                                // By exposure name, or by ProgID as the host's lookup does.
                                                if (n != L"Plant.Sim" && n != L"SpanCOM.TestSim.1") return false;
                                                if (refuse->load() > 0 && refuse->fetch_sub(1) > 0) return false;
                                                e->buffer_bytes = buffer;
                                                e->prog_id = L"SpanCOM.TestSim.1";
                                                e->read_only = false;
                                                return true;
                                            },
                                            connector_settings);
        *holder = connector;
        link::LinkSettings ls = settings("server", spancom::config::LinkMode::listen);
        ls.peer_check = transport::pin_fingerprint(client_id->fingerprint());
        ls.test_clock_skew_ms = server_clock_skew_ms;
        server_link = link::Link::create(io, timers, server_id, ls, server_mux->link_handlers());
        server_mux->attach(server_link, false);
        if (!server_link->start().ok()) return false;
        // Client side: the facade.
        facade = fac::Facade::create(facade_timeout_ms);
        client_mux = link::Mux::create(timers, link::Mux::Settings(), facade->mux_handlers());
        facade->attach(client_mux);
        link::LinkSettings ds = settings("client", spancom::config::LinkMode::dial);
        ds.address = "127.0.0.1";
        ds.port = server_link->listen_port();
        if (use_relay) {
            relay.reset(new spancom::test::FaultRelay(ds.port));
            ds.port = relay->port();
            ds.reconnect_first_ms = 100;
            ds.reconnect_max_ms = 500;
            // A dial made while the cable is cut reaches the relay and then
            // waits for the handshake: give up on it sooner than the product
            // default of 15 s, so that the tests measure the rebuild.
            ds.handshake_timeout_ms = 2000;
        }
        ds.peer_check = transport::pin_fingerprint(server_id->fingerprint());
        client_link = link::Link::create(io, timers, client_id, ds, client_mux->link_handlers());
        client_mux->attach(client_link, true);
        if (!client_link->start().ok()) return false;
        const ULONGLONG end = GetTickCount64() + 10000;
        while (!facade->link_up() && GetTickCount64() < end) Sleep(20);
        return facade->link_up();
    }
    void stop() {
        if (client_link) client_link->stop();
        if (server_link) server_link->stop();
        if (relay) relay->stop();
        if (client_mux) client_mux->detach();
        if (server_mux) server_mux->detach();
        if (connector) connector->close_all();
        if (facade) facade->detach();
        timers.stop();
        io.stop();
    }
};

struct Com {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~Com() {
        if (SUCCEEDED(hr)) CoUninitialize();
    }
};

class ShutdownSink : public opc::IOPCShutdown {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (riid == IID_IUnknown || riid == opc::IID_IOPCShutdown) {
            *ppv = static_cast<opc::IOPCShutdown*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG r = --refs_;
        if (r == 0) delete this;
        return r;
    }
    STDMETHODIMP ShutdownRequest(LPWSTR reason) override {
        std::lock_guard<std::mutex> lock(m_);
        reason_ = reason != nullptr ? reason : L"";
        thread_ = GetCurrentThreadId();
        return S_OK;
    }
    std::wstring reason() {
        std::lock_guard<std::mutex> lock(m_);
        return reason_;
    }
    DWORD thread() {
        std::lock_guard<std::mutex> lock(m_);
        return thread_;
    }

private:
    std::atomic<ULONG> refs_{0};
    std::mutex m_;
    std::wstring reason_;
    DWORD thread_ = 0;
};

}  // namespace

TEST_CASE("facade.server_object_loopback") {
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        Bench bench;
        CHECK(bench.start());
        ComPtr<IClassFactory> factory;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", &factory)));

        // The required interfaces of a version 2.0 server object (4.2.1).
        ComPtr<opc::IOPCServer> server;
        HRESULT hr = factory->CreateInstance(nullptr, opc::IID_IOPCServer,
                                             reinterpret_cast<void**>(server.GetAddressOf()));
        std::printf("    CreateInstance: 0x%08lX\n", static_cast<unsigned long>(hr));
        CHECK(SUCCEEDED(hr) && server);
        if (!server) {
            bench.stop();
            run_sim(L"-unregserver");
            return;
        }
        ComPtr<opc::IOPCCommon> common;
        ComPtr<opc::IOPCItemProperties> props;
        ComPtr<IConnectionPointContainer> cpc;
        CHECK(SUCCEEDED(server.As(&common)));
        CHECK(SUCCEEDED(server.As(&props)));
        CHECK(SUCCEEDED(server.As(&cpc)));
        CHECK(bench.facade->session_count() == 1);

        // GetStatus through the tunnel: the real server's status.
        opc::OPCSERVERSTATUS* st = nullptr;
        CHECK(server->GetStatus(&st) == S_OK);
        if (st != nullptr) {
            std::printf("    GetStatus through the tunnel: state %d, vendor \"%ls\"\n",
                        static_cast<int>(st->dwServerState), st->szVendorInfo);
            CHECK(st->dwServerState == opc::OPC_STATUS_RUNNING);
            CHECK(std::wstring(st->szVendorInfo) == L"SpanCOM test simulation server");
            CoTaskMemFree(st->szVendorInfo);
            CoTaskMemFree(st);
        }
        // IOPCCommon and the error texts of the tunnel's own codes.
        CHECK(common->SetClientName(L"facade test") == S_OK);
        LPWSTR text = nullptr;
        CHECK(common->GetErrorString(static_cast<HRESULT>(codec::TUNNEL_E_LINK_DOWN), &text) == S_OK);
        if (text != nullptr) {
            std::printf("    error text: \"%ls\"\n", text);
            CoTaskMemFree(text);
        }
        // Groups: E_NOTIMPL in WP-2.2, as its brief stated; implemented in
        // WP-2.3, so this placeholder check now expects success (disclosed in
        // the WP-2.3 result).
        opc::OPCHANDLE hg = 0;
        DWORD revised = 0;
        ComPtr<IUnknown> g;
        CHECK(server->AddGroup(L"g", TRUE, 1000, 1, nullptr, nullptr, 0, &hg, &revised,
                               IID_IUnknown, g.GetAddressOf()) == S_OK);
        g.Reset();
        CHECK(server->RemoveGroup(hg, FALSE) == S_OK);

        // Shutdown notice from the remote side reaches the client's sink, on
        // the client's callback thread, not the link's.
        ComPtr<IConnectionPoint> cp;
        CHECK(SUCCEEDED(cpc->FindConnectionPoint(opc::IID_IOPCShutdown, &cp)));
        ComPtr<ShutdownSink> sink(new ShutdownSink);
        DWORD cookie = 0;
        CHECK(SUCCEEDED(cp->Advise(sink.Get(), &cookie)));
        const std::vector<std::uint32_t> channels = bench.facade->session_channels();
        CHECK(channels.size() == 1);
        if (channels.size() == 1) {
            codec::ShutdownNotice n;
            n.reason = L"remote server stopping";
            bench.facade->mux_handlers().on_message(channels[0], msg::kShutdownNotice, codec::encode(n));
            const ULONGLONG end = GetTickCount64() + 5000;
            while (sink->reason().empty() && GetTickCount64() < end) Sleep(20);
            std::printf("    ShutdownRequest: \"%ls\"\n", sink->reason().c_str());
            CHECK(sink->reason() == L"remote server stopping");
            CHECK(sink->thread() != GetCurrentThreadId());
        }
        cp->Unadvise(cookie);

        // An exposure the server side does not serve: refused at creation.
        ComPtr<IClassFactory> other;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Not.Exposed", &other)));
        ComPtr<opc::IOPCServer> none;
        hr = other->CreateInstance(nullptr, opc::IID_IOPCServer,
                                   reinterpret_cast<void**>(none.GetAddressOf()));
        CHECK(hr == static_cast<HRESULT>(codec::TUNNEL_E_NOT_EXPOSED));

        // Releasing the object ends the session on both sides.
        cp.Reset();
        cpc.Reset();
        props.Reset();
        common.Reset();
        server.Reset();
        CHECK(bench.facade->session_count() == 0);
        const ULONGLONG end = GetTickCount64() + 5000;
        while (bench.connector->session_count() != 0 && GetTickCount64() < end) Sleep(20);
        CHECK(bench.connector->session_count() == 0);

        // With the link down, creation fails at once with the tunnel code.
        bench.server_link->stop();
        const ULONGLONG down = GetTickCount64() + 10000;
        while (bench.facade->link_up() && GetTickCount64() < down) Sleep(20);
        ComPtr<opc::IOPCServer> late;
        hr = factory->CreateInstance(nullptr, opc::IID_IOPCServer,
                                     reinterpret_cast<void**>(late.GetAddressOf()));
        CHECK(hr == static_cast<HRESULT>(codec::TUNNEL_E_LINK_DOWN));
        bench.stop();
    }
    run_sim(L"-unregserver");
}

namespace {

std::string hx(HRESULT h) {
    char b[16];
    std::snprintf(b, sizeof b, "%08lX", static_cast<unsigned long>(h));
    return b;
}

std::string value_text(const VARIANT& v) {
    VARIANT s;
    VariantInit(&s);
    std::string out = "vt" + std::to_string(v.vt) + "=";
    if (SUCCEEDED(VariantChangeType(&s, &v, 0, VT_BSTR)) && s.bstrVal != nullptr) {
        out += spancom::to_utf8(s.bstrVal);
    }
    VariantClear(&s);
    return out;
}

// The scripted client of TC-303 to TC-306: the same calls, recorded as text,
// so that a direct connection and the tunnel can be compared line by line.
std::vector<std::string> script(opc::IOPCServer* server) {
    std::vector<std::string> t;
    // TC-303: groups.
    opc::OPCHANDLE hg = 0;
    DWORD revised = 0;
    ComPtr<opc::IOPCItemMgt> items;
    HRESULT hr = server->AddGroup(L"eq", TRUE, 10, 7, nullptr, nullptr, 0, &hg, &revised,
                                  opc::IID_IOPCItemMgt, reinterpret_cast<LPUNKNOWN*>(items.GetAddressOf()));
    t.push_back("AddGroup rate 10: " + hx(hr) + " revised " + std::to_string(revised));
    ComPtr<opc::IOPCItemMgt> dup;
    opc::OPCHANDLE hd = 0;
    hr = server->AddGroup(L"eq", TRUE, 1000, 8, nullptr, nullptr, 0, &hd, &revised,
                          opc::IID_IOPCItemMgt, reinterpret_cast<LPUNKNOWN*>(dup.GetAddressOf()));
    t.push_back("AddGroup duplicate name: " + hx(hr));
    if (!items) return t;
    ComPtr<opc::IOPCGroupStateMgt> state;
    items.As(&state);
    // Every output pointer is passed, as a client must ([out] parameters;
    // the proxy refuses a null one before the server is called).
    DWORD rate = 0;
    BOOL active = FALSE;
    LPWSTR name = nullptr;
    LONG bias = 0;
    FLOAT deadband = 0.0f;
    DWORD lcid = 0;
    opc::OPCHANDLE client = 0;
    opc::OPCHANDLE server_handle = 0;
    hr = state->GetState(&rate, &active, &name, &bias, &deadband, &lcid, &client, &server_handle);
    t.push_back("GetState: " + hx(hr) + " rate " + std::to_string(rate) + " active " +
                std::to_string(active) + " name " + spancom::to_utf8(name ? name : L"") +
                " client " + std::to_string(client) + " handle matches " +
                std::to_string(server_handle == hg));
    CoTaskMemFree(name);
    DWORD want = 2000;
    hr = state->SetState(&want, &revised, nullptr, nullptr, nullptr, nullptr, nullptr);
    t.push_back("SetState rate 2000: " + hx(hr) + " revised " + std::to_string(revised));
    want = 50;
    hr = state->SetState(&want, &revised, nullptr, nullptr, nullptr, nullptr, nullptr);
    t.push_back("SetState rate 50: " + hx(hr) + " revised " + std::to_string(revised));

    // TC-304: items.
    wchar_t i0[] = L"Static.Int4";
    wchar_t i1[] = L"Writable.Int4";
    wchar_t i2[] = L"No.Such.Item";
    wchar_t i3[] = L"";
    wchar_t i4[] = L"Static.Int4";
    wchar_t* ids[] = {i0, i1, i2, i3, i4};
    opc::OPCITEMDEF defs[5] = {};
    for (int i = 0; i < 5; ++i) {
        defs[i].szItemID = ids[i];
        defs[i].bActive = TRUE;
        defs[i].hClient = 100 + i;
    }
    opc::OPCITEMRESULT* res = nullptr;
    HRESULT* err = nullptr;
    hr = items->AddItems(5, defs, &res, &err);
    std::string line = "AddItems: " + hx(hr);
    opc::OPCHANDLE h[5] = {};
    for (int i = 0; res && err && i < 5; ++i) {
        line += " [" + hx(err[i]) + " vt" + std::to_string(res[i].vtCanonicalDataType) + " r" +
                std::to_string(res[i].dwAccessRights) + "]";
        h[i] = res[i].hServer;
    }
    t.push_back(line);
    CoTaskMemFree(res);
    CoTaskMemFree(err);
    wchar_t v0[] = L"Static.R8";
    wchar_t v1[] = L"Bad.Item";
    opc::OPCITEMDEF vdefs[2] = {};
    vdefs[0].szItemID = v0;
    vdefs[1].szItemID = v1;
    vdefs[1].vtRequestedDataType = VT_I4;
    hr = items->ValidateItems(2, vdefs, FALSE, &res, &err);
    line = "ValidateItems: " + hx(hr);
    for (int i = 0; res && err && i < 2; ++i) {
        line += " [" + hx(err[i]) + " vt" + std::to_string(res[i].vtCanonicalDataType) + "]";
    }
    t.push_back(line);
    CoTaskMemFree(res);
    CoTaskMemFree(err);

    // TC-305: synchronous read, device and cache, active and inactive.
    ComPtr<opc::IOPCSyncIO> sync;
    items.As(&sync);
    auto read = [&](opc::OPCDATASOURCE src, const char* what) {
        opc::OPCHANDLE hr2[2] = {h[0], h[1]};
        opc::OPCITEMSTATE* st = nullptr;
        HRESULT* e = nullptr;
        const HRESULT r = sync->Read(src, 2, hr2, &st, &e);
        std::string l = std::string("Read ") + what + ": " + hx(r);
        for (int i = 0; st && e && i < 2; ++i) {
            l += " [" + hx(e[i]) + " client " + std::to_string(st[i].hClient) + " q" +
                 std::to_string(st[i].wQuality) + " " + value_text(st[i].vDataValue) + "]";
            VariantClear(&st[i].vDataValue);
        }
        CoTaskMemFree(st);
        CoTaskMemFree(e);
        t.push_back(l);
    };
    read(opc::OPC_DS_DEVICE, "device");
    read(opc::OPC_DS_CACHE, "cache");
    HRESULT* se = nullptr;
    opc::OPCHANDLE one = h[1];
    hr = items->SetActiveState(1, &one, FALSE, &se);
    t.push_back("SetActiveState off: " + hx(hr) + " [" + (se ? hx(se[0]) : "-") + "]");
    CoTaskMemFree(se);
    read(opc::OPC_DS_CACHE, "cache, one inactive");

    // TC-306: synchronous write: good, bad type, read-only.
    VARIANT vals[3];
    for (VARIANT& x : vals) VariantInit(&x);
    vals[0].vt = VT_I4;
    vals[0].lVal = 5;
    vals[1].vt = VT_BSTR;
    vals[1].bstrVal = SysAllocString(L"not a number");
    vals[2].vt = VT_I4;
    vals[2].lVal = 9;
    opc::OPCHANDLE wh[3] = {h[1], h[1], h[0]};
    HRESULT* we = nullptr;
    hr = sync->Write(3, wh, vals, &we);
    line = "Write: " + hx(hr);
    for (int i = 0; we && i < 3; ++i) line += " [" + hx(we[i]) + "]";
    t.push_back(line);
    CoTaskMemFree(we);
    for (VARIANT& x : vals) VariantClear(&x);
    read(opc::OPC_DS_DEVICE, "after write");

    // TC-304: remove, with a handle that is not valid.
    opc::OPCHANDLE rh[2] = {h[4], 0xDEADu};
    HRESULT* re = nullptr;
    hr = items->RemoveItems(2, rh, &re);
    t.push_back("RemoveItems: " + hx(hr) + " [" + (re ? hx(re[0]) : "-") + "] [" + (re ? hx(re[1]) : "-") + "]");
    CoTaskMemFree(re);
    sync.Reset();
    state.Reset();
    items.Reset();
    hr = server->RemoveGroup(hg, FALSE);
    t.push_back("RemoveGroup: " + hx(hr));
    return t;
}

}  // namespace

TEST_CASE("facade.tc303_to_tc306_equal_to_direct") {
    // TC-303 groups, TC-304 items, TC-305 synchronous read, TC-306
    // synchronous write: "equal to a direct connection". The same script
    // against the test simulation server directly and through the tunnel
    // (facade, link, connector). Timestamps are not compared: the two runs
    // talk to separate server instances; the tunnel carries timestamps
    // unchanged (codec round trip, WP-1.4).
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        ComPtr<opc::IOPCServer> direct;
        CHECK(SUCCEEDED(CoCreateInstance(spancom::opcsim::CLSID_TestSim, nullptr, CLSCTX_LOCAL_SERVER,
                                         opc::IID_IOPCServer,
                                         reinterpret_cast<void**>(direct.GetAddressOf()))));
        std::vector<std::string> a;
        if (direct) a = script(direct.Get());
        direct.Reset();
        Bench bench;
        CHECK(bench.start());
        ComPtr<IClassFactory> factory;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", &factory)));
        ComPtr<opc::IOPCServer> tunnel;
        CHECK(SUCCEEDED(factory->CreateInstance(nullptr, opc::IID_IOPCServer,
                                                reinterpret_cast<void**>(tunnel.GetAddressOf()))));
        std::vector<std::string> b;
        if (tunnel) b = script(tunnel.Get());
        tunnel.Reset();
        CHECK(a.size() == b.size() && !a.empty());
        for (std::size_t i = 0; i < a.size() || i < b.size(); ++i) {
            const std::string x = i < a.size() ? a[i] : "(none)";
            const std::string y = i < b.size() ? b[i] : "(none)";
            std::printf("    %s %s\n", x == y ? "same" : "DIFF", x.c_str());
            if (x != y) std::printf("         tunnel: %s\n", y.c_str());
            CHECK(x == y);
        }
        bench.stop();
    }
    run_sim(L"-unregserver");
}

TEST_CASE("facade.tc307_50000_items_two_sessions") {
    // TC-307: 50 000 items in two sessions; client and server handles never
    // confused (Part 2, 5.4).
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        Bench bench;
        CHECK(bench.start());
        ComPtr<IClassFactory> factory;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", &factory)));
        const DWORD n = 25000;
        for (int session = 0; session < 2; ++session) {
            ComPtr<opc::IOPCServer> s;
            CHECK(SUCCEEDED(factory->CreateInstance(nullptr, opc::IID_IOPCServer,
                                                    reinterpret_cast<void**>(s.GetAddressOf()))));
            if (!s) break;
            opc::OPCHANDLE hg = 0;
            DWORD revised = 0;
            ComPtr<opc::IOPCItemMgt> items;
            CHECK(s->AddGroup(L"big", TRUE, 1000, 1, nullptr, nullptr, 0, &hg, &revised,
                              opc::IID_IOPCItemMgt, reinterpret_cast<LPUNKNOWN*>(items.GetAddressOf())) == S_OK);
            if (!items) break;
            std::vector<opc::OPCITEMDEF> defs(n);
            wchar_t a[] = L"Static.Int4";
            wchar_t b[] = L"Writable.Int4";
            const opc::OPCHANDLE base = session == 0 ? 1u : 1000000u;
            for (DWORD i = 0; i < n; ++i) {
                defs[i] = opc::OPCITEMDEF();
                defs[i].szItemID = (i % 2) ? b : a;
                defs[i].bActive = TRUE;
                defs[i].hClient = base + i;
            }
            const ULONGLONG t0 = GetTickCount64();
            opc::OPCITEMRESULT* res = nullptr;
            HRESULT* err = nullptr;
            CHECK(items->AddItems(n, defs.data(), &res, &err) == S_OK);
            std::vector<opc::OPCHANDLE> h(n);
            std::map<opc::OPCHANDLE, opc::OPCHANDLE> expect;  // server handle -> client handle
            for (DWORD i = 0; res && i < n; ++i) {
                h[i] = res[i].hServer;
                expect[res[i].hServer] = base + i;
            }
            CoTaskMemFree(res);
            CoTaskMemFree(err);
            CHECK(expect.size() == n);  // every server handle distinct
            ComPtr<opc::IOPCSyncIO> sync;
            items.As(&sync);
            opc::OPCITEMSTATE* st = nullptr;
            HRESULT* re = nullptr;
            CHECK(sync->Read(opc::OPC_DS_DEVICE, n, h.data(), &st, &re) == S_OK);
            DWORD wrong = 0;
            for (DWORD i = 0; st && i < n; ++i) {
                if (st[i].hClient != expect[h[i]]) ++wrong;
                VariantClear(&st[i].vDataValue);
            }
            CoTaskMemFree(st);
            CoTaskMemFree(re);
            std::printf("    session %d: %lu items added and read back in %llu ms; client handles wrong: %lu\n",
                        session + 1, n, GetTickCount64() - t0, wrong);
            CHECK(wrong == 0);
            sync.Reset();
            items.Reset();
            s->RemoveGroup(hg, FALSE);
        }
        bench.stop();
    }
    run_sim(L"-unregserver");
}

namespace {

// The client's IOPCDataCallback: records completions and data changes.
class DataSink : public opc::IOPCDataCallback {
public:
    struct Event {
        char kind;  // 'D' data change, 'R' read, 'W' write, 'C' cancel
        DWORD transid;
        opc::OPCHANDLE group;
        HRESULT master;
        std::vector<opc::OPCHANDLE> clients;
        std::vector<LONG> values;
        std::vector<HRESULT> errors;
    };
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (riid == IID_IUnknown || riid == opc::IID_IOPCDataCallback) {
            *ppv = static_cast<opc::IOPCDataCallback*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG r = --refs_;
        if (r == 0) delete this;
        return r;
    }
    STDMETHODIMP OnDataChange(DWORD t, opc::OPCHANDLE g, HRESULT, HRESULT err, DWORD n,
                              opc::OPCHANDLE* c, VARIANT* v, WORD*, FILETIME*, HRESULT* e) override {
        record('D', t, g, err, n, c, v, e);
        return S_OK;
    }
    STDMETHODIMP OnReadComplete(DWORD t, opc::OPCHANDLE g, HRESULT, HRESULT err, DWORD n,
                                opc::OPCHANDLE* c, VARIANT* v, WORD*, FILETIME*, HRESULT* e) override {
        record('R', t, g, err, n, c, v, e);
        return S_OK;
    }
    STDMETHODIMP OnWriteComplete(DWORD t, opc::OPCHANDLE g, HRESULT err, DWORD n,
                                 opc::OPCHANDLE* c, HRESULT* e) override {
        record('W', t, g, err, n, c, nullptr, e);
        return S_OK;
    }
    STDMETHODIMP OnCancelComplete(DWORD t, opc::OPCHANDLE g) override {
        record('C', t, g, S_OK, 0, nullptr, nullptr, nullptr);
        return S_OK;
    }
    std::vector<Event> events() {
        std::lock_guard<std::mutex> lock(m_);
        return events_;
    }
    std::size_t count(char kind, DWORD transid) {
        std::lock_guard<std::mutex> lock(m_);
        std::size_t n = 0;
        for (const Event& e : events_) {
            if (e.kind == kind && e.transid == transid) ++n;
        }
        return n;
    }

private:
    void record(char k, DWORD t, opc::OPCHANDLE g, HRESULT err, DWORD n, opc::OPCHANDLE* c,
                VARIANT* v, HRESULT* e) {
        Event ev;
        ev.kind = k;
        ev.transid = t;
        ev.group = g;
        ev.master = err;
        for (DWORD i = 0; i < n; ++i) {
            ev.clients.push_back(c[i]);
            ev.values.push_back(v != nullptr && v[i].vt == VT_I4 ? v[i].lVal : 0);
            ev.errors.push_back(e != nullptr ? e[i] : S_OK);
        }
        std::lock_guard<std::mutex> lock(m_);
        events_.push_back(ev);
    }
    std::atomic<ULONG> refs_{0};
    std::mutex m_;
    std::vector<Event> events_;
};

bool wait_until(const std::function<bool()>& pred, unsigned ms) {
    const ULONGLONG end = GetTickCount64() + ms;
    while (GetTickCount64() < end) {
        if (pred()) return true;
        Sleep(20);
    }
    return pred();
}

}  // namespace

TEST_CASE("facade.tc308_async_calls") {
    // TC-308: asynchronous read, write, refresh and cancel through the
    // tunnel; transaction identifiers preserved; one completion per call
    // (DA 2.05a 4.5.6, 4.6.1; DA-005).
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        Bench bench;
        CHECK(bench.start());
        ComPtr<IClassFactory> factory;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", &factory)));
        ComPtr<opc::IOPCServer> server;
        CHECK(SUCCEEDED(factory->CreateInstance(nullptr, opc::IID_IOPCServer,
                                                reinterpret_cast<void**>(server.GetAddressOf()))));
        if (!server) {
            bench.stop();
            run_sim(L"-unregserver");
            return;
        }
        opc::OPCHANDLE hg = 0;
        DWORD revised = 0;
        ComPtr<opc::IOPCItemMgt> items;
        CHECK(server->AddGroup(L"async", TRUE, 60000, 33, nullptr, nullptr, 0, &hg, &revised,
                               opc::IID_IOPCItemMgt, reinterpret_cast<LPUNKNOWN*>(items.GetAddressOf())) == S_OK);
        wchar_t i0[] = L"Static.Int4";
        wchar_t i1[] = L"Writable.Int4";
        opc::OPCITEMDEF defs[2] = {};
        defs[0].szItemID = i0;
        defs[0].bActive = TRUE;
        defs[0].hClient = 501;
        defs[1].szItemID = i1;
        defs[1].bActive = TRUE;
        defs[1].hClient = 502;
        opc::OPCITEMRESULT* res = nullptr;
        HRESULT* err = nullptr;
        CHECK(items->AddItems(2, defs, &res, &err) == S_OK);
        opc::OPCHANDLE h[2] = {res ? res[0].hServer : 0, res ? res[1].hServer : 0};
        CoTaskMemFree(res);
        CoTaskMemFree(err);
        ComPtr<opc::IOPCAsyncIO2> async;
        CHECK(SUCCEEDED(items.As(&async)));
        // Without a callback connection: CONNECT_E_NOCONNECTION (4.5.6.1).
        DWORD cancel = 0;
        HRESULT* e = nullptr;
        CHECK(async->Read(1, h, 1, &cancel, &e) == CONNECT_E_NOCONNECTION);
        ComPtr<IConnectionPointContainer> cpc;
        CHECK(SUCCEEDED(items.As(&cpc)));
        ComPtr<IConnectionPoint> cp;
        CHECK(SUCCEEDED(cpc->FindConnectionPoint(opc::IID_IOPCDataCallback, &cp)));
        ComPtr<DataSink> sink(new DataSink);
        DWORD cookie = 0;
        CHECK(SUCCEEDED(cp->Advise(sink.Get(), &cookie)));

        // Read, transaction 7001.
        CHECK(async->Read(2, h, 7001, &cancel, &e) == S_OK);
        CoTaskMemFree(e);
        // Write, transaction 7002.
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_I4;
        v.lVal = 4242;
        CHECK(async->Write(1, &h[1], &v, 7002, &cancel, &e) == S_OK);
        CoTaskMemFree(e);
        // Refresh, transaction 7003.
        CHECK(async->Refresh2(opc::OPC_DS_DEVICE, 7003, &cancel) == S_OK);
        // A read with one invalid handle: the item fails now, the other
        // completes (transaction 7004).
        opc::OPCHANDLE mixed[2] = {h[0], 0xBADu};
        CHECK(async->Read(2, mixed, 7004, &cancel, &e) == S_FALSE);
        if (e != nullptr) CHECK(e[1] == opc::OPC_E_INVALIDHANDLE);
        CoTaskMemFree(e);
        // Cancel, transaction 7005: either the cancel or the read completes,
        // never both, never neither.
        DWORD cancel5 = 0;
        CHECK(async->Read(1, h, 7005, &cancel5, &e) == S_OK);
        CoTaskMemFree(e);
        CHECK(async->Cancel2(cancel5) == S_OK);
        CHECK(async->Cancel2(cancel5) == E_FAIL);  // the cancel ID is used up

        CHECK(wait_until([&] {
            return sink->count('R', 7001) == 1 && sink->count('W', 7002) == 1 &&
                   sink->count('D', 7003) == 1 && sink->count('R', 7004) == 1 &&
                   sink->count('R', 7005) + sink->count('C', 7005) == 1;
        }, 10000));
        Sleep(500);  // nothing more must arrive
        const std::vector<DataSink::Event> ev = sink->events();
        for (const DataSink::Event& x : ev) {
            if (x.transid == 0) continue;  // subscription updates
            std::printf("    %c transaction %lu: group %lu, %u item(s)", x.kind, x.transid, x.group,
                        static_cast<unsigned>(x.clients.size()));
            for (std::size_t i = 0; i < x.clients.size(); ++i) {
                std::printf(" [client %lu value %ld]", x.clients[i], x.values[i]);
            }
            std::printf("\n");
            CHECK(x.group == 33);  // the client's group handle
        }
        CHECK(sink->count('R', 7001) == 1 && sink->count('W', 7002) == 1);
        CHECK(sink->count('D', 7003) == 1 && sink->count('R', 7004) == 1);
        CHECK(sink->count('R', 7005) + sink->count('C', 7005) == 1);
        for (const DataSink::Event& x : ev) {
            if (x.kind == 'R' && x.transid == 7001) {
                CHECK(x.clients.size() == 2 && x.clients[0] == 501 && x.values[0] == 1234);
            }
            if (x.kind == 'D' && x.transid == 7003) CHECK(x.clients.size() == 2);
            if (x.kind == 'R' && x.transid == 7004) CHECK(x.clients.size() == 1 && x.clients[0] == 501);
        }
        cp->Unadvise(cookie);
        cp.Reset();
        cpc.Reset();
        async.Reset();
        items.Reset();
        server->RemoveGroup(hg, FALSE);
        server.Reset();
        bench.stop();
    }
    run_sim(L"-unregserver");
}

TEST_CASE("facade.tc309_callback_order") {
    // TC-309 (DA-005): the server issues 10 000 updates on one item; the
    // client receives them in the same order.
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        Bench bench;
        CHECK(bench.start());
        ComPtr<IClassFactory> factory;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", &factory)));
        ComPtr<opc::IOPCServer> server;
        CHECK(SUCCEEDED(factory->CreateInstance(nullptr, opc::IID_IOPCServer,
                                                reinterpret_cast<void**>(server.GetAddressOf()))));
        if (!server) {
            bench.stop();
            run_sim(L"-unregserver");
            return;
        }
        opc::OPCHANDLE hg = 0;
        DWORD revised = 0;
        ComPtr<opc::IOPCItemMgt> items;
        CHECK(server->AddGroup(L"order", TRUE, 60000, 44, nullptr, nullptr, 0, &hg, &revised,
                               opc::IID_IOPCItemMgt, reinterpret_cast<LPUNKNOWN*>(items.GetAddressOf())) == S_OK);
        wchar_t i0[] = L"Burst.Int4";
        wchar_t i1[] = L"Control.Burst";
        opc::OPCITEMDEF defs[2] = {};
        defs[0].szItemID = i0;
        defs[0].bActive = TRUE;
        defs[0].hClient = 900;
        defs[1].szItemID = i1;
        defs[1].bActive = TRUE;
        defs[1].hClient = 901;
        opc::OPCITEMRESULT* res = nullptr;
        HRESULT* err = nullptr;
        CHECK(items->AddItems(2, defs, &res, &err) == S_OK);
        opc::OPCHANDLE control = res ? res[1].hServer : 0;
        CoTaskMemFree(res);
        CoTaskMemFree(err);
        ComPtr<IConnectionPointContainer> cpc;
        items.As(&cpc);
        ComPtr<IConnectionPoint> cp;
        CHECK(SUCCEEDED(cpc->FindConnectionPoint(opc::IID_IOPCDataCallback, &cp)));
        ComPtr<DataSink> sink(new DataSink);
        DWORD cookie = 0;
        CHECK(SUCCEEDED(cp->Advise(sink.Get(), &cookie)));
        Sleep(300);  // the initial update first
        ComPtr<opc::IOPCSyncIO> sync;
        items.As(&sync);
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_I4;
        v.lVal = 10000;
        HRESULT* we = nullptr;
        const ULONGLONG t0 = GetTickCount64();
        CHECK(sync->Write(1, &control, &v, &we) == S_OK);
        CoTaskMemFree(we);
        auto burst_values = [&] {
            std::vector<LONG> out;
            for (const DataSink::Event& x : sink->events()) {
                for (std::size_t i = 0; i < x.clients.size(); ++i) {
                    if (x.kind == 'D' && x.clients[i] == 900 && x.values[i] > 0) out.push_back(x.values[i]);
                }
            }
            return out;
        };
        CHECK(wait_until([&] { return burst_values().size() >= 10000; }, 60000));
        const std::vector<LONG> got = burst_values();
        std::size_t out_of_order = 0;
        for (std::size_t i = 0; i < got.size(); ++i) {
            if (got[i] != static_cast<LONG>(i + 1)) ++out_of_order;
        }
        std::printf("    %u updates received in %llu ms; first %ld, last %ld; out of order or missing: %u\n",
                    static_cast<unsigned>(got.size()), GetTickCount64() - t0,
                    got.empty() ? 0L : got.front(), got.empty() ? 0L : got.back(),
                    static_cast<unsigned>(out_of_order));
        CHECK(got.size() == 10000);
        CHECK(out_of_order == 0);
        cp->Unadvise(cookie);
        cp.Reset();
        cpc.Reset();
        sync.Reset();
        items.Reset();
        server->RemoveGroup(hg, FALSE);
        server.Reset();
        bench.stop();
    }
    run_sim(L"-unregserver");
}

namespace {

std::vector<std::wstring> strings_of(IEnumString* e) {
    std::vector<std::wstring> out;
    if (e == nullptr) return out;
    LPOLESTR s = nullptr;
    ULONG got = 0;
    while (e->Next(1, &s, &got) == S_OK && got == 1) {
        out.push_back(s != nullptr ? s : L"");
        CoTaskMemFree(s);
    }
    return out;
}

std::string join(const std::vector<std::wstring>& v) {
    std::string out;
    for (const std::wstring& x : v) out += (out.empty() ? "" : ",") + spancom::to_utf8(x);
    return out;
}

// TC-310's walk of the address space and of every item's properties.
std::vector<std::string> walk(opc::IOPCServer* server) {
    std::vector<std::string> t;
    ComPtr<opc::IOPCBrowseServerAddressSpace> b;
    const HRESULT qi = server->QueryInterface(opc::IID_IOPCBrowseServerAddressSpace,
                                              reinterpret_cast<void**>(b.GetAddressOf()));
    t.push_back("browse interface: " + hx(qi));
    if (!b) return t;
    opc::OPCNAMESPACETYPE org = opc::OPC_NS_FLAT;
    HRESULT hr = b->QueryOrganization(&org);
    t.push_back("organization: " + hx(hr) + " " + std::to_string(org));
    auto list = [&](opc::OPCBROWSETYPE type, const wchar_t* filter, VARTYPE vt, DWORD rights,
                    const char* what) {
        ComPtr<IEnumString> e;
        const HRESULT r = b->BrowseOPCItemIDs(type, filter, vt, rights, e.GetAddressOf());
        const std::vector<std::wstring> v = strings_of(e.Get());
        t.push_back(std::string(what) + ": " + hx(r) + " enumerator " + (e ? "yes" : "no") + " [" +
                    join(v) + "]");
        return v;
    };
    const std::vector<std::wstring> branches = list(opc::OPC_BRANCH, L"", VT_EMPTY, 0, "branches");
    std::vector<std::wstring> all_ids;
    for (const std::wstring& br : branches) {
        hr = b->ChangeBrowsePosition(opc::OPC_BROWSE_DOWN, br.c_str());
        t.push_back("down " + spancom::to_utf8(br) + ": " + hx(hr));
        const std::vector<std::wstring> leaves =
            list(opc::OPC_LEAF, L"", VT_EMPTY, 0, ("leaves of " + spancom::to_utf8(br)).c_str());
        for (const std::wstring& leaf : leaves) {
            std::wstring copy = leaf;
            LPWSTR id = nullptr;
            hr = b->GetItemID(&copy[0], &id);
            t.push_back("  item ID of " + spancom::to_utf8(leaf) + ": " + hx(hr) + " " +
                        spancom::to_utf8(id ? id : L""));
            if (id != nullptr) all_ids.push_back(id);
            CoTaskMemFree(id);
        }
        hr = b->ChangeBrowsePosition(opc::OPC_BROWSE_UP, L"");
        t.push_back("up: " + hx(hr));
    }
    list(opc::OPC_FLAT, L"", VT_EMPTY, 0, "flat");
    list(opc::OPC_FLAT, L"*.Int4", VT_EMPTY, 0, "flat *.Int4");
    list(opc::OPC_FLAT, L"", VT_I4, opc::OPC_WRITEABLE, "flat VT_I4 writable");
    t.push_back("up at the root: " + hx(b->ChangeBrowsePosition(opc::OPC_BROWSE_UP, L"")));
    t.push_back("down to nowhere: " + hx(b->ChangeBrowsePosition(opc::OPC_BROWSE_DOWN, L"Nowhere")));
    t.push_back("to the root: " + hx(b->ChangeBrowsePosition(opc::OPC_BROWSE_TO, L"")));
    list(opc::OPC_LEAF, L"", VT_EMPTY, 0, "leaves at the root");
    ComPtr<IEnumString> paths;
    t.push_back("access paths: " + hx(b->BrowseAccessPaths(L"Static.Int4", paths.GetAddressOf())));

    // Properties of every item (4.4.6), the vendor property included.
    ComPtr<opc::IOPCItemProperties> p;
    server->QueryInterface(opc::IID_IOPCItemProperties, reinterpret_cast<void**>(p.GetAddressOf()));
    if (!p) return t;
    all_ids.push_back(L"");
    all_ids.push_back(L"No.Such.Item");
    for (const std::wstring& id : all_ids) {
        std::wstring copy = id;
        DWORD n = 0;
        DWORD* ids = nullptr;
        LPWSTR* desc = nullptr;
        VARTYPE* vts = nullptr;
        hr = p->QueryAvailableProperties(&copy[0], &n, &ids, &desc, &vts);
        std::string line = "properties of '" + spancom::to_utf8(id) + "': " + hx(hr);
        std::vector<DWORD> pids;
        for (DWORD i = 0; SUCCEEDED(hr) && i < n; ++i) {
            line += " [" + std::to_string(ids[i]) + " " + spancom::to_utf8(desc[i] ? desc[i] : L"") +
                    " vt" + std::to_string(vts[i]) + "]";
            pids.push_back(ids[i]);
            CoTaskMemFree(desc[i]);
        }
        CoTaskMemFree(ids);
        CoTaskMemFree(desc);
        CoTaskMemFree(vts);
        t.push_back(line);
        if (FAILED(hr)) continue;
        pids.push_back(9999);  // not a property of this server
        VARIANT* values = nullptr;
        HRESULT* errors = nullptr;
        hr = p->GetItemProperties(&copy[0], static_cast<DWORD>(pids.size()), pids.data(), &values, &errors);
        line = "  values: " + hx(hr);
        for (std::size_t i = 0; values && errors && i < pids.size(); ++i) {
            // Separate server instances differ in their start time (property
            // 4) and in the ramp's value: for those, the type only.
            const bool varies = pids[i] == 4 || (pids[i] == 2 && id == L"Ramp.Int4");
            line += " [" + std::to_string(pids[i]) + " " + hx(errors[i]) + " " +
                    (varies ? "vt" + std::to_string(values[i].vt) : value_text(values[i])) + "]";
            VariantClear(&values[i]);
        }
        CoTaskMemFree(values);
        CoTaskMemFree(errors);
        t.push_back(line);
        LPWSTR* found = nullptr;
        hr = p->LookupItemIDs(&copy[0], static_cast<DWORD>(pids.size()), pids.data(), &found, &errors);
        line = "  lookup: " + hx(hr);
        for (std::size_t i = 0; found && errors && i < pids.size(); ++i) {
            line += " [" + hx(errors[i]) + " " + spancom::to_utf8(found[i] ? found[i] : L"") + "]";
            CoTaskMemFree(found[i]);
        }
        CoTaskMemFree(found);
        CoTaskMemFree(errors);
        t.push_back(line);
    }
    return t;
}

}  // namespace

TEST_CASE("facade.tc310_browse_and_properties_equal") {
    // TC-310: the full address space and every item's properties, directly
    // and through the tunnel: identical, vendor property included.
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        ComPtr<opc::IOPCServer> direct;
        CHECK(SUCCEEDED(CoCreateInstance(spancom::opcsim::CLSID_TestSim, nullptr, CLSCTX_LOCAL_SERVER,
                                         opc::IID_IOPCServer,
                                         reinterpret_cast<void**>(direct.GetAddressOf()))));
        std::vector<std::string> a;
        if (direct) a = walk(direct.Get());
        direct.Reset();
        Bench bench;
        CHECK(bench.start());
        ComPtr<IClassFactory> factory;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", &factory)));
        ComPtr<opc::IOPCServer> tunnel;
        CHECK(SUCCEEDED(factory->CreateInstance(nullptr, opc::IID_IOPCServer,
                                                reinterpret_cast<void**>(tunnel.GetAddressOf()))));
        std::vector<std::string> b;
        if (tunnel) b = walk(tunnel.Get());
        tunnel.Reset();
        CHECK(a.size() == b.size() && a.size() > 20);
        std::size_t diffs = 0;
        for (std::size_t i = 0; i < a.size() || i < b.size(); ++i) {
            const std::string x = i < a.size() ? a[i] : "(none)";
            const std::string y = i < b.size() ? b[i] : "(none)";
            if (x != y) {
                ++diffs;
                std::printf("    DIFF direct: %s\n         tunnel: %s\n", x.c_str(), y.c_str());
            } else if (i < 8 || x.find("5001") != std::string::npos) {
                if (i < 12) std::printf("    same %s\n", x.substr(0, 150).c_str());
            }
        }
        std::printf("    %u lines compared, %u different\n", static_cast<unsigned>(a.size()),
                    static_cast<unsigned>(diffs));
        CHECK(diffs == 0);
        bench.stop();
    }
    run_sim(L"-unregserver");
}

TEST_CASE("facade.wp27_discovery_local_and_over_link") {
    // TUN-005: the installed DA servers by component category (DA 5.1),
    // locally and from the paired node (LIST_SERVERS). No server is started.
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        spancom::Result<std::vector<spancom::discovery::ServerInfo>> local =
            spancom::discovery::list_da_servers();
        CHECK(local.ok());
        bool sim_found = false;
        if (local.ok()) {
            for (const spancom::discovery::ServerInfo& s : local.value()) {
                if (s.prog_id == L"SpanCOM.TestSim.1") {
                    sim_found = true;
                    std::printf("    local: %ls, versions %u, \"%ls\"\n", s.prog_id.c_str(), s.versions,
                                s.description.c_str());
                    CHECK((s.versions & spancom::discovery::kDa20) != 0);
                    CHECK(s.description == L"SpanCOM test simulation server");
                }
            }
            std::printf("    %u DA server(s) installed here\n", static_cast<unsigned>(local.value().size()));
        }
        CHECK(sim_found);
        Bench bench;
        CHECK(bench.start());
        std::vector<std::wstring> ids;
        std::vector<bool> exposed;
        const HRESULT hr = bench.facade->list_remote_servers(&ids, &exposed);
        CHECK(hr == S_OK);
        CHECK(local.ok() && ids.size() == local.value().size());
        std::size_t same = 0;
        for (std::size_t i = 0; local.ok() && i < ids.size() && i < local.value().size(); ++i) {
            if (ids[i] == local.value()[i].prog_id) ++same;
            if (ids[i] == L"SpanCOM.TestSim.1") CHECK(exposed[i]);
            else CHECK(!exposed[i]);
        }
        std::printf("    over the link: %u server(s), %u equal to the local list, the test server marked exposed\n",
                    static_cast<unsigned>(ids.size()), static_cast<unsigned>(same));
        CHECK(local.ok() && same == local.value().size());
        bench.stop();
    }
    run_sim(L"-unregserver");
}

namespace {

// The process of the test simulation server, ended as a crash would end it.
int kill_opcsim() {
    int killed = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe;
    pe.dwSize = sizeof pe;
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (_wcsicmp(pe.szExeFile, L"spancom_opcsim.exe") == 0) {
            HANDLE h = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pe.th32ProcessID);
            if (h != nullptr) {
                if (TerminateProcess(h, 9)) ++killed;
                WaitForSingleObject(h, 5000);
                CloseHandle(h);
            }
        }
    }
    CloseHandle(snap);
    return killed;
}

struct Session {
    ComPtr<opc::IOPCServer> server;
    ComPtr<opc::IOPCItemMgt> items;
    ComPtr<opc::IOPCSyncIO> sync;
    std::vector<opc::OPCHANDLE> h;
    opc::OPCHANDLE group = 0;
};

bool open_session(IClassFactory* f, const std::vector<std::wstring>& ids, opc::OPCHANDLE client_group,
                  DWORD rate, Session* s) {
    if (FAILED(f->CreateInstance(nullptr, opc::IID_IOPCServer, reinterpret_cast<void**>(s->server.GetAddressOf())))) {
        return false;
    }
    DWORD revised = 0;
    if (FAILED(s->server->AddGroup(L"sup", TRUE, rate, client_group, nullptr, nullptr, 0, &s->group, &revised,
                                   opc::IID_IOPCItemMgt, reinterpret_cast<LPUNKNOWN*>(s->items.GetAddressOf())))) {
        return false;
    }
    std::vector<std::wstring> copy = ids;
    std::vector<opc::OPCITEMDEF> defs(ids.size());
    for (std::size_t i = 0; i < ids.size(); ++i) {
        defs[i] = opc::OPCITEMDEF();
        defs[i].szItemID = &copy[i][0];
        defs[i].bActive = TRUE;
        defs[i].hClient = static_cast<opc::OPCHANDLE>(700 + i);
    }
    opc::OPCITEMRESULT* res = nullptr;
    HRESULT* err = nullptr;
    const HRESULT hr = s->items->AddItems(static_cast<DWORD>(ids.size()), defs.data(), &res, &err);
    for (std::size_t i = 0; res && i < ids.size(); ++i) s->h.push_back(res[i].hServer);
    CoTaskMemFree(res);
    CoTaskMemFree(err);
    s->items.As(&s->sync);
    return hr == S_OK;
}

HRESULT read_one(Session& s, std::size_t index, LONG* value) {
    opc::OPCITEMSTATE* st = nullptr;
    HRESULT* e = nullptr;
    opc::OPCHANDLE h = s.h[index];
    const HRESULT hr = s.sync->Read(opc::OPC_DS_DEVICE, 1, &h, &st, &e);
    if (st != nullptr) {
        if (value != nullptr) *value = st[0].vDataValue.vt == VT_I4 ? st[0].vDataValue.lVal : 0;
        VariantClear(&st[0].vDataValue);
    }
    CoTaskMemFree(st);
    CoTaskMemFree(e);
    return hr;
}

// Quality per data change for one client handle, in arrival order.
class QualitySink : public opc::IOPCDataCallback {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (riid == IID_IUnknown || riid == opc::IID_IOPCDataCallback) {
            *ppv = static_cast<opc::IOPCDataCallback*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG r = --refs_;
        if (r == 0) delete this;
        return r;
    }
    STDMETHODIMP OnDataChange(DWORD transid, opc::OPCHANDLE, HRESULT, HRESULT, DWORD n, opc::OPCHANDLE* c,
                              VARIANT*, WORD* q, FILETIME*, HRESULT*) override {
        std::lock_guard<std::mutex> lock(m_);
        if (transid != 0) refreshes_.push_back(transid);
        for (DWORD i = 0; i < n; ++i) seen_.push_back(std::make_pair(c[i], q[i]));
        return S_OK;
    }
    STDMETHODIMP OnReadComplete(DWORD transid, opc::OPCHANDLE, HRESULT, HRESULT, DWORD n, opc::OPCHANDLE*,
                                VARIANT*, WORD*, FILETIME*, HRESULT* e) override {
        std::lock_guard<std::mutex> lock(m_);
        reads_.push_back(std::make_pair(transid, n > 0 && e != nullptr ? e[0] : S_OK));
        return S_OK;
    }
    // The completions of asynchronous reads: transaction, first item's error.
    std::vector<std::pair<DWORD, HRESULT>> reads() {
        std::lock_guard<std::mutex> lock(m_);
        return reads_;
    }
    STDMETHODIMP OnWriteComplete(DWORD, opc::OPCHANDLE, HRESULT, DWORD, opc::OPCHANDLE*,
                                 HRESULT*) override { return S_OK; }
    STDMETHODIMP OnCancelComplete(DWORD, opc::OPCHANDLE) override { return S_OK; }
    // The qualities seen for a client handle, from position "from" on.
    std::vector<WORD> qualities(opc::OPCHANDLE client, std::size_t from = 0) {
        std::lock_guard<std::mutex> lock(m_);
        std::vector<WORD> out;
        for (std::size_t i = from; i < seen_.size(); ++i) {
            if (seen_[i].first == client) out.push_back(seen_[i].second);
        }
        return out;
    }
    std::size_t size() {
        std::lock_guard<std::mutex> lock(m_);
        return seen_.size();
    }

private:
    std::atomic<ULONG> refs_{0};
    std::mutex m_;
    std::vector<std::pair<opc::OPCHANDLE, WORD>> seen_;
    std::vector<std::pair<DWORD, HRESULT>> reads_;
    std::vector<DWORD> refreshes_;

public:
    // A refresh with this transaction has completed.
    bool refreshed(DWORD transid) {
        std::lock_guard<std::mutex> lock(m_);
        for (DWORD t : refreshes_) {
            if (t == transid) return true;
        }
        return false;
    }
};

bool contains(const std::vector<WORD>& v, WORD q) {
    for (WORD x : v) {
        if (x == q) return true;
    }
    return false;
}

// ADR-0035: starts the test server and keeps it running, allowing its
// first start by Windows the product's call time-out (30 s). For tests whose
// own time-outs are deliberately short, so that the timed part does not
// include the start of the test server process.
ComPtr<IUnknown> start_test_server() {
    const ULONGLONG t0 = GetTickCount64();
    ComPtr<IUnknown> held;
    const HRESULT hr = CoCreateInstance(spancom::opcsim::CLSID_TestSim, nullptr, CLSCTX_LOCAL_SERVER, IID_IUnknown,
                                        reinterpret_cast<void**>(held.GetAddressOf()));
    const ULONGLONG took = GetTickCount64() - t0;
    std::printf("    test server started: 0x%08lX after %llu ms\n", static_cast<unsigned long>(hr), took);
    CHECK(SUCCEEDED(hr));
    CHECK(took < 30000);
    return held;
}

}  // namespace

TEST_CASE("facade.tc407_hung_server") {
    // TC-407 (REL-005): the server hangs in a call. The call fails at the
    // time-out; while the hang lasts, the session's next call is refused at
    // once and its items show bad quality (ADR-0021); another session goes
    // on; after the hang the session works again with good values.
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        const ComPtr<IUnknown> running = start_test_server();  // ADR-0035
        Bench bench;
        bench.connector_settings.call_timeout_ms = 1500;
        bench.facade_timeout_ms = 2000;
        CHECK(bench.start());
        ComPtr<IClassFactory> factory;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", &factory)));
        Session a;
        Session b;
        CHECK(open_session(factory.Get(), {L"Hang.Read", L"Static.Int4"}, 61, 100, &a));
        CHECK(open_session(factory.Get(), {L"Static.Int4", L"Control.ReleaseHang"}, 62, 100, &b));
        ComPtr<IConnectionPointContainer> cpc;
        a.items.As(&cpc);
        ComPtr<IConnectionPoint> cp;
        CHECK(cpc && SUCCEEDED(cpc->FindConnectionPoint(opc::IID_IOPCDataCallback, &cp)));
        ComPtr<QualitySink> sink(new QualitySink);
        DWORD cookie = 0;
        CHECK(cp && SUCCEEDED(cp->Advise(sink.Get(), &cookie)));
        CHECK(wait_until([&] { return contains(sink->qualities(701), opc::OPC_QUALITY_GOOD); }, 5000));

        ULONGLONG t0 = GetTickCount64();
        const HRESULT hung = read_one(a, 0, nullptr);
        const ULONGLONG took = GetTickCount64() - t0;
        std::printf("    hung read: 0x%08lX after %llu ms\n", static_cast<unsigned long>(hung), took);
        CHECK(hung == static_cast<HRESULT>(spancom::codec::TUNNEL_E_TIMEOUT));
        CHECK(took >= 1900 && took < 5000);
        Sleep(300);  // the connector has marked the session suspect
        t0 = GetTickCount64();
        const HRESULT refused = read_one(a, 1, nullptr);
        const ULONGLONG refused_ms = GetTickCount64() - t0;
        std::printf("    next call on the hung session: 0x%08lX after %llu ms\n",
                    static_cast<unsigned long>(refused), refused_ms);
        CHECK(refused == static_cast<HRESULT>(spancom::codec::TUNNEL_E_SERVER_UNAVAILABLE));
        CHECK(refused_ms < 1000);
        CHECK(wait_until([&] { return contains(sink->qualities(701), opc::OPC_QUALITY_COMM_FAILURE); }, 3000));
        LONG v = 0;
        CHECK(read_one(b, 0, &v) == S_OK && v == 1234);  // the other session goes on
        // Release the hang; the session recovers, with good quality again.
        const std::size_t mark = sink->size();
        VARIANT t;
        VariantInit(&t);
        t.vt = VT_BOOL;
        t.boolVal = VARIANT_TRUE;
        HRESULT* we = nullptr;
        opc::OPCHANDLE rel = b.h[1];
        CHECK(b.sync->Write(1, &rel, &t, &we) == S_OK);
        CoTaskMemFree(we);
        CHECK(wait_until([&] { return read_one(a, 1, &v) == S_OK; }, 5000));
        CHECK(v == 1234);
        CHECK(wait_until([&] { return contains(sink->qualities(701, mark), opc::OPC_QUALITY_GOOD); }, 5000));
        std::printf("    after the release: read again works, Static.Int4 good again\n");
        cp->Unadvise(cookie);
        cp.Reset();
        cpc.Reset();
        a = Session();
        b = Session();
        bench.stop();
    }
    run_sim(L"-unregserver");
}

TEST_CASE("facade.tc408_server_restart") {
    // TC-408 (REL-005): the real server stops (its process is killed while a
    // subscription runs): bad quality, then automatic recovery without any
    // call by the client.
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        Bench bench;
        bench.connector_settings.status_poll_ms = 500;
        bench.connector_settings.reconnect_first_ms = 500;
        CHECK(bench.start());
        ComPtr<IClassFactory> factory;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", &factory)));
        Session a;
        CHECK(open_session(factory.Get(), {L"Ramp.Int4", L"Static.Int4"}, 71, 100, &a));
        ComPtr<IConnectionPointContainer> cpc;
        a.items.As(&cpc);
        ComPtr<IConnectionPoint> cp;
        CHECK(cpc && SUCCEEDED(cpc->FindConnectionPoint(opc::IID_IOPCDataCallback, &cp)));
        ComPtr<QualitySink> sink(new QualitySink);
        DWORD cookie = 0;
        CHECK(cp && SUCCEEDED(cp->Advise(sink.Get(), &cookie)));
        CHECK(wait_until([&] { return contains(sink->qualities(701), opc::OPC_QUALITY_GOOD); }, 5000));
        const std::size_t before = sink->size();
        const ULONGLONG t0 = GetTickCount64();
        const int killed = kill_opcsim();
        std::printf("    test server processes ended: %d\n", killed);
        CHECK(killed >= 1);
        CHECK(wait_until([&] { return contains(sink->qualities(701, before), opc::OPC_QUALITY_COMM_FAILURE); }, 5000));
        const ULONGLONG bad_ms = GetTickCount64() - t0;
        const std::size_t after_bad = sink->size();
        CHECK(wait_until([&] { return contains(sink->qualities(701, after_bad), opc::OPC_QUALITY_GOOD); }, 15000));
        const ULONGLONG good_ms = GetTickCount64() - t0;
        std::printf("    bad quality after %llu ms; good again after %llu ms (server started again, group rebuilt)\n",
                    bad_ms, good_ms);
        LONG v = 0;
        CHECK(read_one(a, 1, &v) == S_OK && v == 1234);  // the same handles work again
        cp->Unadvise(cookie);
        cp.Reset();
        cpc.Reset();
        a = Session();
        bench.stop();
    }
    run_sim(L"-unregserver");
}

namespace {

// After advising: current values for every item, since the first data
// change may have come before the callback was connected.
void refresh_now(Session& s) {
    ComPtr<opc::IOPCAsyncIO2> async;
    s.items.As(&async);
    DWORD cancel = 0;
    if (async) async->Refresh2(opc::OPC_DS_CACHE, 1, &cancel);
}

std::size_t count_of(const std::vector<WORD>& v, WORD q) {
    std::size_t n = 0;
    for (WORD x : v) {
        if (x == q) ++n;
    }
    return n;
}

// Every client handle from first to first + n - 1 has quality q at least once
// from position "from" on.
bool all_have(QualitySink& sink, opc::OPCHANDLE first, std::size_t n, WORD q, std::size_t from) {
    for (std::size_t i = 0; i < n; ++i) {
        if (!contains(sink.qualities(static_cast<opc::OPCHANDLE>(first + i), from), q)) return false;
    }
    return true;
}

}  // namespace

TEST_CASE("facade.tc401_to_tc404_link_cut_and_replay") {
    // TC-401 (REL-002): with 1 000 subscribed items the cable is cut. Every
    // item is reported once as bad, communication failure (0x18).
    // TC-402: the client's objects stay valid during the cut.
    // TC-403 (REL-004): a write during the cut fails at once with the tunnel
    // code, and nothing reaches the server after the reconnection. An
    // asynchronous read outstanding at the cut completes with a failure
    // (Part 2, 5.4).
    // TC-404 (TUN-006): the cable is restored; the session is rebuilt and
    // values return to good without any call by the client.
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        Bench bench;
        bench.use_relay = true;
        CHECK(bench.start());
        ComPtr<IClassFactory> factory;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", &factory)));
        const std::size_t kItems = 1000;
        std::vector<std::wstring> ids(kItems, L"Static.Int4");
        ids.push_back(L"Writable.Int4");  // client handle 700 + 1000
        Session a;
        CHECK(open_session(factory.Get(), ids, 81, 100, &a));
        ComPtr<IConnectionPointContainer> cpc;
        a.items.As(&cpc);
        ComPtr<IConnectionPoint> cp;
        CHECK(cpc && SUCCEEDED(cpc->FindConnectionPoint(opc::IID_IOPCDataCallback, &cp)));
        ComPtr<QualitySink> sink(new QualitySink);
        DWORD cookie = 0;
        CHECK(cp && SUCCEEDED(cp->Advise(sink.Get(), &cookie)));
        refresh_now(a);
        CHECK(wait_until([&] { return all_have(*sink.Get(), 700, kItems + 1, opc::OPC_QUALITY_GOOD, 0); }, 10000));
        // No refresh may be outstanding at the cut: it would be completed
        // with a failure too, as Part 2, 5.4 requires, and counted here.
        const ULONGLONG r0 = GetTickCount64();
        CHECK(wait_until([&] { return sink->refreshed(1); }, 30000));
        std::printf("    refresh before the cut completed after %llu ms%c", GetTickCount64() - r0, 10);
        LONG before = 0;
        CHECK(read_one(a, kItems, &before) == S_OK);

        const std::size_t mark = sink->size();
        const ULONGLONG t0 = GetTickCount64();
        bench.relay->cut();
        // Sent into the cut cable: no answer can come.
        ComPtr<opc::IOPCAsyncIO2> async;
        a.items.As(&async);
        DWORD cancel = 0;
        HRESULT* ae = nullptr;
        opc::OPCHANDLE h0 = a.h[0];
        CHECK(async && async->Read(1, &h0, 555, &cancel, &ae) == S_OK);
        CoTaskMemFree(ae);
        CHECK(wait_until([&] { return !bench.facade->link_up(); }, 10000));
        const ULONGLONG detect_ms = GetTickCount64() - t0;
        CHECK(wait_until([&] { return all_have(*sink.Get(), 700, kItems + 1, opc::OPC_QUALITY_COMM_FAILURE, mark); },
                         5000));
        const ULONGLONG bad_ms = GetTickCount64() - t0;
        Sleep(500);  // nothing more may follow
        std::size_t once = 0;
        for (std::size_t i = 0; i <= kItems; ++i) {
            if (count_of(sink->qualities(static_cast<opc::OPCHANDLE>(700 + i), mark), opc::OPC_QUALITY_COMM_FAILURE) == 1) {
                ++once;
            }
        }
        std::printf("    TC-401: link loss detected after %llu ms; %zu of %zu items reported bad (0x18) exactly once, "
                    "all within %llu ms of the cut\n",
                    detect_ms, once, kItems + 1, bad_ms);
        CHECK(once == kItems + 1);
        bool interrupted = false;
        for (const auto& r : sink->reads()) {
            if (r.first == 555 && r.second == static_cast<HRESULT>(spancom::codec::TUNNEL_E_INTERRUPTED)) interrupted = true;
        }
        std::printf("    outstanding asynchronous read completed with TUNNEL_E_INTERRUPTED: %s\n",
                    interrupted ? "yes" : "no");
        CHECK(interrupted);

        // TC-402: the objects stay valid.
        opc::OPCSERVERSTATUS* st = nullptr;
        CHECK(a.server->GetStatus(&st) == S_OK);
        if (st != nullptr) {
            std::printf("    TC-402: GetStatus during the cut: state %d (suspended = 4), groups %lu\n",
                        static_cast<int>(st->dwServerState), static_cast<unsigned long>(st->dwGroupCount));
            CHECK(st->dwServerState == opc::OPC_STATUS_SUSPENDED);
            CHECK(st->dwGroupCount == 1);
            CoTaskMemFree(st->szVendorInfo);
            CoTaskMemFree(st);
        }
        ComPtr<opc::IOPCGroupStateMgt> state;
        a.items.As(&state);
        DWORD rate = 0;
        CHECK(state && state->GetState(&rate, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr) == S_OK);
        CHECK(rate == 100);

        // TC-403: a write fails at once.
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_I4;
        v.lVal = before + 4242;
        HRESULT* we = nullptr;
        opc::OPCHANDLE hw = a.h[kItems];
        const ULONGLONG w0 = GetTickCount64();
        const HRESULT wr = a.sync->Write(1, &hw, &v, &we);
        const ULONGLONG w_ms = GetTickCount64() - w0;
        CoTaskMemFree(we);
        std::printf("    TC-403: write during the cut: 0x%08lX after %llu ms\n", static_cast<unsigned long>(wr), w_ms);
        CHECK(wr == static_cast<HRESULT>(spancom::codec::TUNNEL_E_LINK_DOWN));
        CHECK(w_ms < 100);

        // TC-404: restored. The test makes no call until good values are back.
        const std::size_t mark2 = sink->size();
        const ULONGLONG t1 = GetTickCount64();
        bench.relay->restore();
        CHECK(wait_until([&] { return all_have(*sink.Get(), 700, kItems + 1, opc::OPC_QUALITY_GOOD, mark2); }, 20000));
        const ULONGLONG back_ms = GetTickCount64() - t1;
        std::printf("    TC-404: cable restored; all %zu items good again after %llu ms, with no call by the client\n",
                    kItems + 1, back_ms);
        LONG v0 = 0;
        CHECK(read_one(a, 0, &v0) == S_OK);
        CHECK(v0 == 1234);  // the client's handles work unchanged
        LONG after = 0;
        CHECK(read_one(a, kItems, &after) == S_OK);
        std::printf("    TC-403: Writable.Int4 before the cut %ld, after the reconnection %ld (the refused write never arrived)\n",
                    static_cast<long>(before), static_cast<long>(after));
        CHECK(after == before);
        // A write works again.
        v.lVal = before + 1;
        we = nullptr;
        CHECK(a.sync->Write(1, &hw, &v, &we) == S_OK);
        CoTaskMemFree(we);
        CHECK(read_one(a, kItems, &after) == S_OK && after == before + 1);
        v.lVal = before;  // put it back
        we = nullptr;
        a.sync->Write(1, &hw, &v, &we);
        CoTaskMemFree(we);
        cp->Unadvise(cookie);
        cp.Reset();
        cpc.Reset();
        state.Reset();
        async.Reset();
        a = Session();
        bench.stop();
    }
    run_sim(L"-unregserver");
}

namespace {

// The last quality per client handle 700 + i, and how many are good.
class CountingSink : public opc::IOPCDataCallback {
public:
    explicit CountingSink(std::size_t n) : last_(n, 0) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (riid == IID_IUnknown || riid == opc::IID_IOPCDataCallback) {
            *ppv = static_cast<opc::IOPCDataCallback*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG r = --refs_;
        if (r == 0) delete this;
        return r;
    }
    STDMETHODIMP OnDataChange(DWORD, opc::OPCHANDLE, HRESULT, HRESULT, DWORD n, opc::OPCHANDLE* c,
                              VARIANT*, WORD* q, FILETIME*, HRESULT*) override {
        std::lock_guard<std::mutex> lock(m_);
        for (DWORD i = 0; i < n; ++i) {
            const std::size_t k = c[i] - 700;
            if (k >= last_.size()) continue;
            if (last_[k] == opc::OPC_QUALITY_GOOD) --good_;
            if (last_[k] == opc::OPC_QUALITY_COMM_FAILURE) --bad_;
            last_[k] = q[i];
            if (q[i] == opc::OPC_QUALITY_GOOD) ++good_;
            if (q[i] == opc::OPC_QUALITY_COMM_FAILURE) ++bad_;
        }
        return S_OK;
    }
    STDMETHODIMP OnReadComplete(DWORD, opc::OPCHANDLE, HRESULT, HRESULT, DWORD, opc::OPCHANDLE*,
                                VARIANT*, WORD*, FILETIME*, HRESULT*) override { return S_OK; }
    STDMETHODIMP OnWriteComplete(DWORD, opc::OPCHANDLE, HRESULT, DWORD, opc::OPCHANDLE*,
                                 HRESULT*) override { return S_OK; }
    STDMETHODIMP OnCancelComplete(DWORD, opc::OPCHANDLE) override { return S_OK; }
    std::size_t good() {
        std::lock_guard<std::mutex> lock(m_);
        return good_;
    }
    std::size_t bad() {
        std::lock_guard<std::mutex> lock(m_);
        return bad_;
    }

private:
    std::atomic<ULONG> refs_{0};
    std::mutex m_;
    std::vector<WORD> last_;
    std::size_t good_ = 0;
    std::size_t bad_ = 0;
};

}  // namespace

TEST_CASE("facade.tc405_replay_50000_items") {
    // TC-405 (Part 2, 6.7): the time to rebuild 50 000 items after a
    // reconnection, measured from the restored cable to all values good.
    // The target of 30 s is for the lab LAN; this is the bench figure.
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        Bench bench;
        bench.use_relay = true;
        CHECK(bench.start());
        ComPtr<IClassFactory> factory;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", &factory)));
#if defined(__SANITIZE_ADDRESS__)
        // The AddressSanitizer build runs many times slower: there the test
        // checks the function with 10 000 items, and the time is not judged.
        const std::size_t kPer = 5000;
#else
        const std::size_t kPer = 25000;
#endif
        std::vector<std::wstring> ids(kPer, L"Static.Int4");
        Session s[2];
        ComPtr<CountingSink> sinks[2];
        ComPtr<IConnectionPoint> points[2];
        DWORD cookies[2] = {0, 0};
        for (int i = 0; i < 2; ++i) {
            CHECK(open_session(factory.Get(), ids, 90 + i, 1000, &s[i]));
            ComPtr<IConnectionPointContainer> cpc;
            s[i].items.As(&cpc);
            CHECK(cpc && SUCCEEDED(cpc->FindConnectionPoint(opc::IID_IOPCDataCallback, &points[i])));
            sinks[i] = ComPtr<CountingSink>(new CountingSink(kPer));
            CHECK(points[i] && SUCCEEDED(points[i]->Advise(sinks[i].Get(), &cookies[i])));
            refresh_now(s[i]);
        }
        auto all = [&](bool good) {
            for (int i = 0; i < 2; ++i) {
                if ((good ? sinks[i]->good() : sinks[i]->bad()) != kPer) return false;
            }
            return true;
        };
        CHECK(wait_until([&] { return all(true); }, 30000));
        bench.relay->cut();
        CHECK(wait_until([&] { return all(false); }, 10000));
        const ULONGLONG t0 = GetTickCount64();
        bench.relay->restore();
        CHECK(wait_until([&] { return all(true); }, 60000));
        const ULONGLONG ms = GetTickCount64() - t0;
        std::printf("    TC-405: %zu items in two sessions rebuilt, all good again %llu ms after the cable was restored "
                    "(includes the reconnection)\n",
                    2 * kPer, ms);
#if !defined(__SANITIZE_ADDRESS__)
        CHECK(ms < 30000);
#endif
        for (int i = 0; i < 2; ++i) {
            points[i]->Unadvise(cookies[i]);
            points[i].Reset();
            s[i] = Session();
        }
        bench.stop();
    }
    run_sim(L"-unregserver");
}

namespace {

// Static.Int4's timestamp read through a server object (synchronous read).
bool static_stamp(opc::IOPCServer* server, FILETIME* out) {
    opc::OPCHANDLE hg = 0;
    DWORD revised = 0;
    ComPtr<opc::IOPCItemMgt> items;
    if (FAILED(server->AddGroup(L"clock", TRUE, 1000, 1, nullptr, nullptr, 0, &hg, &revised, opc::IID_IOPCItemMgt,
                                reinterpret_cast<LPUNKNOWN*>(items.GetAddressOf())))) {
        return false;
    }
    wchar_t id[] = L"Static.Int4";
    opc::OPCITEMDEF def = opc::OPCITEMDEF();
    def.szItemID = id;
    def.bActive = TRUE;
    opc::OPCITEMRESULT* res = nullptr;
    HRESULT* err = nullptr;
    const HRESULT hr = items->AddItems(1, &def, &res, &err);
    opc::OPCHANDLE h = res != nullptr ? res[0].hServer : 0;
    CoTaskMemFree(res);
    CoTaskMemFree(err);
    if (hr != S_OK) return false;
    ComPtr<opc::IOPCSyncIO> sync;
    items.As(&sync);
    opc::OPCITEMSTATE* st = nullptr;
    HRESULT* e = nullptr;
    const HRESULT rr = sync ? sync->Read(opc::OPC_DS_DEVICE, 1, &h, &st, &e) : E_NOINTERFACE;
    if (st != nullptr) {
        *out = st[0].ftTimeStamp;
        VariantClear(&st[0].vDataValue);
    }
    CoTaskMemFree(st);
    CoTaskMemFree(e);
    items.Reset();
    server->RemoveGroup(hg, TRUE);
    return rr == S_OK;
}

}  // namespace

TEST_CASE("facade.tc406_clock_difference") {
    // TC-406 (REL-010): the server-side node's clock is 10 minutes ahead (a
    // test setting shifts the clock it announces). The difference is measured
    // and shown; timestamps reach the client unchanged.
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        Bench bench;
        bench.server_clock_skew_ms = 600000;
        CHECK(bench.start());
        const std::int64_t offset = bench.client_link->status().clock_offset_ms;
        std::printf("    TC-406: clock difference measured by the client node: %lld ms (server announced +600000)\n",
                    static_cast<long long>(offset));
        CHECK(offset > 598000 && offset < 602000);
        ComPtr<opc::IOPCServer> direct;
        CHECK(SUCCEEDED(CoCreateInstance(spancom::opcsim::CLSID_TestSim, nullptr, CLSCTX_LOCAL_SERVER,
                                         opc::IID_IOPCServer, reinterpret_cast<void**>(direct.GetAddressOf()))));
        ComPtr<IClassFactory> factory;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", &factory)));
        ComPtr<opc::IOPCServer> tunnel;
        CHECK(factory && SUCCEEDED(factory->CreateInstance(nullptr, opc::IID_IOPCServer,
                                                           reinterpret_cast<void**>(tunnel.GetAddressOf()))));
        FILETIME a = {};
        FILETIME b = {};
        CHECK(direct && static_stamp(direct.Get(), &a));
        CHECK(tunnel && static_stamp(tunnel.Get(), &b));
        std::printf("    timestamp direct %08lX%08lX, through the tunnel %08lX%08lX\n",
                    static_cast<unsigned long>(a.dwHighDateTime), static_cast<unsigned long>(a.dwLowDateTime),
                    static_cast<unsigned long>(b.dwHighDateTime), static_cast<unsigned long>(b.dwLowDateTime));
        // The direct client and the tunnel each start a copy of the test
        // server, which stamps its static items when it starts: the stamps
        // differ by milliseconds. Shifted by the clock difference, they would
        // differ by 600 s.
        auto u64 = [](const FILETIME& f) {
            return static_cast<std::int64_t>((static_cast<std::uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime);
        };
        FILETIME nf;
        GetSystemTimeAsFileTime(&nf);
        const std::int64_t apart_ms = (u64(b) - u64(a)) / 10000;
        const std::int64_t age_ms = (u64(nf) - u64(b)) / 10000;
        std::printf("    the stamps differ by %lld ms; the tunnel's is %lld ms old\n",
                    static_cast<long long>(apart_ms), static_cast<long long>(age_ms));
        CHECK(apart_ms > -5000 && apart_ms < 5000);
        CHECK(age_ms >= 0 && age_ms < 60000);
        tunnel.Reset();
        direct.Reset();
        bench.stop();
    }
    run_sim(L"-unregserver");
}

namespace {

std::string ascii(const wchar_t* w) {
    std::string s;
    for (; w != nullptr && *w != 0; ++w) s.push_back(*w < 128 ? static_cast<char>(*w) : '?');
    return s;
}

// The attributes from an item enumerator's current position, as text without
// the server handles (the facade gives its own, Part 2, 5.4).
void list_attributes(opc::IEnumOPCItemAttributes* e, ULONG batch, std::vector<std::string>* t,
                     const std::string& prefix) {
    for (;;) {
        opc::OPCITEMATTRIBUTES* a = nullptr;
        ULONG got = 0;
        const HRESULT hr = e->Next(batch, &a, &got);
        t->push_back(prefix + " Next(" + std::to_string(batch) + "): " + hx(hr) + " fetched " + std::to_string(got));
// The server fills the first "got" entries.
#pragma warning(push)
#pragma warning(disable : 6001)
        for (ULONG i = 0; i < got; ++i) {
            t->push_back(prefix + "   " + ascii(a[i].szItemID) + " path '" + ascii(a[i].szAccessPath) + "' active " +
                         std::to_string(a[i].bActive) + " client " + std::to_string(a[i].hClient) + " rights " +
                         std::to_string(a[i].dwAccessRights) + " requested " + std::to_string(a[i].vtRequestedDataType) +
                         " canonical " + std::to_string(a[i].vtCanonicalDataType) + " EU " +
                         std::to_string(static_cast<int>(a[i].dwEUType)) + " EU info vt " +
                         std::to_string(a[i].vEUInfo.vt) + " blob " + std::to_string(a[i].dwBlobSize));
            CoTaskMemFree(a[i].szItemID);
            CoTaskMemFree(a[i].szAccessPath);
            CoTaskMemFree(a[i].pBlob);
            VariantClear(&a[i].vEUInfo);
        }
#pragma warning(pop)
        CoTaskMemFree(a);
        if (hr != S_OK || got == 0) break;
    }
}

std::vector<std::string> enum_names(IEnumString* e) {
    std::vector<std::string> out;
    LPOLESTR s = nullptr;
    ULONG got = 0;
    while (e->Next(1, &s, &got) == S_OK && got == 1) {
        out.push_back(ascii(s));
        CoTaskMemFree(s);
    }
    return out;
}

// The scripted client for the group and item enumerators, SetName and
// CloneGroup (DA 2.05a 4.4.4.6, 4.5.2.7, 4.5.3.3, 4.5.3.4).
std::vector<std::string> script_enum(opc::IOPCServer* server) {
    std::vector<std::string> t;
    opc::OPCHANDLE hg = 0;
    DWORD revised = 0;
    ComPtr<opc::IOPCItemMgt> items;
    HRESULT hr = server->AddGroup(L"g1", TRUE, 1000, 50, nullptr, nullptr, 0, &hg, &revised, opc::IID_IOPCItemMgt,
                                  reinterpret_cast<LPUNKNOWN*>(items.GetAddressOf()));
    t.push_back("AddGroup g1: " + hx(hr));
    if (!items) return t;
    wchar_t a[] = L"Static.Int4";
    wchar_t b[] = L"Writable.Int4";
    wchar_t c[] = L"Static.R8";
    opc::OPCITEMDEF defs[3] = {};
    defs[0].szItemID = a;
    defs[0].bActive = TRUE;
    defs[0].hClient = 11;
    defs[1].szItemID = b;
    defs[1].bActive = FALSE;
    defs[1].hClient = 12;
    defs[1].vtRequestedDataType = VT_R8;
    defs[2].szItemID = c;
    defs[2].bActive = TRUE;
    defs[2].hClient = 13;
    opc::OPCITEMRESULT* res = nullptr;
    HRESULT* err = nullptr;
    hr = items->AddItems(3, defs, &res, &err);
    t.push_back("AddItems: " + hx(hr));
    opc::OPCHANDLE h1 = res != nullptr ? res[1].hServer : 0;
    CoTaskMemFree(res);
    CoTaskMemFree(err);
    ComPtr<opc::IOPCItemMgt> empty;
    opc::OPCHANDLE he = 0;
    hr = server->AddGroup(L"empty", FALSE, 2000, 51, nullptr, nullptr, 0, &he, &revised, opc::IID_IOPCItemMgt,
                          reinterpret_cast<LPUNKNOWN*>(empty.GetAddressOf()));
    t.push_back("AddGroup empty: " + hx(hr));

    // Group enumerator.
    ComPtr<IEnumString> names;
    hr = server->CreateGroupEnumerator(opc::OPC_ENUM_PRIVATE, IID_IEnumString,
                                       reinterpret_cast<LPUNKNOWN*>(names.GetAddressOf()));
    std::string line = "CreateGroupEnumerator private, names: " + hx(hr);
    if (names) {
        for (const std::string& n : enum_names(names.Get())) line += " " + n;
    }
    t.push_back(line);
    ComPtr<IEnumUnknown> objects;
    hr = server->CreateGroupEnumerator(opc::OPC_ENUM_ALL, IID_IEnumUnknown,
                                       reinterpret_cast<LPUNKNOWN*>(objects.GetAddressOf()));
    ULONG count = 0;
    std::string kinds;
    if (objects) {
        IUnknown* u = nullptr;
        ULONG got = 0;
        while (objects->Next(1, &u, &got) == S_OK && got == 1) {
            ++count;
            ComPtr<opc::IOPCGroupStateMgt> st;
            kinds += SUCCEEDED(u->QueryInterface(opc::IID_IOPCGroupStateMgt, reinterpret_cast<void**>(st.GetAddressOf())))
                         ? " group"
                         : " other";
            u->Release();
        }
    }
    t.push_back("CreateGroupEnumerator all, objects: " + hx(hr) + " count " + std::to_string(count) + kinds);
    ComPtr<IEnumString> pub;
    hr = server->CreateGroupEnumerator(opc::OPC_ENUM_PUBLIC, IID_IEnumString,
                                       reinterpret_cast<LPUNKNOWN*>(pub.GetAddressOf()));
    t.push_back("CreateGroupEnumerator public: " + hx(hr) + (pub ? " enumerator" : " none") + " count " +
                std::to_string(pub ? enum_names(pub.Get()).size() : 0));
    ComPtr<IUnknown> bad;
    hr = server->CreateGroupEnumerator(opc::OPC_ENUM_ALL, opc::IID_IOPCServer, bad.GetAddressOf());
    t.push_back("CreateGroupEnumerator other interface: " + hx(hr));
    hr = server->CreateGroupEnumerator(static_cast<opc::OPCENUMSCOPE>(9), IID_IEnumString, bad.ReleaseAndGetAddressOf());
    t.push_back("CreateGroupEnumerator bad scope: " + hx(hr));

    // Item enumerator.
    ComPtr<IUnknown> eu;
    hr = items->CreateEnumerator(opc::IID_IEnumOPCItemAttributes, eu.GetAddressOf());
    t.push_back("CreateEnumerator: " + hx(hr));
    ComPtr<opc::IEnumOPCItemAttributes> e;
    if (eu) eu.As(&e);
    if (e) {
        list_attributes(e.Get(), 2, &t, "items");
        t.push_back("Reset: " + hx(e->Reset()));
        t.push_back("Skip(2): " + hx(e->Skip(2)));
        ComPtr<opc::IEnumOPCItemAttributes> copy;
        t.push_back("Clone: " + hx(e->Clone(&copy)));
        if (copy) list_attributes(copy.Get(), 10, &t, "clone");
        t.push_back("Skip(5): " + hx(e->Skip(5)));
    }
    hr = items->CreateEnumerator(opc::IID_IOPCItemMgt, bad.ReleaseAndGetAddressOf());
    t.push_back("CreateEnumerator other interface: " + hx(hr) + (bad ? " object" : " none"));
    if (empty) {
        hr = empty->CreateEnumerator(opc::IID_IEnumOPCItemAttributes, bad.ReleaseAndGetAddressOf());
        t.push_back("CreateEnumerator empty group: " + hx(hr) + (bad ? " object" : " none"));
    }

    // SetName.
    ComPtr<opc::IOPCGroupStateMgt> st;
    items.As(&st);
    if (!st) return t;
    t.push_back("SetName to a name in use: " + hx(st->SetName(L"empty")));
    t.push_back("SetName: " + hx(st->SetName(L"renamed")));
    DWORD rate = 0;
    BOOL active = FALSE;
    LPWSTR nm = nullptr;
    LONG bias = 0;
    FLOAT deadband = 0.0f;
    DWORD lcid = 0;
    opc::OPCHANDLE client = 0;
    opc::OPCHANDLE sh = 0;
    hr = st->GetState(&rate, &active, &nm, &bias, &deadband, &lcid, &client, &sh);
    t.push_back("GetState after SetName: " + hx(hr) + " name " + ascii(nm));
    CoTaskMemFree(nm);

    // CloneGroup.
    hr = st->CloneGroup(L"empty", opc::IID_IOPCItemMgt, bad.ReleaseAndGetAddressOf());
    t.push_back("CloneGroup to a name in use: " + hx(hr));
    ComPtr<opc::IOPCItemMgt> clone;
    hr = st->CloneGroup(L"copy", opc::IID_IOPCItemMgt, reinterpret_cast<LPUNKNOWN*>(clone.GetAddressOf()));
    t.push_back("CloneGroup copy: " + hx(hr));
    if (clone) {
        ComPtr<opc::IOPCGroupStateMgt> cst;
        clone.As(&cst);
        nm = nullptr;
        if (cst) hr = cst->GetState(&rate, &active, &nm, &bias, &deadband, &lcid, &client, &sh);
        t.push_back("clone GetState: " + hx(hr) + " rate " + std::to_string(rate) + " active " + std::to_string(active) +
                    " name " + ascii(nm) + " client " + std::to_string(client) + " deadband " +
                    std::to_string(deadband));
        CoTaskMemFree(nm);
        ComPtr<IUnknown> ceu;
        hr = clone->CreateEnumerator(opc::IID_IEnumOPCItemAttributes, ceu.GetAddressOf());
        t.push_back("clone CreateEnumerator: " + hx(hr));
        ComPtr<opc::IEnumOPCItemAttributes> ce;
        if (ceu) ceu.As(&ce);
        if (ce) list_attributes(ce.Get(), 10, &t, "clone items");
        // Independent of the original (4.5.3.4).
        HRESULT* re = nullptr;
        opc::OPCHANDLE x = h1;
        hr = items->RemoveItems(1, &x, &re);
        CoTaskMemFree(re);
        t.push_back("RemoveItems from the original: " + hx(hr));
        ceu.Reset();
        ce.Reset();
        hr = clone->CreateEnumerator(opc::IID_IEnumOPCItemAttributes, ceu.GetAddressOf());
        if (ceu) ceu.As(&ce);
        if (ce) list_attributes(ce.Get(), 10, &t, "clone after");
    }
    ComPtr<opc::IOPCItemMgt> clone2;
    hr = st->CloneGroup(L"", opc::IID_IOPCItemMgt, reinterpret_cast<LPUNKNOWN*>(clone2.GetAddressOf()));
    t.push_back("CloneGroup without a name: " + hx(hr) + (clone2 ? " group" : " none"));
    hr = st->CloneGroup(L"other", opc::IID_IOPCServer, bad.ReleaseAndGetAddressOf());
    t.push_back("CloneGroup other interface: " + hx(hr));
    names.Reset();
    hr = server->CreateGroupEnumerator(opc::OPC_ENUM_PRIVATE, IID_IEnumString,
                                       reinterpret_cast<LPUNKNOWN*>(names.GetAddressOf()));
    line = "groups at the end: " + hx(hr);
    std::size_t n_groups = 0;
    if (names) {
        for (const std::string& n : enum_names(names.Get())) {
            ++n_groups;
            if (n == "renamed" || n == "empty" || n == "copy") line += " " + n;
        }
    }
    t.push_back(line + " count " + std::to_string(n_groups));
    return t;
}

}  // namespace

TEST_CASE("facade.enumerators_clone_equal_to_direct") {
    // The group and item enumerators, SetName and CloneGroup through the
    // tunnel equal to a direct connection (WP-2.12), server handles excepted.
    // Expected results: tests/citations/da-2.05a.md.
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        ComPtr<opc::IOPCServer> direct;
        CHECK(SUCCEEDED(CoCreateInstance(spancom::opcsim::CLSID_TestSim, nullptr, CLSCTX_LOCAL_SERVER,
                                         opc::IID_IOPCServer, reinterpret_cast<void**>(direct.GetAddressOf()))));
        std::vector<std::string> a;
        if (direct) a = script_enum(direct.Get());
        direct.Reset();
        Bench bench;
        CHECK(bench.start());
        ComPtr<IClassFactory> factory;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", &factory)));
        ComPtr<opc::IOPCServer> tunnel;
        CHECK(factory && SUCCEEDED(factory->CreateInstance(nullptr, opc::IID_IOPCServer,
                                                           reinterpret_cast<void**>(tunnel.GetAddressOf()))));
        std::vector<std::string> b;
        if (tunnel) b = script_enum(tunnel.Get());
        tunnel.Reset();
        CHECK(a.size() == b.size() && a.size() > 20);
        for (std::size_t i = 0; i < a.size() || i < b.size(); ++i) {
            const std::string x = i < a.size() ? a[i] : "(none)";
            const std::string y = i < b.size() ? b[i] : "(none)";
            std::printf("    %s %s\n", x == y ? "same" : "DIFF", x.c_str());
            if (x != y) std::printf("         tunnel: %s\n", y.c_str());
            CHECK(x == y);
        }
        bench.stop();
    }
    run_sim(L"-unregserver");
}

TEST_CASE("facade.tc313_public_groups") {
    // TC-313 (DA-010, ADR-0023): no public-group interfaces; the public group
    // enumerator is empty. Also the connection point enumerators (COM).
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        Bench bench;
        CHECK(bench.start());
        ComPtr<IClassFactory> factory;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", &factory)));
        ComPtr<opc::IOPCServer> s;
        CHECK(factory && SUCCEEDED(factory->CreateInstance(nullptr, opc::IID_IOPCServer,
                                                           reinterpret_cast<void**>(s.GetAddressOf()))));
        if (s) {
            ComPtr<IUnknown> x;
            const HRESULT q1 = s->QueryInterface(opc::IID_IOPCServerPublicGroups, reinterpret_cast<void**>(x.GetAddressOf()));
            opc::OPCHANDLE hg = 0;
            DWORD revised = 0;
            ComPtr<opc::IOPCItemMgt> items;
            CHECK(s->AddGroup(L"p", TRUE, 1000, 1, nullptr, nullptr, 0, &hg, &revised, opc::IID_IOPCItemMgt,
                              reinterpret_cast<LPUNKNOWN*>(items.GetAddressOf())) == S_OK);
            HRESULT q2 = E_FAIL;
            if (items) q2 = items->QueryInterface(opc::IID_IOPCPublicGroupStateMgt, reinterpret_cast<void**>(x.ReleaseAndGetAddressOf()));
            ComPtr<IEnumString> pub;
            const HRESULT pe = s->CreateGroupEnumerator(opc::OPC_ENUM_PUBLIC, IID_IEnumString,
                                                        reinterpret_cast<LPUNKNOWN*>(pub.GetAddressOf()));
            std::printf("    TC-313: IOPCServerPublicGroups 0x%08lX, IOPCPublicGroupStateMgt 0x%08lX, public groups enumerator 0x%08lX\n",
                        static_cast<unsigned long>(q1), static_cast<unsigned long>(q2), static_cast<unsigned long>(pe));
            CHECK(q1 == E_NOINTERFACE);
            CHECK(q2 == E_NOINTERFACE);
            CHECK(pe == S_FALSE && pub && enum_names(pub.Get()).empty());
            // Connection point enumerators: one point; its connection once advised.
            ComPtr<IConnectionPointContainer> cpc;
            if (items) items.As(&cpc);
            ComPtr<IEnumConnectionPoints> points;
            CHECK(cpc && cpc->EnumConnectionPoints(&points) == S_OK);
            IConnectionPoint* cp = nullptr;
            ULONG got = 0;
            CHECK(points && points->Next(1, &cp, &got) == S_OK && got == 1);
            if (cp != nullptr) {
                IID iid = {};
                CHECK(cp->GetConnectionInterface(&iid) == S_OK && iid == opc::IID_IOPCDataCallback);
                ComPtr<QualitySink> sink(new QualitySink);
                DWORD cookie = 0;
                CHECK(cp->Advise(sink.Get(), &cookie) == S_OK);
                ComPtr<IEnumConnections> conns;
                CHECK(cp->EnumConnections(&conns) == S_OK);
                CONNECTDATA cd = {};
                CHECK(conns && conns->Next(1, &cd, &got) == S_OK && got == 1 && cd.dwCookie == cookie);
                if (cd.pUnk != nullptr) cd.pUnk->Release();
                cp->Unadvise(cookie);
                cp->Release();
            }
            ComPtr<IConnectionPointContainer> scpc;
            s.As(&scpc);
            ComPtr<IEnumConnectionPoints> spoints;
            CHECK(scpc && scpc->EnumConnectionPoints(&spoints) == S_OK);
        }
        s.Reset();
        bench.stop();
    }
    run_sim(L"-unregserver");
}

namespace {

// ------------------------------------------------------------ TC-315

// Completions of asynchronous calls by transaction, as text (the plain data
// changes of the subscription, transaction 0, depend on timing and are not
// recorded).
class EqSink : public opc::IOPCDataCallback {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (riid == IID_IUnknown || riid == opc::IID_IOPCDataCallback) {
            *ppv = static_cast<opc::IOPCDataCallback*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG r = --refs_;
        if (r == 0) delete this;
        return r;
    }
    STDMETHODIMP OnDataChange(DWORD t, opc::OPCHANDLE g, HRESULT mq, HRESULT me, DWORD n, opc::OPCHANDLE* c,
                              VARIANT* v, WORD* q, FILETIME*, HRESULT* e) override {
        if (t != 0) put(t, "refresh", g, mq, me, n, c, v, q, e);
        return S_OK;
    }
    STDMETHODIMP OnReadComplete(DWORD t, opc::OPCHANDLE g, HRESULT mq, HRESULT me, DWORD n, opc::OPCHANDLE* c,
                                VARIANT* v, WORD* q, FILETIME*, HRESULT* e) override {
        put(t, "read", g, mq, me, n, c, v, q, e);
        return S_OK;
    }
    STDMETHODIMP OnWriteComplete(DWORD t, opc::OPCHANDLE g, HRESULT me, DWORD n, opc::OPCHANDLE* c,
                                 HRESULT* e) override {
        std::string s = "write group " + std::to_string(g) + " master " + hx(me);
        for (DWORD i = 0; i < n; ++i) s += " [" + std::to_string(c[i]) + " " + hx(e[i]) + "]";
        store(t, s);
        return S_OK;
    }
    STDMETHODIMP OnCancelComplete(DWORD t, opc::OPCHANDLE g) override {
        store(t, "cancel group " + std::to_string(g));
        return S_OK;
    }
    // The completion of a transaction, waited for (at most 10 s).
    std::string take(DWORD t) {
        std::unique_lock<std::mutex> lock(m_);
        cv_.wait_for(lock, std::chrono::seconds(10), [&] { return done_.count(t) != 0; });
        auto it = done_.find(t);
        if (it == done_.end()) return "(no completion)";
        const std::string s = it->second;
        done_.erase(it);
        return s;
    }

private:
    void put(DWORD t, const char* what, opc::OPCHANDLE g, HRESULT mq, HRESULT me, DWORD n, opc::OPCHANDLE* c,
             VARIANT* v, WORD* q, HRESULT* e) {
        std::string s = std::string(what) + " group " + std::to_string(g) + " quality " + hx(mq) + " master " + hx(me);
        for (DWORD i = 0; i < n; ++i) {
            s += " [" + std::to_string(c[i]) + " " + hx(e[i]) + " q" + std::to_string(q[i]);
            if (SUCCEEDED(e[i])) s += " " + value_text(v[i]);
            s += "]";
        }
        store(t, s);
    }
    void store(DWORD t, const std::string& s) {
        {
            std::lock_guard<std::mutex> lock(m_);
            done_[t] = s;
        }
        cv_.notify_all();
    }
    std::atomic<ULONG> refs_{0};
    std::mutex m_;
    std::condition_variable cv_;
    std::map<DWORD, std::string> done_;

public:
    static std::string value_text(const VARIANT& v) {
        char buf[64] = {};
        switch (v.vt) {
        case VT_I4: return "i4:" + std::to_string(v.lVal);
        case VT_R8: std::snprintf(buf, sizeof buf, "r8:%.17g", v.dblVal); return buf;
        case VT_BOOL: return std::string("bool:") + (v.boolVal ? "1" : "0");
        case VT_BSTR: return "str:" + ascii(v.bstrVal);
        case VT_EMPTY: return "empty";
        default: return "vt" + std::to_string(v.vt);
        }
    }
};

// A deterministic pseudo-random sequence.
struct Lcg {
    std::uint32_t x;
    explicit Lcg(std::uint32_t seed) : x(seed * 2654435761u + 1) {}
    std::uint32_t next(std::uint32_t n) {
        x = x * 1664525u + 1013904223u;
        return (x >> 8) % n;
    }
};

struct EqItem {
    opc::OPCHANDLE server = 0;
    opc::OPCHANDLE client = 0;
    std::wstring id;
};

struct EqGroup {
    std::string name;
    opc::OPCHANDLE client = 0;
    ComPtr<opc::IOPCItemMgt> items;
    ComPtr<opc::IOPCSyncIO> sync;
    ComPtr<opc::IOPCAsyncIO2> async;
    ComPtr<opc::IOPCGroupStateMgt> state;
    ComPtr<IConnectionPoint> point;
    DWORD cookie = 0;
    opc::OPCHANDLE handle = 0;
    std::vector<EqItem> list;
};

// The scripted client of TC-315: "ops" mixed operations chosen by the seed,
// recorded as text without server handles and timestamps.
std::vector<std::string> script_mixed(opc::IOPCServer* server, std::uint32_t seed, int ops) {
    static const wchar_t* const kIds[] = {L"Static.Int4", L"Static.R8", L"Static.String", L"Static.Bool",
                                         L"Writable.Int4", L"Writable.R8", L"Writable.String", L"No.Such.Item"};
    static const VARTYPE kTypes[] = {VT_EMPTY, VT_EMPTY, VT_I4, VT_R8, VT_BSTR, VT_BOOL};
    static const DWORD kRates[] = {100, 250, 1000, 50};
    std::vector<std::string> t;
    Lcg r(seed);
    ComPtr<EqSink> sink(new EqSink);
    std::vector<EqGroup> groups;
    opc::OPCHANDLE next_client = 1;
    DWORD next_trans = 1;
    int next_group = 1;
    // Known starting values for the writable items.
    {
        opc::OPCHANDLE hg = 0;
        DWORD rev = 0;
        ComPtr<opc::IOPCItemMgt> im;
        server->AddGroup(L"setup", FALSE, 1000, 0, nullptr, nullptr, 0, &hg, &rev, opc::IID_IOPCItemMgt,
                         reinterpret_cast<LPUNKNOWN*>(im.GetAddressOf()));
        if (im) {
            opc::OPCITEMDEF d[3] = {};
            wchar_t a[] = L"Writable.Int4";
            wchar_t b[] = L"Writable.R8";
            wchar_t c[] = L"Writable.String";
            d[0].szItemID = a;
            d[1].szItemID = b;
            d[2].szItemID = c;
            opc::OPCITEMRESULT* res = nullptr;
            HRESULT* err = nullptr;
            if (im->AddItems(3, d, &res, &err) == S_OK) {
                opc::OPCHANDLE h[3] = {res[0].hServer, res[1].hServer, res[2].hServer};
                VARIANT v[3];
                for (VARIANT& x : v) VariantInit(&x);
                v[0].vt = VT_I4;
                v[0].lVal = 0;
                v[1].vt = VT_R8;
                v[1].dblVal = 0.0;
                v[2].vt = VT_BSTR;
                v[2].bstrVal = SysAllocString(L"");
                ComPtr<opc::IOPCSyncIO> sio;
                im.As(&sio);
                HRESULT* we = nullptr;
                if (sio) sio->Write(3, h, v, &we);
                CoTaskMemFree(we);
                VariantClear(&v[2]);
            }
            CoTaskMemFree(res);
            CoTaskMemFree(err);
            im.Reset();
            server->RemoveGroup(hg, TRUE);
        }
    }
    auto pick_handles = [&](EqGroup& g, std::vector<opc::OPCHANDLE>* h, std::vector<std::size_t>* idx) {
        const std::size_t n = 1 + r.next(4);
        for (std::size_t k = 0; k < n; ++k) {
            if (!g.list.empty() && r.next(8) != 0) {
                const std::size_t i = r.next(static_cast<std::uint32_t>(g.list.size()));
                h->push_back(g.list[i].server);
                idx->push_back(i);
            } else {
                h->push_back(0xFFFF0000u + static_cast<opc::OPCHANDLE>(k));  // not a handle of this group
                idx->push_back(static_cast<std::size_t>(-1));
            }
        }
    };
    auto errs = [](HRESULT hr, DWORD n, HRESULT* e) {
        std::string s = hx(hr);
        for (DWORD i = 0; e != nullptr && i < n; ++i) s += " " + hx(e[i]);
        return s;
    };
    for (int op = 0; op < ops; ++op) {
        const std::string at = "#" + std::to_string(op) + " ";
        const std::uint32_t kind = groups.empty() ? 0 : r.next(15);
        EqGroup* g = groups.empty() ? nullptr : &groups[r.next(static_cast<std::uint32_t>(groups.size()))];
        switch (kind) {
        case 0: {  // AddGroup
            if (groups.size() >= 6) break;
            EqGroup ng;
            ng.name = "G" + std::to_string(next_group++);
            ng.client = 100 + static_cast<opc::OPCHANDLE>(next_group);
            const BOOL active = r.next(4) != 0;
            const DWORD rate = kRates[r.next(4)];
            DWORD revised = 0;
            std::wstring wn(ng.name.begin(), ng.name.end());
            const HRESULT hr = server->AddGroup(wn.c_str(), active, rate, ng.client, nullptr, nullptr, 0, &ng.handle,
                                                &revised, opc::IID_IOPCItemMgt,
                                                reinterpret_cast<LPUNKNOWN*>(ng.items.GetAddressOf()));
            t.push_back(at + "AddGroup " + ng.name + " active " + std::to_string(active) + " rate " +
                        std::to_string(rate) + ": " + hx(hr) + " revised " + std::to_string(revised));
            if (!ng.items) break;
            ng.items.As(&ng.sync);
            ng.items.As(&ng.async);
            ng.items.As(&ng.state);
            ComPtr<IConnectionPointContainer> cpc;
            ng.items.As(&cpc);
            if (cpc && SUCCEEDED(cpc->FindConnectionPoint(opc::IID_IOPCDataCallback, &ng.point))) {
                ng.point->Advise(sink.Get(), &ng.cookie);
            }
            groups.push_back(ng);
            break;
        }
        case 1: {  // RemoveGroup
            if (r.next(3) != 0) break;  // seldom
            const std::size_t i = static_cast<std::size_t>(g - &groups[0]);
            const opc::OPCHANDLE h = g->handle;
            const std::string name = g->name;
            if (g->point) g->point->Unadvise(g->cookie);
            groups.erase(groups.begin() + static_cast<std::ptrdiff_t>(i));
            t.push_back(at + "RemoveGroup " + name + ": " + hx(server->RemoveGroup(h, FALSE)));
            break;
        }
        case 2: case 3: {  // AddItems
            const DWORD n = 1 + r.next(4);
            std::vector<std::wstring> ids(n);
            std::vector<opc::OPCITEMDEF> defs(n);
            std::string line = at + "AddItems " + g->name + ":";
            for (DWORD i = 0; i < n; ++i) {
                ids[i] = kIds[r.next(8)];
                defs[i] = opc::OPCITEMDEF();
                defs[i].szItemID = &ids[i][0];
                defs[i].bActive = r.next(5) != 0;
                defs[i].hClient = next_client++;
                defs[i].vtRequestedDataType = kTypes[r.next(6)];
                line += " " + ascii(ids[i].c_str()) + "/" + std::to_string(defs[i].vtRequestedDataType);
            }
            opc::OPCITEMRESULT* res = nullptr;
            HRESULT* e = nullptr;
            const HRESULT hr = g->items->AddItems(n, defs.data(), &res, &e);
            line += " -> " + errs(hr, n, e);
            for (DWORD i = 0; res != nullptr && e != nullptr && i < n; ++i) {
                if (FAILED(e[i])) continue;
                line += " c" + std::to_string(res[i].vtCanonicalDataType) + "r" + std::to_string(res[i].dwAccessRights);
                EqItem it;
                it.server = res[i].hServer;
                it.client = defs[i].hClient;
                it.id = ids[i];
                g->list.push_back(it);
                CoTaskMemFree(res[i].pBlob);
            }
            CoTaskMemFree(res);
            CoTaskMemFree(e);
            t.push_back(line);
            break;
        }
        case 4: {  // RemoveItems
            std::vector<opc::OPCHANDLE> h;
            std::vector<std::size_t> idx;
            pick_handles(*g, &h, &idx);
            HRESULT* e = nullptr;
            const HRESULT hr = g->items->RemoveItems(static_cast<DWORD>(h.size()), h.data(), &e);
            t.push_back(at + "RemoveItems " + g->name + " " + std::to_string(h.size()) + ": " +
                        errs(hr, static_cast<DWORD>(h.size()), e));
            CoTaskMemFree(e);
            if (SUCCEEDED(hr)) {
                for (opc::OPCHANDLE x : h) {
                    for (std::size_t k = 0; k < g->list.size(); ++k) {
                        if (g->list[k].server == x) {
                            g->list.erase(g->list.begin() + static_cast<std::ptrdiff_t>(k));
                            break;
                        }
                    }
                }
            }
            break;
        }
        case 5: {  // SetActiveState
            std::vector<opc::OPCHANDLE> h;
            std::vector<std::size_t> idx;
            pick_handles(*g, &h, &idx);
            const BOOL active = r.next(2);
            HRESULT* e = nullptr;
            const HRESULT hr = g->items->SetActiveState(static_cast<DWORD>(h.size()), h.data(), active, &e);
            t.push_back(at + "SetActiveState " + g->name + " " + std::to_string(active) + ": " +
                        errs(hr, static_cast<DWORD>(h.size()), e));
            CoTaskMemFree(e);
            break;
        }
        case 6: {  // SetState
            DWORD rate = kRates[r.next(4)];
            BOOL active = r.next(3) != 0;
            DWORD revised = 0;
            const HRESULT hr = g->state->SetState(&rate, &revised, &active, nullptr, nullptr, nullptr, nullptr);
            t.push_back(at + "SetState " + g->name + " rate " + std::to_string(rate) + " active " +
                        std::to_string(active) + ": " + hx(hr) + " revised " + std::to_string(revised));
            break;
        }
        case 7: case 8: {  // sync Read
            std::vector<opc::OPCHANDLE> h;
            std::vector<std::size_t> idx;
            pick_handles(*g, &h, &idx);
            const opc::OPCDATASOURCE src = r.next(2) ? opc::OPC_DS_DEVICE : opc::OPC_DS_CACHE;
            opc::OPCITEMSTATE* st = nullptr;
            HRESULT* e = nullptr;
            const HRESULT hr = g->sync->Read(src, static_cast<DWORD>(h.size()), h.data(), &st, &e);
            std::string line = at + "Read " + g->name + (src == opc::OPC_DS_DEVICE ? " device" : " cache") + ": " +
                               hx(hr);
            for (std::size_t i = 0; st != nullptr && e != nullptr && i < h.size(); ++i) {
                line += " [" + hx(e[i]);
                if (SUCCEEDED(e[i])) {
                    line += " c" + std::to_string(st[i].hClient) + " q" + std::to_string(st[i].wQuality) + " " +
                            EqSink::value_text(st[i].vDataValue);
                }
                line += "]";
                VariantClear(&st[i].vDataValue);
            }
            CoTaskMemFree(st);
            CoTaskMemFree(e);
            t.push_back(line);
            break;
        }
        case 9: case 10: {  // sync or async Write
            std::vector<opc::OPCHANDLE> h;
            std::vector<std::size_t> idx;
            pick_handles(*g, &h, &idx);
            std::vector<VARIANT> v(h.size());
            std::string line;
            for (std::size_t i = 0; i < h.size(); ++i) {
                VariantInit(&v[i]);
                const std::uint32_t k = r.next(1000);
                switch (r.next(3)) {
                case 0: v[i].vt = VT_I4; v[i].lVal = static_cast<LONG>(k); break;
                case 1: v[i].vt = VT_R8; v[i].dblVal = k * 0.25; break;
                default: {
                    v[i].vt = VT_BSTR;
                    const std::wstring w = L"s" + std::to_wstring(k);
                    v[i].bstrVal = SysAllocString(w.c_str());
                }
                }
                line += " " + EqSink::value_text(v[i]);
            }
            HRESULT* e = nullptr;
            if (kind == 9) {
                const HRESULT hr = g->sync->Write(static_cast<DWORD>(h.size()), h.data(), v.data(), &e);
                t.push_back(at + "Write " + g->name + line + ": " + errs(hr, static_cast<DWORD>(h.size()), e));
            } else {
                const DWORD trans = next_trans++;
                DWORD cancel = 0;
                const HRESULT hr =
                    g->async->Write(static_cast<DWORD>(h.size()), h.data(), v.data(), trans, &cancel, &e);
                std::string s = at + "AsyncWrite " + g->name + line + ": " + errs(hr, static_cast<DWORD>(h.size()), e);
                if (hr == S_OK || (hr == S_FALSE && e != nullptr && [&] {
                        for (std::size_t i = 0; i < h.size(); ++i) {
                            if (SUCCEEDED(e[i])) return true;
                        }
                        return false;
                    }())) {
                    s += " | " + sink->take(trans);
                }
                t.push_back(s);
            }
            CoTaskMemFree(e);
            for (VARIANT& x : v) VariantClear(&x);
            break;
        }
        case 11: {  // async Read
            std::vector<opc::OPCHANDLE> h;
            std::vector<std::size_t> idx;
            pick_handles(*g, &h, &idx);
            const DWORD trans = next_trans++;
            DWORD cancel = 0;
            HRESULT* e = nullptr;
            const HRESULT hr = g->async->Read(static_cast<DWORD>(h.size()), h.data(), trans, &cancel, &e);
            std::string s = at + "AsyncRead " + g->name + ": " + errs(hr, static_cast<DWORD>(h.size()), e);
            bool any = false;
            for (std::size_t i = 0; SUCCEEDED(hr) && e != nullptr && i < h.size(); ++i) any = any || SUCCEEDED(e[i]);
            if (any) s += " | " + sink->take(trans);
            CoTaskMemFree(e);
            t.push_back(s);
            break;
        }
        case 12: {  // Refresh
            const DWORD trans = next_trans++;
            DWORD cancel = 0;
            const opc::OPCDATASOURCE src = r.next(2) ? opc::OPC_DS_DEVICE : opc::OPC_DS_CACHE;
            const HRESULT hr = g->async->Refresh2(src, trans, &cancel);
            std::string s = at + "Refresh " + g->name + ": " + hx(hr);
            if (SUCCEEDED(hr)) s += " | " + sink->take(trans);
            t.push_back(s);
            break;
        }
        case 13: {  // SetDatatypes
            std::vector<opc::OPCHANDLE> h;
            std::vector<std::size_t> idx;
            pick_handles(*g, &h, &idx);
            std::vector<VARTYPE> types(h.size());
            for (VARTYPE& x : types) x = kTypes[r.next(6)];
            HRESULT* e = nullptr;
            const HRESULT hr = g->items->SetDatatypes(static_cast<DWORD>(h.size()), h.data(), types.data(), &e);
            t.push_back(at + "SetDatatypes " + g->name + ": " + errs(hr, static_cast<DWORD>(h.size()), e));
            CoTaskMemFree(e);
            break;
        }
        default: {  // item enumerator and status
            ComPtr<IUnknown> u;
            const HRESULT hr = g->items->CreateEnumerator(opc::IID_IEnumOPCItemAttributes, u.GetAddressOf());
            std::string s = at + "CreateEnumerator " + g->name + ": " + hx(hr);
            ComPtr<opc::IEnumOPCItemAttributes> e;
            if (u) u.As(&e);
            if (e) {
                std::vector<std::string> lines;
                list_attributes(e.Get(), 100, &lines, "");
                for (const std::string& x : lines) s += " |" + x;
            }
            opc::OPCSERVERSTATUS* st = nullptr;
            const HRESULT sh = server->GetStatus(&st);
            s += " | GetStatus " + hx(sh);
            if (st != nullptr) {
                s += " state " + std::to_string(static_cast<int>(st->dwServerState)) + " groups " +
                     std::to_string(st->dwGroupCount);
                CoTaskMemFree(st->szVendorInfo);
                CoTaskMemFree(st);
            }
            t.push_back(s);
            break;
        }
        }
    }
    for (EqGroup& g : groups) {
        if (g.point) g.point->Unadvise(g.cookie);
        const opc::OPCHANDLE h = g.handle;
        g = EqGroup();
        server->RemoveGroup(h, FALSE);
    }
    return t;
}

// Runs the script directly and through the tunnel; the number of differing
// lines, with the first ones printed.
std::size_t equality_run(Bench& bench, std::uint32_t seed, int ops, std::size_t* lines) {
    // A server object that cannot be created leaves its list empty, which
    // counts as a difference below.
    // Starting a copy of the test server can fail when the machine is slow
    // (COM's start time limit, or the tunnel's call time-out while the server
    // starts): as a client would, try again, up to three times, and log it.
    // A script that still cannot start counts as a difference.
    ComPtr<opc::IOPCServer> direct;
    std::vector<std::string> a;
    for (int attempt = 1; attempt <= 3 && !direct; ++attempt) {
        const HRESULT dh = CoCreateInstance(spancom::opcsim::CLSID_TestSim, nullptr, CLSCTX_LOCAL_SERVER,
                                            opc::IID_IOPCServer, reinterpret_cast<void**>(direct.GetAddressOf()));
        if (FAILED(dh)) {
            direct.Reset();
            std::printf("    seed %u: direct server object not created (attempt %d): 0x%08lX\n", seed, attempt,
                        static_cast<unsigned long>(dh));
        }
    }
    if (direct) a = script_mixed(direct.Get(), seed, ops);
    direct.Reset();
    ComPtr<IClassFactory> factory;
    ComPtr<opc::IOPCServer> tunnel;
    std::vector<std::string> b;
    if (SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", &factory)) && factory) {
        for (int attempt = 1; attempt <= 3 && !tunnel; ++attempt) {
            const HRESULT th =
                factory->CreateInstance(nullptr, opc::IID_IOPCServer, reinterpret_cast<void**>(tunnel.GetAddressOf()));
            if (FAILED(th)) {
                tunnel.Reset();
                std::printf("    seed %u: tunnel server object not created (attempt %d): 0x%08lX\n", seed, attempt,
                            static_cast<unsigned long>(th));
            }
        }
    }
    if (tunnel) b = script_mixed(tunnel.Get(), seed, ops);
    tunnel.Reset();
    std::size_t diffs = 0;
    for (std::size_t i = 0; i < a.size() || i < b.size(); ++i) {
        const std::string x = i < a.size() ? a[i] : "(none)";
        const std::string y = i < b.size() ? b[i] : "(none)";
        if (x == y) continue;
        if (++diffs <= 5) std::printf("    DIFF direct: %s\n         tunnel: %s\n", x.c_str(), y.c_str());
    }
    *lines = a.size();
    if (a.empty() || b.empty()) ++diffs;
    return diffs;
}

}  // namespace

TEST_CASE("facade.tc315_equality_run_short") {
    // TC-315, short version for every run: a scripted client with mixed
    // operations (groups, items, active states, rates, synchronous and
    // asynchronous reads and writes, refreshes, data types, enumerators,
    // status) directly and through the tunnel; no difference except timing.
    // The one-hour run is manual.tc315_equality_one_hour.
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        Bench bench;
        CHECK(bench.start());
        std::size_t total = 0;
        std::size_t diffs = 0;
        const ULONGLONG t0 = GetTickCount64();
        for (std::uint32_t seed = 1; seed <= 5; ++seed) {
            std::size_t lines = 0;
            diffs += equality_run(bench, seed, 1000, &lines);
            total += lines;
        }
        std::printf("    TC-315 (short): 5 scripts of 1000 operations, %zu result lines, %zu differences, %llu ms\n",
                    total, diffs, GetTickCount64() - t0);
        CHECK(diffs == 0);
        CHECK(total > 4000);
        bench.stop();
    }
    run_sim(L"-unregserver");
}

TEST_CASE("manual.tc315_equality_one_hour") {
    // TC-315 as specified: one hour of scripts with new seeds, each compared
    // directly and through the tunnel. Run by tests/facade/run-equality-hour.cmd.
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        Bench bench;
        CHECK(bench.start());
        std::size_t total = 0;
        std::size_t diffs = 0;
        std::uint32_t seed = 1000;
        // SPANCOM_TC315_MINUTES shortens the run for diagnosis; 60 by default.
        unsigned minutes = 60;
        char env[16] = {};
        if (GetEnvironmentVariableA("SPANCOM_TC315_MINUTES", env, sizeof env) > 0) minutes = static_cast<unsigned>(std::atoi(env));
        const ULONGLONG end = GetTickCount64() + minutes * 60ull * 1000ull;
        while (GetTickCount64() < end) {
            std::size_t lines = 0;
            diffs += equality_run(bench, seed++, 1000, &lines);
            total += lines;
        }
        std::printf("    TC-315 (%u minutes): %u scripts of 1000 operations, %zu result lines, %zu differences\n",
                    minutes, seed - 1000, total, diffs);
        CHECK(diffs == 0);
        bench.stop();
    }
    run_sim(L"-unregserver");
}

namespace {

// One group with one item on a server object; the group's interfaces.
struct OneItem {
    ComPtr<opc::IOPCItemMgt> items;
    ComPtr<opc::IOPCSyncIO> sync;
    opc::OPCHANDLE group = 0;
    opc::OPCHANDLE h = 0;
};

bool add_one(opc::IOPCServer* server, const wchar_t* name, const wchar_t* id, opc::OPCHANDLE client, OneItem* out) {
    DWORD revised = 0;
    if (FAILED(server->AddGroup(name, TRUE, 1000, client, nullptr, nullptr, 0, &out->group, &revised,
                                opc::IID_IOPCItemMgt, reinterpret_cast<LPUNKNOWN*>(out->items.GetAddressOf())))) {
        return false;
    }
    std::wstring copy = id;
    opc::OPCITEMDEF d = opc::OPCITEMDEF();
    d.szItemID = &copy[0];
    d.bActive = TRUE;
    d.hClient = 1;
    opc::OPCITEMRESULT* res = nullptr;
    HRESULT* err = nullptr;
    const HRESULT hr = out->items->AddItems(1, &d, &res, &err);
    if (res != nullptr) out->h = res[0].hServer;
    CoTaskMemFree(res);
    CoTaskMemFree(err);
    out->items.As(&out->sync);
    return hr == S_OK && out->sync;
}

HRESULT write_variant(OneItem& g, const VARIANT& v) {
    HRESULT* e = nullptr;
    opc::OPCHANDLE h = g.h;
    const HRESULT hr = g.sync->Write(1, &h, const_cast<VARIANT*>(&v), &e);
    CoTaskMemFree(e);
    return hr;
}

HRESULT read_variant(OneItem& g, VARIANT* out) {
    opc::OPCITEMSTATE* st = nullptr;
    HRESULT* e = nullptr;
    opc::OPCHANDLE h = g.h;
    const HRESULT hr = g.sync->Read(opc::OPC_DS_DEVICE, 1, &h, &st, &e);
    VariantInit(out);
    if (st != nullptr) *out = st[0].vDataValue;  // the caller clears it
    CoTaskMemFree(st);
    CoTaskMemFree(e);
    return hr;
}

}  // namespace

TEST_CASE("facade.rebuild_refused_group_never_uses_old_handles") {
    // Review C-03: after a reconnection the real server refuses the second
    // of three groups. The new session numbers its groups again, so the
    // refused group's old handle now names the third group there. A write
    // and a RemoveGroup on the refused group must fail or stay local, and
    // must never reach the third group.
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        // A direct client keeps the test server process (and its control
        // items) alive across the link cut.
        ComPtr<opc::IOPCServer> direct;
        CHECK(SUCCEEDED(CoCreateInstance(spancom::opcsim::CLSID_TestSim, nullptr, CLSCTX_LOCAL_SERVER,
                                         opc::IID_IOPCServer, reinterpret_cast<void**>(direct.GetAddressOf()))));
        if (!direct) return;
        OneItem control;
        OneItem r8;
        CHECK(add_one(direct.Get(), L"control", L"Control.RefuseAddGroup", 1, &control));
        CHECK(add_one(direct.Get(), L"watch", L"Writable.R8", 2, &r8));
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_R8;
        v.dblVal = 1.5;
        CHECK(write_variant(r8, v) == S_OK);

        Bench bench;
        bench.use_relay = true;
        CHECK(bench.start());
        ComPtr<IClassFactory> factory;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", &factory)));
        ComPtr<opc::IOPCServer> server;
        CHECK(factory && SUCCEEDED(factory->CreateInstance(nullptr, opc::IID_IOPCServer,
                                                           reinterpret_cast<void**>(server.GetAddressOf()))));
        if (!server) return;
        OneItem g1;
        OneItem g2;
        OneItem g3;
        CHECK(add_one(server.Get(), L"g1", L"Static.Int4", 11, &g1));
        CHECK(add_one(server.Get(), L"g2", L"Writable.Int4", 12, &g2));
        CHECK(add_one(server.Get(), L"g3", L"Writable.R8", 13, &g3));
        // g3's item is read through the tunnel (values belong to the server
        // object; after the rebuild it is a new one, starting at 0).

        bench.relay->cut();
        CHECK(wait_until([&] { return !bench.facade->link_up(); }, 10000));
        VARIANT n;
        VariantInit(&n);
        n.vt = VT_I4;
        n.lVal = 2;  // the second AddGroup of the rebuild: g2
        CHECK(write_variant(control, n) == S_OK);
        bench.relay->restore();
        VARIANT x;
        CHECK(wait_until([&] {
            const HRESULT hr = read_variant(g1, &x);
            VariantClear(&x);
            return hr == S_OK;
        }, 20000));

        // A write to g2's item: fails, and nothing reaches g3's item.
        VARIANT w;
        VariantInit(&w);
        w.vt = VT_I4;
        w.lVal = 4242;
        const HRESULT wr = write_variant(g2, w);
        VARIANT now;
        CHECK(read_variant(g3, &now) == S_OK);
        std::printf("    write to the refused group: 0x%08lX; Writable.R8 is %g (4242 = the write reached the wrong group)\n",
                    static_cast<unsigned long>(wr), now.vt == VT_R8 ? now.dblVal : -1.0);
        CHECK(FAILED(wr));
        CHECK(now.vt == VT_R8 && now.dblVal != 4242.0);
        VariantClear(&now);
        // A read of g2 does not return g3's value.
        VARIANT g2v;
        CHECK(FAILED(read_variant(g2, &g2v)));
        VariantClear(&g2v);
        // RemoveGroup(g2) leaves g3 in place on the remote side.
        const opc::OPCHANDLE g2_handle = g2.group;
        g2 = OneItem();
        const HRESULT rr = server->RemoveGroup(g2_handle, TRUE);
        VARIANT g3v;
        const HRESULT g3r = read_variant(g3, &g3v);
        std::printf("    RemoveGroup of the refused group: 0x%08lX; read of g3 afterwards: 0x%08lX\n",
                    static_cast<unsigned long>(rr), static_cast<unsigned long>(g3r));
        CHECK(rr == S_OK);
        CHECK(g3r == S_OK);
        VariantClear(&g3v);

        g1 = OneItem();
        g3 = OneItem();
        server.Reset();
        factory.Reset();
        bench.stop();
        control = OneItem();
        r8 = OneItem();
        direct.Reset();
    }
    run_sim(L"-unregserver");
}

TEST_CASE("facade.rebuild_retried_after_refused_group_and_open") {
    // Review M-02, M-03: after a reconnection the real server refuses a
    // group, and for another session the OPEN. Both are tried again while
    // the link stays up, and values return without another link break; the
    // refused session does not hold up the session after it.
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        ComPtr<opc::IOPCServer> direct;
        CHECK(SUCCEEDED(CoCreateInstance(spancom::opcsim::CLSID_TestSim, nullptr, CLSCTX_LOCAL_SERVER,
                                         opc::IID_IOPCServer, reinterpret_cast<void**>(direct.GetAddressOf()))));
        if (!direct) return;
        OneItem control;
        CHECK(add_one(direct.Get(), L"control", L"Control.RefuseAddGroup", 1, &control));

        Bench bench;
        bench.use_relay = true;
        CHECK(bench.start());
        ComPtr<IClassFactory> factory;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", &factory)));
        // Session A (opened first, rebuilt first): its OPEN is refused once.
        // Session B: its group is refused once.
        ComPtr<opc::IOPCServer> a;
        ComPtr<opc::IOPCServer> b;
        CHECK(SUCCEEDED(factory->CreateInstance(nullptr, opc::IID_IOPCServer, reinterpret_cast<void**>(a.GetAddressOf()))));
        CHECK(SUCCEEDED(factory->CreateInstance(nullptr, opc::IID_IOPCServer, reinterpret_cast<void**>(b.GetAddressOf()))));
        if (!a || !b) return;
        OneItem ga;
        OneItem gb;
        CHECK(add_one(a.Get(), L"a", L"Static.Int4", 21, &ga));
        CHECK(add_one(b.Get(), L"b", L"Static.Int4", 22, &gb));

        bench.relay->cut();
        CHECK(wait_until([&] { return !bench.facade->link_up(); }, 10000));
        *bench.refuse_opens = 1;  // A's OPEN at the rebuild
        VARIANT n;
        VariantInit(&n);
        n.vt = VT_I4;
        n.lVal = 1;  // the first AddGroup of the rebuild: B's group (A is not open)
        CHECK(write_variant(control, n) == S_OK);
        const ULONGLONG t0 = GetTickCount64();
        bench.relay->restore();
        auto readable = [](OneItem& g) {
            VARIANT x;
            const HRESULT hr = read_variant(g, &x);
            VariantClear(&x);
            return hr == S_OK;
        };
        const bool b_back = wait_until([&] { return readable(gb); }, 20000);
        const ULONGLONG b_ms = GetTickCount64() - t0;
        const bool a_back = wait_until([&] { return readable(ga); }, 20000);
        const ULONGLONG a_ms = GetTickCount64() - t0;
        std::printf("    after the cable was restored: B (group refused once) back %s after %llu ms; "
                    "A (OPEN refused once) back %s after %llu ms\n",
                    b_back ? "yes" : "NO", b_ms, a_back ? "yes" : "NO", a_ms);
        CHECK(b_back);
        CHECK(a_back);
        CHECK(bench.facade->link_up());

        ga = OneItem();
        gb = OneItem();
        a.Reset();
        b.Reset();
        factory.Reset();
        bench.stop();
        control = OneItem();
        direct.Reset();
    }
    run_sim(L"-unregserver");
}

namespace {

// Counts completions per transaction.
class CountSink : public opc::IOPCDataCallback {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (riid == IID_IUnknown || riid == opc::IID_IOPCDataCallback) {
            *ppv = static_cast<opc::IOPCDataCallback*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG r = --refs_;
        if (r == 0) delete this;
        return r;
    }
    STDMETHODIMP OnDataChange(DWORD, opc::OPCHANDLE, HRESULT, HRESULT, DWORD, opc::OPCHANDLE*, VARIANT*, WORD*,
                              FILETIME*, HRESULT*) override {
        return S_OK;
    }
    STDMETHODIMP OnReadComplete(DWORD transid, opc::OPCHANDLE, HRESULT, HRESULT, DWORD, opc::OPCHANDLE*, VARIANT*,
                                WORD*, FILETIME*, HRESULT*) override {
        std::lock_guard<std::mutex> lock(m_);
        ++reads_[transid];
        return S_OK;
    }
    STDMETHODIMP OnWriteComplete(DWORD transid, opc::OPCHANDLE, HRESULT, DWORD, opc::OPCHANDLE*, HRESULT*) override {
        std::lock_guard<std::mutex> lock(m_);
        ++writes_[transid];
        return S_OK;
    }
    STDMETHODIMP OnCancelComplete(DWORD, opc::OPCHANDLE) override { return S_OK; }
    int writes(DWORD t) {
        std::lock_guard<std::mutex> lock(m_);
        return writes_[t];
    }
    std::size_t read_count() {
        std::lock_guard<std::mutex> lock(m_);
        std::size_t n = 0;
        for (const auto& kv : reads_) n += kv.second;
        return n;
    }

private:
    std::atomic<ULONG> refs_{0};
    std::mutex m_;
    std::map<DWORD, int> writes_;
    std::map<DWORD, int> reads_;
};

}  // namespace

TEST_CASE("facade.async_completion_once_and_cancel_ids_released") {
    // Review M-10: a completion for a call that has been completed already
    // (here: injected a second time) is not delivered to the client again.
    // Review M-05: a finished call's cancel ID is released; Cancel2 for it
    // fails (4.5.6.4, cited for the test server in WP-2.4).
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        Bench bench;
        CHECK(bench.start());
        ComPtr<IClassFactory> factory;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", &factory)));
        Session a;
        CHECK(open_session(factory.Get(), {L"Writable.Int4"}, 91, 1000, &a));
        ComPtr<IConnectionPointContainer> cpc;
        a.items.As(&cpc);
        ComPtr<IConnectionPoint> cp;
        CHECK(cpc && SUCCEEDED(cpc->FindConnectionPoint(opc::IID_IOPCDataCallback, &cp)));
        ComPtr<CountSink> sink(new CountSink);
        DWORD cookie = 0;
        CHECK(cp && SUCCEEDED(cp->Advise(sink.Get(), &cookie)));
        ComPtr<opc::IOPCAsyncIO2> async;
        a.items.As(&async);
        if (!async || a.h.empty()) return;
        // M-10.
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_I4;
        v.lVal = 5;
        opc::OPCHANDLE h = a.h[0];
        DWORD cancel = 0;
        HRESULT* e = nullptr;
        CHECK(async->Write(1, &h, &v, 77, &cancel, &e) == S_OK);
        CoTaskMemFree(e);
        CHECK(wait_until([&] { return sink->writes(77) == 1; }, 5000));
        spancom::codec::WriteComplete again;
        again.client_group = static_cast<std::uint32_t>(a.group);
        again.transaction = 77;
        const std::vector<std::uint32_t> channels = bench.facade->session_channels();
        CHECK(channels.size() == 1);
        if (channels.size() == 1) {
            bench.facade->mux_handlers().on_message(channels[0], spancom::codec::msg::kWriteComplete,
                                                    spancom::codec::encode(again));
        }
        Sleep(300);
        std::printf("    write completions delivered for transaction 77: %d (1 expected)\n", sink->writes(77));
        CHECK(sink->writes(77) == 1);
        // M-05: many reads, each completed; then Cancel2 of the first.
        DWORD first = 0;
        const int kReads = 1000;
        for (int i = 0; i < kReads; ++i) {
            e = nullptr;
            DWORD c = 0;
            CHECK(async->Read(1, &h, static_cast<DWORD>(1000 + i), &c, &e) == S_OK);
            CoTaskMemFree(e);
            if (i == 0) first = c;
        }
        CHECK(wait_until([&] { return sink->read_count() == static_cast<std::size_t>(kReads); }, 20000));
        const HRESULT cr = async->Cancel2(first);
        std::printf("    Cancel2 of a finished call: 0x%08lX (E_FAIL expected)\n", static_cast<unsigned long>(cr));
        CHECK(cr == E_FAIL);
        cp->Unadvise(cookie);
        cp.Reset();
        cpc.Reset();
        async.Reset();
        a = Session();
        bench.stop();
    }
    run_sim(L"-unregserver");
}

namespace {

// A client that blocks in its first OnDataChange until released, then
// records the burst item's values.
class BlockingSink : public opc::IOPCDataCallback {
public:
    BlockingSink() : release_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    ~BlockingSink() { CloseHandle(release_); }
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (riid == IID_IUnknown || riid == opc::IID_IOPCDataCallback) {
            *ppv = static_cast<opc::IOPCDataCallback*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG r = --refs_;
        if (r == 0) delete this;
        return r;
    }
    STDMETHODIMP OnDataChange(DWORD, opc::OPCHANDLE, HRESULT, HRESULT, DWORD n, opc::OPCHANDLE* c, VARIANT* v,
                              WORD*, FILETIME*, HRESULT*) override {
        WaitForSingleObject(release_, 60000);
        std::lock_guard<std::mutex> lock(m_);
        ++callbacks_;
        for (DWORD i = 0; i < n; ++i) {
            if (c[i] == 900 && v[i].vt == VT_I4) last_ = v[i].lVal;
        }
        return S_OK;
    }
    STDMETHODIMP OnReadComplete(DWORD, opc::OPCHANDLE, HRESULT, HRESULT, DWORD, opc::OPCHANDLE*, VARIANT*, WORD*,
                                FILETIME*, HRESULT*) override {
        return S_OK;
    }
    STDMETHODIMP OnWriteComplete(DWORD, opc::OPCHANDLE, HRESULT, DWORD, opc::OPCHANDLE*, HRESULT*) override {
        return S_OK;
    }
    STDMETHODIMP OnCancelComplete(DWORD, opc::OPCHANDLE) override { return S_OK; }
    void release() { SetEvent(release_); }
    LONG last() {
        std::lock_guard<std::mutex> lock(m_);
        return last_;
    }
    std::size_t callbacks() {
        std::lock_guard<std::mutex> lock(m_);
        return callbacks_;
    }

private:
    std::atomic<ULONG> refs_{0};
    HANDLE release_;
    std::mutex m_;
    LONG last_ = 0;
    std::size_t callbacks_ = 0;
};

}  // namespace

TEST_CASE("facade.blocked_client_queue_bounded") {
    // Review M-07: a client that does not return from OnDataChange makes
    // the data changes for it wait. Past the queue limit they are merged per
    // item: the client still gets the newest value, and what waits for it
    // stays bounded (here: far fewer callbacks than changes).
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        Bench bench;
        CHECK(bench.start());
        bench.facade->set_callback_queue_limit(16 * 1024);  // the product default is 64 MiB
        ComPtr<IClassFactory> factory;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", &factory)));
        ComPtr<opc::IOPCServer> server;
        CHECK(SUCCEEDED(factory->CreateInstance(nullptr, opc::IID_IOPCServer,
                                                reinterpret_cast<void**>(server.GetAddressOf()))));
        if (!server) return;
        opc::OPCHANDLE hg = 0;
        DWORD revised = 0;
        ComPtr<opc::IOPCItemMgt> items;
        CHECK(server->AddGroup(L"blocked", TRUE, 60000, 45, nullptr, nullptr, 0, &hg, &revised,
                               opc::IID_IOPCItemMgt, reinterpret_cast<LPUNKNOWN*>(items.GetAddressOf())) == S_OK);
        wchar_t i0[] = L"Burst.Int4";
        wchar_t i1[] = L"Control.Burst";
        opc::OPCITEMDEF defs[2] = {};
        defs[0].szItemID = i0;
        defs[0].bActive = TRUE;
        defs[0].hClient = 900;
        defs[1].szItemID = i1;
        defs[1].bActive = TRUE;
        defs[1].hClient = 901;
        opc::OPCITEMRESULT* res = nullptr;
        HRESULT* err = nullptr;
        CHECK(items->AddItems(2, defs, &res, &err) == S_OK);
        opc::OPCHANDLE burst = res ? res[0].hServer : 0;
        opc::OPCHANDLE control = res ? res[1].hServer : 0;
        CoTaskMemFree(res);
        CoTaskMemFree(err);
        ComPtr<IConnectionPointContainer> cpc;
        items.As(&cpc);
        ComPtr<IConnectionPoint> cp;
        CHECK(SUCCEEDED(cpc->FindConnectionPoint(opc::IID_IOPCDataCallback, &cp)));
        ComPtr<BlockingSink> sink(new BlockingSink);
        DWORD cookie = 0;
        CHECK(SUCCEEDED(cp->Advise(sink.Get(), &cookie)));
        ComPtr<opc::IOPCSyncIO> sync;
        items.As(&sync);
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_I4;
        v.lVal = 10000;
        HRESULT* we = nullptr;
        CHECK(sync->Write(1, &control, &v, &we) == S_OK);
        CoTaskMemFree(we);
        // The client stays blocked until the server has sent the whole burst
        // (Burst.Int4 then reads 10000), and a moment longer for the last
        // changes to cross the link.
        CHECK(wait_until([&] {
            opc::OPCITEMSTATE* st = nullptr;
            HRESULT* re = nullptr;
            opc::OPCHANDLE hb = burst;
            const HRESULT hr = sync->Read(opc::OPC_DS_DEVICE, 1, &hb, &st, &re);
            const bool done = hr == S_OK && st != nullptr && st[0].vDataValue.vt == VT_I4 && st[0].vDataValue.lVal == 10000;
            if (st != nullptr) VariantClear(&st[0].vDataValue);
            CoTaskMemFree(st);
            CoTaskMemFree(re);
            return done;
        }, 60000));
        Sleep(1000);
        sink->release();
        CHECK(wait_until([&] { return sink->last() == 10000; }, 30000));
        Sleep(500);
        std::printf("    blocked client: newest value %ld; %zu callbacks for 10000 changes\n",
                    static_cast<long>(sink->last()), sink->callbacks());
        CHECK(sink->last() == 10000);
        CHECK(sink->callbacks() < 5000);
        cp->Unadvise(cookie);
        cp.Reset();
        cpc.Reset();
        sync.Reset();
        items.Reset();
        server->RemoveGroup(hg, FALSE);
        server.Reset();
        bench.stop();
    }
    run_sim(L"-unregserver");
}

namespace {

// AddGroup("A"), SetName("B"), AddGroup("A"): the results (4.4.4.1, 4.5.3.3).
std::vector<HRESULT> rename_script(opc::IOPCServer* server) {
    std::vector<HRESULT> out;
    opc::OPCHANDLE h1 = 0;
    opc::OPCHANDLE h2 = 0;
    DWORD revised = 0;
    ComPtr<opc::IOPCGroupStateMgt> g1;
    ComPtr<opc::IOPCGroupStateMgt> g2;
    out.push_back(server->AddGroup(L"A", TRUE, 1000, 1, nullptr, nullptr, 0, &h1, &revised,
                                   opc::IID_IOPCGroupStateMgt, reinterpret_cast<LPUNKNOWN*>(g1.GetAddressOf())));
    out.push_back(g1 ? g1->SetName(L"B") : E_POINTER);
    out.push_back(server->AddGroup(L"A", TRUE, 1000, 2, nullptr, nullptr, 0, &h2, &revised,
                                   opc::IID_IOPCGroupStateMgt, reinterpret_cast<LPUNKNOWN*>(g2.GetAddressOf())));
    g1.Reset();
    g2.Reset();
    if (h1 != 0) server->RemoveGroup(h1, TRUE);
    if (h2 != 0) server->RemoveGroup(h2, TRUE);
    return out;
}

}  // namespace

TEST_CASE("facade.set_name_then_reuse_equal_to_direct") {
    // Review M-08: after SetName, the old name is free again. Through the
    // tunnel the results equal a direct connection (4.5.3.3).
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        ComPtr<opc::IOPCServer> direct;
        CHECK(SUCCEEDED(CoCreateInstance(spancom::opcsim::CLSID_TestSim, nullptr, CLSCTX_LOCAL_SERVER,
                                         opc::IID_IOPCServer, reinterpret_cast<void**>(direct.GetAddressOf()))));
        if (!direct) return;
        const std::vector<HRESULT> a = rename_script(direct.Get());
        direct.Reset();
        Bench bench;
        CHECK(bench.start());
        ComPtr<IClassFactory> factory;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", &factory)));
        ComPtr<opc::IOPCServer> server;
        CHECK(factory && SUCCEEDED(factory->CreateInstance(nullptr, opc::IID_IOPCServer,
                                                           reinterpret_cast<void**>(server.GetAddressOf()))));
        std::vector<HRESULT> b;
        if (server) b = rename_script(server.Get());
        std::printf("    direct: 0x%08lX 0x%08lX 0x%08lX; tunnel: 0x%08lX 0x%08lX 0x%08lX\n",
                    a.size() > 2 ? static_cast<unsigned long>(a[0]) : 0, a.size() > 2 ? static_cast<unsigned long>(a[1]) : 0,
                    a.size() > 2 ? static_cast<unsigned long>(a[2]) : 0, b.size() > 2 ? static_cast<unsigned long>(b[0]) : 0,
                    b.size() > 2 ? static_cast<unsigned long>(b[1]) : 0, b.size() > 2 ? static_cast<unsigned long>(b[2]) : 0);
        CHECK(a.size() == 3 && a == b);
        CHECK(a.size() == 3 && a[2] == S_OK);
        server.Reset();
        factory.Reset();
        bench.stop();
    }
    run_sim(L"-unregserver");
}

TEST_CASE("facade.initial_callback_after_late_advise") {
    // DA 2.05a 4.5.6.3 (page 106): Advise gives an initial OnDataChange
    // (transaction 0) with the group's values. Through the tunnel the first
    // values can reach the facade before the client connects its callback
    // (the remote group has one from the start); they must still reach the
    // client once it connects. Found by TC-407 in WP-2.10.
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        Bench bench;
        CHECK(bench.start());
        ComPtr<IClassFactory> factory;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", &factory)));
        Session a;
        CHECK(open_session(factory.Get(), {L"Static.Int4"}, 63, 100, &a));
        Sleep(1000);  // the first data change has reached the facade, with no callback connected
        ComPtr<IConnectionPointContainer> cpc;
        a.items.As(&cpc);
        ComPtr<IConnectionPoint> cp;
        CHECK(cpc && SUCCEEDED(cpc->FindConnectionPoint(opc::IID_IOPCDataCallback, &cp)));
        ComPtr<QualitySink> sink(new QualitySink);
        DWORD cookie = 0;
        CHECK(cp && SUCCEEDED(cp->Advise(sink.Get(), &cookie)));
        const bool got = wait_until([&] { return contains(sink->qualities(700), opc::OPC_QUALITY_GOOD); }, 3000);
        Sleep(500);
        const std::size_t n = sink->qualities(700).size();
        std::printf("    initial callback after a late Advise: %s; callbacks for the item: %zu\n", got ? "yes" : "NO", n);
        CHECK(got);
        CHECK(n == 1);  // once, as from a direct server
        if (cp) cp->Unadvise(cookie);
        cp.Reset();
        cpc.Reset();
        a = Session();
        bench.stop();
    }
    run_sim(L"-unregserver");
}

namespace {

// This process's own account as DOMAIN\user, escaped as the audit log
// writes a backslash.
std::string own_account_in_log() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return std::string();
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<BYTE> buf(size == 0 ? 1 : size);
    std::string out;
    if (size != 0 && GetTokenInformation(token, TokenUser, buf.data(), size, &size)) {
        wchar_t name[256] = {};
        wchar_t domain[256] = {};
        DWORD nl = 256;
        DWORD dl = 256;
        SID_NAME_USE use;
        if (LookupAccountSidW(nullptr, reinterpret_cast<TOKEN_USER*>(buf.data())->User.Sid, name, &nl, domain, &dl,
                              &use)) {
            out = spancom::to_utf8(domain) + "\\\\" + spancom::to_utf8(name);
        }
    }
    CloseHandle(token);
    return out;
}

}  // namespace

TEST_CASE("facade.write_audited_with_caller_account") {
    // SEC-008, ADR-0030: a write through the tunnel is recorded on the
    // server-side node with the calling Windows account (here a call from
    // inside this process: its own account), synchronous and asynchronous.
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        spancom::test::TempDir dir;
        const std::wstring path = dir.path() + L"\\audit.log";
        Bench bench;
        bench.connector_settings.audit = std::make_shared<spancom::security::AuditLog>(path);
        bench.connector_settings.peer = L"client-node";
        CHECK(bench.start());
        ComPtr<IClassFactory> factory;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", &factory)));
        Session a;
        CHECK(open_session(factory.Get(), {L"Writable.Int4"}, 93, 1000, &a));
        ComPtr<IConnectionPointContainer> cpc;
        a.items.As(&cpc);
        ComPtr<IConnectionPoint> cp;
        CHECK(cpc && SUCCEEDED(cpc->FindConnectionPoint(opc::IID_IOPCDataCallback, &cp)));
        ComPtr<CountSink> sink(new CountSink);
        DWORD cookie = 0;
        CHECK(cp && SUCCEEDED(cp->Advise(sink.Get(), &cookie)));
        if (a.h.empty()) return;
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_I4;
        v.lVal = 4711;
        opc::OPCHANDLE h = a.h[0];
        HRESULT* e = nullptr;
        CHECK(a.sync->Write(1, &h, &v, &e) == S_OK);
        CoTaskMemFree(e);
        ComPtr<opc::IOPCAsyncIO2> async;
        a.items.As(&async);
        v.lVal = 4712;
        DWORD cancel = 0;
        e = nullptr;
        CHECK(async && async->Write(1, &h, &v, 61, &cancel, &e) == S_OK);
        CoTaskMemFree(e);
        CHECK(wait_until([&] { return sink->writes(61) == 1; }, 5000));
        const std::string text = spancom::test::read_all(path);
        const std::string account = "account=" + own_account_in_log();
        std::printf("    records: %s", text.c_str());
        CHECK(!own_account_in_log().empty());
        CHECK(text.find(account + "\tserver=SpanCOM.TestSim.1\titem=Writable.Int4\tvalue=4711\tresult=0x00000000") !=
              std::string::npos);
        CHECK(text.find(account + "\tserver=SpanCOM.TestSim.1\titem=Writable.Int4\tvalue=4712\tresult=0x00000000") !=
              std::string::npos);
        CHECK(text.find("peer=client-node") != std::string::npos);
        cp->Unadvise(cookie);
        cp.Reset();
        cpc.Reset();
        async.Reset();
        a = Session();
        bench.stop();
    }
    run_sim(L"-unregserver");
}

namespace {

// Records the Tick.Int4 values (good quality only) in arrival order, with
// their timestamps.
class TickSink : public opc::IOPCDataCallback {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (riid == IID_IUnknown || riid == opc::IID_IOPCDataCallback) {
            *ppv = static_cast<opc::IOPCDataCallback*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG r = --refs_;
        if (r == 0) delete this;
        return r;
    }
    STDMETHODIMP OnDataChange(DWORD, opc::OPCHANDLE, HRESULT, HRESULT, DWORD n, opc::OPCHANDLE*, VARIANT* v, WORD* q,
                              FILETIME* t, HRESULT* e) override {
        std::lock_guard<std::mutex> lock(m_);
        for (DWORD i = 0; i < n; ++i) {
            if (FAILED(e[i]) || q[i] != opc::OPC_QUALITY_GOOD || v[i].vt != VT_I4) continue;
            values_.push_back(v[i].lVal);
            stamps_.push_back((static_cast<std::uint64_t>(t[i].dwHighDateTime) << 32) | t[i].dwLowDateTime);
        }
        return S_OK;
    }
    STDMETHODIMP OnReadComplete(DWORD, opc::OPCHANDLE, HRESULT, HRESULT, DWORD, opc::OPCHANDLE*, VARIANT*, WORD*,
                                FILETIME*, HRESULT*) override {
        return S_OK;
    }
    STDMETHODIMP OnWriteComplete(DWORD, opc::OPCHANDLE, HRESULT, DWORD, opc::OPCHANDLE*, HRESULT*) override {
        return S_OK;
    }
    STDMETHODIMP OnCancelComplete(DWORD, opc::OPCHANDLE) override { return S_OK; }
    void get(std::vector<LONG>* v, std::vector<std::uint64_t>* t) {
        std::lock_guard<std::mutex> lock(m_);
        *v = values_;
        *t = stamps_;
    }
    LONG last() {
        std::lock_guard<std::mutex> lock(m_);
        return values_.empty() ? 0 : values_.back();
    }

private:
    std::atomic<ULONG> refs_{0};
    std::mutex m_;
    std::vector<LONG> values_;
    std::vector<std::uint64_t> stamps_;
};

struct CutResult {
    std::size_t received = 0;
    bool in_order = true;          // values strictly increasing in arrival order
    bool stamps_in_order = true;   // timestamps never go back
    std::size_t gaps = 0;          // places where numbers are missing
    long missing = 0;              // how many numbers are missing in all
    LONG at_cut = 0;               // the last value before the cut
    LONG first_after = 0;          // the first value after it
};

CutResult analyse(TickSink& sink, LONG at_cut) {
    std::vector<LONG> v;
    std::vector<std::uint64_t> t;
    sink.get(&v, &t);
    CutResult r;
    r.received = v.size();
    r.at_cut = at_cut;
    for (std::size_t i = 1; i < v.size(); ++i) {
        if (v[i] <= v[i - 1]) r.in_order = false;
        if (t[i] < t[i - 1]) r.stamps_in_order = false;
        if (v[i] > v[i - 1] + 1) {
            ++r.gaps;
            r.missing += v[i] - v[i - 1] - 1;
        }
        if (v[i - 1] <= at_cut && v[i] > at_cut && r.first_after == 0) r.first_after = v[i];
    }
    return r;
}

// A cut of the given length with 10 subscribed Tick.Int4 handles at 100 ms
// (100 changes per second); the buffer limit in bytes.
CutResult tick_cut(unsigned cut_s, std::uint64_t buffer_bytes, const std::wstring& audit_path,
                   conn::Connector::BufferTotals* totals) {
    CutResult result;
    Bench bench;
    bench.use_relay = true;
    bench.buffer_bytes = buffer_bytes;
    spancom::test::TempDir dir;
    bench.connector_settings.buffer_dir = dir.path();
    if (!audit_path.empty()) bench.connector_settings.audit = std::make_shared<spancom::security::AuditLog>(audit_path);
    if (!bench.start()) return result;
    ComPtr<IClassFactory> factory;
    bench.facade->create_factory(L"Plant.Sim", &factory);
    Session a;
    std::vector<std::wstring> ids(10, L"Tick.Int4");
    if (!factory || !open_session(factory.Get(), ids, 95, 100, &a)) return result;
    ComPtr<IConnectionPointContainer> cpc;
    a.items.As(&cpc);
    ComPtr<IConnectionPoint> cp;
    if (cpc) cpc->FindConnectionPoint(opc::IID_IOPCDataCallback, &cp);
    ComPtr<TickSink> sink(new TickSink);
    DWORD cookie = 0;
    if (cp) cp->Advise(sink.Get(), &cookie);
    Sleep(2000);  // live data
    bench.relay->cut();
    wait_until([&] { return !bench.facade->link_up(); }, 10000);
    const LONG at_detection = sink->last();
    std::printf("    cut; detected; parked sessions: %zu\n", bench.connector->parked_count());
    Sleep(cut_s * 1000);
    const conn::Connector::BufferTotals before = bench.connector->buffer_totals();
    std::printf("    after %u s: %llu entries buffered, %llu item changes dropped\n", cut_s,
                static_cast<unsigned long long>(before.buffered), static_cast<unsigned long long>(before.dropped));
    if (totals != nullptr) *totals = before;
    bench.relay->restore();
    // The buffer, then live data: wait until live values follow.
    wait_until([&] { return bench.facade->link_up(); }, 20000);
    const ULONGLONG t0 = GetTickCount64();
    LONG seen = 0;
    while (GetTickCount64() - t0 < 30000) {
        Sleep(1000);
        const conn::Connector::BufferTotals now = bench.connector->buffer_totals();
        const LONG last = sink->last();
        if (now.buffered == 0 && last > seen && seen != 0) break;  // the buffer is empty and live data flow
        seen = last;
    }
    Sleep(1000);
    result = analyse(*sink.Get(), at_detection);
    if (cp) cp->Unadvise(cookie);
    cp.Reset();
    cpc.Reset();
    a = Session();
    bench.stop();
    return result;
}

}  // namespace

TEST_CASE("facade.tc409_buffer_delivers_in_order") {
    // TC-409 (REL-006): a cut at 100 changes per second with the buffer on.
    // Every change from the moment the break was detected arrives, in order,
    // with its original timestamp, then live data (ADR-0031; the 30-second
    // cut here; 5 minutes in tests/facade/run-buffer-5min.cmd). Changes sent
    // into the broken connection before the detection are lost on the wire:
    // the one gap allowed, at the cut.
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        unsigned minutes_s = 30;
        char env[16] = {};
        if (GetEnvironmentVariableA("SPANCOM_TC409_SECONDS", env, sizeof env) > 0) minutes_s = static_cast<unsigned>(std::atoi(env));
        conn::Connector::BufferTotals totals;
        const CutResult r = tick_cut(minutes_s, 64ull << 20, std::wstring(), &totals);
        std::printf("    TC-409 (%u s cut): %zu values received; in order: %s; timestamps in order: %s; gaps: %zu "
                    "(%ld values lost before the break was detected); buffered: %llu entries\n",
                    minutes_s, r.received, r.in_order ? "yes" : "NO", r.stamps_in_order ? "yes" : "NO", r.gaps,
                    r.missing, static_cast<unsigned long long>(totals.buffered));
        CHECK(r.in_order);
        CHECK(r.stamps_in_order);
        CHECK(r.gaps <= 1);  // only the detection window
        CHECK(totals.buffered >= static_cast<std::uint64_t>(minutes_s) * 10u * 8u / 10u);  // about 10 entries a second
        CHECK(totals.dropped == 0);
        CHECK(r.received >= static_cast<std::size_t>(minutes_s) * 100u * 8u / 10u);
    }
    run_sim(L"-unregserver");
}

TEST_CASE("facade.tc410_buffer_overflow_drops_oldest") {
    // TC-410 (REL-006): a cut longer than the buffer holds. The oldest
    // changes are dropped; the count is kept and audited; what remains
    // arrives in order and joins the live data without a second gap.
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        spancom::test::TempDir dir;
        const std::wstring audit = dir.path() + L"\\audit.log";
        conn::Connector::BufferTotals totals;
        const CutResult r = tick_cut(10, 16 * 1024, audit, &totals);
        const std::string text = spancom::test::read_all(audit);
        const std::size_t at = text.find("\tbuffer\t");
        std::uint64_t audited = 0;
        if (at != std::string::npos) {
            const std::size_t d = text.find("dropped=", at);
            if (d != std::string::npos) audited = std::strtoull(text.c_str() + d + 8, nullptr, 10);
        }
        std::printf("    TC-410: %llu item changes dropped, %llu audited; %zu values received; in order: %s; gaps: %zu\n",
                    static_cast<unsigned long long>(totals.dropped), static_cast<unsigned long long>(audited), r.received,
                    r.in_order ? "yes" : "NO", r.gaps);
        CHECK(totals.dropped > 0);
        CHECK(audited >= totals.dropped);  // audited when taken up, at least what had been dropped when counted here
        CHECK(r.in_order);
        CHECK(r.gaps <= 1);  // the oldest are gone: one gap at the cut, none later
    }
    run_sim(L"-unregserver");
}

// ---------------------------------------------------------------- WP-4.5
// Status items under a configurable branch (DGN-001, ADR-0037).

namespace {

// Values per client handle, as text, from data changes and read
// completions; the transactions seen.
class ValueSink : public opc::IOPCDataCallback {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (riid == IID_IUnknown || riid == opc::IID_IOPCDataCallback) {
            *ppv = static_cast<opc::IOPCDataCallback*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG r = --refs_;
        if (r == 0) delete this;
        return r;
    }
    STDMETHODIMP OnDataChange(DWORD transid, opc::OPCHANDLE, HRESULT, HRESULT, DWORD n, opc::OPCHANDLE* c,
                              VARIANT* v, WORD* q, FILETIME*, HRESULT*) override {
        store(transid, n, c, v, q, false);
        return S_OK;
    }
    STDMETHODIMP OnReadComplete(DWORD transid, opc::OPCHANDLE, HRESULT, HRESULT, DWORD n, opc::OPCHANDLE* c,
                                VARIANT* v, WORD* q, FILETIME*, HRESULT*) override {
        store(transid, n, c, v, q, true);
        return S_OK;
    }
    STDMETHODIMP OnWriteComplete(DWORD, opc::OPCHANDLE, HRESULT, DWORD, opc::OPCHANDLE*, HRESULT*) override {
        return S_OK;
    }
    STDMETHODIMP OnCancelComplete(DWORD, opc::OPCHANDLE) override { return S_OK; }

    std::wstring value(opc::OPCHANDLE c) {
        std::lock_guard<std::mutex> lock(m_);
        auto it = values_.find(c);
        return it == values_.end() ? std::wstring() : it->second;
    }
    std::vector<std::wstring> history(opc::OPCHANDLE c) {
        std::lock_guard<std::mutex> lock(m_);
        return history_[c];
    }
    bool read_completed(DWORD transid) {
        std::lock_guard<std::mutex> lock(m_);
        return reads_.count(transid) != 0;
    }
    bool refreshed(DWORD transid) {
        std::lock_guard<std::mutex> lock(m_);
        return refreshes_.count(transid) != 0;
    }

private:
    void store(DWORD transid, DWORD n, opc::OPCHANDLE* c, VARIANT* v, WORD* q, bool read) {
        std::lock_guard<std::mutex> lock(m_);
        if (read) reads_.insert(transid);
        else if (transid != 0) refreshes_.insert(transid);
        for (DWORD i = 0; i < n; ++i) {
            VARIANT t;
            VariantInit(&t);
            std::wstring text = L"?";
            if (SUCCEEDED(VariantChangeType(&t, &v[i], 0, VT_BSTR)) && t.bstrVal != nullptr) text = t.bstrVal;
            VariantClear(&t);
            if (q[i] != opc::OPC_QUALITY_GOOD) text += L" (quality not good)";
            values_[c[i]] = text;
            history_[c[i]].push_back(text);
        }
    }
    std::atomic<ULONG> refs_{0};
    std::mutex m_;
    std::map<opc::OPCHANDLE, std::wstring> values_;
    std::map<opc::OPCHANDLE, std::vector<std::wstring>> history_;
    std::set<DWORD> reads_;
    std::set<DWORD> refreshes_;
};

// The bench's client link as the status items' source (as the host does).
void use_client_link(Bench& bench) {
    std::weak_ptr<link::Link> l = bench.client_link;
    std::weak_ptr<link::Mux> m = bench.client_mux;
    bench.facade->set_status_source([l, m] {
        auto link = l.lock();
        auto mux = m.lock();
        if (!link) return fac::StatusSnapshot();
        return fac::status_of(link->status(), mux ? mux->queued_total() : 0, link::TimerService::now_ms());
    });
}

std::wstring text_of(const VARIANT& v) {
    VARIANT t;
    VariantInit(&t);
    std::wstring s = L"?";
    if (SUCCEEDED(VariantChangeType(&t, const_cast<VARIANT*>(&v), 0, VT_BSTR)) && t.bstrVal != nullptr) s = t.bstrVal;
    VariantClear(&t);
    return s;
}

}  // namespace

TEST_CASE("facade.status_items_browse") {
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        Bench bench;
        CHECK(bench.start());
        use_client_link(bench);
        const std::vector<std::wstring> names = fac::status_item_names();
        CHECK(names.size() == 13);
        ComPtr<IClassFactory> factory;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", L"_SpanCOM", &factory)));
        ComPtr<opc::IOPCServer> server;
        CHECK(factory && SUCCEEDED(factory->CreateInstance(nullptr, opc::IID_IOPCServer,
                                                           reinterpret_cast<void**>(server.GetAddressOf()))));
        ComPtr<opc::IOPCBrowseServerAddressSpace> b;
        if (server) server.As(&b);
        CHECK(b);
        if (b) {
            ComPtr<IEnumString> e;
            CHECK(SUCCEEDED(b->BrowseOPCItemIDs(opc::OPC_BRANCH, L"", VT_EMPTY, 0, e.GetAddressOf())));
            const std::vector<std::wstring> roots = strings_of(e.Get());
            std::printf("    branches at the root: %s\n", join(roots).c_str());
            CHECK(std::find(roots.begin(), roots.end(), L"_SpanCOM") != roots.end());
            CHECK(std::find(roots.begin(), roots.end(), L"Static") != roots.end());  // the real server's
            CHECK(b->ChangeBrowsePosition(opc::OPC_BROWSE_DOWN, L"_SpanCOM") == S_OK);
            e.Reset();
            CHECK(SUCCEEDED(b->BrowseOPCItemIDs(opc::OPC_LEAF, L"", VT_EMPTY, 0, e.GetAddressOf())));
            const std::vector<std::wstring> leaves = strings_of(e.Get());
            std::printf("    leaves of _SpanCOM: %s\n", join(leaves).c_str());
            CHECK(leaves == names);
            e.Reset();
            CHECK(SUCCEEDED(b->BrowseOPCItemIDs(opc::OPC_BRANCH, L"", VT_EMPTY, 0, e.GetAddressOf())));
            CHECK(strings_of(e.Get()).empty());
            LPWSTR id = nullptr;
            wchar_t leaf[] = L"LinkState";
            CHECK(b->GetItemID(leaf, &id) == S_OK);
            CHECK(id != nullptr && std::wstring(id) == L"_SpanCOM.LinkState");
            CoTaskMemFree(id);
            CHECK(b->ChangeBrowsePosition(opc::OPC_BROWSE_UP, L"") == S_OK);
            // Back at the root of the real server: its branch works as before.
            CHECK(b->ChangeBrowsePosition(opc::OPC_BROWSE_DOWN, L"Static") == S_OK);
            e.Reset();
            CHECK(SUCCEEDED(b->BrowseOPCItemIDs(opc::OPC_LEAF, L"", VT_EMPTY, 0, e.GetAddressOf())));
            const std::vector<std::wstring> stat = strings_of(e.Get());
            CHECK(std::find(stat.begin(), stat.end(), L"Int4") != stat.end());
            CHECK(b->ChangeBrowsePosition(opc::OPC_BROWSE_TO, L"") == S_OK);
            // A flat list holds the status items' full IDs too.
            e.Reset();
            CHECK(SUCCEEDED(b->BrowseOPCItemIDs(opc::OPC_FLAT, L"", VT_EMPTY, 0, e.GetAddressOf())));
            const std::vector<std::wstring> flat = strings_of(e.Get());
            CHECK(std::find(flat.begin(), flat.end(), L"_SpanCOM.RoundTripMs") != flat.end());
            CHECK(std::find(flat.begin(), flat.end(), L"Static.Int4") != flat.end());
        }
        b.Reset();
        server.Reset();
        // Branch switched off: no trace of it.
        ComPtr<IClassFactory> off;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", L"", &off)));
        ComPtr<opc::IOPCServer> s2;
        CHECK(off && SUCCEEDED(off->CreateInstance(nullptr, opc::IID_IOPCServer,
                                                   reinterpret_cast<void**>(s2.GetAddressOf()))));
        ComPtr<opc::IOPCBrowseServerAddressSpace> b2;
        if (s2) s2.As(&b2);
        if (b2) {
            ComPtr<IEnumString> e;
            CHECK(SUCCEEDED(b2->BrowseOPCItemIDs(opc::OPC_BRANCH, L"", VT_EMPTY, 0, e.GetAddressOf())));
            const std::vector<std::wstring> roots = strings_of(e.Get());
            CHECK(std::find(roots.begin(), roots.end(), L"_SpanCOM") == roots.end());
        }
        b2.Reset();
        s2.Reset();
        bench.stop();
    }
    run_sim(L"-unregserver");
}

TEST_CASE("facade.status_items_read_and_add") {
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        Bench bench;
        CHECK(bench.start());
        use_client_link(bench);
        ComPtr<IClassFactory> factory;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", L"_SpanCOM", &factory)));
        Session s;
        ComPtr<opc::IOPCServer> server;
        CHECK(factory && SUCCEEDED(factory->CreateInstance(nullptr, opc::IID_IOPCServer,
                                                           reinterpret_cast<void**>(server.GetAddressOf()))));
        DWORD revised = 0;
        CHECK(server && SUCCEEDED(server->AddGroup(L"st", TRUE, 100, 81, nullptr, nullptr, 0, &s.group, &revised,
                                                   opc::IID_IOPCItemMgt,
                                                   reinterpret_cast<LPUNKNOWN*>(s.items.GetAddressOf()))));
        std::vector<std::wstring> ids = {L"Static.Int4", L"_SpanCOM.LinkState", L"_SpanCOM.LinkUp",
                                         L"_SpanCOM.ReconnectCount", L"_SpanCOM.LicenceState"};
        std::vector<opc::OPCITEMDEF> defs(ids.size());
        for (std::size_t i = 0; i < ids.size(); ++i) {
            defs[i] = opc::OPCITEMDEF();
            defs[i].szItemID = &ids[i][0];
            defs[i].bActive = TRUE;
            defs[i].hClient = static_cast<opc::OPCHANDLE>(900 + i);
        }
        opc::OPCITEMRESULT* res = nullptr;
        HRESULT* err = nullptr;
        if (s.items) CHECK(s.items->AddItems(static_cast<DWORD>(ids.size()), defs.data(), &res, &err) == S_OK);
        const VARTYPE types[] = {VT_I4, VT_BSTR, VT_BOOL, VT_I4, VT_BSTR};
        for (std::size_t i = 0; res != nullptr && i < ids.size(); ++i) {
            CHECK(err[i] == S_OK);
            CHECK(res[i].vtCanonicalDataType == types[i]);
            if (i > 0) CHECK(res[i].dwAccessRights == opc::OPC_READABLE);
            s.h.push_back(res[i].hServer);
        }
        CoTaskMemFree(res);
        CoTaskMemFree(err);
        if (s.items) s.items.As(&s.sync);
        CHECK(s.h.size() == ids.size());
        if (s.h.size() != ids.size() || !s.sync) return;
        // Synchronous reads, from the device and from the cache.
        for (opc::OPCDATASOURCE src : {opc::OPC_DS_DEVICE, opc::OPC_DS_CACHE}) {
            opc::OPCITEMSTATE* st = nullptr;
            HRESULT* re = nullptr;
            CHECK(s.sync->Read(src, static_cast<DWORD>(s.h.size()), s.h.data(), &st, &re) == S_OK);
            if (st != nullptr) {
                std::printf("    read (%s): %ls=%ls %ls=%ls %ls=%ls %ls=%ls %ls=%ls\n",
                            src == opc::OPC_DS_DEVICE ? "device" : "cache", ids[0].c_str(),
                            text_of(st[0].vDataValue).c_str(), ids[1].c_str(), text_of(st[1].vDataValue).c_str(),
                            ids[2].c_str(), text_of(st[2].vDataValue).c_str(), ids[3].c_str(),
                            text_of(st[3].vDataValue).c_str(), ids[4].c_str(), text_of(st[4].vDataValue).c_str());
                if (src == opc::OPC_DS_DEVICE) CHECK(st[0].vDataValue.vt == VT_I4 && st[0].vDataValue.lVal == 1234);
                CHECK(st[1].vDataValue.vt == VT_BSTR && text_of(st[1].vDataValue) == L"up");
                CHECK(st[2].vDataValue.vt == VT_BOOL && st[2].vDataValue.boolVal == VARIANT_TRUE);
                CHECK(st[3].vDataValue.vt == VT_I4 && st[3].vDataValue.lVal == 0);
                CHECK(text_of(st[4].vDataValue) == L"not checked");
                for (std::size_t i = 1; i < ids.size(); ++i) {
                    CHECK(st[i].wQuality == opc::OPC_QUALITY_GOOD);
                    CHECK(st[i].hClient == 900 + i);
                    CHECK(st[i].ftTimeStamp.dwHighDateTime != 0);
                }
                for (std::size_t i = 0; i < ids.size(); ++i) VariantClear(&st[i].vDataValue);
            }
            CoTaskMemFree(st);
            CoTaskMemFree(re);
        }
        // Writes: refused for status items (OPC_E_BADRIGHTS), never sent on.
        {
            VARIANT v;
            VariantInit(&v);
            v.vt = VT_I4;
            v.lVal = 5;
            opc::OPCHANDLE wh = s.h[3];
            HRESULT* we = nullptr;
            CHECK(s.sync->Write(1, &wh, &v, &we) == S_FALSE);
            if (we != nullptr) {
                std::printf("    write to a status item: 0x%08lX\n", static_cast<unsigned long>(we[0]));
                CHECK(we[0] == opc::OPC_E_BADRIGHTS);
            }
            CoTaskMemFree(we);
        }
        // Asynchronous read and refresh deliver the status items too.
        ComPtr<IConnectionPointContainer> cpc;
        s.items.As(&cpc);
        ComPtr<IConnectionPoint> cp;
        CHECK(cpc && SUCCEEDED(cpc->FindConnectionPoint(opc::IID_IOPCDataCallback, &cp)));
        ComPtr<ValueSink> sink(new ValueSink);
        DWORD cookie = 0;
        CHECK(cp && SUCCEEDED(cp->Advise(sink.Get(), &cookie)));
        CHECK(wait_until([&] { return sink->value(901) == L"up"; }, 5000));  // the initial callback
        ComPtr<opc::IOPCAsyncIO2> async;
        s.items.As(&async);
        CHECK(async);
        if (async) {
            DWORD cancel = 0;
            HRESULT* ae = nullptr;
            opc::OPCHANDLE rh[2] = {s.h[2], s.h[0]};
            CHECK(async->Read(2, rh, 4711, &cancel, &ae) == S_OK);
            CoTaskMemFree(ae);
            CHECK(wait_until([&] { return sink->read_completed(4711); }, 5000));
            CHECK(async->Refresh2(opc::OPC_DS_CACHE, 4712, &cancel) == S_OK);
            CHECK(wait_until([&] { return sink->refreshed(4712); }, 5000));
            CHECK(sink->value(902) == L"True" || sink->value(902) == L"-1");
            opc::OPCHANDLE wh = s.h[1];
            VARIANT v;
            VariantInit(&v);
            v.vt = VT_BSTR;
            v.bstrVal = SysAllocString(L"down");
            CHECK(async->Write(1, &wh, &v, 4713, &cancel, &ae) == S_FALSE);
            if (ae != nullptr) CHECK(ae[0] == opc::OPC_E_BADRIGHTS);
            CoTaskMemFree(ae);
            VariantClear(&v);
        }
        // Item properties (DA 2.05a 4.4.6): type, value, quality, timestamp, rights.
        ComPtr<opc::IOPCItemProperties> props;
        server.As(&props);
        CHECK(props);
        if (props) {
            wchar_t id[] = L"_SpanCOM.LinkState";
            DWORD pids[] = {1, 2, 3, 4, 5};
            VARIANT* pv = nullptr;
            HRESULT* pe = nullptr;
            CHECK(props->GetItemProperties(id, 5, pids, &pv, &pe) == S_OK);
            if (pv != nullptr) {
                CHECK(pv[0].vt == VT_I2 && pv[0].iVal == VT_BSTR);
                CHECK(text_of(pv[1]) == L"up");
                CHECK(pv[2].vt == VT_I2 && pv[2].iVal == static_cast<SHORT>(opc::OPC_QUALITY_GOOD));
                CHECK(pv[3].vt == VT_DATE);
                CHECK(pv[4].vt == VT_I4 && pv[4].lVal == static_cast<LONG>(opc::OPC_READABLE));
                for (int i = 0; i < 5; ++i) VariantClear(&pv[i]);
            }
            CoTaskMemFree(pv);
            CoTaskMemFree(pe);
        }
        // The item enumerator lists them with the real item.
        ComPtr<IUnknown> en;
        CHECK(SUCCEEDED(s.items->CreateEnumerator(opc::IID_IEnumOPCItemAttributes, en.GetAddressOf())));
        ComPtr<opc::IEnumOPCItemAttributes> attrs;
        if (en) en.As(&attrs);
        std::set<std::wstring> listed;
        if (attrs) {
            opc::OPCITEMATTRIBUTES* a = nullptr;
            ULONG got = 0;
            attrs->Next(20, &a, &got);
// The enumerator filled every entry it counts; the analyser cannot see that.
#pragma warning(push)
#pragma warning(disable : 6001)
            for (ULONG i = 0; a != nullptr && i < got; ++i) {
                if (a[i].szItemID != nullptr) listed.insert(a[i].szItemID);
                CoTaskMemFree(a[i].szItemID);
                CoTaskMemFree(a[i].szAccessPath);
                CoTaskMemFree(a[i].pBlob);
                VariantClear(&a[i].vEUInfo);
            }
#pragma warning(pop)
            CoTaskMemFree(a);
        }
        CHECK(listed.size() == ids.size());
        CHECK(listed.count(L"_SpanCOM.ReconnectCount") == 1);
        cp->Unadvise(cookie);
        async.Reset();
        attrs.Reset();
        en.Reset();
        props.Reset();
        cp.Reset();
        cpc.Reset();
        s = Session();
        server.Reset();
        bench.stop();
    }
    run_sim(L"-unregserver");
}

TEST_CASE("facade.status_items_validate_and_remove") {
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        Bench bench;
        CHECK(bench.start());
        use_client_link(bench);
        ComPtr<IClassFactory> factory;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", L"_SpanCOM", &factory)));
        Session s;
        CHECK(open_session(factory.Get(), {L"_SpanCOM.LinkState", L"_SpanCOM.ReconnectCount"}, 82, 100, &s));
        CHECK(s.h.size() == 2);
        if (s.h.size() != 2 || !s.sync) return;
        // Validate: a known status item passes, an unknown one under the branch does not.
        std::wstring good = L"_SpanCOM.PeerName";
        std::wstring bad = L"_SpanCOM.NoSuchItem";
        opc::OPCITEMDEF d[2] = {};
        d[0].szItemID = &good[0];
        d[1].szItemID = &bad[0];
        opc::OPCITEMRESULT* vr = nullptr;
        HRESULT* ve = nullptr;
        CHECK(s.items->ValidateItems(2, d, FALSE, &vr, &ve) == S_FALSE);
        if (ve != nullptr) {
            CHECK(ve[0] == S_OK);
            CHECK(ve[1] == opc::OPC_E_UNKNOWNITEMID);
            CHECK(vr[0].vtCanonicalDataType == VT_BSTR);
        }
        CoTaskMemFree(vr);
        CoTaskMemFree(ve);
        // Active state and client handles.
        HRESULT* e = nullptr;
        CHECK(s.items->SetActiveState(1, &s.h[0], FALSE, &e) == S_OK);
        CoTaskMemFree(e);
        opc::OPCHANDLE nc = 777;
        CHECK(s.items->SetClientHandles(1, &s.h[1], &nc, &e) == S_OK);
        CoTaskMemFree(e);
        // Requested type: the count as text.
        VARTYPE want = VT_BSTR;
        CHECK(s.items->SetDatatypes(1, &s.h[1], &want, &e) == S_OK);
        CoTaskMemFree(e);
        opc::OPCITEMSTATE* st = nullptr;
        HRESULT* re = nullptr;
        CHECK(s.sync->Read(opc::OPC_DS_DEVICE, 1, &s.h[1], &st, &re) == S_OK);
        if (st != nullptr) {
            CHECK(st[0].vDataValue.vt == VT_BSTR && text_of(st[0].vDataValue) == L"0");
            CHECK(st[0].hClient == 777);
            VariantClear(&st[0].vDataValue);
        }
        CoTaskMemFree(st);
        CoTaskMemFree(re);
        // Removed: the handle is gone.
        CHECK(s.items->RemoveItems(1, &s.h[1], &e) == S_OK);
        CoTaskMemFree(e);
        st = nullptr;
        re = nullptr;
        CHECK(s.sync->Read(opc::OPC_DS_DEVICE, 1, &s.h[1], &st, &re) == S_FALSE);
        if (re != nullptr) CHECK(re[0] == opc::OPC_E_INVALIDHANDLE);
        if (st != nullptr) VariantClear(&st[0].vDataValue);
        CoTaskMemFree(st);
        CoTaskMemFree(re);
        s = Session();
        bench.stop();
    }
    run_sim(L"-unregserver");
}

TEST_CASE("facade.tc504_status_items_follow_link") {
    // TC-504 (DGN-001): link cut and restored; link state, reconnect count
    // and round-trip time change accordingly.
    CHECK(run_sim(L"-regserver") == 0);
    Com com;
    {
        Bench bench;
        bench.use_relay = true;
        CHECK(bench.start());
        use_client_link(bench);
        ComPtr<IClassFactory> factory;
        CHECK(SUCCEEDED(bench.facade->create_factory(L"Plant.Sim", L"_SpanCOM", &factory)));
        Session s;
        // Client handles 700.. in this order.
        CHECK(open_session(factory.Get(),
                           {L"_SpanCOM.LinkUp", L"_SpanCOM.LinkState", L"_SpanCOM.ReconnectCount",
                            L"_SpanCOM.RoundTripMs", L"Ramp.Int4"},
                           83, 100, &s));
        ComPtr<IConnectionPointContainer> cpc;
        if (s.items) s.items.As(&cpc);
        ComPtr<IConnectionPoint> cp;
        CHECK(cpc && SUCCEEDED(cpc->FindConnectionPoint(opc::IID_IOPCDataCallback, &cp)));
        ComPtr<ValueSink> sink(new ValueSink);
        DWORD cookie = 0;
        CHECK(cp && SUCCEEDED(cp->Advise(sink.Get(), &cookie)));
        CHECK(wait_until([&] { return sink->value(701) == L"up" && !sink->value(702).empty(); }, 5000));
        const long before = std::wcstol(sink->value(702).c_str(), nullptr, 10);
        std::printf("    before: LinkUp %ls, LinkState %ls, ReconnectCount %ld, RoundTripMs %ls\n",
                    sink->value(700).c_str(), sink->value(701).c_str(), before, sink->value(703).c_str());
        CHECK(std::wcstol(sink->value(703).c_str(), nullptr, 10) >= 0);
        const ULONGLONG t0 = GetTickCount64();
        if (bench.relay) bench.relay->cut();
        CHECK(wait_until([&] { return sink->value(701) != L"up" && !sink->value(701).empty(); }, 10000));
        CHECK(wait_until([&] { return sink->value(700) == L"False" || sink->value(700) == L"0"; }, 2000));
        CHECK(wait_until([&] { return sink->value(703) == L"-1"; }, 2000));
        std::printf("    cut: after %llu ms LinkUp %ls, LinkState %ls, RoundTripMs %ls\n", GetTickCount64() - t0,
                    sink->value(700).c_str(), sink->value(701).c_str(), sink->value(703).c_str());
        if (bench.relay) bench.relay->restore();
        CHECK(wait_until([&] { return sink->value(701) == L"up"; }, 20000));
        CHECK(wait_until([&] { return std::wcstol(sink->value(702).c_str(), nullptr, 10) == before + 1; }, 5000));
        CHECK(wait_until([&] { return std::wcstol(sink->value(703).c_str(), nullptr, 10) >= 0; }, 5000));
        std::printf("    restored: LinkUp %ls, LinkState %ls, ReconnectCount %ls, RoundTripMs %ls\n",
                    sink->value(700).c_str(), sink->value(701).c_str(), sink->value(702).c_str(),
                    sink->value(703).c_str());
        CHECK(sink->value(700) == L"True" || sink->value(700) == L"-1");
        cp->Unadvise(cookie);
        cp.Reset();
        cpc.Reset();
        s = Session();
        bench.stop();
    }
    run_sim(L"-unregserver");
}
