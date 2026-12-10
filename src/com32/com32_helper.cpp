// spancom-com32.exe: the modern build's 32-bit helper for in-process OPC
// servers (WP-2.10, TUN-007, ADR-0026).
//
// The 64-bit service cannot load a 32-bit server DLL. It starts this helper,
// which loads the DLL in its own 32-bit process and offers the server's class
// factory to COM under a private class identifier made for this start. The
// service then creates the server object through that identifier, and COM
// carries every call between the two processes with the OPC Foundation's
// proxy/stub (registered for 32-bit and 64-bit by the Core Components).
//
//   spancom-com32.exe --clsid {server} --token {private} --ready <handle>
//                     --stop <handle> --parent <process id>
//
// --ready and --stop are inherited event handles: the helper sets "ready" once
// the class factory is offered, and ends when "stop" is set or the parent
// process ends. The exit code is 0, or the HRESULT that prevented the start.
//
// The helper never touches the network and holds no keys. The real server's
// registration is not changed. Only callers running as this process's own
// account, and the operating system, may call into it.
#include <windows.h>
#include <objbase.h>
#include <sddl.h>
#include <wrl/client.h>

#include <cwchar>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

struct Args {
    CLSID clsid = CLSID_NULL;
    CLSID token = CLSID_NULL;
    HANDLE ready = nullptr;
    HANDLE stop = nullptr;
    DWORD parent = 0;
};

HANDLE handle_arg(const wchar_t* s) {
    // A handle value inherited from the parent, written in decimal.
    wchar_t* end = nullptr;
    const unsigned long long v = std::wcstoull(s, &end, 10);
    if (end == s || *end != L'\0' || v == 0) return nullptr;
    return reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(v));
}

bool parse(int argc, wchar_t** argv, Args* a) {
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::wstring k = argv[i];
        wchar_t* v = argv[i + 1];
        if (k == L"--clsid") {
            if (FAILED(CLSIDFromString(v, &a->clsid))) return false;
        } else if (k == L"--token") {
            if (FAILED(CLSIDFromString(v, &a->token))) return false;
        } else if (k == L"--ready") {
            a->ready = handle_arg(v);
        } else if (k == L"--stop") {
            a->stop = handle_arg(v);
        } else if (k == L"--parent") {
            wchar_t* end = nullptr;
            a->parent = static_cast<DWORD>(std::wcstoul(v, &end, 10));
            if (end == v || *end != L'\0') return false;
        } else {
            return false;
        }
    }
    return a->clsid != CLSID_NULL && a->token != CLSID_NULL && a->ready != nullptr && a->stop != nullptr &&
           a->parent != 0;
}

// Calls into this process: its own account and the operating system only
// (COM_RIGHTS_EXECUTE | COM_RIGHTS_EXECUTE_LOCAL; PS = the process's own
// account, SY = LocalSystem).
HRESULT init_security() {
    PSECURITY_DESCRIPTOR rel = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:BAG:BAD:(A;;0x3;;;PS)(A;;0x3;;;SY)",
                                                              SDDL_REVISION_1, &rel, nullptr)) {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    // CoInitializeSecurity takes the absolute form of a descriptor.
    DWORD sd_size = 0, dacl_size = 0, sacl_size = 0, owner_size = 0, group_size = 0;
    MakeAbsoluteSD(rel, nullptr, &sd_size, nullptr, &dacl_size, nullptr, &sacl_size, nullptr, &owner_size,
                   nullptr, &group_size);
    std::vector<BYTE> sd(sd_size), dacl(dacl_size + 1), sacl(sacl_size + 1), owner(owner_size + 1),
        group(group_size + 1);
    HRESULT hr = S_OK;
    if (!MakeAbsoluteSD(rel, sd.data(), &sd_size, reinterpret_cast<PACL>(dacl.data()), &dacl_size,
                        reinterpret_cast<PACL>(sacl.data()), &sacl_size, owner.data(), &owner_size, group.data(),
                        &group_size)) {
        hr = HRESULT_FROM_WIN32(GetLastError());
    }
    LocalFree(rel);
    if (FAILED(hr)) return hr;
    return CoInitializeSecurity(sd.data(), -1, nullptr, nullptr, RPC_C_AUTHN_LEVEL_PKT, RPC_C_IMP_LEVEL_IDENTIFY,
                                nullptr, EOAC_NONE, nullptr);
}

int run(const Args& a) {
    HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, a.parent);
    if (parent == nullptr) return static_cast<int>(HRESULT_FROM_WIN32(GetLastError()));
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr)) {
        CloseHandle(parent);
        return static_cast<int>(hr);
    }
    hr = init_security();
    DWORD cookie = 0;
    ComPtr<IClassFactory> factory;
    if (SUCCEEDED(hr)) {
        hr = CoGetClassObject(a.clsid, CLSCTX_INPROC_SERVER, nullptr, IID_IClassFactory,
                              reinterpret_cast<void**>(factory.GetAddressOf()));
    }
    if (SUCCEEDED(hr)) {
        hr = CoRegisterClassObject(a.token, factory.Get(), CLSCTX_LOCAL_SERVER, REGCLS_MULTIPLEUSE, &cookie);
    }
    if (SUCCEEDED(hr)) {
        SetEvent(a.ready);
        HANDLE waits[2] = {a.stop, parent};
        WaitForMultipleObjects(2, waits, FALSE, INFINITE);
        CoRevokeClassObject(cookie);
    }
    factory.Reset();
    CoUninitialize();
    CloseHandle(parent);
    return SUCCEEDED(hr) ? 0 : static_cast<int>(hr);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    Args a;
    if (!parse(argc, argv, &a)) return static_cast<int>(E_INVALIDARG);
    const int code = run(a);
    CloseHandle(a.ready);
    CloseHandle(a.stop);
    return code;
}
