#include "connector/com32_launch.h"

#include <objbase.h>

#include <string>

namespace spancom {
namespace connector {

namespace {

std::wstring guid_text(const GUID& g) {
    wchar_t buf[64] = {};
    if (StringFromGUID2(g, buf, 64) == 0) return std::wstring();
    return buf;
}

// A key of HKEY_CLASSES_ROOT in the 32-bit registry view.
bool key32_exists(const std::wstring& path) {
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, path.c_str(), 0, KEY_READ | KEY_WOW64_32KEY, &k) != ERROR_SUCCESS) {
        return false;
    }
    RegCloseKey(k);
    return true;
}

bool default_value32(const std::wstring& path, std::wstring* out) {
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, path.c_str(), 0, KEY_READ | KEY_WOW64_32KEY, &k) != ERROR_SUCCESS) {
        return false;
    }
    wchar_t buf[128] = {};
    DWORD size = sizeof buf - sizeof(wchar_t);
    DWORD type = 0;
    const LONG r = RegQueryValueExW(k, nullptr, nullptr, &type, reinterpret_cast<BYTE*>(buf), &size);
    RegCloseKey(k);
    if (r != ERROR_SUCCESS || type != REG_SZ) return false;
    *out = buf;
    return true;
}

}  // namespace

HRESULT Com32Helper::start(const std::wstring& helper_path, const CLSID& clsid, std::uint32_t timeout_ms,
                           std::unique_ptr<Com32Helper>* out) {
    std::unique_ptr<Com32Helper> h(new Com32Helper);
    SECURITY_ATTRIBUTES sa = {sizeof sa, nullptr, TRUE};  // inherited by the helper only
    HANDLE ready = CreateEventW(&sa, TRUE, FALSE, nullptr);
    h->stop_ = CreateEventW(&sa, TRUE, FALSE, nullptr);
    if (ready == nullptr || h->stop_ == nullptr) {
        const HRESULT e = HRESULT_FROM_WIN32(GetLastError());
        if (ready != nullptr) CloseHandle(ready);
        return e;
    }
    HRESULT hr = CoCreateGuid(&h->token_);
    std::wstring cmd = L"\"" + helper_path + L"\" --clsid " + guid_text(clsid) + L" --token " +
                       guid_text(h->token_) + L" --ready " + std::to_wstring(reinterpret_cast<ULONG_PTR>(ready)) +
                       L" --stop " + std::to_wstring(reinterpret_cast<ULONG_PTR>(h->stop_)) + L" --parent " +
                       std::to_wstring(GetCurrentProcessId());
    // Only the two events are inherited (not every inheritable handle of the
    // service).
    HANDLE inherit[2] = {ready, h->stop_};
    SIZE_T attr_size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
    std::unique_ptr<BYTE[]> attr_buf(new BYTE[attr_size]);
    LPPROC_THREAD_ATTRIBUTE_LIST attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buf.get());
    if (SUCCEEDED(hr) && (!InitializeProcThreadAttributeList(attrs, 1, 0, &attr_size) ||
                          !UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit,
                                                     sizeof inherit, nullptr, nullptr))) {
        hr = HRESULT_FROM_WIN32(GetLastError());
    }
    PROCESS_INFORMATION pi = {};
    if (SUCCEEDED(hr)) {
        STARTUPINFOEXW si = {};
        si.StartupInfo.cb = sizeof si;
        si.lpAttributeList = attrs;
        if (!CreateProcessW(helper_path.c_str(), &cmd[0], nullptr, nullptr, TRUE,
                            CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &si.StartupInfo,
                            &pi)) {
            hr = HRESULT_FROM_WIN32(GetLastError());
        }
        DeleteProcThreadAttributeList(attrs);
    }
    if (SUCCEEDED(hr)) {
        CloseHandle(pi.hThread);
        h->process_ = pi.hProcess;
        HANDLE waits[2] = {ready, pi.hProcess};
        const DWORD w = WaitForMultipleObjects(2, waits, FALSE, timeout_ms);
        if (w == WAIT_OBJECT_0 + 1) {
            DWORD code = 0;
            GetExitCodeProcess(pi.hProcess, &code);
            hr = FAILED(static_cast<HRESULT>(code)) ? static_cast<HRESULT>(code) : E_FAIL;
        } else if (w != WAIT_OBJECT_0) {
            hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        }
    }
    CloseHandle(ready);
    if (FAILED(hr)) return hr;  // the destructor stops and closes
    *out = std::move(h);
    return S_OK;
}

Com32Helper::~Com32Helper() {
    const HANDLE stop = stop_;
    const HANDLE process = process_;
    if (stop != nullptr) SetEvent(stop);
    if (process != nullptr) {
        WaitForSingleObject(process, 5000);
        CloseHandle(process);
    }
    if (stop != nullptr) CloseHandle(stop);
}

std::wstring default_com32_helper() {
#ifdef _WIN64
    wchar_t exe[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return std::wstring();
    std::wstring path(exe, n);
    const std::wstring::size_type slash = path.find_last_of(L"\\/");
    path = (slash == std::wstring::npos ? std::wstring() : path.substr(0, slash + 1)) + L"spancom-com32.exe";
    return GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES ? std::wstring() : path;
#else
    return std::wstring();
#endif
}

bool needs_com32_helper(HRESULT create_result, const std::wstring& prog_id, CLSID* clsid) {
#ifdef _WIN64
    const HRESULT bad_image = HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT);
    if (create_result != bad_image && create_result != REGDB_E_CLASSNOTREG && create_result != CO_E_CLASSSTRING) {
        return false;
    }
    std::wstring text;
    if (!default_value32(prog_id + L"\\CLSID", &text) || FAILED(CLSIDFromString(text.c_str(), clsid))) {
        return false;
    }
    return key32_exists(L"CLSID\\" + text + L"\\InprocServer32");
#else
    (void)create_result;
    (void)prog_id;
    (void)clsid;
    return false;
#endif
}

}  // namespace connector
}  // namespace spancom
