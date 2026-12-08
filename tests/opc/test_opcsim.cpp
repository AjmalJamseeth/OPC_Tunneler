// WP-2.1: the test simulation server, driven as an OPC client through the
// OPC Core Components' proxies (out of process). This also checks the method
// order of src/opc/opc_da.h: the proxy dispatches by method position.
// Expected results: tests/citations/da-2.05a.md, "Behaviour".
#include <windows.h>
#include <wrl/client.h>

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
