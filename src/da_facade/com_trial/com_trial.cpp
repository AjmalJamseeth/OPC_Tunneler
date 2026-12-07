// WP-0.5 trial program: a COM local server registered at run time, activated
// by COM (as a plain process or as a service), called by a client, calling
// back into the client from a thread of its own. Not shipped.
//
//   spancom-comtrial selftest                 per-user registration, no admin
//   spancom-comtrial register-user | unregister-user
//   spancom-comtrial client [--service] [--expect-not-registered]
//   spancom-comtrial service-install | service-remove      (administrator)
//   spancom-comtrial service-selftest                      (administrator)
//   spancom-comtrial -Embedding | service-run   started by COM / by the SCM
//
// Every client run ends with "RESULT: PASS" or "RESULT: FAIL (...)".

#include "core/version.h"

#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <wrl/client.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

// Trial identifiers (docs/wp/WP-0.5.md); not used by the product.
const CLSID kClsidUser = {0xe9ba28a7, 0x504f, 0x4953, {0xa8, 0x1b, 0xa1, 0x4a, 0xff, 0x5c, 0x4b, 0x07}};
const CLSID kClsidService = {0xbe049760, 0xcc3e, 0x4d5d, {0xaa, 0xbd, 0x06, 0x97, 0x66, 0xee, 0xfa, 0xaa}};
const wchar_t kClsidUserStr[] = L"{E9BA28A7-504F-4953-A81B-A14AFF5C4B07}";
const wchar_t kClsidServiceStr[] = L"{BE049760-CC3E-4D5D-AABD-069766EEFAAA}";
const wchar_t kAppIdStr[] = L"{194C7BAB-38EE-4A08-95BC-D6EC48ED45E6}";
const wchar_t kProgIdUser[] = L"SpanCOM.ComTrial.User.1";
const wchar_t kProgIdService[] = L"SpanCOM.ComTrial.Service.1";
const wchar_t kServiceName[] = L"SpanCOMComTrial";

const DISPID kDispPing = 1;
const DISPID kDispCallback = 1;
const DWORD kCallbackWaitMs = 10000;
const DWORD kServerExitWaitMs = 10000;

// ------------------------------------------------------------ small helpers

std::string narrow(const std::wstring& w) {
    if (w.empty()) {
        return std::string();
    }
    const int n = ::WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()),
                                        nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), &s[0], n, nullptr,
                          nullptr);
    return s;
}

std::wstring own_path() {
    std::vector<wchar_t> buf(MAX_PATH * 4);
    const DWORD n = ::GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (n == 0 || n >= buf.size()) {
        return std::wstring();
    }
    return std::wstring(buf.data(), n);
}

// Owns a BSTR.
class Bstr {
public:
    explicit Bstr(const std::wstring& s)
        : b_(::SysAllocStringLen(s.c_str(), static_cast<UINT>(s.size()))) {}
    ~Bstr() { ::SysFreeString(b_); }
    Bstr(const Bstr&) = delete;
    Bstr& operator=(const Bstr&) = delete;
    BSTR get() const { return b_; }

private:
    BSTR b_;
};

