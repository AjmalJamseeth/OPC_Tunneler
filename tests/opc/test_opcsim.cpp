// WP-2.1: the test simulation server, driven as an OPC client through the
// OPC Core Components' proxies (out of process). This also checks the method
// order of src/opc/opc_da.h: the proxy dispatches by method position.
// Expected results: tests/citations/da-2.05a.md, "Behaviour".
#include <windows.h>
#include <ocidl.h>
#include <olectl.h>
#include <wrl/client.h>

#include <atomic>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include <cstdio>
#include <string>

#include "../opcsim/opcsim_ids.h"
#include "opc/opc_da.h"
#include "opc/opc_error.h"
#include "testrunner.h"

using Microsoft::WRL::ComPtr;
namespace opc = spancom::opc;

namespace {

int run_sim(const wchar_t* arg) {
    std::wstring cmd = L"\"" + std::wstring(SPANCOM_OPCSIM_PATH) + L"\" " + arg;
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si,
                        &pi)) {
        return -1;
    }
    CloseHandle(pi.hThread);
    WaitForSingleObject(pi.hProcess, 10000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    return static_cast<int>(code);
}

// COM for this thread, and the simulation server registered for the test.
struct ComScope {
    HRESULT hr;
    ComScope() : hr(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComScope() {
        if (SUCCEEDED(hr)) CoUninitialize();
    }
};

struct SimRegistration {
    bool ok;
    SimRegistration() : ok(run_sim(L"-regserver") == 0) {}
    ~SimRegistration() { run_sim(L"-unregserver"); }
};

std::wstring name_of(HRESULT hr) {
    switch (hr) {
    case S_OK: return L"S_OK";
    case S_FALSE: return L"S_FALSE";
    case opc::OPC_E_UNKNOWNITEMID: return L"OPC_E_UNKNOWNITEMID";
    case opc::OPC_E_BADRIGHTS: return L"OPC_E_BADRIGHTS";
    case opc::OPC_E_INVALIDHANDLE: return L"OPC_E_INVALIDHANDLE";
    case opc::OPC_E_DUPLICATENAME: return L"OPC_E_DUPLICATENAME";
    case opc::OPC_S_UNSUPPORTEDRATE: return L"OPC_S_UNSUPPORTEDRATE";
    default: {
        wchar_t buf[32];
        swprintf_s(buf, L"0x%08lX", static_cast<unsigned long>(hr));
        return buf;
    }
    }
}

}  // namespace

