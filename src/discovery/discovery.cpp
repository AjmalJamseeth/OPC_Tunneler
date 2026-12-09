#include "discovery/discovery.h"

#include <windows.h>

#include <algorithm>
#include <map>

#include "opc/opc_da.h"

namespace spancom {
namespace discovery {

namespace {

std::wstring guid_text(const GUID& g) {
    wchar_t buf[64] = {};
    if (StringFromGUID2(g, buf, 64) == 0) return std::wstring();
    return buf;
}

bool has_key(HKEY root, const std::wstring& path, REGSAM view) {
    HKEY k = nullptr;
    if (RegOpenKeyExW(root, path.c_str(), 0, KEY_READ | view, &k) != ERROR_SUCCESS) return false;
    RegCloseKey(k);
    return true;
}

std::wstring default_value(HKEY root, const std::wstring& path, REGSAM view) {
    HKEY k = nullptr;
    if (RegOpenKeyExW(root, path.c_str(), 0, KEY_READ | view, &k) != ERROR_SUCCESS) return L"";
    wchar_t buf[512] = {};
    DWORD size = sizeof buf - sizeof(wchar_t);
    DWORD type = 0;
    std::wstring out;
    if (RegQueryValueExW(k, nullptr, nullptr, &type, reinterpret_cast<BYTE*>(buf), &size) ==
            ERROR_SUCCESS &&
        type == REG_SZ) {
        out = buf;
    }
    RegCloseKey(k);
    return out;
}

// The classes under root\classes\CLSID that name an OPC DA category in
// "Implemented Categories" (DA 2.05a 5.1), merged into the map.
void scan(HKEY root, const wchar_t* classes, REGSAM view, std::uint32_t view_flag,
          std::map<std::wstring, ServerInfo>* out) {
    const std::wstring base = std::wstring(classes) + L"CLSID";
    HKEY k = nullptr;
    if (RegOpenKeyExW(root, base.c_str(), 0, KEY_READ | view, &k) != ERROR_SUCCESS) return;
    const std::wstring cat10 = guid_text(opc::CATID_OPCDAServer10);
    const std::wstring cat20 = guid_text(opc::CATID_OPCDAServer20);
    wchar_t name[128];
    for (DWORD i = 0;; ++i) {
        DWORD len = 128;
        const LONG r = RegEnumKeyExW(k, i, name, &len, nullptr, nullptr, nullptr, nullptr);
        if (r == ERROR_NO_MORE_ITEMS) break;
        if (r != ERROR_SUCCESS) continue;
        const std::wstring cls = base + L"\\" + name + L"\\Implemented Categories\\";
        std::uint32_t versions = 0;
        if (has_key(root, cls + cat10, view)) versions |= kDa10;
        if (has_key(root, cls + cat20, view)) versions |= kDa20;
        if (versions == 0) continue;
        ServerInfo& s = (*out)[name];
        if (s.clsid.empty()) {
            s.clsid = name;
            s.description = default_value(root, base + L"\\" + name, view);
            s.prog_id = default_value(root, base + L"\\" + name + L"\\ProgID", view);
        }
        s.versions |= versions | view_flag;
    }
    RegCloseKey(k);
}

}  // namespace

Result<std::vector<ServerInfo>> list_da_servers() {
    std::map<std::wstring, ServerInfo> found;
    // Both registry views: a 64-bit process does not see the 32-bit
    // servers' registrations, nor a 32-bit process the 64-bit ones; the
    // per-user classes are shared by both.
    scan(HKEY_LOCAL_MACHINE, L"Software\\Classes\\", KEY_WOW64_64KEY, kView64, &found);
    scan(HKEY_LOCAL_MACHINE, L"Software\\Classes\\", KEY_WOW64_32KEY, kView32, &found);
    scan(HKEY_CURRENT_USER, L"Software\\Classes\\", 0, kViewUser, &found);
    std::vector<ServerInfo> out;
    for (const auto& kv : found) out.push_back(kv.second);
    std::sort(out.begin(), out.end(), [](const ServerInfo& a, const ServerInfo& b) {
        return a.prog_id != b.prog_id ? a.prog_id < b.prog_id : a.clsid < b.clsid;
    });
    return out;
}

}  // namespace discovery
}  // namespace spancom
