#include "diag/dcom_check.h"

#include <windows.h>

#include <cstdio>
#include <map>
#include <set>

#include "core/text.h"

namespace spancom {
namespace diag {

namespace {

const wchar_t* const kSource = L"DistributedCOM";  // [confirm] TC-505 (citation)
const char* const kValue = "RequireIntegrityActivationAuthenticationLevel";

std::uint64_t now_utc() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

// "2026-12-11 10:00 UTC"
std::string when(std::uint64_t t) {
    FILETIME ft;
    ft.dwLowDateTime = static_cast<DWORD>(t & 0xFFFFFFFFu);
    ft.dwHighDateTime = static_cast<DWORD>(t >> 32);
    SYSTEMTIME st;
    if (!FileTimeToSystemTime(&ft, &st)) return "?";
    char buf[32];
    std::snprintf(buf, sizeof buf, "%04u-%02u-%02u %02u:%02u UTC", st.wYear, st.wMonth, st.wDay, st.wHour,
                  st.wMinute);
    return buf;
}

std::string days_text(unsigned days) { return std::to_string(days) + (days == 1 ? " day" : " days"); }

const char* const kServerRemedy =
    "Bring the client computers named here up to the Windows updates of November 2022 or later, or have the "
    "OPC client use the authentication level \"packet integrity\"; or connect those clients through the tunnel, "
    "so that DCOM stays on one computer (Microsoft KB5004442).";
const char* const kClientRemedy =
    "Update the computer this application connects to, or ask the application's vendor to use the "
    "authentication level \"packet integrity\"; or connect through the tunnel, so that DCOM stays on one "
    "computer (Microsoft KB5004442).";

}  // namespace

std::vector<Finding> analyse_dcom(const std::vector<DcomEvent>& events, const DcomSetting& setting,
                                  const DcomContext& context) {
    std::vector<Finding> out;
    std::size_t server = 0;
    std::size_t client = 0;
    std::uint64_t server_newest = 0;
    std::uint64_t client_newest = 0;
    std::set<std::string> who;  // "DOMAIN\user at address"
    for (const DcomEvent& e : events) {
        if (e.id == 10036) {
            ++server;
            if (e.time_utc > server_newest) server_newest = e.time_utc;
            if (e.strings.size() >= 4) {
                who.insert(to_utf8(e.strings[0]) + "\\" + to_utf8(e.strings[1]) + " at " + to_utf8(e.strings[3]));
            }
        } else if (e.id == 10037 || e.id == 10038) {
            ++client;
            if (e.time_utc > client_newest) client_newest = e.time_utc;
        }
    }
    if (server > 0) {
        Finding f;
        f.area = "DCOM";
        f.subject = "Activations refused here (server side)";
        f.severity = Severity::problem;
        f.detail = "This computer refused " + std::to_string(server) +
                   " DCOM activation(s) in the last " + days_text(context.days) +
                   " because the client asked for too low an authentication level (event 10036); newest " +
                   when(server_newest);
        if (!who.empty()) {
            f.detail += "; from ";
            bool first = true;
            for (const std::string& w : who) {
                f.detail += (first ? "" : ", ") + w;
                first = false;
            }
        }
        f.remedy = kServerRemedy;
        out.push_back(f);
    }
    if (client > 0) {
        Finding f;
        f.area = "DCOM";
        f.subject = "Activations refused elsewhere (client side)";
        f.severity = Severity::problem;
        f.detail = "An application on this computer was refused by a DCOM server " + std::to_string(client) +
                   " time(s) in the last " + days_text(context.days) +
                   " because it asked for too low an authentication level (events 10037, 10038); newest " +
                   when(client_newest);
        f.remedy = kClientRemedy;
        out.push_back(f);
    }
    if (server == 0 && client == 0) {
        Finding f;
        f.area = "DCOM";
        f.subject = "System log";
        if (context.logs_events) {
            f.severity = Severity::ok;
            f.detail = "No DCOM hardening refusals in the System log in the last " + days_text(context.days);
        } else {
            f.severity = Severity::warning;
            f.detail = "This Windows version does not record DCOM hardening refusals in its log, so the log "
                       "cannot show whether any happened";
            f.remedy = "If an OPC client gets \"access denied\" from another computer, check the client "
                       "computer's update level and authentication level (Microsoft KB5004442).";
        }
        out.push_back(f);
    }
    Finding r;
    r.area = "DCOM";
    r.subject = kValue;
    if (!setting.present) {
        r.severity = Severity::ok;
        r.detail = "not set: hardening on, as Windows intends";
    } else if (setting.value == 1) {
        r.severity = Severity::ok;
        r.detail = "1: hardening on";
    } else if (setting.value == 0) {
        r.severity = Severity::warning;
        r.detail = std::string(kValue) +
                   " is set to 0 (hardening off). Since the Windows updates of March 2023 this no longer switches "
                   "hardening off; on older update levels it leaves this computer less protected";
        r.remedy = "Remove the value, or set it to 1, then restart Windows.";
    } else {
        r.severity = Severity::warning;
        r.detail = std::string(kValue) + " has the unknown value " + std::to_string(setting.value);
        r.remedy = "Remove the value, or set it to 1, then restart Windows.";
    }
    out.push_back(r);
    return out;
}

Result<std::vector<DcomEvent>> read_dcom_events(std::uint64_t since_utc, std::size_t max_events) {
    HANDLE h = OpenEventLogW(nullptr, L"System");
    if (h == nullptr) {
        return Error(ErrorCode::access_denied, "the System log cannot be opened", GetLastError());
    }
    std::vector<DcomEvent> out;
    std::vector<BYTE> buf(64 * 1024);
    bool done = false;
    Error failure;
    while (!done) {
        DWORD read = 0;
        DWORD needed = 0;
        if (!ReadEventLogW(h, EVENTLOG_SEQUENTIAL_READ | EVENTLOG_BACKWARDS_READ, 0, buf.data(),
                           static_cast<DWORD>(buf.size()), &read, &needed)) {
            const DWORD err = GetLastError();
            if (err == ERROR_INSUFFICIENT_BUFFER && needed > buf.size() && needed <= 16u * 1024u * 1024u) {
                buf.resize(needed);
                continue;
            }
            if (err != ERROR_HANDLE_EOF) failure = Error(ErrorCode::io_error, "the System log cannot be read", err);
            break;
        }
        for (DWORD off = 0; off + sizeof(EVENTLOGRECORD) <= read;) {
            const EVENTLOGRECORD* e = reinterpret_cast<const EVENTLOGRECORD*>(buf.data() + off);
            if (e->Length < sizeof(EVENTLOGRECORD) || off + e->Length > read) {
                done = true;
                break;
            }
            // TimeGenerated: seconds since 1970 (UTC).
            const std::uint64_t t = (static_cast<std::uint64_t>(e->TimeGenerated) + 11644473600ull) * 10000000ull;
            if (t < since_utc) {  // read newest first: the rest is older
                done = true;
                break;
            }
            const DWORD id = e->EventID & 0xFFFF;
            const wchar_t* source = reinterpret_cast<const wchar_t*>(buf.data() + off + sizeof(EVENTLOGRECORD));
            if ((id == 10036 || id == 10037 || id == 10038) && lstrcmpiW(source, kSource) == 0) {
                DcomEvent d;
                d.id = id;
                d.time_utc = t;
                const BYTE* end = buf.data() + off + e->Length;
                const wchar_t* s = reinterpret_cast<const wchar_t*>(buf.data() + off + e->StringOffset);
                for (WORD i = 0; i < e->NumStrings && reinterpret_cast<const BYTE*>(s) < end; ++i) {
                    std::wstring str;
                    while (reinterpret_cast<const BYTE*>(s) + sizeof(wchar_t) <= end && *s != 0) str += *s++;
                    ++s;  // the terminating zero
                    d.strings.push_back(str);
                }
                out.push_back(d);
                if (out.size() >= max_events) {
                    done = true;
                    break;
                }
            }
            off += e->Length;
        }
    }
    CloseEventLog(h);
    if (!failure.ok() && out.empty()) return failure;
    return out;
}

DcomSetting read_dcom_setting() {
    DcomSetting s;
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Ole\\AppCompat", 0, KEY_READ | KEY_WOW64_64KEY,
                      &key) != ERROR_SUCCESS) {
        return s;
    }
    DWORD type = 0;
    DWORD value = 0;
    DWORD size = sizeof value;
    if (RegQueryValueExW(key, L"RequireIntegrityActivationAuthenticationLevel", nullptr, &type,
                         reinterpret_cast<BYTE*>(&value), &size) == ERROR_SUCCESS &&
        type == REG_DWORD && size == sizeof value) {
        s.present = true;
        s.value = value;
    }
    RegCloseKey(key);
    return s;
}