TEST_CASE("opc.sim_groups_items_sync_io") {
    ComScope com;
    CHECK(SUCCEEDED(com.hr));
    SimRegistration reg;
    CHECK(reg.ok);
    ComPtr<opc::IOPCServer> server;
    HRESULT hr = CoCreateInstance(spancom::opcsim::CLSID_TestSim, nullptr, CLSCTX_LOCAL_SERVER,
                                  opc::IID_IOPCServer, reinterpret_cast<void**>(server.GetAddressOf()));
    std::printf("    CoCreateInstance: %ls\n", name_of(hr).c_str());
    CHECK(SUCCEEDED(hr));
    if (FAILED(hr)) {
        return;
    }

    // Server status (4.4.4.4).
    opc::OPCSERVERSTATUS* status = nullptr;
    CHECK(server->GetStatus(&status) == S_OK);
    if (status != nullptr) {
        std::printf("    status: state %d, vendor \"%ls\"\n", static_cast<int>(status->dwServerState),
                    status->szVendorInfo ? status->szVendorInfo : L"");
        CHECK(status->dwServerState == opc::OPC_STATUS_RUNNING);
        CoTaskMemFree(status->szVendorInfo);
        CoTaskMemFree(status);
    }

    // AddGroup (4.4.4.1, pages 31-32): a revised update rate is reported with
    // OPC_S_UNSUPPORTEDRATE; a second group of the same name is refused.
    opc::OPCHANDLE hgroup = 0;
    DWORD revised = 0;
    ComPtr<opc::IOPCItemMgt> items;
    hr = server->AddGroup(L"g1", TRUE, 10, 7, nullptr, nullptr, 0, &hgroup, &revised,
                          opc::IID_IOPCItemMgt, reinterpret_cast<LPUNKNOWN*>(items.GetAddressOf()));
    std::printf("    AddGroup(rate 10): %ls, revised %lu\n", name_of(hr).c_str(), revised);
    CHECK(hr == opc::OPC_S_UNSUPPORTEDRATE);
    CHECK(revised != 10 && items);
    ComPtr<opc::IOPCItemMgt> again;
    opc::OPCHANDLE hrefused = 0;  // the proxy clears outputs of a failed call
    hr = server->AddGroup(L"g1", TRUE, 1000, 8, nullptr, nullptr, 0, &hrefused, &revised,
                          opc::IID_IOPCItemMgt, reinterpret_cast<LPUNKNOWN*>(again.GetAddressOf()));
    CHECK(hr == opc::OPC_E_DUPLICATENAME);
    if (!items) {
        return;
    }

    // AddItems (4.5.2.1, pages 75-76): S_FALSE, and OPC_E_UNKNOWNITEMID for
    // the item that is not in the address space.
    opc::OPCITEMDEF defs[3] = {};
    wchar_t id0[] = L"Static.Int4";
    wchar_t id1[] = L"Writable.Int4";
    wchar_t id2[] = L"No.Such.Item";
    wchar_t* ids[3] = {id0, id1, id2};
    for (int i = 0; i < 3; ++i) {
        defs[i].szAccessPath = nullptr;
        defs[i].szItemID = ids[i];
        defs[i].bActive = TRUE;
        defs[i].hClient = 100 + i;
        defs[i].vtRequestedDataType = VT_EMPTY;
    }
    opc::OPCITEMRESULT* results = nullptr;
    HRESULT* errors = nullptr;
    hr = items->AddItems(3, defs, &results, &errors);
    std::printf("    AddItems: %ls; items %ls / %ls / %ls\n", name_of(hr).c_str(),
                errors ? name_of(errors[0]).c_str() : L"-", errors ? name_of(errors[1]).c_str() : L"-",
                errors ? name_of(errors[2]).c_str() : L"-");
    CHECK(hr == S_FALSE);
    opc::OPCHANDLE hitems[2] = {};
    if (errors != nullptr && results != nullptr) {
        CHECK(errors[0] == S_OK && errors[1] == S_OK);
        CHECK(errors[2] == opc::OPC_E_UNKNOWNITEMID);
        CHECK(results[0].vtCanonicalDataType == VT_I4);
        CHECK((results[1].dwAccessRights & opc::OPC_WRITEABLE) != 0);
        hitems[0] = results[0].hServer;
        hitems[1] = results[1].hServer;
    }
    CoTaskMemFree(results);
    CoTaskMemFree(errors);

    // Synchronous write and read (4.5.5.2 and 4.5.5.1, pages 93-97).
    ComPtr<opc::IOPCSyncIO> sync;
    CHECK(SUCCEEDED(items.As(&sync)));
    if (!sync) {
        return;
    }
    VARIANT v[2];
    VariantInit(&v[0]);
    VariantInit(&v[1]);
    v[0].vt = VT_I4;
    v[0].lVal = 5;
    v[1].vt = VT_I4;
    v[1].lVal = 77;
    HRESULT* werr = nullptr;
    hr = sync->Write(2, hitems, v, &werr);
    std::printf("    Write: %ls; items %ls / %ls\n", name_of(hr).c_str(),
                werr ? name_of(werr[0]).c_str() : L"-", werr ? name_of(werr[1]).c_str() : L"-");
    CHECK(hr == S_FALSE);
    if (werr != nullptr) {
        CHECK(werr[0] == opc::OPC_E_BADRIGHTS);  // Static.Int4 is read-only
        CHECK(werr[1] == S_OK);
    }
    CoTaskMemFree(werr);

    opc::OPCHANDLE hread[3] = {hitems[0], hitems[1], 0xDEADu};
    opc::OPCITEMSTATE* states = nullptr;
    HRESULT* rerr = nullptr;
    hr = sync->Read(opc::OPC_DS_DEVICE, 3, hread, &states, &rerr);
    std::printf("    Read: %ls\n", name_of(hr).c_str());
    CHECK(hr == S_FALSE);  // the invalid handle fails alone (page 94)
    if (states != nullptr && rerr != nullptr) {
        std::printf("    Static.Int4 = %ld (quality 0x%02X, client %lu); Writable.Int4 = %ld; "
                    "bad handle: %ls\n",
                    states[0].vDataValue.lVal, states[0].wQuality, states[0].hClient,
                    states[1].vDataValue.lVal, name_of(rerr[2]).c_str());
        CHECK(rerr[0] == S_OK && rerr[1] == S_OK);
        CHECK(states[0].vDataValue.vt == VT_I4 && states[0].vDataValue.lVal == 1234);
        CHECK(states[0].wQuality == opc::OPC_QUALITY_GOOD);
        CHECK(states[0].hClient == 100);
        CHECK(states[1].vDataValue.lVal == 77);
        CHECK(rerr[2] == opc::OPC_E_INVALIDHANDLE);
        for (int i = 0; i < 3; ++i) {
            VariantClear(&states[i].vDataValue);
        }
    }
    CoTaskMemFree(states);
    CoTaskMemFree(rerr);

    sync.Reset();
    items.Reset();
    CHECK(server->RemoveGroup(hgroup, FALSE) == S_OK);
}