// Owns a kernel handle.
class Handle {
public:
    explicit Handle(HANDLE h = nullptr) : h_(h) {}
    ~Handle() { reset(); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    void reset(HANDLE h = nullptr) {
        if (h_ != nullptr && h_ != INVALID_HANDLE_VALUE) {
            ::CloseHandle(h_);
        }
        h_ = h;
    }
    HANDLE get() const { return h_; }

private:
    HANDLE h_;
};

// Owns a service-manager handle.
class ScHandle {
public:
    explicit ScHandle(SC_HANDLE h = nullptr) : h_(h) {}
    ~ScHandle() {
        if (h_ != nullptr) {
            ::CloseServiceHandle(h_);
        }
    }
    ScHandle(const ScHandle&) = delete;
    ScHandle& operator=(const ScHandle&) = delete;
    SC_HANDLE get() const { return h_; }

private:
    SC_HANDLE h_;
};

LONG set_reg_string(HKEY root, const std::wstring& path, const wchar_t* name,
                    const std::wstring& value) {
    HKEY key = nullptr;
    LONG rc = ::RegCreateKeyExW(root, path.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &key,
                                nullptr);
    if (rc != ERROR_SUCCESS) {
        return rc;
    }
    rc = ::RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                          static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    ::RegCloseKey(key);
    return rc;
}

void delete_reg_tree(HKEY root, const std::wstring& path) {
    ::RegDeleteTreeW(root, path.c_str());
    ::RegDeleteKeyW(root, path.c_str());
}

// ------------------------------------------------------------ server side

std::atomic<bool> g_is_service(false);
HANDLE g_exit_event = nullptr;  // not owned here; see run_server()

// Releases one reference on the server process; the last one ends the
// server (CoReleaseServerProcess also suspends the class objects).
void release_server_process() {
    if (::CoReleaseServerProcess() == 0 && g_exit_event != nullptr) {
        ::SetEvent(g_exit_event);
    }
}

// The trial object: IDispatch with one method, Ping(callback, text).
class TrialServer final : public IDispatch {
public:
    TrialServer() { ::CoAddRefServerProcess(); }

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) {
            return E_POINTER;
        }
        if (riid == IID_IUnknown || riid == IID_IDispatch) {
            *ppv = static_cast<IDispatch*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --refs_;
        if (n == 0) {
            delete this;
        }
        return n;
    }

