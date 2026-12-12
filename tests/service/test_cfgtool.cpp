// WP-4.2: the configuration tool (M-13; CFG-002; Part 2, 7.1). Its actions
// are commands of the command line; the tests check the command text, that
// each action's command does what the form asked, the overview rows, and
// that the real program builds all its windows (self-test).
#include <winsock2.h>
#include <windows.h>
#include <shellapi.h>

#include <cstdio>
#include <string>
#include <vector>

#include "cfgtool/actions.h"
#include "core/config.h"
#include "core/text.h"
#include "service_test_util.h"
#include "testrunner.h"

namespace cfg = spancom::config;
namespace tool = spancom::cfgtool;
using spancom::test::DataRoot;

#define CHECK_EQ(a, b) CHECK((a) == (b))

namespace {

cfg::Config load(const DataRoot& root) {
    cfg::Config c;
    cfg::ConfigError ce;
    if (!cfg::parse(spancom::test::read_all(root.path() + L"\\config.json"), &c, &ce)) {
        std::printf("    config.json refused: %s\n", ce.to_string().c_str());
    }
    return c;
}

tool::Outcome run(const tool::Words& w, const DataRoot& root) {
    const tool::Outcome o = tool::run(w, root.path());
    std::printf("    %s -> %d\n", spancom::to_utf8(o.command).c_str(), o.code);
    if (o.code != 0) {
        std::printf("      %s\n", o.output.c_str());
    }
    return o;
}

bool has_row(const std::vector<tool::Row>& rows, const std::string& label, const std::string& part) {
    for (const tool::Row& r : rows) {
        if (r.label == label && r.value.find(part) != std::string::npos) {
            return true;
        }
    }
    return false;
}

void print_rows(const std::vector<tool::Row>& rows) {
    for (const tool::Row& r : rows) {
        std::printf("    | %-14s %s\n", r.label.c_str(), r.value.c_str());
    }
}

int run_cfg(const std::wstring& arguments) {
    std::wstring cmd = L"\"" + std::wstring(SPANCOM_CFG_PATH) + L"\" " + arguments;
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        return -1;
    }
    if (WaitForSingleObject(pi.hProcess, 60000) != WAIT_OBJECT_0) {
        TerminateProcess(pi.hProcess, 99);
    }
    DWORD code = 0xFFFFFFFF;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return static_cast<int>(code);
}

}  // namespace

TEST_CASE("cfgtool.command_text_quoting") {
    // The equivalent command reads back as the same words (CFG-002: the tool
    // shows the command so that it can be scripted).
    const tool::Words words = {L"expose", L"rule", L"--server", L"Vendor OPC.1", L"--add", L"Tank \"A\"*",
                               L"--file", L"C:\\Pair Files\\", L"--empty", L"", L"plain\\path"};
    const std::wstring text = tool::command_text(words);
    std::printf("    %s\n", spancom::to_utf8(text).c_str());
    CHECK(text.compare(0, 8, L"spancom ") == 0);
    CHECK_EQ(tool::quote_arg(L"simple"), std::wstring(L"simple"));
    CHECK_EQ(tool::quote_arg(L""), std::wstring(L"\"\""));
    CHECK_EQ(tool::quote_arg(L"a b"), std::wstring(L"\"a b\""));
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(text.c_str(), &argc);
    CHECK(argv != nullptr);
    if (argv == nullptr) {
        return;
    }
    CHECK_EQ(static_cast<std::size_t>(argc), words.size() + 1);
    for (int i = 1; i < argc && static_cast<std::size_t>(i) <= words.size(); ++i) {
        CHECK_EQ(std::wstring(argv[i]), words[static_cast<std::size_t>(i - 1)]);
    }
    LocalFree(argv);
    const tool::Words d = tool::with_data({L"pair", L"list"}, L"D:\\Data Root");
    CHECK_EQ(d.size(), 4u);
    CHECK(d.size() == 4 && d[2] == L"--data" && d[3] == L"D:\\Data Root");
    CHECK_EQ(tool::with_data({L"pair", L"list"}, L"").size(), 2u);
}

