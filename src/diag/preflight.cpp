// Pre-flight check and firewall rule (M-11/M-12/M-13, WP-4.3; CFG-005,
// CFG-006; ADR-0034). Read-only checks; nothing here changes the computer
// except apply_firewall_rule and remove_firewall_rule.
#include "diag/preflight.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <authz.h>
#include <iphlpapi.h>
#include <ocidl.h>
#include <netfw.h>
#include <sddl.h>
#include <wrl/client.h>

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "core/log.h"
#include "core/text.h"
#include "opc/opc_da.h"
#include "service/service_control.h"

namespace spancom {
namespace diag {

const char* severity_name(Severity s) {
    switch (s) {
    case Severity::ok: return "ok";
    case Severity::warning: return "warning";
    case Severity::problem: return "problem";
    }
    return "?";
}

namespace {

Finding make(const char* area, const std::string& subject, Severity s, const std::string& detail,
             const std::string& remedy = std::string()) {
    Finding f;
    f.area = area;
    f.subject = subject;
    f.severity = s;
    f.detail = detail;
    f.remedy = remedy;
    return f;
}

std::wstring guid_text(const GUID& g) {
    wchar_t buf[64] = {};
    if (StringFromGUID2(g, buf, 64) == 0) return std::wstring();
    return buf;
}

// A string value from the registry; empty when absent.
std::wstring reg_string(HKEY root, const std::wstring& key, const wchar_t* value, REGSAM view) {
    HKEY k = nullptr;
    if (RegOpenKeyExW(root, key.c_str(), 0, KEY_QUERY_VALUE | view, &k) != ERROR_SUCCESS) {
        return std::wstring();
    }
    wchar_t buf[1024] = {};
    DWORD size = sizeof buf - sizeof(wchar_t);
    DWORD type = 0;
    std::wstring out;
    if (RegQueryValueExW(k, value, nullptr, &type, reinterpret_cast<BYTE*>(buf), &size) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ)) {
        buf[size / sizeof(wchar_t)] = 0;
        out = buf;
        if (type == REG_EXPAND_SZ) {
            wchar_t ex[1024] = {};
            if (ExpandEnvironmentStringsW(buf, ex, 1024) > 0) out = ex;
        }
    }
    RegCloseKey(k);
    return out;
}

bool reg_binary(HKEY root, const std::wstring& key, const wchar_t* value, REGSAM view, std::vector<BYTE>* out) {
    HKEY k = nullptr;
    if (RegOpenKeyExW(root, key.c_str(), 0, KEY_QUERY_VALUE | view, &k) != ERROR_SUCCESS) {
        return false;
    }
    DWORD size = 0;
    DWORD type = 0;
    bool ok = RegQueryValueExW(k, value, nullptr, &type, nullptr, &size) == ERROR_SUCCESS && type == REG_BINARY &&
              size > 0 && size < 64 * 1024;
    if (ok) {
        out->resize(size);
        ok = RegQueryValueExW(k, value, nullptr, &type, out->data(), &size) == ERROR_SUCCESS;
    }
    RegCloseKey(k);
    return ok;
}

bool key_exists(HKEY root, const std::wstring& key, REGSAM view) {
    HKEY k = nullptr;
    if (RegOpenKeyExW(root, key.c_str(), 0, KEY_QUERY_VALUE | view, &k) != ERROR_SUCCESS) return false;
    RegCloseKey(k);
    return true;
}

bool os_is_64bit() {
#if defined(_WIN64)
    return true;
#else
    BOOL wow = FALSE;
    return IsWow64Process(GetCurrentProcess(), &wow) && wow;
#endif
}

struct View {
    REGSAM flag;
    const char* name;
    bool bits32;
};

std::vector<View> views() {
    std::vector<View> v;
    v.push_back(View{KEY_WOW64_32KEY, "32-bit", true});
    if (os_is_64bit()) v.push_back(View{KEY_WOW64_64KEY, "64-bit", false});
    return v;
}

// A DLL path from the registry, as this process must look for it: the
// 32-bit view's System32 is SysWOW64 for a 64-bit process, and the 64-bit
// view's System32 is Sysnative for a 32-bit process on a 64-bit system.
std::wstring file_for_view(std::wstring path, bool view32) {
    if (path.find(L'\\') == std::wstring::npos) {
        // A bare file name (Windows' own proxies, such as combase.dll) is
        // loaded from the system folder.
        wchar_t sys[MAX_PATH] = {};
        if (GetSystemDirectoryW(sys, MAX_PATH) > 0) path = std::wstring(sys) + L"\\" + path;
    }
    std::wstring lower;
    for (wchar_t c : path) lower.push_back(static_cast<wchar_t>(towlower(c)));
    const std::size_t at = lower.find(L"\\system32\\");
    if (at == std::wstring::npos || !os_is_64bit()) return path;
#if defined(_WIN64)
    if (view32) path.replace(at, 10, L"\\SysWOW64\\");
#else
    if (!view32) path.replace(at, 10, L"\\Sysnative\\");
#endif
    return path;
}

bool file_exists(const std::wstring& path) {
    return !path.empty() && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

// ---- DCOM permission evaluation (ADR-0034 point 3).

const DWORD kComExecute = 0x1;
const DWORD kComExecuteLocal = 0x2;
const DWORD kComActivateLocal = 0x8;

struct AuthzRm {
    AUTHZ_RESOURCE_MANAGER_HANDLE h = nullptr;
    AuthzRm() { AuthzInitializeResourceManager(AUTHZ_RM_FLAG_NO_AUDIT, nullptr, nullptr, nullptr, nullptr, &h); }
    ~AuthzRm() {
        if (h != nullptr) AuthzFreeResourceManager(h);
    }
};

// The rights the SID gets from the descriptor; false when it cannot be
// evaluated (the reason in *why).
bool granted_rights(const std::vector<BYTE>& sd, const std::string& sid_text, DWORD* granted, std::string* why) {
    if (!IsValidSecurityDescriptor(const_cast<BYTE*>(sd.data()))) {
        *why = "the stored permission is damaged";
        return false;
    }
    PSID sid = nullptr;
    if (!ConvertStringSidToSidW(from_utf8(sid_text).c_str(), &sid)) {
        *why = "the account's SID is not valid";
        return false;
    }
    AuthzRm rm;
    AUTHZ_CLIENT_CONTEXT_HANDLE ctx = nullptr;
    LUID none = {};
    bool ok = rm.h != nullptr && AuthzInitializeContextFromSid(0, sid, rm.h, nullptr, none, nullptr, &ctx);
    if (ok) {
        AUTHZ_ACCESS_REQUEST req = {};
        req.DesiredAccess = MAXIMUM_ALLOWED;
        ACCESS_MASK mask = 0;
        DWORD error = 0;
        AUTHZ_ACCESS_REPLY reply = {};
        reply.ResultListLength = 1;
        reply.GrantedAccessMask = &mask;
        reply.Error = &error;
        ok = AuthzAccessCheck(0, ctx, &req, nullptr, const_cast<BYTE*>(sd.data()), nullptr, 0, &reply, nullptr) !=
             FALSE;
        *granted = ok && error == ERROR_SUCCESS ? mask : 0;
        AuthzFreeContext(ctx);
    }
    if (!ok) *why = "the permission cannot be evaluated (Windows error " + std::to_string(GetLastError()) + ")";
    LocalFree(sid);
    return ok;
}

// COM's reading of a mask: bit 1 alone is the old form (all rights); with
// the newer bits, local use needs the local bits.
bool allows_local(DWORD granted, bool launch) {
    if ((granted & kComExecute) == 0) return false;
    if ((granted & ~kComExecute & 0x1F) == 0) return true;
    return (granted & kComExecuteLocal) != 0 && (!launch || (granted & kComActivateLocal) != 0);
}

std::vector<BYTE> sd_from_sddl(const wchar_t* sddl) {
    PSECURITY_DESCRIPTOR sd = nullptr;
    ULONG size = 0;
    std::vector<BYTE> out;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, &size)) {
        out.assign(static_cast<BYTE*>(sd), static_cast<BYTE*>(sd) + size);
        LocalFree(sd);
    }
    return out;
}

std::string account_name(const std::string& sid_text) {
    PSID sid = nullptr;
    if (!ConvertStringSidToSidW(from_utf8(sid_text).c_str(), &sid)) return sid_text;
    wchar_t name[256] = {};
    wchar_t domain[256] = {};
    DWORD n = 256;
    DWORD d = 256;
    SID_NAME_USE use = SidTypeUnknown;
    std::string out = sid_text;
    if (LookupAccountSidW(nullptr, sid, name, &n, domain, &d, &use)) {
        out = (domain[0] != 0 ? to_utf8(domain) + "\\" : std::string()) + to_utf8(name);
    }
    LocalFree(sid);
    return out;
}

}  // namespace