    // IDispatch
    HRESULT STDMETHODCALLTYPE GetTypeInfoCount(UINT* count) override {
        if (count == nullptr) {
            return E_POINTER;
        }
        *count = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTypeInfo(UINT, LCID, ITypeInfo** info) override {
        if (info != nullptr) {
            *info = nullptr;
        }
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE GetIDsOfNames(REFIID, LPOLESTR* names, UINT count, LCID,
                                            DISPID* ids) override {
        if (names == nullptr || ids == nullptr || count != 1) {
            return E_INVALIDARG;
        }
        if (_wcsicmp(names[0], L"Ping") == 0) {
            ids[0] = kDispPing;
            return S_OK;
        }
        ids[0] = DISPID_UNKNOWN;
        return DISP_E_UNKNOWNNAME;
    }
    HRESULT STDMETHODCALLTYPE Invoke(DISPID id, REFIID, LCID, WORD flags, DISPPARAMS* params,
                                     VARIANT* result, EXCEPINFO*, UINT*) override {
        // No C++ exception may leave a COM method (CLAUDE.md coding rules).
        try {
            if (id != kDispPing) {
                return DISP_E_MEMBERNOTFOUND;
            }
            if ((flags & DISPATCH_METHOD) == 0 || params == nullptr || params->cArgs != 2) {
                return DISP_E_BADPARAMCOUNT;
            }
            // Arguments arrive in reverse order.
            const VARIANT& text = params->rgvarg[0];
            const VARIANT& cb = params->rgvarg[1];
            if (text.vt != VT_BSTR || cb.vt != VT_DISPATCH || cb.pdispVal == nullptr) {
                return DISP_E_TYPEMISMATCH;
            }
            const std::wstring t(text.bstrVal, ::SysStringLen(text.bstrVal));
            wchar_t info[96];
            std::swprintf(info, sizeof(info) / sizeof(info[0]), L" pid=%lu service=%ls",
                          ::GetCurrentProcessId(), g_is_service ? L"yes" : L"no");
            if (result != nullptr) {
                ::VariantInit(result);
                const std::wstring reply = L"pong:" + t + info;
                result->vt = VT_BSTR;
                result->bstrVal =
                    ::SysAllocStringLen(reply.c_str(), static_cast<UINT>(reply.size()));
                if (result->bstrVal == nullptr) {
                    result->vt = VT_EMPTY;
                    return E_OUTOFMEMORY;
                }
            }
            // Call back from a thread of our own, as the facade's callback
            // thread will. The thread keeps this object and the callback alive.
            ComPtr<IDispatch> callback(cb.pdispVal);
            ComPtr<TrialServer> self(this);
            std::thread([callback, self, t]() mutable {
                if (FAILED(::CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
                    return;  // the process's multi-threaded apartment still exists
                }
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    const std::wstring msg = L"callback:" + t;
                    Bstr arg(msg);
                    VARIANT v;
                    ::VariantInit(&v);
                    v.vt = VT_BSTR;
                    v.bstrVal = arg.get();
                    DISPPARAMS dp = {&v, nullptr, 1, 0};
                    callback->Invoke(kDispCallback, IID_NULL, LOCALE_USER_DEFAULT,
                                     DISPATCH_METHOD, &dp, nullptr, nullptr, nullptr);
                    // arg still owns the string; v is not cleared.
                }
                // Release both before leaving COM on this thread. Releasing
                // self may end the server (last reference).
                callback.Reset();
                self.Reset();
                ::CoUninitialize();
            }).detach();
            return S_OK;
        } catch (...) {
            return E_UNEXPECTED;
        }
    }

private:
    ~TrialServer() { release_server_process(); }
    std::atomic<ULONG> refs_{1};
};

class TrialFactory final : public IClassFactory {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) {
            return E_POINTER;
        }
        if (riid == IID_IUnknown || riid == IID_IClassFactory) {
            *ppv = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    // The factory lives as long as the process (static instance).
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }

    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override {
        if (ppv == nullptr) {
            return E_POINTER;
        }
        *ppv = nullptr;
        if (outer != nullptr) {
            return CLASS_E_NOAGGREGATION;
        }
        try {
            ComPtr<TrialServer> obj;
            obj.Attach(new TrialServer());  // created with one reference
            return obj->QueryInterface(riid, ppv);
        } catch (...) {
            return E_OUTOFMEMORY;
        }
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override {
        if (lock) {
            ::CoAddRefServerProcess();
        } else {
            release_server_process();
        }
        return S_OK;
    }
};

TrialFactory g_factory;

// Registers the class object, waits until the last object is released (or
// the stop event of the service is set), revokes. Returns a process exit code.
int run_server(const CLSID& clsid, HANDLE stop_event) {
    HRESULT hr = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr)) {
        return 1;
    }
    // Default authentication; access checks are designed in WP-2.2 (SEC-009).
    hr = ::CoInitializeSecurity(nullptr, -1, nullptr, nullptr, RPC_C_AUTHN_LEVEL_PKT_PRIVACY,
                                RPC_C_IMP_LEVEL_IDENTIFY, nullptr, EOAC_NONE, nullptr);
    Handle exit_event(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
    g_exit_event = exit_event.get();
    DWORD cookie = 0;
    if (SUCCEEDED(hr)) {
        hr = ::CoRegisterClassObject(clsid, &g_factory, CLSCTX_LOCAL_SERVER, REGCLS_MULTIPLEUSE,
                                     &cookie);
    }
    if (SUCCEEDED(hr)) {
        HANDLE waits[2] = {exit_event.get(), stop_event};
        ::WaitForMultipleObjects(stop_event != nullptr ? 2 : 1, waits, FALSE, INFINITE);
        ::CoRevokeClassObject(cookie);
    }
    g_exit_event = nullptr;
    ::CoUninitialize();
    return SUCCEEDED(hr) ? 0 : 1;
}

// ------------------------------------------------------------ service

SERVICE_STATUS_HANDLE g_status_handle = nullptr;
HANDLE g_service_stop = nullptr;  // owned by service_main

void report_status(DWORD state, DWORD exit_code) {
    SERVICE_STATUS st;
    std::memset(&st, 0, sizeof(st));
    st.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    st.dwCurrentState = state;
    st.dwControlsAccepted = state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP : 0;
    st.dwWin32ExitCode = exit_code;
    st.dwWaitHint = 5000;
    ::SetServiceStatus(g_status_handle, &st);
}

DWORD WINAPI service_control(DWORD control, DWORD, LPVOID, LPVOID) {
    if (control == SERVICE_CONTROL_STOP) {
        report_status(SERVICE_STOP_PENDING, NO_ERROR);
        if (g_service_stop != nullptr) {
            ::SetEvent(g_service_stop);
        }
        return NO_ERROR;
    }
    return control == SERVICE_CONTROL_INTERROGATE ? NO_ERROR : ERROR_CALL_NOT_IMPLEMENTED;
}

void WINAPI service_main(DWORD, LPWSTR*) {
    g_status_handle = ::RegisterServiceCtrlHandlerExW(kServiceName, service_control, nullptr);
    if (g_status_handle == nullptr) {
        return;
    }
    Handle stop(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
    g_service_stop = stop.get();
    g_is_service = true;
    report_status(SERVICE_RUNNING, NO_ERROR);
    const int rc = run_server(kClsidService, stop.get());
    g_service_stop = nullptr;
    report_status(SERVICE_STOPPED, rc == 0 ? NO_ERROR : ERROR_SERVICE_SPECIFIC_ERROR);
}

// ------------------------------------------------------------ registration

int register_user() {
    const std::wstring exe = own_path();
    const std::wstring base = std::wstring(L"Software\\Classes\\CLSID\\") + kClsidUserStr;
    LONG rc = set_reg_string(HKEY_CURRENT_USER, base, nullptr, L"SpanCOM COM trial (per user)");
    if (rc == ERROR_SUCCESS)
        rc = set_reg_string(HKEY_CURRENT_USER, base + L"\\LocalServer32", nullptr,
                            L"\"" + exe + L"\"");
    if (rc == ERROR_SUCCESS)
        rc = set_reg_string(HKEY_CURRENT_USER, base + L"\\ProgID", nullptr, kProgIdUser);
    if (rc == ERROR_SUCCESS)
        rc = set_reg_string(HKEY_CURRENT_USER,
                            std::wstring(L"Software\\Classes\\") + kProgIdUser + L"\\CLSID",
                            nullptr, kClsidUserStr);
    std::printf("register-user: %s\n", rc == ERROR_SUCCESS ? "ok" : "FAILED");
    return rc == ERROR_SUCCESS ? 0 : 1;
}

int unregister_user() {
    delete_reg_tree(HKEY_CURRENT_USER, std::wstring(L"Software\\Classes\\CLSID\\") + kClsidUserStr);
    delete_reg_tree(HKEY_CURRENT_USER, std::wstring(L"Software\\Classes\\") + kProgIdUser);
    std::printf("unregister-user: done\n");
    return 0;
}

bool stop_service_if_running(SC_HANDLE svc) {
    SERVICE_STATUS st;
    if (!::QueryServiceStatus(svc, &st)) {
        return false;
    }
    if (st.dwCurrentState != SERVICE_STOPPED) {
        ::ControlService(svc, SERVICE_CONTROL_STOP, &st);
        for (int i = 0; i < 100 && st.dwCurrentState != SERVICE_STOPPED; ++i) {
            ::Sleep(100);
            if (!::QueryServiceStatus(svc, &st)) {
                return false;
            }
        }
    }
    return st.dwCurrentState == SERVICE_STOPPED;
}

int service_remove() {
    ScHandle scm(::OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    if (scm.get() != nullptr) {
        ScHandle svc(::OpenServiceW(scm.get(), kServiceName, SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE));
        if (svc.get() != nullptr) {
            stop_service_if_running(svc.get());
            ::DeleteService(svc.get());
        }
    }
    delete_reg_tree(HKEY_LOCAL_MACHINE,
                    std::wstring(L"Software\\Classes\\CLSID\\") + kClsidServiceStr);
    delete_reg_tree(HKEY_LOCAL_MACHINE, std::wstring(L"Software\\Classes\\AppID\\") + kAppIdStr);
    delete_reg_tree(HKEY_LOCAL_MACHINE, std::wstring(L"Software\\Classes\\") + kProgIdService);
    std::printf("service-remove: done\n");
    return 0;
}

int service_install() {
    const std::wstring exe = own_path();
    ScHandle scm(::OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CREATE_SERVICE));
    if (scm.get() == nullptr) {
        std::printf("service-install: cannot open the service manager (error %lu; run as "
                    "administrator)\n",
                    ::GetLastError());
        return 1;
    }
    const std::wstring cmd = L"\"" + exe + L"\" service-run";
    ScHandle svc(::CreateServiceW(scm.get(), kServiceName, L"SpanCOM COM trial (WP-0.5)",
                                  SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
                                  SERVICE_DEMAND_START, SERVICE_ERROR_NORMAL, cmd.c_str(),
                                  nullptr, nullptr, nullptr, nullptr, nullptr));
    if (svc.get() == nullptr && ::GetLastError() != ERROR_SERVICE_EXISTS) {
        std::printf("service-install: CreateService failed (error %lu)\n", ::GetLastError());
        return 1;
    }
    const std::wstring base = std::wstring(L"Software\\Classes\\CLSID\\") + kClsidServiceStr;
    const std::wstring appid = std::wstring(L"Software\\Classes\\AppID\\") + kAppIdStr;
    LONG rc = set_reg_string(HKEY_LOCAL_MACHINE, base, nullptr, L"SpanCOM COM trial (service)");
    if (rc == ERROR_SUCCESS) rc = set_reg_string(HKEY_LOCAL_MACHINE, base, L"AppID", kAppIdStr);
    if (rc == ERROR_SUCCESS)
        rc = set_reg_string(HKEY_LOCAL_MACHINE, base + L"\\ProgID", nullptr, kProgIdService);
    if (rc == ERROR_SUCCESS)
        rc = set_reg_string(HKEY_LOCAL_MACHINE, appid, nullptr, L"SpanCOM COM trial (service)");
    if (rc == ERROR_SUCCESS)
        rc = set_reg_string(HKEY_LOCAL_MACHINE, appid, L"LocalService", kServiceName);
    if (rc == ERROR_SUCCESS)
        rc = set_reg_string(HKEY_LOCAL_MACHINE,
                            std::wstring(L"Software\\Classes\\") + kProgIdService + L"\\CLSID",
                            nullptr, kClsidServiceStr);
    std::printf("service-install: %s\n", rc == ERROR_SUCCESS ? "ok" : "FAILED (registry)");
    return rc == ERROR_SUCCESS ? 0 : 1;
}

// ------------------------------------------------------------ client side

class ClientCallback final : public IDispatch {
public:
    ClientCallback() : event_(::CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) {
            return E_POINTER;
        }
        if (riid == IID_IUnknown || riid == IID_IDispatch) {
            *ppv = static_cast<IDispatch*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --refs_;
        if (n == 0) {
            delete this;
        }
        return n;
    }
    HRESULT STDMETHODCALLTYPE GetTypeInfoCount(UINT* count) override {
        if (count == nullptr) {
            return E_POINTER;
        }
        *count = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTypeInfo(UINT, LCID, ITypeInfo** info) override {
        if (info != nullptr) {
            *info = nullptr;
        }
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE GetIDsOfNames(REFIID, LPOLESTR*, UINT, LCID, DISPID*) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE Invoke(DISPID id, REFIID, LCID, WORD, DISPPARAMS* params, VARIANT*,
                                     EXCEPINFO*, UINT*) override {
        try {
            if (id != kDispCallback || params == nullptr || params->cArgs != 1 ||
                params->rgvarg[0].vt != VT_BSTR) {
                return DISP_E_BADPARAMCOUNT;
            }
            text_ = std::wstring(params->rgvarg[0].bstrVal,
                                 ::SysStringLen(params->rgvarg[0].bstrVal));
            thread_id_ = ::GetCurrentThreadId();
            ::SetEvent(event_.get());
            return S_OK;
        } catch (...) {
            return E_UNEXPECTED;
        }
    }

    bool wait(DWORD ms) const { return ::WaitForSingleObject(event_.get(), ms) == WAIT_OBJECT_0; }
    const std::wstring& text() const { return text_; }
    DWORD thread_id() const { return thread_id_; }

private:
    ~ClientCallback() = default;
    std::atomic<ULONG> refs_{1};
    Handle event_;
    std::wstring text_;   // written before the event is set, read after
    DWORD thread_id_ = 0;
};

struct ClientOptions {
    bool service = false;
    bool expect_not_registered = false;
};

int run_client(const ClientOptions& o, bool* ran_as_service) {
    HRESULT hr = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr)) {
        std::printf("RESULT: FAIL (CoInitializeEx 0x%08lX)\n", static_cast<unsigned long>(hr));
        return 1;
    }
    hr = ::CoInitializeSecurity(nullptr, -1, nullptr, nullptr, RPC_C_AUTHN_LEVEL_DEFAULT,
                                RPC_C_IMP_LEVEL_IDENTIFY, nullptr, EOAC_NONE, nullptr);
    if (FAILED(hr) && hr != RPC_E_TOO_LATE) {
        // Not fatal: COM then applies the machine defaults.
        std::printf("note: CoInitializeSecurity 0x%08lX; machine defaults apply\n",
                    static_cast<unsigned long>(hr));
    }
    int rc = 1;
    {
        const CLSID& clsid = o.service ? kClsidService : kClsidUser;
        ComPtr<IDispatch> server;
        const auto t0 = std::chrono::steady_clock::now();
        hr = ::CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&server));
        const double activation_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                .count();
        if (o.expect_not_registered) {
            const bool ok = hr == REGDB_E_CLASSNOTREG;
            std::printf("activation: 0x%08lX (%s)\n", static_cast<unsigned long>(hr),
                        ok ? "class not registered, as expected" : "unexpected");
            std::printf("RESULT: %s\n", ok ? "PASS" : "FAIL (expected 0x80040154)");
            rc = ok ? 0 : 1;
        } else if (FAILED(hr)) {
            std::printf("RESULT: FAIL (activation 0x%08lX)\n", static_cast<unsigned long>(hr));
        } else {
            std::printf("activation: ok in %.1f ms\n", activation_ms);
            ComPtr<ClientCallback> cb;
            cb.Attach(new ClientCallback());
            const std::wstring text = L"trial-" + std::to_wstring(::GetCurrentProcessId());
            Bstr arg_text(text);
            VARIANT args[2];
            ::VariantInit(&args[0]);
            ::VariantInit(&args[1]);
            args[0].vt = VT_BSTR;  // reverse order: last argument first
            args[0].bstrVal = arg_text.get();
            args[1].vt = VT_DISPATCH;
            args[1].pdispVal = cb.Get();
            DISPPARAMS dp = {args, nullptr, 2, 0};
            VARIANT result;
            ::VariantInit(&result);
            hr = server->Invoke(kDispPing, IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_METHOD, &dp,
                                &result, nullptr, nullptr);
            std::wstring reply;
            if (SUCCEEDED(hr) && result.vt == VT_BSTR) {
                reply.assign(result.bstrVal, ::SysStringLen(result.bstrVal));
            }
            ::VariantClear(&result);
            std::printf("call: 0x%08lX reply=\"%s\"\n", static_cast<unsigned long>(hr),
                        narrow(reply).c_str());
            const bool callback_ok = SUCCEEDED(hr) && cb->wait(kCallbackWaitMs) &&
                                     cb->text() == L"callback:" + text;
            std::printf("callback: %s text=\"%s\" on thread %lu (client main thread %lu)\n",
                        callback_ok ? "received" : "NOT received", narrow(cb->text()).c_str(),
                        cb->thread_id(), ::GetCurrentThreadId());

            // The server reports its process id; after release it must exit.
            unsigned long pid = 0;
            const size_t pos = reply.find(L" pid=");
            if (pos != std::wstring::npos) {
                pid = std::wcstoul(reply.c_str() + pos + 5, nullptr, 10);
            }
            if (ran_as_service != nullptr) {
                *ran_as_service = reply.find(L"service=yes") != std::wstring::npos;
            }
            Handle proc(pid != 0 ? ::OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr);
            const bool reply_ok = reply.compare(0, 5 + text.size(), L"pong:" + text) == 0;
            server.Reset();
            cb.Reset();
            bool exited = false;
            if (proc.get() != nullptr) {
                exited = ::WaitForSingleObject(proc.get(), kServerExitWaitMs) == WAIT_OBJECT_0;
            }
            std::printf("server process %lu: %s\n", pid,
                        proc.get() == nullptr ? "not observable from here"
                                              : (exited ? "exited after release" : "STILL RUNNING"));
            // A service may stay registered with the SCM after the object is
            // released; only a plain server process must end.
            const bool exit_ok = exited || o.service || proc.get() == nullptr;
            const bool pass = reply_ok && callback_ok && exit_ok;
            if (pass) {
                std::printf("RESULT: PASS\n");
            } else {
                std::printf("RESULT: FAIL (%s%s%s)\n", reply_ok ? "" : "reply ",
                            callback_ok ? "" : "callback ", exit_ok ? "" : "server-exit");
            }
            rc = pass ? 0 : 1;
        }
    }
    ::CoUninitialize();
    return rc;
}