bool system_logs_dcom_events() {
    // RtlGetVersion tells the truth on every version (GetVersionEx does not
    // from Windows 8.1 on); loaded at run time.
    typedef LONG(WINAPI * RtlGetVersionFn)(OSVERSIONINFOW*);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    RtlGetVersionFn fn =
        ntdll != nullptr ? reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion")) : nullptr;
    OSVERSIONINFOW v = {};
    v.dwOSVersionInfoSize = sizeof v;
    if (fn == nullptr || fn(&v) != 0) return true;  // unknown: assume a current system
    // Windows 8.1 / Server 2012 R2 is 6.3 (citation: "Versions").
    return v.dwMajorVersion > 6 || (v.dwMajorVersion == 6 && v.dwMinorVersion >= 3);
}

std::vector<Finding> check_dcom(unsigned days) {
    DcomContext context;
    context.days = days;
    context.logs_events = system_logs_dcom_events();
    const std::uint64_t since = now_utc() - static_cast<std::uint64_t>(days) * 24u * 3600u * 10000000ull;
    Result<std::vector<DcomEvent>> events = read_dcom_events(since);
    std::vector<Finding> out = analyse_dcom(events.ok() ? events.value() : std::vector<DcomEvent>(),
                                            read_dcom_setting(), context);
    if (!events.ok()) {
        Finding f;
        f.area = "DCOM";
        f.subject = "System log";
        f.severity = Severity::warning;
        f.detail = "the System log could not be read: " + events.error().to_string();
        f.remedy = "Run the check as an administrator, or read the System log for events 10036, 10037 and 10038.";
        // In place of the "no refusals" line, which would not be true.
        for (auto it = out.begin(); it != out.end(); ++it) {
            if (it->subject == "System log") {
                out.erase(it);
                break;
            }
        }
        out.insert(out.begin(), f);
    }
    return out;
}

}  // namespace diag
}  // namespace spancom