// ------------------------------------------------------------ proxy/stub

const std::vector<NamedIid>& opc_interfaces() {
    static const std::vector<NamedIid> list = {
        {"IOPCServer", opc::IID_IOPCServer},
        {"IOPCCommon", opc::IID_IOPCCommon},
        {"IOPCItemMgt", opc::IID_IOPCItemMgt},
        {"IOPCGroupStateMgt", opc::IID_IOPCGroupStateMgt},
        {"IOPCSyncIO", opc::IID_IOPCSyncIO},
        {"IOPCAsyncIO2", opc::IID_IOPCAsyncIO2},
        {"IOPCDataCallback", opc::IID_IOPCDataCallback},
        {"IOPCBrowseServerAddressSpace", opc::IID_IOPCBrowseServerAddressSpace},
        {"IOPCItemProperties", opc::IID_IOPCItemProperties},
        {"IConnectionPointContainer", IID_IConnectionPointContainer},
    };
    return list;
}

std::vector<Finding> check_proxy_stubs(const std::vector<NamedIid>& interfaces) {
    std::vector<Finding> out;
    for (const View& v : views()) {
        for (const NamedIid& n : interfaces) {
            const std::string subject = std::string(n.name) + " (" + v.name + ")";
            const std::wstring ps =
                reg_string(HKEY_CLASSES_ROOT, L"Interface\\" + guid_text(n.iid) + L"\\ProxyStubClsid32", nullptr, v.flag);
            std::wstring dll;
            if (!ps.empty()) {
                dll = reg_string(HKEY_CLASSES_ROOT, L"CLSID\\" + ps + L"\\InprocServer32", nullptr, v.flag);
            }
            if (ps.empty() || dll.empty()) {
                out.push_back(make("OPC components", subject, Severity::problem,
                                   std::string("no proxy/stub is registered in the ") + v.name + " view",
                                   "Install the OPC Core Components (OPC Foundation) for x86 and, on a 64-bit "
                                   "system, x64; then run the check again"));
            } else if (!file_exists(file_for_view(dll, v.bits32))) {
                out.push_back(make("OPC components", subject, Severity::problem,
                                   "the registered proxy/stub file is missing: " + to_utf8(dll),
                                   "Repair or reinstall the OPC Core Components"));
            } else {
                out.push_back(make("OPC components", subject, Severity::ok, "registered: " + to_utf8(dll)));
            }
        }
    }
    return out;
}