namespace {

// The client's callback object: records what the server sends.
class Sink : public opc::IOPCDataCallback, public opc::IOPCShutdown {
public:
    struct Change {
        DWORD transid = 0;
        std::vector<opc::OPCHANDLE> clients;
        std::vector<LONG> values;  // VT_I4 values, 0 for others
    };
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (riid == IID_IUnknown || riid == opc::IID_IOPCDataCallback) {
            *ppv = static_cast<opc::IOPCDataCallback*>(this);
        } else if (riid == opc::IID_IOPCShutdown) {
            *ppv = static_cast<opc::IOPCShutdown*>(this);
        } else {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG r = --refs_;
        if (r == 0) delete this;
        return r;
    }
    STDMETHODIMP OnDataChange(DWORD transid, opc::OPCHANDLE, HRESULT, HRESULT, DWORD n,
                              opc::OPCHANDLE* clients, VARIANT* values, WORD*, FILETIME*,
                              HRESULT*) override {
        record(&changes_, transid, n, clients, values);
        return S_OK;
    }
    STDMETHODIMP OnReadComplete(DWORD transid, opc::OPCHANDLE, HRESULT, HRESULT, DWORD n,
                                opc::OPCHANDLE* clients, VARIANT* values, WORD*, FILETIME*,
                                HRESULT*) override {
        record(&reads_, transid, n, clients, values);
        return S_OK;
    }
    STDMETHODIMP OnWriteComplete(DWORD transid, opc::OPCHANDLE, HRESULT master, DWORD n,
                                 opc::OPCHANDLE* clients, HRESULT*) override {
        std::lock_guard<std::mutex> lock(mutex_);
        writes_.push_back(std::make_pair(transid, master));
        (void)n;
        (void)clients;
        return S_OK;
    }
    STDMETHODIMP OnCancelComplete(DWORD, opc::OPCHANDLE) override { return S_OK; }
    STDMETHODIMP ShutdownRequest(LPWSTR reason) override {
        std::lock_guard<std::mutex> lock(mutex_);
        shutdown_ = reason != nullptr ? reason : L"";
        return S_OK;
    }

