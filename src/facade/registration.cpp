#include "facade/registration.h"

#include <sddl.h>

#include <cstdio>
#include <memory>

#include "core/text.h"
#include "opc/opc_da.h"
#include "security/crypto.h"

namespace spancom {
namespace facade {

namespace {

// COM access rights for the permission descriptors (COM_RIGHTS_*).
const DWORD kExecute = 0x1;
const DWORD kExecuteLocal = 0x2;
const DWORD kActivateLocal = 0x8;

HKEY root_of(Scope s) { return s == Scope::machine ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER; }
const wchar_t* const kClasses = L"Software\\Classes\\";

Error os_error(const std::string& what, LONG code) {
    return Error(code == ERROR_ACCESS_DENIED ? ErrorCode::access_denied : ErrorCode::io_error,
                 what + (code == ERROR_ACCESS_DENIED ? " (administrator rights needed)" : ""),
                 static_cast<std::uint32_t>(code));
}

Error set(Scope s, const std::wstring& key, const wchar_t* name, const std::wstring& value) {
    HKEY k = nullptr;
    LONG r = RegCreateKeyExW(root_of(s), (kClasses + key).c_str(), 0, nullptr, 0, KEY_WRITE,
                             nullptr, &k, nullptr);
    if (r != ERROR_SUCCESS) return os_error("cannot create the registry key " + to_utf8(key), r);
    r = RegSetValueExW(k, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                       static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
    if (r != ERROR_SUCCESS) return os_error("cannot write the registry key " + to_utf8(key), r);
    return Error::success();
}

Error set_binary(Scope s, const std::wstring& key, const wchar_t* name, const void* data,
                 DWORD size) {
    HKEY k = nullptr;
    LONG r = RegCreateKeyExW(root_of(s), (kClasses + key).c_str(), 0, nullptr, 0, KEY_WRITE,
                             nullptr, &k, nullptr);
    if (r != ERROR_SUCCESS) return os_error("cannot create the registry key " + to_utf8(key), r);
    r = RegSetValueExW(k, name, 0, REG_BINARY, static_cast<const BYTE*>(data), size);
    RegCloseKey(k);
    if (r != ERROR_SUCCESS) return os_error("cannot write the registry key " + to_utf8(key), r);
    return Error::success();
}

Error remove_tree(Scope s, const std::wstring& key) {
    const LONG r = RegDeleteTreeW(root_of(s), (kClasses + key).c_str());
    if (r != ERROR_SUCCESS && r != ERROR_FILE_NOT_FOUND) {
        return os_error("cannot remove the registry key " + to_utf8(key), r);
    }
    RegDeleteKeyW(root_of(s), (kClasses + key).c_str());
    return Error::success();
}

// A permission descriptor allowing only local use (SEC-009): authenticated
// users, SYSTEM and Administrators; rights limited to the local ones.
Error local_only(Scope s, const std::wstring& key, const wchar_t* value, DWORD rights) {
    wchar_t sddl[256];
    std::swprintf(sddl, 256, L"O:BAG:BAD:(A;;0x%lx;;;AU)(A;;0x%lx;;;SY)(A;;0x%lx;;;BA)",
                  rights, rights, rights);
    PSECURITY_DESCRIPTOR sd = nullptr;
    ULONG size = 0;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, &size)) {
        return Error(ErrorCode::internal, "cannot build the COM permission descriptor",
                     GetLastError());
    }
    const Error e = set_binary(s, key, value, sd, size);
    LocalFree(sd);
    return e;
}

}  // namespace

std::wstring guid_text(const GUID& g) {
    wchar_t buf[64] = {};
    if (StringFromGUID2(g, buf, 64) == 0) return std::wstring();
    return buf;
}

GUID class_id_for(const std::string& node, const std::wstring& prog_id) {
    // Name-based: SHA-256 of a fixed prefix, the node and the ProgID; the
    // first 16 bytes with the version (5, name-based) and variant bits set.
    const std::string name = "spancom-facade\n" + node + "\n" + to_utf8(prog_id);
    const std::string hex = security::sha256_hex(
        reinterpret_cast<const std::uint8_t*>(name.data()), name.size());
    unsigned char b[16] = {};
    for (int i = 0; i < 16 && hex.size() >= 32; ++i) {
        b[i] = static_cast<unsigned char>(std::stoul(hex.substr(static_cast<std::size_t>(i) * 2, 2),
                                                     nullptr, 16));
    }
    b[6] = static_cast<unsigned char>((b[6] & 0x0F) | 0x50);
    b[8] = static_cast<unsigned char>((b[8] & 0x3F) | 0x80);
    GUID g;
    g.Data1 = (static_cast<unsigned long>(b[0]) << 24) | (static_cast<unsigned long>(b[1]) << 16) |
              (static_cast<unsigned long>(b[2]) << 8) | b[3];
    g.Data2 = static_cast<unsigned short>((b[4] << 8) | b[5]);
    g.Data3 = static_cast<unsigned short>((b[6] << 8) | b[7]);
    for (int i = 0; i < 8; ++i) g.Data4[i] = b[8 + i];
    return g;
}

Error register_class(Scope s, const GUID& clsid, const ClassRegistration& r) {
    if (r.prog_id.empty() || r.local_server.empty()) {
        return Error(ErrorCode::invalid_argument, "a ProgID and a program are needed");
    }
    const std::wstring cls = L"CLSID\\" + guid_text(clsid);
    const std::wstring app = L"AppID\\" + guid_text(kAppId);
    const std::wstring cat = guid_text(opc::CATID_OPCDAServer20);
    Error e = set(s, r.prog_id, nullptr, r.description);
    if (e.ok()) e = set(s, r.prog_id + L"\\CLSID", nullptr, guid_text(clsid));
    if (e.ok()) e = set(s, r.prog_id + L"\\OPC", L"Vendor", L"SpanCOM OPC Tunneler");
    if (e.ok()) e = set(s, cls, nullptr, r.description);
    if (e.ok()) e = set(s, cls, L"AppID", guid_text(kAppId));
    if (e.ok()) e = set(s, cls + L"\\ProgID", nullptr, r.prog_id);
    if (e.ok()) e = set(s, cls + L"\\LocalServer32", nullptr, r.local_server);
    if (e.ok()) e = set(s, cls + L"\\Implemented Categories\\" + cat, nullptr, L"");
    // The category itself, created when no other OPC server has done so (5.1).
    if (e.ok()) e = set(s, L"Component Categories\\" + cat, L"409",
                        L"OPC Data Access Servers Version 2.0");
    if (e.ok()) e = set(s, app, nullptr, L"SpanCOM OPC Tunneler");
    if (e.ok() && !r.service_name.empty()) e = set(s, app, L"LocalService", r.service_name);
    if (e.ok()) e = local_only(s, app, L"LaunchPermission", kExecute | kExecuteLocal | kActivateLocal);
    if (e.ok()) e = local_only(s, app, L"AccessPermission", kExecute | kExecuteLocal);
    if (!e.ok()) {
        unregister_class(s, clsid, r.prog_id);  // nothing half-registered
    }
    return e;
}

Error unregister_class(Scope s, const GUID& clsid, const std::wstring& prog_id) {
    Error e = remove_tree(s, L"CLSID\\" + guid_text(clsid));
    if (!prog_id.empty()) {
        const Error e2 = remove_tree(s, prog_id);
        if (e.ok()) e = e2;
    }
    return e;
}

Error remove_app_id(Scope s) { return remove_tree(s, L"AppID\\" + guid_text(kAppId)); }

}  // namespace facade
}  // namespace spancom