// ------------------------------------------------------------- OPC server

std::vector<Finding> check_server_access(const std::wstring& prog_id, const std::string& account_sid) {
    std::vector<Finding> out;
    const std::string subject = to_utf8(prog_id);
    // Where the ProgID and its class are registered.
    std::wstring clsid;
    View found{0, "", true};
    for (const View& v : views()) {
        std::wstring c = reg_string(HKEY_CLASSES_ROOT, prog_id + L"\\CLSID", nullptr, v.flag);
        if (c.empty()) {
            const std::wstring cur = reg_string(HKEY_CLASSES_ROOT, prog_id + L"\\CurVer", nullptr, v.flag);
            if (!cur.empty()) c = reg_string(HKEY_CLASSES_ROOT, cur + L"\\CLSID", nullptr, v.flag);
        }
        if (!c.empty() && key_exists(HKEY_CLASSES_ROOT, L"CLSID\\" + c, v.flag)) {
            clsid = c;
            found = v;
            break;
        }
    }
    if (clsid.empty()) {
        out.push_back(make("OPC server", subject, Severity::problem, "not installed on this computer (no such ProgID)",
                           "Install the OPC server, or correct the ProgID: spancom expose list"));
        return out;
    }
    const std::wstring ckey = L"CLSID\\" + clsid;
    const std::wstring local = reg_string(HKEY_CLASSES_ROOT, ckey + L"\\LocalServer32", nullptr, found.flag);
    const std::wstring inproc = reg_string(HKEY_CLASSES_ROOT, ckey + L"\\InprocServer32", nullptr, found.flag);
    std::string kind = std::string(found.name) + (local.empty() ? " in-process server " : " local server ");
    kind += to_utf8(local.empty() ? inproc : local);
    Severity ks = Severity::ok;
    std::string kremedy;
#if defined(_WIN64)
    if (local.empty() && found.bits32) {
        kind += "; reached through the 32-bit helper (spancom-com32.exe)";
    }
#else
    if (!found.bits32) {
        ks = Severity::problem;
        kind += "; a 64-bit server cannot be reached from the legacy (32-bit) build";
        kremedy = "Use the modern build on this computer";
    }
#endif
    out.push_back(make("OPC server", subject, ks, "installed: " + kind, kremedy));

    // Its AppID settings, or the computer's defaults.
    const std::wstring appid = reg_string(HKEY_CLASSES_ROOT, ckey, L"AppID", found.flag);
    const std::wstring akey = L"AppID\\" + appid;
    const std::string who = account_name(account_sid);
    if (!appid.empty()) {
        const std::wstring run_as = reg_string(HKEY_CLASSES_ROOT, akey, L"RunAs", found.flag);
        if (_wcsicmp(run_as.c_str(), L"Interactive User") == 0) {
            out.push_back(make("OPC server", subject, Severity::warning,
                               "runs as the interactive user: it works only while somebody is logged on to this "
                               "computer",
                               "In dcomcnfg (DCOM Config > the server > Properties > Identity) choose \"The "
                               "launching user\" or a fixed account (Part 2, 5.3)"));
        }
    }
    struct Right {
        const wchar_t* app_value;
        const wchar_t* default_value;
        const wchar_t* builtin;      // when neither is stored
        const wchar_t* restriction;  // the machine-wide limit
        bool launch;
        const char* what;
        const char* place;
    };
    const Right rights[] = {
        {L"LaunchPermission", L"DefaultLaunchPermission", L"O:BAG:BAD:(A;;0xb;;;BA)(A;;0xb;;;SY)(A;;0xb;;;IU)",
         L"MachineLaunchRestriction", true, "launch and activate", "Launch and Activation Permissions"},
        {L"AccessPermission", L"DefaultAccessPermission", nullptr, L"MachineAccessRestriction", false, "access",
         "Access Permissions"},
    };
    for (const Right& r : rights) {
        std::vector<BYTE> sd;
        std::string source;
        if (!appid.empty() && reg_binary(HKEY_CLASSES_ROOT, akey, r.app_value, found.flag, &sd)) {
            source = "the server's own setting";
        } else if (reg_binary(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Ole", r.default_value, 0, &sd)) {
            source = "the computer's default";
        } else if (r.builtin != nullptr) {
            sd = sd_from_sddl(r.builtin);
            source = "the Windows default";
        } else {
            // No access list anywhere: COM allows the server's own account
            // and SYSTEM; with "the launching user" that is the caller.
            out.push_back(make("OPC server", subject, Severity::ok,
                               std::string("may ") + r.what + " (no access list set; the Windows default applies)"));
            continue;
        }
        DWORD granted = 0;
        std::string why;
        if (!granted_rights(sd, account_sid, &granted, &why)) {
            out.push_back(make("OPC server", subject, Severity::warning, std::string(r.what) + ": " + why,
                               "Check the permissions in dcomcnfg"));
            continue;
        }
        const std::string remedy = std::string("Run dcomcnfg: Component Services > Computers > My Computer > DCOM "
                                               "Config > the server > Properties > Security > ") +
                                   r.place + ": give " + who + " the local " + r.what + " rights";
        if (!allows_local(granted, r.launch)) {
            out.push_back(make("OPC server", subject, Severity::problem,
                               "the service account " + who + " may not " + r.what + " the server (" + source + ")",
                               remedy));
            continue;
        }
        std::vector<BYTE> limit;
        if (reg_binary(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Ole", r.restriction, 0, &limit)) {
            DWORD lg = 0;
            if (granted_rights(limit, account_sid, &lg, &why) && !allows_local(lg, r.launch)) {
                out.push_back(make("OPC server", subject, Severity::problem,
                                   "the computer-wide COM limit does not let " + who + " " + r.what + " COM servers",
                                   "Run dcomcnfg: My Computer > Properties > COM Security > Edit Limits"));
                continue;
            }
        }
        out.push_back(make("OPC server", subject, Severity::ok,
                           "the service account " + who + " may " + r.what + " it (" + source + ")"));
    }
    return out;
}

// ------------------------------------------------------------------ port

Finding check_port(const std::string& link, const std::string& address, std::uint16_t port) {
    const std::string subject = "link " + link + ", port " + std::to_string(port);
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        return make("Port", subject, Severity::warning, "Windows sockets cannot be started", "");
    }
    addrinfo hints = {};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE | AI_NUMERICHOST;
    addrinfo* ai = nullptr;
    const std::string service = std::to_string(port);
    Finding f;
    if (getaddrinfo(address.empty() ? nullptr : address.c_str(), service.c_str(), &hints, &ai) != 0 || ai == nullptr) {
        f = make("Port", subject, Severity::problem, "the address \"" + address + "\" is not an address of this computer",
                 "Correct it: spancom config set links." + link + ".address <address>");
    } else {
        SOCKET s = socket(ai->ai_family, SOCK_STREAM, IPPROTO_TCP);
        BOOL one = TRUE;
        setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&one), sizeof one);
        const bool free_now = s != INVALID_SOCKET && bind(s, ai->ai_addr, static_cast<int>(ai->ai_addrlen)) == 0;
        const int err = free_now ? 0 : WSAGetLastError();
        if (s != INVALID_SOCKET) closesocket(s);
        if (free_now) {
            f = make("Port", subject, Severity::ok, "free");
        } else if (err == WSAEADDRNOTAVAIL) {
            f = make("Port", subject, Severity::problem, "the address " + address + " does not belong to this computer",
                     "Correct it: spancom config set links." + link + ".address <address>");
        } else {
            // Who holds it (IPv4 listeners).
            std::string holder = "another program";
            std::string exe;
            // The listener table; grown once when the first size is too small.
            std::vector<BYTE> buf(64 * 1024);
            ULONG size = static_cast<ULONG>(buf.size());
            DWORD got = GetExtendedTcpTable(buf.data(), &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0);
            if (got == ERROR_INSUFFICIENT_BUFFER && size > buf.size() && size < 16u * 1024u * 1024u) {
                buf.resize(size);
                got = GetExtendedTcpTable(buf.data(), &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0);
            }
            if (got == NO_ERROR) {
                const MIB_TCPTABLE_OWNER_PID* t = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(buf.data());
                for (DWORD i = 0; i < t->dwNumEntries; ++i) {
                    if (ntohs(static_cast<u_short>(t->table[i].dwLocalPort)) != port) continue;
                    const DWORD pid = t->table[i].dwOwningPid;
                    holder = "process " + std::to_string(pid);
                    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
                    if (p != nullptr) {
                        wchar_t path[MAX_PATH] = {};
                        DWORD n = MAX_PATH;
                        if (QueryFullProcessImageNameW(p, 0, path, &n)) {
                            const std::wstring full(path, n);
                            const std::size_t slash = full.find_last_of(L'\\');
                            exe = to_utf8(full.substr(slash == std::wstring::npos ? 0 : slash + 1));
                            holder = exe + " (process " + std::to_string(pid) + ")";
                        }
                        CloseHandle(p);
                    }
                    break;
                }
            }
            if (_stricmp(exe.c_str(), "spancom.exe") == 0) {
                f = make("Port", subject, Severity::ok, "in use by the SpanCOM service itself: " + holder);
            } else {
                f = make("Port", subject, Severity::problem, "in use by " + holder,
                         "Stop that program, or choose another port: spancom config set links." + link + ".port <n> "
                         "(and tell the other node)");
            }
        }
        freeaddrinfo(ai);
    }
    WSACleanup();
    return f;
}

