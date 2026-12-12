// WP-4.7: DCOM-hardening checker (DGN-004, TC-505, ADR-0039). Facts:
// tests/citations/kb5004442-dcom-hardening.md.
#include <winsock2.h>
#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

#include "diag/dcom_check.h"
#include "testrunner.h"

namespace dg = spancom::diag;

namespace {

std::uint64_t utc(int day, int hour) {
    SYSTEMTIME st = {};
    st.wYear = 2026;
    st.wMonth = 12;
    st.wDay = static_cast<WORD>(day);
    st.wHour = static_cast<WORD>(hour);
    FILETIME ft;
    SystemTimeToFileTime(&st, &ft);
    return (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

// A server-side refusal. Insertion strings in the order domain, user, SID,
// address ([confirm] in the lab, TC-505).
dg::DcomEvent refused(const wchar_t* user, const wchar_t* address, int day) {
    dg::DcomEvent e;
    e.id = 10036;
    e.time_utc = utc(day, 10);
    e.strings = {L"PLANT", user, L"S-1-5-21-1-2-3-1001", address};
    return e;
}

const dg::Finding* find(const std::vector<dg::Finding>& f, dg::Severity s, const std::string& part) {
    for (const dg::Finding& x : f) {
        if (x.severity == s && (x.detail + " " + x.subject).find(part) != std::string::npos) return &x;
    }
    return nullptr;
}

void print(const std::vector<dg::Finding>& f) {
    for (const dg::Finding& x : f) {
        std::printf("    [%s] %s: %s%s%s\n", dg::severity_name(x.severity), x.subject.c_str(), x.detail.c_str(),
                    x.remedy.empty() ? "" : " | remedy: ", x.remedy.c_str());
    }
}

}  // namespace

TEST_CASE("dcom.analyse_server_events") {
    // TC-505, first machine: refusals present; explained, with who and from where.
    const std::vector<dg::DcomEvent> events = {refused(L"opcuser", L"10.1.2.3", 10),
                                               refused(L"scada", L"10.1.2.4", 11),
                                               refused(L"opcuser", L"10.1.2.3", 11)};
    dg::DcomSetting setting;
    dg::DcomContext context;
    const std::vector<dg::Finding> f = dg::analyse_dcom(events, setting, context);
    print(f);
    const dg::Finding* p = find(f, dg::Severity::problem, "3 ");
    CHECK(p != nullptr);
    if (p != nullptr) {
        CHECK(p->area == "DCOM");
        CHECK(p->detail.find("PLANT\\opcuser") != std::string::npos);
        CHECK(p->detail.find("PLANT\\scada") != std::string::npos);
        CHECK(p->detail.find("10.1.2.3") != std::string::npos);
        CHECK(p->detail.find("10.1.2.4") != std::string::npos);
        CHECK(p->detail.find("2026-12-11") != std::string::npos);  // the newest
        CHECK(p->remedy.find("packet integrity") != std::string::npos);
        CHECK(p->remedy.find("tunnel") != std::string::npos);
    }
    CHECK(dg::has_problem(f));
}

TEST_CASE("dcom.analyse_client_events") {
    dg::DcomEvent a;
    a.id = 10037;
    a.time_utc = utc(9, 8);
    dg::DcomEvent b;
    b.id = 10038;
    b.time_utc = utc(12, 7);
    const std::vector<dg::Finding> f = dg::analyse_dcom({a, b}, dg::DcomSetting(), dg::DcomContext());
    print(f);
    const dg::Finding* p = find(f, dg::Severity::problem, "2 ");
    CHECK(p != nullptr);
    if (p != nullptr) {
        CHECK(p->detail.find("application on this computer") != std::string::npos);
        CHECK(p->detail.find("2026-12-12") != std::string::npos);
        CHECK(!p->remedy.empty());
    }
    CHECK(dg::has_problem(f));
}

TEST_CASE("dcom.analyse_none") {
    // TC-505, second machine: nothing wrong.
    dg::DcomContext context;
    context.days = 7;
    std::vector<dg::Finding> f = dg::analyse_dcom({}, dg::DcomSetting(), context);
    print(f);
    CHECK(!dg::has_problem(f));
    CHECK(find(f, dg::Severity::ok, "No DCOM hardening refusals") != nullptr);
    CHECK(find(f, dg::Severity::warning, "") == nullptr);
    // A Windows version that does not write the events cannot tell.
    context.logs_events = false;
    f = dg::analyse_dcom({}, dg::DcomSetting(), context);
    print(f);
    CHECK(!dg::has_problem(f));
    CHECK(find(f, dg::Severity::warning, "does not record") != nullptr);
}

TEST_CASE("dcom.registry_setting") {
    dg::DcomSetting s;
    std::vector<dg::Finding> f = dg::analyse_dcom({}, s, dg::DcomContext());
    CHECK(find(f, dg::Severity::ok, "on") != nullptr);
    s.present = true;
    s.value = 1;
    f = dg::analyse_dcom({}, s, dg::DcomContext());
    CHECK(find(f, dg::Severity::warning, "") == nullptr);
    s.value = 0;
    f = dg::analyse_dcom({}, s, dg::DcomContext());
    print(f);
    const dg::Finding* w = find(f, dg::Severity::warning, "RequireIntegrityActivationAuthenticationLevel");
    CHECK(w != nullptr);
    if (w != nullptr) CHECK(w->detail.find("March 2023") != std::string::npos);
    CHECK(!dg::has_problem(f));
}

TEST_CASE("dcom.read_system_log") {
    // This computer's System log, last 7 days: the read works and returns
    // only the three events.
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    const std::uint64_t t = (static_cast<std::uint64_t>(now.dwHighDateTime) << 32) | now.dwLowDateTime;
    const std::uint64_t week = 7ull * 24 * 3600 * 10000000ull;
    spancom::Result<std::vector<dg::DcomEvent>> r = dg::read_dcom_events(t - week);
    CHECK(r.ok());
    if (r.ok()) {
        std::printf("    hardening events on this computer in the last 7 days: %zu\n", r.value().size());
        for (const dg::DcomEvent& e : r.value()) {
            CHECK(e.id == 10036 || e.id == 10037 || e.id == 10038);
            CHECK(e.time_utc >= t - week);
        }
    }
    std::printf("    this Windows writes the events: %s\n", dg::system_logs_dcom_events() ? "yes" : "no");
    CHECK(dg::system_logs_dcom_events());  // the build laptop is Windows 11
    const std::vector<dg::Finding> all = dg::check_dcom(7);
    print(all);
    CHECK(!all.empty());
}