    std::vector<Change> changes() {
        std::lock_guard<std::mutex> lock(mutex_);
        return changes_;
    }
    std::vector<Change> reads() {
        std::lock_guard<std::mutex> lock(mutex_);
        return reads_;
    }
    std::vector<std::pair<DWORD, HRESULT>> writes() {
        std::lock_guard<std::mutex> lock(mutex_);
        return writes_;
    }
    std::wstring shutdown() {
        std::lock_guard<std::mutex> lock(mutex_);
        return shutdown_;
    }

private:
    void record(std::vector<Change>* to, DWORD transid, DWORD n, opc::OPCHANDLE* clients,
                VARIANT* values) {
        Change c;
        c.transid = transid;
        for (DWORD i = 0; i < n; ++i) {
            c.clients.push_back(clients[i]);
            c.values.push_back(values[i].vt == VT_I4 ? values[i].lVal : 0);
        }
        std::lock_guard<std::mutex> lock(mutex_);
        to->push_back(c);
    }
    std::atomic<ULONG> refs_{0};
    std::mutex mutex_;
    std::vector<Change> changes_;
    std::vector<Change> reads_;
    std::vector<std::pair<DWORD, HRESULT>> writes_;
    std::wstring shutdown_;
};

bool wait_until(const std::function<bool()>& pred, unsigned ms) {
    const ULONGLONG end = GetTickCount64() + ms;
    while (GetTickCount64() < end) {
        if (pred()) return true;
        Sleep(20);
    }
    return pred();
}

struct Group {
    opc::OPCHANDLE handle = 0;
    ComPtr<opc::IOPCItemMgt> items;
    std::vector<opc::OPCHANDLE> server_handles;
};

// A group with the given items (client handles 1, 2, 3, ...).
bool add_group(opc::IOPCServer* server, const wchar_t* name, DWORD rate,
               const std::vector<std::wstring>& ids, Group* g) {
    DWORD revised = 0;
    if (FAILED(server->AddGroup(name, TRUE, rate, 50, nullptr, nullptr, 0, &g->handle, &revised,
                                opc::IID_IOPCItemMgt,
                                reinterpret_cast<LPUNKNOWN*>(g->items.GetAddressOf())))) {
        return false;
    }
    std::vector<opc::OPCITEMDEF> defs(ids.size());
    std::vector<std::wstring> copies = ids;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        defs[i] = opc::OPCITEMDEF();
        defs[i].szItemID = &copies[i][0];
        defs[i].bActive = TRUE;
        defs[i].hClient = static_cast<opc::OPCHANDLE>(i + 1);
    }
    opc::OPCITEMRESULT* results = nullptr;
    HRESULT* errors = nullptr;
    const HRESULT hr = g->items->AddItems(static_cast<DWORD>(ids.size()), defs.data(), &results,
                                          &errors);
    bool ok = hr == S_OK;
    for (std::size_t i = 0; ok && i < ids.size(); ++i) {
        g->server_handles.push_back(results[i].hServer);
    }
    CoTaskMemFree(results);
    CoTaskMemFree(errors);
    return ok;
}

ComPtr<opc::IOPCServer> connect_sim() {
    ComPtr<opc::IOPCServer> server;
    if (FAILED(CoCreateInstance(spancom::opcsim::CLSID_TestSim, nullptr, CLSCTX_LOCAL_SERVER,
                                opc::IID_IOPCServer,
                                reinterpret_cast<void**>(server.GetAddressOf())))) {
        server.Reset();
    }
    return server;
}

}  // namespace