// ---------------------------------------------------------- clock, system

std::vector<Finding> check_clock() {
    std::vector<Finding> out;
    SYSTEMTIME st;
    GetSystemTime(&st);
    char when[64];
    std::snprintf(when, sizeof when, "%04u-%02u-%02u %02u:%02u:%02u UTC", st.wYear, st.wMonth, st.wDay, st.wHour,
                  st.wMinute, st.wSecond);
    TIME_ZONE_INFORMATION tz = {};
    GetTimeZoneInformation(&tz);
    const long bias = -tz.Bias;
    char zone[32];
    std::snprintf(zone, sizeof zone, "UTC%c%02ld:%02ld", bias < 0 ? '-' : '+', (bias < 0 ? -bias : bias) / 60,
                  (bias < 0 ? -bias : bias) % 60);
    out.push_back(make("Clock", "UTC time", Severity::ok,
                       std::string(when) + "; time zone " + to_utf8(tz.StandardName) + " (" + zone +
                           "); the peer's clock difference is shown once a link is up"));
    Result<service::ServiceState> w32 = service::query_service(L"W32Time");
    if (w32.ok() && w32.value() == service::ServiceState::running) {
        out.push_back(make("Clock", "Windows Time service", Severity::ok, "running"));
    } else {
        out.push_back(make("Clock", "Windows Time service", Severity::warning,
                           std::string("not running (") +
                               (w32.ok() ? service::service_state_name(w32.value()) : "unknown") + ")",
                           "Start the Windows Time service, or keep the clock set by other means; the tunnel shows "
                           "the clock difference but never changes timestamps (REL-010)"));
    }
    return out;
}

