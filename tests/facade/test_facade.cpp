// WP-2.2: the facade server object in loop-back: facade -> client-side link
// -> server-side link -> connector -> test simulation server (the standard
// automated bench, Part 2, 6.5). M-06 and M-07 meet only through the link.
#include <windows.h>
#include <ocidl.h>
#include <olectl.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

#include "codec/messages.h"
#include "codec/session.h"
#include "codec/tunnel_errors.h"
#include "connector/connector.h"
#include "facade/facade.h"
#include "link/link.h"
#include "link/mux.h"
#include "link/timer.h"
#include "opc/opc_da.h"
#include "security/identity.h"
#include "testrunner.h"
#include "transport/io_service.h"
#include "transport/tls.h"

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
        connector = conn::Connector::create(std::make_shared<conn::MuxTransport>(server_mux),
                                            [](const std::wstring& n, conn::Exposure* e) {
                                                if (n != L"Plant.Sim") return false;
                                                e->prog_id = L"SpanCOM.TestSim.1";
                                                e->read_only = false;
                                                return true;
                                            });
        *holder = connector;
        link::LinkSettings ls = settings("server", spancom::config::LinkMode::listen);
        ls.peer_check = transport::pin_fingerprint(client_id->fingerprint());
        server_link = link::Link::create(io, timers, server_id, ls, server_mux->link_handlers());
        server_mux->attach(server_link, false);
        if (!server_link->start().ok()) return false;
        // Client side: the facade.
        facade = fac::Facade::create(10000);
        client_mux = link::Mux::create(timers, link::Mux::Settings(), facade->mux_handlers());
        facade->attach(client_mux);
        link::LinkSettings ds = settings("client", spancom::config::LinkMode::dial);
        ds.address = "127.0.0.1";
        ds.port = server_link->listen_port();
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