TEST_CASE("cfgtool.actions_are_commands") {
    // Each action of the tabs runs as a command and changes what the form asked.
    DataRoot root;
    CHECK(spancom::test::write_config(root, spancom::test::listen_config("node-a", 4855, std::string())));
    CHECK_EQ(run(tool::config_set("node.name", "plant-gw"), root).code, 0);
    CHECK_EQ(run(tool::config_set("node.role", "both"), root).code, 0);
    cfg::Config c = load(root);
    CHECK_STR_EQ(c.node_name, "plant-gw");
    CHECK(c.role == cfg::Role::both);
    CHECK_EQ(run(tool::expose_add("to-client", "Sim.A.1", false, 0), root).code, 0);
    CHECK_EQ(run(tool::expose_add("to-client", "Sim.B.1", true, 32), root).code, 0);
    CHECK_EQ(run(tool::expose_rule("to-client", "Sim.B.1", "write", "add", "Tank*.SP"), root).code, 0);
    c = load(root);
    CHECK_EQ(c.exposures.size(), 2u);
    if (c.exposures.size() == 2) {
        CHECK(c.exposures[0].read_only);
        CHECK(!c.exposures[1].read_only);
        CHECK_EQ(c.exposures[1].buffer.max_mb, 32u);
        CHECK(c.exposures[1].has_rules && c.exposures[1].rules.write.size() == 1);
    }
    CHECK_EQ(run(tool::expose_rule("to-client", "Sim.B.1", "write", "clear", ""), root).code, 0);
    CHECK_EQ(run(tool::expose_remove("to-client", "Sim.A.1"), root).code, 0);
    CHECK_EQ(load(root).exposures.size(), 1u);
    CHECK_EQ(run(tool::remote_add("to-client", "Far.C.1", "Near.C.1"), root).code, 0);
    CHECK_EQ(run(tool::remote_add("to-client", "Far.D.1", ""), root).code, 0);
    c = load(root);
    CHECK_EQ(c.remotes.size(), 2u);
    if (c.remotes.size() == 2) {
        CHECK_STR_EQ(c.remotes[0].local_progid, "Near.C.1");
        CHECK_STR_EQ(c.remotes[1].local_progid, "Far.D.1");
    }
    CHECK_EQ(run(tool::remote_remove("to-client", "Far.D.1"), root).code, 0);
    CHECK_EQ(load(root).remotes.size(), 1u);
    // Link settings: one command per changed field; a value out of range is
    // refused by the command with the range.
    cfg::Link before = load(root).links[0];
    cfg::Link after = before;
    after.keepalive_ms = 1500;
    after.compression = false;
    after.reconnect.max_ms = 20000;
    after.allow = std::vector<std::string>{"10.0.0.0/8", "::1"};
    const std::vector<tool::Words> changes = tool::link_changes(before, after);
    CHECK_EQ(changes.size(), 4u);
    for (const tool::Words& w : changes) {
        CHECK_EQ(run(w, root).code, 0);
    }
    const cfg::Link now = load(root).links[0];
    CHECK_EQ(now.keepalive_ms, 1500u);
    CHECK(!now.compression);
    CHECK_EQ(now.reconnect.max_ms, 20000u);
    CHECK_EQ(now.allow.size(), 2u);
    CHECK(tool::link_changes(now, now).empty());
    after = now;
    after.keepalive_ms = 100;
    const tool::Outcome refused = run(tool::link_changes(now, after).at(0), root);
    CHECK_EQ(refused.code, 1);
    CHECK(refused.output.find("between") != std::string::npos);
    // Pairing between two data folders, and a revoke that names no peer.
    DataRoot b;
    cfg::Config cb;
    cb.node_name = "node-b";
    cb.role = cfg::Role::client_side;
    CHECK(spancom::test::write_config(b, cb));
    const std::wstring file = root.path() + L"\\pair file.json";
    CHECK_EQ(run(tool::pair_export("to-client", "127.0.0.1", 2, file), root).code, 0);
    CHECK_EQ(run(tool::pair_import(file, "to-plant"), b).code, 0);
    CHECK_EQ(load(b).links.size(), 1u);
    CHECK_EQ(run(tool::pair_revoke(std::string(64, 'e')), root).code, 1);
    // Service actions name the service; a service that does not exist fails.
    const tool::Outcome st = run(tool::service_action(L"status", L"SpanComNoSuchService-WP42"), root);
    CHECK_EQ(st.code, 1);
    CHECK(st.output.find("not installed") != std::string::npos);
    CHECK(st.command.find(L"--name SpanComNoSuchService-WP42") != std::wstring::npos);
}