std::vector<Finding> check_system() {
    std::vector<Finding> out;
    typedef LONG(WINAPI * RtlGetVersionFn)(OSVERSIONINFOEXW*);
    OSVERSIONINFOEXW v = {};
    v.dwOSVersionInfoSize = sizeof v;
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    RtlGetVersionFn get = ntdll != nullptr
                              ? reinterpret_cast<RtlGetVersionFn>(
                                    reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlGetVersion")))
                              : nullptr;
    if (get == nullptr || get(&v) != 0) {
        out.push_back(make("System", "Windows", Severity::warning, "the version cannot be read"));
        return out;
    }
    const std::wstring cv = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    std::string name = to_utf8(reg_string(HKEY_LOCAL_MACHINE, cv, L"ProductName", KEY_WOW64_64KEY));
    if (name.empty()) name = "Windows";
    DWORD ubr = 0;
    {
        HKEY k = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, cv.c_str(), 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &k) == ERROR_SUCCESS) {
            DWORD size = sizeof ubr;
            DWORD type = 0;
            if (RegQueryValueExW(k, L"UBR", nullptr, &type, reinterpret_cast<BYTE*>(&ubr), &size) != ERROR_SUCCESS ||
                type != REG_DWORD) {
                ubr = 0;
            }
            RegCloseKey(k);
        }
    }
    std::string detail = name + ", version " + std::to_string(v.dwMajorVersion) + "." +
                         std::to_string(v.dwMinorVersion) + ", build " + std::to_string(v.dwBuildNumber);
    if (ubr != 0) detail += "." + std::to_string(ubr);
    if (v.szCSDVersion[0] != 0) detail += ", " + to_utf8(v.szCSDVersion);
    detail += os_is_64bit() ? ", 64-bit" : ", 32-bit";
    if (v.dwMajorVersion < 6) {
        out.push_back(make("System", "Windows", Severity::warning, detail,
                           "Windows XP and Server 2003 are outside Release 1 (ADR-0006)"));
    } else {
        out.push_back(make("System", "Windows", Severity::ok, detail));
    }
    return out;
}

