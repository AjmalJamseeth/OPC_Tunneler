// WP-2.10: the 32-bit in-process test server, loaded directly into this
// 32-bit test process (what the legacy build and the helper do).
#include <windows.h>

#include <wrl/client.h>

#include "opc/opc_da.h"
#include "opcsim_ids.h"
#include "testrunner.h"

using Microsoft::WRL::ComPtr;
namespace opc = spancom::opc;

namespace {

typedef HRESULT(STDAPICALLTYPE* SelfReg)();

// DllRegisterServer / DllUnregisterServer of the test DLL (current user).
bool self_register(const char* entry) {
    HMODULE m = LoadLibraryW(SPANCOM_OPCSIM32_PATH);
    if (m == nullptr) return false;
    SelfReg f = reinterpret_cast<SelfReg>(reinterpret_cast<void*>(GetProcAddress(m, entry)));
    const bool ok = f != nullptr && SUCCEEDED(f());
    FreeLibrary(m);
    return ok;
}

struct Com {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~Com() {
        if (SUCCEEDED(hr)) CoUninitialize();
    }
};

}  // namespace

TEST_CASE("com32.inproc_test_server_loads_in_32bit_process") {
    CHECK(sizeof(void*) == 4);
    CHECK(self_register("DllRegisterServer"));
    {
        Com com;
        ComPtr<opc::IOPCServer> server;
        const HRESULT hr = CoCreateInstance(spancom::opcsim::CLSID_TestSim32, nullptr, CLSCTX_INPROC_SERVER,
                                            opc::IID_IOPCServer, reinterpret_cast<void**>(server.GetAddressOf()));
        CHECK(SUCCEEDED(hr) && server);
        if (server) {
            opc::OPCSERVERSTATUS* st = nullptr;
            CHECK(server->GetStatus(&st) == S_OK);
            if (st != nullptr) {
                CHECK(st->dwServerState == opc::OPC_STATUS_RUNNING);
                CoTaskMemFree(st->szVendorInfo);
                CoTaskMemFree(st);
            }
        }
    }
    CHECK(self_register("DllUnregisterServer"));
}