TEST_CASE("opc.sim_subscription_async_shutdown") {
    ComScope com;
    SimRegistration reg;
    CHECK(reg.ok);
    ComPtr<opc::IOPCServer> server = connect_sim();
    CHECK(server);
    if (!server) return;
    Group g;
    CHECK(add_group(server.Get(), L"sub", 100, {L"Ramp.Int4", L"Static.Int4", L"Writable.Int4"}, &g));
    if (!g.items) return;
    ComPtr<Sink> sink(new Sink);

    // Without a callback connection, asynchronous reads are refused
    // (4.5.6.1, pages 100-101).
    ComPtr<opc::IOPCAsyncIO2> async;
    CHECK(SUCCEEDED(g.items.As(&async)));
    DWORD cancel = 0;
    HRESULT* errors = nullptr;
    HRESULT hr = async->Read(1, &g.server_handles[1], 41, &cancel, &errors);
    std::printf("    async read without a connection: 0x%08lX\n", static_cast<unsigned long>(hr));
    CHECK(hr == CONNECT_E_NOCONNECTION);
    CoTaskMemFree(errors);

    // Subscription (4.3.3, page 26): the first callback has every active
    // item; later ones only what changed. Transaction 0 (4.6.1.1, page 133).
    ComPtr<IConnectionPointContainer> cpc;
    CHECK(SUCCEEDED(g.items.As(&cpc)));
    ComPtr<IConnectionPoint> cp;
    CHECK(SUCCEEDED(cpc->FindConnectionPoint(opc::IID_IOPCDataCallback, &cp)));
    DWORD cookie = 0;
    CHECK(SUCCEEDED(cp->Advise(static_cast<opc::IOPCDataCallback*>(sink.Get()), &cookie)));
    CHECK(wait_until([&] { return sink->changes().size() >= 3; }, 5000));
    const std::vector<Sink::Change> ch = sink->changes();
    if (ch.size() >= 3) {
        std::printf("    first change: transaction %lu, %u items; later: %u item(s), client %lu\n",
                    ch[0].transid, static_cast<unsigned>(ch[0].clients.size()),
                    static_cast<unsigned>(ch[2].clients.size()),
                    ch[2].clients.empty() ? 0ul : ch[2].clients[0]);
        CHECK(ch[0].transid == 0 && ch[0].clients.size() == 3);
        CHECK(ch[2].transid == 0 && ch[2].clients.size() == 1 && ch[2].clients[0] == 1);
    }

    // Asynchronous read and write (4.5.6.1, 4.5.6.2): results through the
    // callback with the client's transaction ID.
    hr = async->Read(1, &g.server_handles[1], 42, &cancel, &errors);
    CHECK(hr == S_OK);
    CoTaskMemFree(errors);
    CHECK(wait_until([&] { return !sink->reads().empty(); }, 5000));
    if (!sink->reads().empty()) {
        const Sink::Change r = sink->reads()[0];
        std::printf("    read complete: transaction %lu, value %ld\n", r.transid,
                    r.values.empty() ? 0L : r.values[0]);
        CHECK(r.transid == 42 && r.values.size() == 1 && r.values[0] == 1234);
    }
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_I4;
    v.lVal = 9;
    hr = async->Write(1, &g.server_handles[2], &v, 43, &cancel, &errors);
    CHECK(hr == S_OK);
    CoTaskMemFree(errors);
    CHECK(wait_until([&] { return !sink->writes().empty(); }, 5000));
    if (!sink->writes().empty()) {
        CHECK(sink->writes()[0].first == 43 && sink->writes()[0].second == S_OK);
    }
    // The written value arrives as a change (client handle 3, value 9).
    CHECK(wait_until([&] {
        for (const Sink::Change& c : sink->changes()) {
            for (std::size_t i = 0; i < c.clients.size(); ++i) {
                if (c.clients[i] == 3 && c.values[i] == 9) return true;
            }
        }
        return false;
    }, 5000));

    // Refresh2 (4.5.6.3, pages 103-104): every active item, with the
    // client's transaction ID.
    hr = async->Refresh2(opc::OPC_DS_DEVICE, 44, &cancel);
    CHECK(hr == S_OK);
    CHECK(wait_until([&] {
        for (const Sink::Change& c : sink->changes()) {
            if (c.transid == 44 && c.clients.size() == 3) return true;
        }
        return false;
    }, 5000));

    // Shutdown request (4.6.2, page 140) through the server's connection point.
    ComPtr<IConnectionPointContainer> scpc;
    CHECK(SUCCEEDED(server.As(&scpc)));
    ComPtr<IConnectionPoint> scp;
    CHECK(SUCCEEDED(scpc->FindConnectionPoint(opc::IID_IOPCShutdown, &scp)));
    DWORD scookie = 0;
    CHECK(SUCCEEDED(scp->Advise(static_cast<opc::IOPCShutdown*>(sink.Get()), &scookie)));
    Group control;
    CHECK(add_group(server.Get(), L"control", 1000, {L"Control.Shutdown"}, &control));
    ComPtr<opc::IOPCSyncIO> csync;
    if (control.items && SUCCEEDED(control.items.As(&csync))) {
        VARIANT t;
        VariantInit(&t);
        t.vt = VT_BOOL;
        t.boolVal = VARIANT_TRUE;
        HRESULT* werr = nullptr;
        csync->Write(1, &control.server_handles[0], &t, &werr);
        CoTaskMemFree(werr);
    }
    CHECK(wait_until([&] { return !sink->shutdown().empty(); }, 5000));
    std::printf("    shutdown request: \"%ls\"\n", sink->shutdown().c_str());

    scp->Unadvise(scookie);
    cp->Unadvise(cookie);
    csync.Reset();
    async.Reset();
    cpc.Reset();
    scpc.Reset();
    control.items.Reset();
    g.items.Reset();
    server->RemoveGroup(control.handle, FALSE);
    server->RemoveGroup(g.handle, FALSE);
}