// ----------------------------------------------------------------- report

Result<std::string> service_account_sid(const config::Config& config) {
    if (config.service_account.empty()) {
        return std::string("S-1-5-18");  // LocalSystem (ADR-0019)
    }
    const std::wstring account = from_utf8(config.service_account);
    DWORD sid_size = 0;
    DWORD domain_size = 0;
    SID_NAME_USE use = SidTypeUnknown;
    LookupAccountNameW(nullptr, account.c_str(), nullptr, &sid_size, nullptr, &domain_size, &use);
    if (sid_size == 0) {
        return Error(ErrorCode::not_found, "the service account \"" + config.service_account + "\" is not known");
    }
    std::vector<BYTE> sid(sid_size);
    std::vector<wchar_t> domain(domain_size + 1);
    if (!LookupAccountNameW(nullptr, account.c_str(), sid.data(), &sid_size, domain.data(), &domain_size, &use)) {
        return Error(ErrorCode::not_found, "the service account \"" + config.service_account + "\" is not known");
    }
    wchar_t* text = nullptr;
    if (!ConvertSidToStringSidW(sid.data(), &text) || text == nullptr) {
        return Error(ErrorCode::internal, "the account's SID cannot be converted");
    }
    const std::string out = to_utf8(text);
    LocalFree(text);
    return out;
}

std::vector<Finding> preflight(const config::Config& config, const std::string& account_sid) {
    std::vector<Finding> out;
    out.push_back(make("Service account", account_name(account_sid), Severity::ok,
                       config.service_account.empty() ? "LocalSystem (no account configured)" : "SID " + account_sid));
    for (const Finding& f : check_system()) out.push_back(f);
    for (const Finding& f : check_clock()) out.push_back(f);
    for (const Finding& f : check_proxy_stubs(opc_interfaces())) out.push_back(f);
    if (config.role != config::Role::client_side) {
        for (const config::Exposure& x : config.exposures) {
            for (const Finding& f : check_server_access(from_utf8(x.server), account_sid)) out.push_back(f);
        }
    }
    for (const config::Link& l : config.links) {
        if (l.mode == config::LinkMode::listen) {
            out.push_back(check_port(l.name, l.address, config::effective_port(l)));
        }
    }
    return out;
}