TEST_CASE("cfgtool.overview_rows") {
    DataRoot root;
    // Nothing there yet: the overview says so instead of failing.
    std::vector<tool::Row> rows = tool::overview(root.path(), L"SpanComNoSuchService-WP42");
    print_rows(rows);
    CHECK(has_row(rows, "Configuration", "missing"));
    cfg::Config c = spancom::test::listen_config("node-a", 4855, std::string());
    cfg::Exposure x;
    x.link = "to-client";
    x.server = "Sim.A.1";
    c.exposures.push_back(x);
    CHECK(spancom::test::write_config(root, c));
    rows = tool::overview(root.path(), L"SpanComNoSuchService-WP42");
    print_rows(rows);
    CHECK(has_row(rows, "Node", "node-a"));
    CHECK(has_row(rows, "Role", "server-side"));
    CHECK(has_row(rows, "Service", "not installed"));
    CHECK(has_row(rows, "Link", "to-client"));
    CHECK(has_row(rows, "Link", "not running"));  // no status file
    CHECK(has_row(rows, "Exposure", "Sim.A.1"));
    CHECK(has_row(rows, "Exposure", "read-only"));
    // A fresh status file: the link's state, peer and last error.
    CreateDirectoryW((root.path() + L"\\data").c_str(), nullptr);
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    const unsigned long long now = (static_cast<unsigned long long>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    const std::string status =
        "{ \"state\": \"running\", \"written_utc\": " + std::to_string(now) +
        ", \"links\": [ { \"name\": \"to-client\", \"state\": \"down\", \"peer_node\": \"node-b\", "
        "\"last_error\": \"connection reset\" } ] }";
    CHECK(spancom::test::write_all(root.path() + L"\\data\\status.json", status));
    rows = tool::overview(root.path(), L"SpanComNoSuchService-WP42");
    print_rows(rows);
    CHECK(has_row(rows, "Link", "down"));
    CHECK(has_row(rows, "Link", "node-b"));
    CHECK(has_row(rows, "Link", "connection reset"));
    // A refused configuration is shown with its reason.
    CHECK(spancom::test::write_all(root.path() + L"\\config.json", "{ \"schema\": 1 "));
    rows = tool::overview(root.path(), L"SpanComNoSuchService-WP42");
    print_rows(rows);
    CHECK(has_row(rows, "Configuration", "line "));
}

TEST_CASE("cfgtool.overview_live_changes") {
    // WP-4.4 (ADR-0036): the running service's view of the configuration.
    // Settings waiting for a restart are named with the hint; a file the
    // service refused while running is shown with its reason.
    DataRoot root;
    cfg::Config c = spancom::test::listen_config("node-a", 4855, std::string());
    CHECK(spancom::test::write_config(root, c));
    CreateDirectoryW((root.path() + L"\\data").c_str(), nullptr);
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    const unsigned long long now = (static_cast<unsigned long long>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    const std::string status =
        "{ \"state\": \"running\", \"written_utc\": " + std::to_string(now) +
        ", \"links\": [], \"restart_needed\": [\"links.to-client\", \"remotes\"], "
        "\"config_error\": \"line 3, column 9: links[0].port: must be a number\" }";
    CHECK(spancom::test::write_all(root.path() + L"\\data\\status.json", status));
    std::vector<tool::Row> rows = tool::overview(root.path(), L"SpanComNoSuchService-WP42");
    print_rows(rows);
    CHECK(has_row(rows, "Restart needed", "links.to-client, remotes"));
    CHECK(has_row(rows, "Restart needed", "restart the service"));
    CHECK(has_row(rows, "Running configuration", "refused"));
    CHECK(has_row(rows, "Running configuration", "links[0].port"));
    // Nothing waiting, nothing refused: no such rows.
    const std::string calm = "{ \"state\": \"running\", \"written_utc\": " + std::to_string(now) +
                             ", \"links\": [], \"restart_needed\": [], \"config_error\": \"\" }";
    CHECK(spancom::test::write_all(root.path() + L"\\data\\status.json", calm));
    rows = tool::overview(root.path(), L"SpanComNoSuchService-WP42");
    CHECK(!has_row(rows, "Restart needed", ""));
    CHECK(!has_row(rows, "Running configuration", ""));
}

TEST_CASE("cfgtool.self_test_program") {
    // The real program builds every tab without showing the window and ends
    // with 0; with a configuration and without one (first start).
    DataRoot empty;
    CHECK_EQ(run_cfg(L"--self-test --data \"" + empty.path() + L"\""), 0);
    DataRoot root;
    cfg::Config c = spancom::test::listen_config("node-a", 4855, std::string());
    cfg::Exposure x;
    x.link = "to-client";
    x.server = "Sim.A.1";
    c.exposures.push_back(x);
    CHECK(spancom::test::write_config(root, c));
    CHECK_EQ(run_cfg(L"--self-test --data \"" + root.path() + L"\""), 0);
    CHECK_EQ(run_cfg(L"--bogus"), 2);
}

TEST_CASE("cfgtool.monitor_rows") {
    // WP-4.10 (DGN-007, ADR-0042): the Monitor tab from the status file.
    DataRoot root;
    cfg::Config c = spancom::test::listen_config("node-a", 4855, std::string());
    cfg::Exposure x;
    x.link = "to-client";
    x.server = "Sim.A.1";
    x.trace = true;
    c.exposures.push_back(x);
    CHECK(spancom::test::write_config(root, c));
    // No status yet.
    std::vector<tool::Row> rows = tool::monitor(root.path());
    print_rows(rows);
    CHECK(has_row(rows, "Service", "not running"));
    CreateDirectoryW((root.path() + L"\\data").c_str(), nullptr);
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    const unsigned long long now = (static_cast<unsigned long long>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    auto status = [&](unsigned long long at) {
        return "{ \"state\": \"running\", \"written_utc\": " + std::to_string(at) +
               ", \"links\": [ { \"name\": \"to-client\", \"state\": \"up\", \"peer_node\": \"node-b\", "
               "\"rtt_ms\": 3, \"reconnects\": 2, \"queue_bytes\": 0, \"up_time_s\": 120, "
               "\"sessions\": 1, \"groups\": 2, \"items\": 5, \"update_rate\": 12, "
               "\"peer_sessions\": 1, \"parked\": 0, \"buffered\": 7 } ] }";
    };
    CHECK(spancom::test::write_all(root.path() + L"\\data\\status.json", status(now)));
    rows = tool::monitor(root.path());
    print_rows(rows);
    CHECK(has_row(rows, "Service", "running"));
    CHECK(has_row(rows, "Link", "to-client: up, peer node-b"));
    CHECK(has_row(rows, "Link", "round trip 3 ms"));
    CHECK(has_row(rows, "Link", "reconnects 2"));
    CHECK(has_row(rows, "Link", "waiting 0 bytes"));
    CHECK(has_row(rows, "Local clients", "to-client: 1 session(s), 2 group(s), 5 item(s), 12 change(s)/s"));
    CHECK(has_row(rows, "Peer sessions", "to-client: 1 session(s), 0 parked, 7 buffered value(s)"));
    CHECK(has_row(rows, "Trace", "Sim.A.1 on to-client: on"));
    // A stale file (a minute old): not running, no numbers.
    CHECK(spancom::test::write_all(root.path() + L"\\data\\status.json", status(now - 600000000ull)));
    rows = tool::monitor(root.path());
    print_rows(rows);
    CHECK(has_row(rows, "Service", "not running"));
    CHECK(!has_row(rows, "Link", "round trip"));
}

TEST_CASE("cfgtool.licence_rows") {
    // WP-5.1 (Part 2, 7.1 "Licence"): the Licence tab and the overview row,
    // from the licence file, and from the running service's status.
    DataRoot root;
    const std::string fp = spancom::test::make_identity(root, "node-a");
    CHECK(spancom::test::write_config(root, spancom::test::listen_config("node-a", 4855, std::string())));
    std::vector<tool::Row> rows = tool::licence_rows(root.path());
    print_rows(rows);
    CHECK(has_row(rows, "Licence", "no licence"));
    CHECK(has_row(rows, "This node", fp));
    rows = tool::overview(root.path(), L"SpanComNoSuchService-WP51");
    CHECK(has_row(rows, "Licence", "trial"));
    CHECK(tool::command_text(tool::licence_load(L"C:\\orders\\site a.lic")).find(L"licence load") !=
          std::wstring::npos);
    const std::string good = spancom::test::test_licence({fp, std::string(64, 'b')});
    if (good.empty()) {
        std::printf("    this build trusts another licence key: nothing more to check\n");
        return;
    }
    CHECK(has_row(tool::licence_rows(root.path()), "Warning", "test licence key: not for release"));
    CHECK(spancom::test::write_all(root.path() + L"\\licence.lic", good));
    rows = tool::licence_rows(root.path());
    print_rows(rows);
    CHECK(has_row(rows, "Licence", "valid"));
    CHECK(has_row(rows, "Licensee", "Example plant"));
    CHECK(has_row(rows, "Features", "DA"));
    CHECK(has_row(rows, "Nodes", std::string(64, 'b')));
    CHECK(has_row(rows, "Expires", "2099-12-31"));
    rows = tool::overview(root.path(), L"SpanComNoSuchService-WP51");
    CHECK(has_row(rows, "Licence", "licensed to Example plant"));
    // The running service's view: the trial time left, or that it ended.
    CreateDirectoryW((root.path() + L"\\data").c_str(), nullptr);
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    const unsigned long long now = (static_cast<unsigned long long>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    CHECK(spancom::test::write_all(root.path() + L"\\data\\status.json",
                                   "{ \"state\": \"running\", \"written_utc\": " + std::to_string(now) +
                                       ", \"links\": [], \"licence\": { \"state\": \"trial ended\", "
                                       "\"problem\": \"no licence file\", \"trial_left_s\": 0 } }"));
    rows = tool::overview(root.path(), L"SpanComNoSuchService-WP51");
    print_rows(rows);
    CHECK(has_row(rows, "Licence", "trial ended"));
    CHECK(has_row(rows, "Licence", "load a licence"));
    CHECK(has_row(tool::licence_rows(root.path()), "Service", "trial ended"));
    CHECK(spancom::test::write_all(root.path() + L"\\data\\status.json",
                                   "{ \"state\": \"running\", \"written_utc\": " + std::to_string(now) +
                                       ", \"links\": [], \"licence\": { \"state\": \"trial\", "
                                       "\"problem\": \"no licence file\", \"trial_left_s\": 3600 } }"));
    CHECK(has_row(tool::overview(root.path(), L"SpanComNoSuchService-WP51"), "Licence", "trial: 1 h left"));
}