int selftest() {
    if (register_user() != 0) {
        unregister_user();
        std::printf("RESULT: FAIL (registration)\n");
        return 1;
    }
    ClientOptions o;
    const int rc = run_client(o, nullptr);
    unregister_user();
    return rc;
}

int service_selftest() {
    if (service_install() != 0) {
        service_remove();
        std::printf("RESULT: FAIL (service-install; run as administrator)\n");
        return 1;
    }
    {
        ScHandle scm(::OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
        ScHandle svc(scm.get() != nullptr
                         ? ::OpenServiceW(scm.get(), kServiceName,
                                          SERVICE_STOP | SERVICE_QUERY_STATUS)
                         : nullptr);
        if (svc.get() == nullptr || !stop_service_if_running(svc.get())) {
            std::printf("could not confirm the service is stopped before the test\n");
        } else {
            std::printf("service is stopped; the client now asks COM for the class\n");
        }
    }
    ClientOptions o;
    o.service = true;
    bool as_service = false;
    int rc = run_client(o, &as_service);
    std::printf("server ran as a service started by COM: %s\n", as_service ? "yes" : "NO");
    if (rc == 0 && !as_service) {
        std::printf("RESULT: FAIL (server did not run as a service)\n");
        rc = 1;
    }
    service_remove();
    return rc;
}

void usage() {
    std::printf(
        "usage:\n"
        "  spancom-comtrial selftest\n"
        "  spancom-comtrial register-user | unregister-user\n"
        "  spancom-comtrial client [--service] [--expect-not-registered]\n"
        "  spancom-comtrial service-install | service-remove | service-selftest   (administrator)\n");
}

// Ends the process if a run takes longer than the limit.
void start_watchdog(unsigned seconds) {
    std::thread([seconds]() {
        std::this_thread::sleep_for(std::chrono::seconds(seconds));
        std::printf("RESULT: FAIL (no outcome after %u s; watchdog ended the run)\n", seconds);
        std::fflush(stdout);
        std::_Exit(3);
    }).detach();
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::wstring mode = argc > 1 ? argv[1] : L"";

    if (_wcsicmp(mode.c_str(), L"-Embedding") == 0 || _wcsicmp(mode.c_str(), L"/Embedding") == 0) {
        return run_server(kClsidUser, nullptr);
    }
    if (mode == L"service-run") {
        wchar_t name[sizeof(kServiceName) / sizeof(wchar_t)];
        wcscpy_s(name, kServiceName);
        SERVICE_TABLE_ENTRYW table[] = {{name, service_main}, {nullptr, nullptr}};
        return ::StartServiceCtrlDispatcherW(table) ? 0 : 1;
    }

    std::printf("%s - COM trial (WP-0.5)\n", spancom::version::full().c_str());
    start_watchdog(120);
    if (mode == L"selftest") {
        return selftest();
    }
    if (mode == L"register-user") {
        return register_user();
    }
    if (mode == L"unregister-user") {
        return unregister_user();
    }
    if (mode == L"client") {
        ClientOptions o;
        for (int i = 2; i < argc; ++i) {
            if (std::wcscmp(argv[i], L"--service") == 0) {
                o.service = true;
            } else if (std::wcscmp(argv[i], L"--expect-not-registered") == 0) {
                o.expect_not_registered = true;
            } else {
                usage();
                return 2;
            }
        }
        return run_client(o, nullptr);
    }
    if (mode == L"service-install") {
        return service_install();
    }
    if (mode == L"service-remove") {
        return service_remove();
    }
    if (mode == L"service-selftest") {
        return service_selftest();
    }
    usage();
    return 2;
}