std::string format(const std::vector<Finding>& findings) {
    std::string s;
    int problems = 0;
    int warnings = 0;
    for (const Finding& f : findings) {
        if (f.severity == Severity::problem) ++problems;
        if (f.severity == Severity::warning) ++warnings;
        s += std::string("[") + severity_name(f.severity) + "] " + f.area + " - " + f.subject + ": " + f.detail + "\n";
        if (!f.remedy.empty()) s += "      what to do: " + f.remedy + "\n";
    }
    s += std::to_string(problems) + " problem(s), " + std::to_string(warnings) + " warning(s)\n";
    return s;
}

bool has_problem(const std::vector<Finding>& findings) {
    for (const Finding& f : findings) {
        if (f.severity == Severity::problem) return true;
    }
    return false;
}

// --------------------------------------------------------------- firewall

namespace {

// A BSTR owned for the length of a call.
class Bstr {
public:
    explicit Bstr(const std::wstring& s) : b_(SysAllocStringLen(s.data(), static_cast<UINT>(s.size()))) {}
    ~Bstr() { SysFreeString(b_); }
    Bstr(const Bstr&) = delete;
    Bstr& operator=(const Bstr&) = delete;
    BSTR get() const { return b_; }

private:
    BSTR b_;
};

std::wstring take(BSTR b) {
    std::wstring s = b != nullptr ? std::wstring(b, SysStringLen(b)) : std::wstring();
    SysFreeString(b);
    return s;
}

// COM for the length of one firewall call (the caller's apartment is kept
// when it has one).
class ComScope {
public:
    ComScope() : hr_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComScope() {
        if (SUCCEEDED(hr_)) CoUninitialize();
    }
    bool ok() const { return SUCCEEDED(hr_) || hr_ == RPC_E_CHANGED_MODE; }

private:
    HRESULT hr_;
};

Error fw_error(const std::string& what, HRESULT hr) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "0x%08lX", static_cast<unsigned long>(hr));
    if (hr == E_ACCESSDENIED || hr == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED)) {
        return Error(ErrorCode::access_denied, what + ": access denied (run the command prompt as administrator)");
    }
    return Error(ErrorCode::io_error, what + " (" + buf + ")");
}

Error open_rules(Microsoft::WRL::ComPtr<INetFwRules>* rules) {
    Microsoft::WRL::ComPtr<INetFwPolicy2> policy;
    HRESULT hr = CoCreateInstance(__uuidof(NetFwPolicy2), nullptr, CLSCTX_INPROC_SERVER, __uuidof(INetFwPolicy2),
                                  reinterpret_cast<void**>(policy.GetAddressOf()));
    if (FAILED(hr)) return fw_error("the Windows Firewall cannot be reached", hr);
    hr = policy->get_Rules(rules->GetAddressOf());
    if (FAILED(hr)) return fw_error("the firewall rules cannot be read", hr);
    return Error::success();
}

std::string join_remote(const std::vector<std::string>& remote) {
    std::string s;
    for (const std::string& r : remote) s += (s.empty() ? "" : ",") + r;
    return s;
}

}  // namespace

std::vector<FirewallRule> firewall_rules(const config::Config& config, const std::wstring& program) {
    std::vector<FirewallRule> out;
    for (const config::Link& l : config.links) {
        if (l.mode != config::LinkMode::listen) continue;
        FirewallRule r;
        r.name = "SpanCOM OPC Tunneler - " + l.name;
        r.link = l.name;
        r.port = config::effective_port(l);
        r.program = program;
        r.remote = l.allow;  // NET-005: the same addresses the link admits
        out.push_back(r);
    }
    return out;
}

std::string netsh_command(const FirewallRule& rule) {
    std::string s = "netsh advfirewall firewall add rule name=\"" + rule.name +
                    "\" dir=in action=allow protocol=TCP localport=" + std::to_string(rule.port) + " program=\"" +
                    to_utf8(rule.program) + "\"";
    if (!rule.remote.empty()) s += " remoteip=" + join_remote(rule.remote);
    s += " enable=yes profile=any";
    return s;
}