TEST_CASE("opc.sim_hang_on_command") {
    // The test plan's "simulation server that can hang on command" (Part 3,
    // 4.1): a read of Hang.Read blocks; another client's calls go on.
    ComScope com;
    SimRegistration reg;
    CHECK(reg.ok);
    ComPtr<opc::IOPCServer> a = connect_sim();
    ComPtr<opc::IOPCServer> b = connect_sim();
    CHECK(a && b);
    if (!a || !b) return;
    Group ga;
    Group gb;
    CHECK(add_group(a.Get(), L"hang", 1000, {L"Hang.Read"}, &ga));
    CHECK(add_group(b.Get(), L"other", 1000, {L"Static.Int4", L"Control.ReleaseHang"}, &gb));
    ComPtr<opc::IOPCSyncIO> sa;
    ComPtr<opc::IOPCSyncIO> sb;
    CHECK(ga.items && SUCCEEDED(ga.items.As(&sa)));
    CHECK(gb.items && SUCCEEDED(gb.items.As(&sb)));
    if (!sa || !sb) return;
    std::atomic<bool> returned(false);
    std::atomic<ULONGLONG> took(0);
    opc::IOPCSyncIO* raw_a = sa.Get();
    opc::OPCHANDLE h_hang = ga.server_handles[0];
    std::thread reader([raw_a, h_hang, &returned, &took] {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const ULONGLONG t0 = GetTickCount64();
        opc::OPCITEMSTATE* st = nullptr;
        HRESULT* err = nullptr;
        opc::OPCHANDLE h = h_hang;
        raw_a->Read(opc::OPC_DS_DEVICE, 1, &h, &st, &err);
        took = GetTickCount64() - t0;
        if (st != nullptr) VariantClear(&st[0].vDataValue);
        CoTaskMemFree(st);
        CoTaskMemFree(err);
        returned = true;
        if (SUCCEEDED(com)) CoUninitialize();
    });
    Sleep(500);
    CHECK(!returned.load());  // hung
    // The other client is not affected.
    opc::OPCITEMSTATE* st = nullptr;
    HRESULT* err = nullptr;
    const ULONGLONG t0 = GetTickCount64();
    CHECK(sb->Read(opc::OPC_DS_DEVICE, 1, &gb.server_handles[0], &st, &err) == S_OK);
    const ULONGLONG other_ms = GetTickCount64() - t0;
    if (st != nullptr) VariantClear(&st[0].vDataValue);
    CoTaskMemFree(st);
    CoTaskMemFree(err);
    // Release the hang.
    VARIANT t;
    VariantInit(&t);
    t.vt = VT_BOOL;
    t.boolVal = VARIANT_TRUE;
    HRESULT* werr = nullptr;
    CHECK(sb->Write(1, &gb.server_handles[1], &t, &werr) == S_OK);
    CoTaskMemFree(werr);
    CHECK(wait_until([&] { return returned.load(); }, 5000));
    reader.join();
    std::printf("    other client's read took %llu ms while the hang lasted; the hung read "
                "returned after %llu ms\n", other_ms, took.load());
    CHECK(other_ms < 1000);
    CHECK(took.load() >= 500);
    sa.Reset();
    sb.Reset();
    ga.items.Reset();
    gb.items.Reset();
    a->RemoveGroup(ga.handle, FALSE);
    b->RemoveGroup(gb.handle, FALSE);
}

namespace {

// Every attribute of an item enumerator from its current position, freed.
std::vector<std::pair<std::wstring, opc::OPCHANDLE>> drain(opc::IEnumOPCItemAttributes* e,
                                                          std::vector<opc::OPCHANDLE>* servers,
                                                          std::vector<VARTYPE>* canonical) {
    std::vector<std::pair<std::wstring, opc::OPCHANDLE>> out;
    for (;;) {
        opc::OPCITEMATTRIBUTES* a = nullptr;
        ULONG got = 0;
        const HRESULT hr = e->Next(1, &a, &got);
// The server fills the first "got" entries.
#pragma warning(push)
#pragma warning(disable : 6001)
        for (ULONG i = 0; i < got; ++i) {
            out.push_back(std::make_pair(std::wstring(a[i].szItemID), a[i].hClient));
            if (servers) servers->push_back(a[i].hServer);
            if (canonical) canonical->push_back(a[i].vtCanonicalDataType);
            CoTaskMemFree(a[i].szItemID);
            CoTaskMemFree(a[i].szAccessPath);
            CoTaskMemFree(a[i].pBlob);
            VariantClear(&a[i].vEUInfo);
        }
#pragma warning(pop)
        CoTaskMemFree(a);
        if (hr != S_OK || got == 0) break;
    }
    return out;
}

std::vector<std::wstring> names_of(IEnumString* e) {
    std::vector<std::wstring> out;
    LPOLESTR s = nullptr;
    ULONG got = 0;
    while (e->Next(1, &s, &got) == S_OK && got == 1) {
        out.push_back(s);
        CoTaskMemFree(s);
    }
    return out;
}

}  // namespace

