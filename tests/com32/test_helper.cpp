// WP-2.10: the helper spancom-com32.exe, driven from a 32-bit test process:
// start, readiness, the server reached through the private identifier, and
// the end on "stop" and when the parent process ends.
#include <windows.h>

#include <objbase.h>
#include <wrl/client.h>

#include <cstdio>
#include <string>

#include "opc/opc_da.h"
#include "opcsim_ids.h"
#include "testrunner.h"

using Microsoft::WRL::ComPtr;
namespace opc = spancom::opc;

namespace {

typedef HRESULT(STDAPICALLTYPE* SelfReg)();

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

std::wstring guid_text(const GUID& g) {
    wchar_t buf[64] = {};
    if (StringFromGUID2(g, buf, 64) == 0) return std::wstring();
    return buf;
}

// A started helper with its events.
struct Helper {
    PROCESS_INFORMATION pi = {};
    HANDLE ready = nullptr;
    HANDLE stop = nullptr;
    CLSID token = CLSID_NULL;
    ~Helper() {
        if (stop != nullptr) SetEvent(stop);
        if (pi.hProcess != nullptr) {
            WaitForSingleObject(pi.hProcess, 5000);
            CloseHandle(pi.hProcess);
        }
        if (ready != nullptr) CloseHandle(ready);
        if (stop != nullptr) CloseHandle(stop);
    }
};

bool start_helper(const CLSID& clsid, DWORD parent, Helper* h) {
    SECURITY_ATTRIBUTES sa = {sizeof sa, nullptr, TRUE};  // inherited by the helper
    h->ready = CreateEventW(&sa, TRUE, FALSE, nullptr);
    h->stop = CreateEventW(&sa, TRUE, FALSE, nullptr);
    if (h->ready == nullptr || h->stop == nullptr || FAILED(CoCreateGuid(&h->token))) return false;
    std::wstring cmd = L"\"" + std::wstring(SPANCOM_COM32_HELPER_PATH) + L"\" --clsid " + guid_text(clsid) +
                       L" --token " + guid_text(h->token) + L" --ready " +
                       std::to_wstring(reinterpret_cast<ULONG_PTR>(h->ready)) + L" --stop " +
                       std::to_wstring(reinterpret_cast<ULONG_PTR>(h->stop)) + L" --parent " +
                       std::to_wstring(parent);
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si,
                        &h->pi)) {
        return false;
    }
    CloseHandle(h->pi.hThread);
    h->pi.hThread = nullptr;
    HANDLE waits[2] = {h->ready, h->pi.hProcess};
    const bool ok = WaitForMultipleObjects(2, waits, FALSE, 10000) == WAIT_OBJECT_0;
    if (!ok) {
        DWORD code = 0;
        GetExitCodeProcess(h->pi.hProcess, &code);
        std::printf("    helper did not become ready; exit code 0x%08lX\n", static_cast<unsigned long>(code));
    }
    return ok;
}

DWORD exit_code_after(Helper& h, DWORD ms) {
    if (WaitForSingleObject(h.pi.hProcess, ms) != WAIT_OBJECT_0) return STILL_ACTIVE;
    DWORD code = STILL_ACTIVE;
    GetExitCodeProcess(h.pi.hProcess, &code);
    return code;
}

}  // namespace

TEST_CASE("com32.helper_serves_inproc_server_and_stops") {
    CHECK(self_register("DllRegisterServer"));
    {
        Com com;
        Helper h;
        CHECK(start_helper(spancom::opcsim::CLSID_TestSim32, GetCurrentProcessId(), &h));
        {
            // Out of process: the object lives in the helper.
            ComPtr<opc::IOPCServer> server;
            const HRESULT hr = CoCreateInstance(h.token, nullptr, CLSCTX_LOCAL_SERVER, opc::IID_IOPCServer,
                                                reinterpret_cast<void**>(server.GetAddressOf()));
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
        SetEvent(h.stop);
        CHECK(exit_code_after(h, 5000) == 0);
    }
    CHECK(self_register("DllUnregisterServer"));
}

TEST_CASE("com32.helper_ends_with_its_parent") {
    CHECK(self_register("DllRegisterServer"));
    {
        Com com;
        // A short-lived parent: the helper must end when it does.
        wchar_t cmd[] = L"cmd.exe /c ping -n 3 127.0.0.1 >nul";
        STARTUPINFOW si = {};
        si.cb = sizeof si;
        PROCESS_INFORMATION parent = {};
        CHECK(CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si,
                             &parent) != FALSE);
        if (parent.hProcess != nullptr) {
            CloseHandle(parent.hThread);
            Helper h;
            CHECK(start_helper(spancom::opcsim::CLSID_TestSim32, parent.dwProcessId, &h));
            WaitForSingleObject(parent.hProcess, 10000);
            CloseHandle(parent.hProcess);
            CHECK(exit_code_after(h, 5000) == 0);
        }
    }
    CHECK(self_register("DllUnregisterServer"));
}

TEST_CASE("com32.helper_refuses_bad_arguments_and_unknown_class") {
    Helper h;
    // An unknown class: the helper ends with the reason, never signals ready.
    CLSID unknown;
    CHECK(SUCCEEDED(CoCreateGuid(&unknown)));
    CHECK(!start_helper(unknown, GetCurrentProcessId(), &h));
    const DWORD code = exit_code_after(h, 5000);
    CHECK(code == static_cast<DWORD>(REGDB_E_CLASSNOTREG));
    // No arguments at all.
    std::wstring cmd = L"\"" + std::wstring(SPANCOM_COM32_HELPER_PATH) + L"\"";
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    CHECK(CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi) !=
          FALSE);
    if (pi.hProcess != nullptr) {
        WaitForSingleObject(pi.hProcess, 5000);
        DWORD c = 0;
        GetExitCodeProcess(pi.hProcess, &c);
        CHECK(c == static_cast<DWORD>(E_INVALIDARG));
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
}