Result<bool> firewall_rule_present(const FirewallRule& rule) {
    ComScope com;
    if (!com.ok()) return Error(ErrorCode::internal, "COM cannot be started");
    Microsoft::WRL::ComPtr<INetFwRules> rules;
    const Error e = open_rules(&rules);
    if (!e.ok()) return e;
    Microsoft::WRL::ComPtr<INetFwRule> r;
    Bstr name(from_utf8(rule.name));
    if (FAILED(rules->Item(name.get(), r.GetAddressOf())) || !r) return false;
    VARIANT_BOOL enabled = VARIANT_FALSE;
    NET_FW_RULE_DIRECTION dir = NET_FW_RULE_DIR_OUT;
    NET_FW_ACTION action = NET_FW_ACTION_BLOCK;
    LONG protocol = 0;
    BSTR ports = nullptr;
    BSTR app = nullptr;
    if (FAILED(r->get_Enabled(&enabled)) || FAILED(r->get_Direction(&dir)) || FAILED(r->get_Action(&action)) ||
        FAILED(r->get_Protocol(&protocol)) || FAILED(r->get_LocalPorts(&ports)) ||
        FAILED(r->get_ApplicationName(&app))) {
        SysFreeString(ports);
        SysFreeString(app);
        return false;
    }
    const std::wstring p = take(ports);
    const std::wstring a = take(app);
    return enabled == VARIANT_TRUE && dir == NET_FW_RULE_DIR_IN && action == NET_FW_ACTION_ALLOW &&
           protocol == NET_FW_IP_PROTOCOL_TCP && p == std::to_wstring(rule.port) &&
           _wcsicmp(a.c_str(), rule.program.c_str()) == 0;
}

Error remove_firewall_rule(const std::string& name) {
    ComScope com;
    if (!com.ok()) return Error(ErrorCode::internal, "COM cannot be started");
    Microsoft::WRL::ComPtr<INetFwRules> rules;
    const Error e = open_rules(&rules);
    if (!e.ok()) return e;
    Bstr n(from_utf8(name));
    // Remove takes one rule of that name at a time.
    for (int i = 0; i < 100; ++i) {
        Microsoft::WRL::ComPtr<INetFwRule> r;
        if (FAILED(rules->Item(n.get(), r.GetAddressOf())) || !r) return Error::success();
        const HRESULT hr = rules->Remove(n.get());
        if (FAILED(hr)) return fw_error("the rule \"" + name + "\" cannot be removed", hr);
    }
    return Error::success();
}

Error apply_firewall_rule(const FirewallRule& rule) {
    Error e = remove_firewall_rule(rule.name);  // applying again replaces it
    if (!e.ok()) return e;
    ComScope com;
    if (!com.ok()) return Error(ErrorCode::internal, "COM cannot be started");
    Microsoft::WRL::ComPtr<INetFwRules> rules;
    e = open_rules(&rules);
    if (!e.ok()) return e;
    Microsoft::WRL::ComPtr<INetFwRule> r;
    HRESULT hr = CoCreateInstance(__uuidof(NetFwRule), nullptr, CLSCTX_INPROC_SERVER, __uuidof(INetFwRule),
                                  reinterpret_cast<void**>(r.GetAddressOf()));
    if (FAILED(hr)) return fw_error("a firewall rule cannot be made", hr);
    Bstr name(from_utf8(rule.name));
    Bstr description(L"Inbound AJTP link of the SpanCOM OPC Tunneler (CFG-005)");
    Bstr app(rule.program);
    Bstr ports(std::to_wstring(rule.port));
    Bstr remote(from_utf8(rule.remote.empty() ? std::string("*") : join_remote(rule.remote)));
    if (SUCCEEDED(hr)) hr = r->put_Name(name.get());
    if (SUCCEEDED(hr)) hr = r->put_Description(description.get());
    if (SUCCEEDED(hr)) hr = r->put_ApplicationName(app.get());
    if (SUCCEEDED(hr)) hr = r->put_Protocol(NET_FW_IP_PROTOCOL_TCP);
    if (SUCCEEDED(hr)) hr = r->put_LocalPorts(ports.get());
    if (SUCCEEDED(hr)) hr = r->put_RemoteAddresses(remote.get());
    if (SUCCEEDED(hr)) hr = r->put_Direction(NET_FW_RULE_DIR_IN);
    if (SUCCEEDED(hr)) hr = r->put_Action(NET_FW_ACTION_ALLOW);
    if (SUCCEEDED(hr)) hr = r->put_Profiles(NET_FW_PROFILE2_ALL);
    if (SUCCEEDED(hr)) hr = r->put_Enabled(VARIANT_TRUE);
    if (FAILED(hr)) return fw_error("the rule's settings were refused", hr);
    hr = rules->Add(r.Get());
    if (FAILED(hr)) return fw_error("the rule cannot be added", hr);
    return Error::success();
}

}  // namespace diag
}  // namespace spancom