TEST_CASE("opc.sim_enumerators_clone_setname") {
    // The test simulation server's group enumerator (DA 2.05a 4.4.4.6), item
    // enumerator (4.5.2.7, 4.5.8, 6.7.4), SetName (4.5.3.3) and CloneGroup
    // (4.5.3.4); expected results in tests/citations/da-2.05a.md.
    ComScope com;
    SimRegistration reg;
    CHECK(reg.ok);
    ComPtr<opc::IOPCServer> s = connect_sim();
    CHECK(s);
    if (!s) return;
    Group g;
    CHECK(add_group(s.Get(), L"g1", 1000, {L"Static.Int4", L"Writable.Int4"}, &g));
    if (!g.items) return;

    // Group enumerator: private groups by name and as objects.
    ComPtr<IEnumString> names;
    CHECK(s->CreateGroupEnumerator(opc::OPC_ENUM_PRIVATE, IID_IEnumString,
                                   reinterpret_cast<LPUNKNOWN*>(names.GetAddressOf())) == S_OK);
    std::vector<std::wstring> n = names ? names_of(names.Get()) : std::vector<std::wstring>();
    CHECK(n.size() == 1 && n[0] == L"g1");
    ComPtr<IEnumUnknown> objects;
    CHECK(s->CreateGroupEnumerator(opc::OPC_ENUM_ALL, IID_IEnumUnknown,
                                   reinterpret_cast<LPUNKNOWN*>(objects.GetAddressOf())) == S_OK);
    IUnknown* first = nullptr;
    ULONG got = 0;
    CHECK(objects && objects->Next(1, &first, &got) == S_OK && got == 1);
    if (first != nullptr) {
        ComPtr<opc::IOPCItemMgt> im;
        CHECK(SUCCEEDED(first->QueryInterface(opc::IID_IOPCItemMgt, reinterpret_cast<void**>(im.GetAddressOf()))));
        first->Release();
    }
    // Public groups: nothing to enumerate, an empty enumerator all the same.
    ComPtr<IEnumString> pub;
    CHECK(s->CreateGroupEnumerator(opc::OPC_ENUM_PUBLIC, IID_IEnumString,
                                   reinterpret_cast<LPUNKNOWN*>(pub.GetAddressOf())) == S_FALSE);
    CHECK(pub && names_of(pub.Get()).empty());
    ComPtr<IUnknown> bad;
    CHECK(s->CreateGroupEnumerator(opc::OPC_ENUM_ALL, opc::IID_IOPCServer, bad.GetAddressOf()) == E_NOINTERFACE);

    // Item enumerator.
    ComPtr<IUnknown> eu;
    CHECK(g.items->CreateEnumerator(opc::IID_IEnumOPCItemAttributes, eu.GetAddressOf()) == S_OK);
    ComPtr<opc::IEnumOPCItemAttributes> e;
    CHECK(eu && SUCCEEDED(eu.As(&e)));
    if (!e) return;
    std::vector<opc::OPCHANDLE> servers;
    std::vector<VARTYPE> canonical;
    auto items = drain(e.Get(), &servers, &canonical);
    CHECK(items.size() == 2);
    if (items.size() == 2) {
        CHECK(items[0].first == L"Static.Int4" && items[0].second == 1);
        CHECK(items[1].first == L"Writable.Int4" && items[1].second == 2);
        CHECK(servers[0] == g.server_handles[0] && servers[1] == g.server_handles[1]);
        CHECK(canonical[0] == VT_I4);
    }
    CHECK(e->Reset() == S_OK);
    CHECK(e->Skip(1) == S_OK);
    ComPtr<opc::IEnumOPCItemAttributes> copy;
    CHECK(e->Clone(&copy) == S_OK);
    CHECK(copy && drain(copy.Get(), nullptr, nullptr).size() == 1);  // the clone keeps the position
    CHECK(drain(e.Get(), nullptr, nullptr).size() == 1);
    ComPtr<IUnknown> none;
    CHECK(g.items->CreateEnumerator(opc::IID_IOPCItemMgt, none.GetAddressOf()) == E_INVALIDARG);
    Group empty;
    CHECK(add_group(s.Get(), L"empty", 1000, {}, &empty) || empty.items);
    if (empty.items) {
        ComPtr<IUnknown> ee;
        CHECK(empty.items->CreateEnumerator(opc::IID_IEnumOPCItemAttributes, ee.GetAddressOf()) == S_FALSE);
        CHECK(!ee);
    }

    // SetName.
    ComPtr<opc::IOPCGroupStateMgt> st;
    CHECK(SUCCEEDED(g.items.As(&st)));
    if (!st) return;
    CHECK(st->SetName(L"empty") == opc::OPC_E_DUPLICATENAME);
    CHECK(st->SetName(L"renamed") == S_OK);
    // Every [out] pointer given: across processes COM refuses null ones.
    DWORD r0 = 0;
    BOOL a0 = FALSE;
    LPWSTR nm = nullptr;
    LONG b0 = 0;
    FLOAT d0 = 0.0f;
    DWORD l0 = 0;
    opc::OPCHANDLE c0 = 0;
    opc::OPCHANDLE s0 = 0;
    CHECK(st->GetState(&r0, &a0, &nm, &b0, &d0, &l0, &c0, &s0) == S_OK);
    CHECK(nm != nullptr && std::wstring(nm) == L"renamed");
    CoTaskMemFree(nm);

    // CloneGroup.
    CHECK(st->CloneGroup(L"empty", opc::IID_IOPCItemMgt, bad.ReleaseAndGetAddressOf()) == opc::OPC_E_DUPLICATENAME);
    ComPtr<opc::IOPCItemMgt> clone;
    CHECK(st->CloneGroup(L"copy", opc::IID_IOPCItemMgt, reinterpret_cast<LPUNKNOWN*>(clone.GetAddressOf())) == S_OK);
    if (!clone) return;
    ComPtr<opc::IOPCGroupStateMgt> cst;
    CHECK(SUCCEEDED(clone.As(&cst)));
    DWORD rate = 0;
    BOOL active = TRUE;
    opc::OPCHANDLE client = 0;
    opc::OPCHANDLE server = 0;
    LPWSTR cname = nullptr;
    CHECK(cst && cst->GetState(&rate, &active, &cname, &b0, &d0, &l0, &client, &server) == S_OK);
    CHECK(cname != nullptr && std::wstring(cname) == L"copy");
    CoTaskMemFree(cname);
    CHECK(rate == 1000 && active == FALSE && client == 50 && server != g.handle);
    ComPtr<IUnknown> ceu;
    CHECK(clone->CreateEnumerator(opc::IID_IEnumOPCItemAttributes, ceu.GetAddressOf()) == S_OK);
    ComPtr<opc::IEnumOPCItemAttributes> ce;
    if (ceu) ceu.As(&ce);
    CHECK(ce && drain(ce.Get(), nullptr, nullptr) == items);  // same item IDs and client handles
    ComPtr<opc::IOPCItemMgt> clone2;
    CHECK(st->CloneGroup(L"", opc::IID_IOPCItemMgt, reinterpret_cast<LPUNKNOWN*>(clone2.GetAddressOf())) == S_OK);
    // Independent: removing an item from the clone leaves the original alone.
    opc::OPCHANDLE h0 = 0;
    {
        std::vector<opc::OPCHANDLE> cs;
        ComPtr<IUnknown> x;
        clone->CreateEnumerator(opc::IID_IEnumOPCItemAttributes, x.GetAddressOf());
        ComPtr<opc::IEnumOPCItemAttributes> xe;
        if (x) x.As(&xe);
        if (xe) drain(xe.Get(), &cs, nullptr);
        if (!cs.empty()) h0 = cs[0];
    }
    HRESULT* re = nullptr;
    CHECK(clone->RemoveItems(1, &h0, &re) == S_OK);
    CoTaskMemFree(re);
    ComPtr<IUnknown> oeu;
    CHECK(g.items->CreateEnumerator(opc::IID_IEnumOPCItemAttributes, oeu.GetAddressOf()) == S_OK);
    ComPtr<opc::IEnumOPCItemAttributes> oe;
    if (oeu) oeu.As(&oe);
    CHECK(oe && drain(oe.Get(), nullptr, nullptr).size() == 2);
    std::printf("    group and item enumerators, SetName and CloneGroup as cited\n");
}
