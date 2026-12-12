// WP-4.1: the command line (M-12; CFG-003, CFG-009; Part 2, 7.2; ADR-0033).
// Every command of Part 2, 7.2 has a test here; failures check their exit
// code (0 done, 1 failed, 2 wrong command line, 3 later package).
#include <winsock2.h>
#include <windows.h>
#include <wrl/client.h>

#include <cstdio>
#include <functional>
#include <initializer_list>
#include <string>
#include <vector>

#include "cli/cli.h"
#include "core/config.h"
#include "core/config_store.h"
#include "core/text.h"
#include "security/pairing.h"
#include "service/host.h"
#include "service_test_util.h"
#include "testrunner.h"
#include "transport/io_service.h"

// The runner has CHECK and CHECK_STR_EQ; equality of numbers reads better.
#define CHECK_EQ(a, b) CHECK((a) == (b))

namespace svc = spancom::service;
namespace cfg = spancom::config;
using spancom::test::DataRoot;
using spancom::test::status_field;

namespace {

const int kOk = 0;
const int kFailed = 1;
const int kUsage = 2;
const int kLater = 3;

// Runs one command against the data root; prints it and its output.
int cli(const DataRoot& root, std::string* out, std::initializer_list<std::wstring> words) {
    std::vector<std::wstring> args(words.begin(), words.end());
    args.push_back(L"--data");
    args.push_back(root.path());
    std::string text;
    const int code = spancom::cli::run(args, &text);
    std::string line;
    for (const std::wstring& w : words) {
        line += " " + spancom::to_utf8(w);
    }
    std::printf("    spancom%s -> %d\n", line.c_str(), code);
    for (std::size_t s = 0; s < text.size();) {
        const std::size_t e = text.find('\n', s);
        std::printf("      | %s\n", text.substr(s, e == std::string::npos ? e : e - s).c_str());
        s = e == std::string::npos ? text.size() : e + 1;
    }
    if (out != nullptr) {
        *out = text;
    }
    return code;
}

// The same without a data root (help, usage).
int cli_plain(std::string* out, std::initializer_list<std::wstring> words) {
    std::vector<std::wstring> args(words.begin(), words.end());
    std::string text;
    const int code = spancom::cli::run(args, &text);
    std::string line;
    for (const std::wstring& w : words) {
        line += " " + spancom::to_utf8(w);
    }
    std::printf("    spancom%s -> %d\n", line.c_str(), code);
    if (out != nullptr) {
        *out = text;
    }
    return code;
}

bool contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

cfg::Config load(const DataRoot& root) {
    cfg::Config c;
    cfg::ConfigError ce;
    const std::string text = spancom::test::read_all(root.path() + L"\\config.json");
    if (!cfg::parse(text, &c, &ce)) {
        std::printf("    config.json refused: %s\n", ce.to_string().c_str());
    }
    return c;
}

cfg::Config sample(const char* node) {
    cfg::Config c = spancom::test::listen_config(node, 4855, std::string());
    return c;
}

bool wait_for(const std::function<bool()>& pred, unsigned ms) {
    const unsigned long long end = GetTickCount64() + ms;
    while (GetTickCount64() < end) {
        if (pred()) {
            return true;
        }
        Sleep(20);
    }
    return pred();
}

svc::HostOptions options(const DataRoot& root) {
    svc::HostOptions o;
    o.data_root = root.path();
    o.status_interval_ms = 200;
    o.install_crash_handler = false;
    return o;
}

// Runs the real program and returns its exit code (-1 when it cannot start).
int run_exe(const std::wstring& arguments) {
    std::wstring cmd = L"\"" + std::wstring(SPANCOM_EXE_PATH) + L"\" " + arguments;
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        return -1;
    }
    WaitForSingleObject(pi.hProcess, 60000);
    DWORD code = 0xFFFFFFFF;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return static_cast<int>(code);
}

}  // namespace

TEST_CASE("cli.help_and_usage") {
    std::string out;
    CHECK_EQ(cli_plain(&out, {L"help"}), kOk);
    for (const char* group : {"service", "config", "pair", "expose", "remote", "check", "test", "log",
                              "support", "licence"}) {
        CHECK(contains(out, group));
    }
    CHECK_EQ(cli_plain(&out, {L"help", L"expose"}), kOk);
    CHECK(contains(out, "expose rule"));
    // A group without a sub-command, an unknown word, an unknown option and
    // an option without its value are command-line errors: code 2, usage.
    CHECK_EQ(cli_plain(&out, {L"config"}), kUsage);
    CHECK(contains(out, "config show"));
    CHECK_EQ(cli_plain(&out, {L"nosuch"}), kUsage);
    CHECK_EQ(cli_plain(&out, {L"config", L"nosuch"}), kUsage);
    CHECK_EQ(cli_plain(&out, {L"config", L"show", L"--bogus", L"x"}), kUsage);
    CHECK_EQ(cli_plain(&out, {L"expose", L"add", L"--link"}), kUsage);
    CHECK_EQ(cli_plain(&out, {L"help", L"nosuch"}), kUsage);
}

TEST_CASE("cli.later_packages_answer_code_3") {
    // ADR-0033: the commands of later packages named their package with code
    // 3. WP-5.1 brought the last of them (licence show and load), so no
    // command answers 3 any more (changed with WP-5.1; ADR-0044).
    DataRoot root;
    std::string out;
    CHECK(cli(root, &out, {L"licence", L"show"}) != kLater);
    CHECK(!contains(out, "WP-5.1"));
    CHECK(cli(root, &out, {L"licence", L"load"}) == kUsage);
}

TEST_CASE("cli.config_show_and_validate") {
    DataRoot root;
    std::string out;
    // No configuration yet: show and validate fail.
    CHECK_EQ(cli(root, &out, {L"config", L"show"}), kFailed);
    CHECK_EQ(cli(root, &out, {L"config", L"validate"}), kFailed);
    CHECK(spancom::test::write_config(root, sample("node-a")));
    CHECK_EQ(cli(root, &out, {L"config", L"show"}), kOk);
    // Every field is shown, defaults included (CFG-001).
    CHECK(contains(out, "\"name\": \"node-a\""));
    CHECK(contains(out, "\"keepalive_ms\""));
    CHECK(contains(out, "\"compression\""));
    CHECK_EQ(cli(root, &out, {L"config", L"validate"}), kOk);
    // A file with a value out of range: refused with line and reason.
    std::string bad = cfg::to_json(sample("node-a"));
    const std::size_t k = bad.find("\"keepalive_ms\": 500");
    CHECK(k != std::string::npos);
    bad.replace(k, 19, "\"keepalive_ms\": 100");
    const std::wstring file = root.path() + L"\\bad.json";
    CHECK(spancom::test::write_all(file, bad));
    CHECK_EQ(cli(root, &out, {L"config", L"validate", L"--file", file}), kFailed);
    CHECK(contains(out, "line "));
    CHECK(contains(out, "keepalive_ms"));
    CHECK_EQ(cli(root, &out, {L"config", L"validate", L"--file", root.path() + L"\\none.json"}),
             kFailed);
}

TEST_CASE("cli.config_export_import") {
    // CFG-009: export on one node, import on another: the same configuration.
    DataRoot a;
    DataRoot b;
    std::string out;
    cfg::Config original = sample("node-a");
    cfg::Exposure x;
    x.link = "to-client";
    x.server = "Vendor.Server.1";
    original.exposures.push_back(x);
    CHECK(spancom::test::write_config(a, original));
    const std::wstring file = a.path() + L"\\export.json";
    CHECK_EQ(cli(a, &out, {L"config", L"export"}), kUsage);  // --file is required
    CHECK_EQ(cli(a, &out, {L"config", L"export", L"--file", file}), kOk);
    CHECK_EQ(cli(b, &out, {L"config", L"import", L"--file", file}), kOk);
    CHECK(load(b) == original);
    // An invalid file is refused and the configuration stays as it was.
    const std::string before = spancom::test::read_all(b.path() + L"\\config.json");
    const std::wstring bad = a.path() + L"\\bad.json";
    CHECK(spancom::test::write_all(bad, "{ \"schema\": 1, \"node_name\": "));
    CHECK_EQ(cli(b, &out, {L"config", L"import", L"--file", bad}), kFailed);
    CHECK(contains(out, "line "));
    CHECK_STR_EQ(spancom::test::read_all(b.path() + L"\\config.json"), before);
    CHECK_EQ(cli(b, &out, {L"config", L"import", L"--file", a.path() + L"\\none.json"}), kFailed);
    CHECK_STR_EQ(spancom::test::read_all(b.path() + L"\\config.json"), before);
    // The import kept the previous file as the backup (CFG-001).
    CHECK_EQ(cli(b, &out, {L"config", L"import", L"--file", file}), kOk);
    CHECK(spancom::test::exists(b.path() + L"\\config.json.bak"));
}

TEST_CASE("cli.config_set") {
    DataRoot root;
    std::string out;
    CHECK(spancom::test::write_config(root, sample("node-a")));
    CHECK_EQ(cli(root, &out, {L"config", L"set", L"node.name", L"plant-7"}), kOk);
    CHECK_STR_EQ(load(root).node_name, "plant-7");
    CHECK_EQ(cli(root, &out, {L"config", L"set", L"node.role", L"both"}), kOk);
    CHECK(load(root).role == cfg::Role::both);
    CHECK_EQ(cli(root, &out, {L"config", L"set", L"service.log_level", L"debug"}), kOk);
    CHECK_EQ(cli(root, &out, {L"config", L"set", L"links.to-client.keepalive_ms", L"1500"}), kOk);
    CHECK_EQ(load(root).links[0].keepalive_ms, 1500u);
    CHECK_EQ(cli(root, &out, {L"config", L"set", L"links.to-client.reconnect.first_ms", L"2000"}),
             kOk);
    CHECK_EQ(load(root).links[0].reconnect.first_ms, 2000u);
    CHECK_EQ(cli(root, &out, {L"config", L"set", L"links.to-client.compression", L"false"}), kOk);
    CHECK(!load(root).links[0].compression);
    CHECK_EQ(cli(root, &out, {L"config", L"set", L"links.to-client.allow", L"10.0.0.0/8,::1"}), kOk);
    CHECK_EQ(load(root).links[0].allow.size(), 2u);
    // Out of range: refused with the range; nothing changes.
    const std::string before = spancom::test::read_all(root.path() + L"\\config.json");
    CHECK_EQ(cli(root, &out, {L"config", L"set", L"links.to-client.keepalive_ms", L"100"}), kFailed);
    CHECK(contains(out, "between"));
    CHECK_EQ(cli(root, &out, {L"config", L"set", L"links.to-client.keepalive_ms", L"abc"}), kFailed);
    CHECK_EQ(cli(root, &out, {L"config", L"set", L"links.nosuch.port", L"1"}), kFailed);
    CHECK_EQ(cli(root, &out, {L"config", L"set", L"nosuch", L"1"}), kFailed);
    CHECK_EQ(cli(root, &out, {L"config", L"set", L"node.role", L"sideways"}), kFailed);
    CHECK_STR_EQ(spancom::test::read_all(root.path() + L"\\config.json"), before);
    CHECK_EQ(cli(root, &out, {L"config", L"set", L"node.name"}), kUsage);
}

TEST_CASE("cli.expose_commands") {
    DataRoot root;
    std::string out;
    CHECK(spancom::test::write_config(root, sample("node-a")));
    CHECK_EQ(cli(root, &out, {L"expose", L"list"}), kOk);
    CHECK(contains(out, "0 exposure(s)"));
    CHECK_EQ(cli(root, &out, {L"expose", L"add", L"--link", L"to-client", L"--server", L"Sim.A.1"}),
             kOk);
    CHECK_EQ(cli(root, &out, {L"expose", L"add", L"--link", L"to-client", L"--server", L"Sim.A.1"}),
             kFailed);  // already exposed
    CHECK_EQ(cli(root, &out, {L"expose", L"add", L"--link", L"nosuch", L"--server", L"Sim.B.1"}),
             kFailed);  // no such link
    CHECK_EQ(cli(root, &out, {L"expose", L"add", L"--link", L"to-client", L"--server", L"Sim.B.1",
                              L"--read-write", L"--buffer-mb", L"16"}),
             kOk);
    cfg::Config c = load(root);
    CHECK_EQ(c.exposures.size(), 2u);
    if (c.exposures.size() != 2) {
        return;
    }
    CHECK(c.exposures[0].read_only);  // read-only unless asked (SEC-006)
    CHECK(!c.exposures[0].buffer.enabled);
    CHECK(!c.exposures[1].read_only);
    CHECK(c.exposures[1].buffer.enabled);
    CHECK_EQ(c.exposures[1].buffer.max_mb, 16u);
    CHECK_EQ(cli(root, &out, {L"expose", L"add", L"--link", L"to-client", L"--server", L"Sim.C.1",
                              L"--buffer-mb", L"0"}),
             kFailed);  // out of range
    // Item rules, one pattern at a time.
    CHECK_EQ(cli(root, &out, {L"expose", L"rule", L"--link", L"to-client", L"--server", L"Sim.B.1",
                              L"--kind", L"write", L"--add", L"Tank*.Setpoint"}),
             kOk);
    CHECK_EQ(cli(root, &out, {L"expose", L"rule", L"--link", L"to-client", L"--server", L"Sim.B.1",
                              L"--kind", L"write", L"--add", L"!Tank9.*"}),
             kOk);
    c = load(root);
    CHECK(c.exposures[1].has_rules);
    CHECK_EQ(c.exposures[1].rules.write.size(), 2u);
    CHECK_EQ(cli(root, &out, {L"expose", L"rule", L"--link", L"to-client", L"--server", L"Sim.B.1",
                              L"--kind", L"write", L"--remove", L"Tank*.Setpoint"}),
             kOk);
    CHECK_EQ(load(root).exposures[1].rules.write.size(), 1u);
    CHECK_EQ(cli(root, &out, {L"expose", L"rule", L"--link", L"to-client", L"--server", L"Sim.B.1",
                              L"--kind", L"write", L"--remove", L"Nothing"}),
             kFailed);
    CHECK_EQ(cli(root, &out, {L"expose", L"rule", L"--link", L"to-client", L"--server", L"Sim.B.1",
                              L"--kind", L"write", L"--clear"}),
             kOk);
    CHECK_EQ(load(root).exposures[1].rules.write.size(), 0u);
    CHECK_EQ(cli(root, &out, {L"expose", L"rule", L"--link", L"to-client", L"--server", L"Sim.B.1",
                              L"--kind", L"sideways", L"--clear"}),
             kUsage);
    CHECK_EQ(cli(root, &out, {L"expose", L"rule", L"--link", L"to-client", L"--server", L"Sim.B.1",
                              L"--kind", L"read"}),
             kUsage);  // no action
    CHECK_EQ(cli(root, &out, {L"expose", L"list"}), kOk);
    CHECK(contains(out, "Sim.A.1"));
    CHECK(contains(out, "Sim.B.1"));
    CHECK(contains(out, "read-write"));
    CHECK_EQ(cli(root, &out, {L"expose", L"remove", L"--link", L"to-client", L"--server", L"Sim.A.1"}),
             kOk);
    CHECK_EQ(cli(root, &out, {L"expose", L"remove", L"--link", L"to-client", L"--server", L"Sim.A.1"}),
             kFailed);
    CHECK_EQ(load(root).exposures.size(), 1u);
}

TEST_CASE("cli.remote_commands") {
    DataRoot root;
    std::string out;
    CHECK(spancom::test::write_config(root, spancom::test::dial_config("node-b", 4855, std::string(64, 'a'))));
    CHECK_EQ(cli(root, &out, {L"remote", L"list"}), kOk);
    CHECK(contains(out, "0 remote server(s)"));
    CHECK_EQ(cli(root, &out, {L"remote", L"add", L"--link", L"to-server", L"--server", L"Sim.A.1"}), kOk);
    CHECK_EQ(cli(root, &out, {L"remote", L"add", L"--link", L"to-server", L"--server", L"Sim.B.1",
                              L"--progid", L"Local.B.1"}),
             kOk);
    CHECK_EQ(cli(root, &out, {L"remote", L"add", L"--link", L"to-server", L"--server", L"Sim.A.1"}),
             kFailed);
    CHECK_EQ(cli(root, &out, {L"remote", L"add", L"--link", L"nosuch", L"--server", L"Sim.C.1"}),
             kFailed);
    cfg::Config c = load(root);
    CHECK_EQ(c.remotes.size(), 2u);
    if (c.remotes.size() != 2) {
        return;
    }
    CHECK_STR_EQ(c.remotes[0].local_progid, "Sim.A.1");  // defaults to the server's name
    CHECK_STR_EQ(c.remotes[1].local_progid, "Local.B.1");
    CHECK_EQ(cli(root, &out, {L"remote", L"list"}), kOk);
    CHECK(contains(out, "Local.B.1"));
    CHECK_EQ(cli(root, &out, {L"remote", L"remove", L"--link", L"to-server", L"--server", L"Sim.A.1"}),
             kOk);
    CHECK_EQ(cli(root, &out, {L"remote", L"remove", L"--link", L"to-server", L"--server", L"Sim.A.1"}),
             kFailed);
    CHECK_EQ(load(root).remotes.size(), 1u);
    CHECK_EQ(cli(root, &out, {L"remote", L"add", L"--server", L"Sim.D.1"}), kUsage);
}

TEST_CASE("cli.service_commands") {
    // Installing and starting a real service needs administrator rights:
    // covered by tests/service/run-as-service.cmd. Here: a service that does
    // not exist, and command-line errors.
    DataRoot root;
    std::string out;
    const std::wstring none = L"SpanComNoSuchService-WP41";
    CHECK_EQ(cli(root, &out, {L"service", L"status", L"--name", none}), kFailed);
    CHECK(contains(out, "not installed"));
    CHECK_EQ(cli(root, &out, {L"service", L"start", L"--name", none}), kFailed);
    CHECK_EQ(cli(root, &out, {L"service", L"stop", L"--name", none}), kFailed);
    CHECK_EQ(cli(root, &out, {L"service", L"remove", L"--name", none}), kFailed);
    CHECK_EQ(cli(root, &out, {L"service", L"install", L"--password", L"x"}), kUsage);  // no account
}

TEST_CASE("cli.test_servers") {
    DataRoot root;
    std::string out;
    CHECK_EQ(cli(root, &out, {L"test", L"servers"}), kOk);
    CHECK(contains(out, "server(s)"));
    CHECK_EQ(cli(root, &out, {L"test"}), kUsage);
}

TEST_CASE("cli.pair_failures") {
    DataRoot a;
    DataRoot b;
    std::string out;
    CHECK(spancom::test::write_config(a, sample("node-a")));
    CHECK(spancom::test::write_config(b, spancom::test::dial_config("node-b", 4855, std::string(64, 'a'))));
    const std::wstring file = a.path() + L"\\pair.json";
    CHECK_EQ(cli(a, &out, {L"pair", L"export", L"--link", L"to-client", L"--file", file}), kUsage);
    CHECK_EQ(cli(a, &out, {L"pair", L"export", L"--link", L"nosuch", L"--address", L"127.0.0.1",
                           L"--file", file}),
             kFailed);
    // Only a listening link can be exported.
    CHECK_EQ(cli(b, &out, {L"pair", L"export", L"--link", L"to-server", L"--address", L"127.0.0.1",
                           L"--file", file}),
             kFailed);
    CHECK_EQ(cli(a, &out, {L"pair", L"export", L"--link", L"to-client", L"--address", L"127.0.0.1",
                           L"--file", file, L"--hours", L"0"}),
             kFailed);  // validity out of range
    // A damaged file and an expired file are refused and named as such.
    const std::wstring damaged = a.path() + L"\\damaged.json";
    CHECK(spancom::test::write_all(damaged, "{ \"version\": 1 }"));
    CHECK_EQ(cli(b, &out, {L"pair", L"import", L"--file", damaged}), kFailed);
    spancom::security::PairingFile pf;
    pf.node_name = "node-a";
    pf.link = "to-node-a";
    pf.address = "127.0.0.1";
    pf.port = 4855;
    pf.fingerprint = std::string(64, 'b');
    pf.token = std::string(64, 'c');
    pf.expires_utc = 1;  // long past
    const std::wstring expired = a.path() + L"\\expired.json";
    CHECK(spancom::test::write_all(expired, spancom::security::write_pairing_file(pf)));
    CHECK_EQ(cli(b, &out, {L"pair", L"import", L"--file", expired}), kFailed);
    CHECK(contains(out, "expire"));
    CHECK_EQ(cli(b, &out, {L"pair", L"revoke", L"--fingerprint", std::wstring(64, L'd')}), kFailed);
    CHECK_EQ(cli(b, &out, {L"pair", L"revoke"}), kUsage);
    CHECK_EQ(cli(b, &out, {L"pair", L"list"}), kOk);
    CHECK(contains(out, "0 authorised peer(s)"));
}

TEST_CASE("cli.pair_end_to_end_and_check_link") {
    // Two nodes paired only through the command line; the link comes up and
    // each node has the other in its authorised-peer list. Revoking the
    // client node on the server node stops the next connection.
    spancom::transport::WinsockScope winsock;
    DataRoot a;  // server side, listening
    DataRoot b;  // client side, dialing
    std::string out;
    const std::uint16_t port = spancom::test::free_port();
    cfg::Config ca = spancom::test::listen_config("node-a", port, std::string());
    CHECK(spancom::test::write_config(a, ca));
    cfg::Config cb;
    cb.node_name = "node-b";
    cb.role = cfg::Role::client_side;
    CHECK(spancom::test::write_config(b, cb));

    const std::wstring file = a.path() + L"\\pair.json";
    CHECK_EQ(cli(a, &out, {L"pair", L"export", L"--link", L"to-client", L"--address", L"127.0.0.1",
                           L"--file", file, L"--hours", L"1"}),
             kOk);
    CHECK(spancom::test::exists(a.path() + L"\\identity\\node.crt"));  // created when missing
    CHECK_EQ(cli(b, &out, {L"pair", L"import", L"--file", file, L"--link", L"to-server"}), kOk);
    cfg::Config nb = load(b);
    CHECK_EQ(nb.links.size(), 1u);
    if (nb.links.size() != 1) {
        return;
    }
    CHECK_STR_EQ(nb.links[0].name, "to-server");
    CHECK(nb.links[0].mode == cfg::LinkMode::dial);
    CHECK_STR_EQ(nb.links[0].address, "127.0.0.1");
    CHECK_EQ(nb.links[0].port, port);
    CHECK_EQ(nb.links[0].peer_fingerprint.size(), 64u);
    CHECK_EQ(cli(b, &out, {L"pair", L"list"}), kOk);
    CHECK(contains(out, "waiting"));  // the token waits for the first connection
    // Shorter timing for the test.
    CHECK_EQ(cli(b, &out, {L"config", L"set", L"links.to-server.keepalive_ms", L"500"}), kOk);
    CHECK_EQ(cli(b, &out, {L"config", L"set", L"links.to-server.reconnect.first_ms", L"500"}), kOk);

    // Nothing runs yet: check link fails.
    CHECK_EQ(cli(b, &out, {L"check", L"link"}), kFailed);

    std::string fa;
    std::string fb;
    {
        svc::Host ha(options(a));
        svc::Host hb(options(b));
        CHECK(ha.start().ok());
        CHECK(hb.start().ok());
        CHECK(wait_for([&] {
            return status_field(a, "links.0.state") == "up" && status_field(b, "links.0.state") == "up";
        }, 15000));
        fa = status_field(a, "fingerprint");
        fb = status_field(b, "fingerprint");
        CHECK_EQ(cli(b, &out, {L"check", L"link"}), kOk);
        CHECK(contains(out, "to-server"));
        CHECK_EQ(cli(b, &out, {L"check", L"link", L"--link", L"to-server"}), kOk);
        CHECK_EQ(cli(b, &out, {L"check", L"link", L"--link", L"nosuch"}), kFailed);
        hb.stop();
        ha.stop();
    }
    CHECK_EQ(fa.size(), 64u);
    CHECK_EQ(fb.size(), 64u);
    CHECK_EQ(cli(a, &out, {L"pair", L"list"}), kOk);
    CHECK(contains(out, fb));
    CHECK(contains(out, "1 authorised peer(s)"));
    CHECK_EQ(cli(b, &out, {L"pair", L"list"}), kOk);
    CHECK(contains(out, fa));
    CHECK(!contains(out, "waiting"));  // the token was used and removed
    // The pending-token file is gone with its last entry or holds none.
    // A stopped service: check link fails again (the status says stopped).
    CHECK_EQ(cli(b, &out, {L"check", L"link"}), kFailed);

    // Revoke node-b on node-a; the next connection is refused.
    CHECK_EQ(cli(a, &out, {L"pair", L"revoke", L"--fingerprint", spancom::from_utf8(fb)}), kOk);
    CHECK_EQ(cli(a, &out, {L"pair", L"list"}), kOk);
    CHECK(!contains(out, fb));
    {
        svc::Host ha(options(a));
        svc::Host hb(options(b));
        CHECK(ha.start().ok());
        CHECK(hb.start().ok());
        CHECK(!wait_for([&] { return status_field(b, "links.0.state") == "up"; }, 4000));
        hb.stop();
        ha.stop();
    }
}

TEST_CASE("cli.program_exit_codes") {
    // The real program returns the codes to the command prompt.
    DataRoot root;
    CHECK_EQ(run_exe(L"help"), kOk);
    CHECK_EQ(run_exe(L"nosuch"), kUsage);
    CHECK_EQ(run_exe(L"config validate --data \"" + root.path() + L"\""), kFailed);
    // Code 3 (a later package) was checked with "licence show" until WP-5.1
    // brought that command; it now answers 0 (changed with WP-5.1).
    CHECK_EQ(run_exe(L"licence show --data \"" + root.path() + L"\""), kOk);
    CHECK(spancom::test::write_config(root, sample("node-a")));
    CHECK_EQ(run_exe(L"config validate --data \"" + root.path() + L"\""), kOk);
    CHECK_EQ(run_exe(L"version"), kOk);
}

TEST_CASE("manual.cli_service_commands") {
    // WP-4.1 with administrator rights; run by tests/service/run-as-service.cmd.
    // The service commands of the real program against a test service.
    DataRoot root;
    CHECK(spancom::test::make_identity(root, "service-node").size() == 64);
    CHECK(spancom::test::write_config(root, spancom::test::listen_config("service-node",
                                                                         spancom::test::free_port(),
                                                                         std::string(64, 'a'))));
    const std::wstring data = L" --name SpanComTest --data \"" + root.path() + L"\"";
    run_exe(L"service remove --name SpanComTest");  // a left-over from an interrupted run
    CHECK_EQ(run_exe(L"service install" + data), kOk);
    CHECK_EQ(run_exe(L"service status --name SpanComTest"), kFailed);  // installed, stopped
    CHECK_EQ(run_exe(L"service start --name SpanComTest"), kOk);
    CHECK_EQ(run_exe(L"service status --name SpanComTest"), kOk);      // running
    CHECK_EQ(run_exe(L"service stop --name SpanComTest"), kOk);
    CHECK_EQ(run_exe(L"service status --name SpanComTest"), kFailed);
    CHECK_EQ(run_exe(L"service remove --name SpanComTest"), kOk);
    CHECK_EQ(run_exe(L"service status --name SpanComTest"), kFailed);  // not installed
}

TEST_CASE("cli.log_commands") {
    // WP-4.6 (Part 2, 7.2; ADR-0038): log tail and log trace.
    DataRoot root;
    std::string out;
    CHECK(spancom::test::write_config(root, sample("node-a")));
    CHECK_EQ(cli(root, &out, {L"log", L"tail"}), kFailed);  // no log yet
    CHECK(contains(out, "spancom.log"));
    CreateDirectoryW((root.path() + L"\\data").c_str(), nullptr);
    CreateDirectoryW((root.path() + L"\\data\\logs").c_str(), nullptr);
    std::string text;
    for (int i = 0; i < 60; ++i) text += "2026-12-12T10:00:00.000Z INFO    [    1] test: line " + std::to_string(i) + "\r\n";
    CHECK(spancom::test::write_all(root.path() + L"\\data\\logs\\spancom.log", text));
    CHECK_EQ(cli(root, &out, {L"log", L"tail", L"--lines", L"5"}), kOk);
    CHECK(contains(out, "line 59"));
    CHECK(contains(out, "line 55"));
    CHECK(!contains(out, "line 54"));
    CHECK_EQ(cli(root, &out, {L"log", L"tail"}), kOk);  // 50 by default
    CHECK(contains(out, "line 10"));
    CHECK(!contains(out, "line 9\r") && !contains(out, "line 9\n"));
    // The trace switch of an exposure.
    CHECK_EQ(cli(root, &out, {L"expose", L"add", L"--link", L"to-client", L"--server", L"Sim.A.1"}), kOk);
    CHECK_EQ(cli(root, &out, {L"log", L"trace", L"Sim.A.1", L"on"}), kOk);
    cfg::Config c = load(root);
    CHECK(c.exposures.size() == 1 && c.exposures[0].trace);
    CHECK_EQ(cli(root, &out, {L"log", L"trace", L"Sim.A.1", L"off", L"--link", L"to-client"}), kOk);
    c = load(root);
    CHECK(c.exposures.size() == 1 && !c.exposures[0].trace);
    CHECK_EQ(cli(root, &out, {L"log", L"trace", L"No.Such.1", L"on"}), kFailed);
    CHECK(contains(out, "No.Such.1"));
    CHECK_EQ(cli(root, &out, {L"log", L"trace", L"Sim.A.1", L"maybe"}), kUsage);
}

TEST_CASE("cli.check_dcom") {
    // WP-4.7: the findings are printed and the exit code matches them.
    DataRoot root;
    std::string out;
    const int code = cli(root, &out, {L"check", L"dcom", L"--days", L"3"});
    std::printf("%s", out.c_str());
    CHECK(code == kOk || code == kFailed);
    CHECK(contains(out, "DCOM"));
    CHECK(contains(out, "3 days"));
    CHECK_EQ(cli(root, &out, {L"check", L"dcom", L"--days", L"0"}), kUsage);
}

// ---------------------------------------------------------------- WP-4.9
// The test client (DGN-006, ADR-0041) against the project's test simulation
// server, standing in for the third-party simulators (WP-2.1).

namespace {

int run_program(const std::wstring& cmd_line) {
    std::wstring cmd = cmd_line;
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return -1;
    }
    CloseHandle(pi.hThread);
    WaitForSingleObject(pi.hProcess, 20000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    return static_cast<int>(code);
}

int opcsim(const wchar_t* arg) { return run_program(L"\"" + std::wstring(SPANCOM_OPCSIM_PATH) + L"\" " + arg); }

bool regsvr32(bool reg) {
    wchar_t dir[MAX_PATH] = {};
    if (GetSystemWow64DirectoryW(dir, MAX_PATH) == 0) GetSystemDirectoryW(dir, MAX_PATH);
    return run_program(L"\"" + std::wstring(dir) + L"\\regsvr32.exe\" /s " + (reg ? L"" : L"/u ") + L"\"" +
                       std::wstring(SPANCOM_OPCSIM32_PATH) + L"\"") == 0;
}

}  // namespace

TEST_CASE("cli.test_browse") {
    CHECK(opcsim(L"-regserver") == 0);
    DataRoot root;
    std::string out;
    CHECK_EQ(cli(root, &out, {L"test", L"browse", L"--server", L"SpanCOM.TestSim.1"}), kOk);
    CHECK(contains(out, "branch Static"));
    CHECK_EQ(cli(root, &out, {L"test", L"browse", L"--server", L"SpanCOM.TestSim.1", L"--branch", L"Static"}), kOk);
    CHECK(contains(out, "item Int4"));
    CHECK(contains(out, "Static.Int4"));
    CHECK_EQ(cli(root, &out, {L"test", L"browse", L"--server", L"SpanCOM.TestSim.1", L"--flat"}), kOk);
    CHECK(contains(out, "Static.Int4"));
    CHECK(contains(out, "Ramp.Int4"));
    CHECK_EQ(cli(root, &out, {L"test", L"browse", L"--server", L"No.Such.Server.1"}), kFailed);
    CHECK(contains(out, "No.Such.Server.1"));
    opcsim(L"-unregserver");
}

TEST_CASE("cli.test_read") {
    CHECK(opcsim(L"-regserver") == 0);
    DataRoot root;
    std::string out;
    CHECK_EQ(cli(root, &out, {L"test", L"read", L"--server", L"SpanCOM.TestSim.1", L"--items", L"Static.Int4"}), kOk);
    CHECK(contains(out, "Static.Int4 = 1234"));
    CHECK(contains(out, "VT_I4"));
    CHECK(contains(out, "good"));
    CHECK_EQ(cli(root, &out, {L"test", L"read", L"--server", L"SpanCOM.TestSim.1", L"--items",
                              L"Static.Int4,No.Such.Item", L"--cache"}),
             kFailed);
    CHECK(contains(out, "Static.Int4 = 1234"));
    CHECK(contains(out, "No.Such.Item"));
    CHECK(contains(out, "0xC0040007"));  // OPC_E_UNKNOWNITEMID
    opcsim(L"-unregserver");
}

TEST_CASE("cli.test_subscribe") {
    CHECK(opcsim(L"-regserver") == 0);
    DataRoot root;
    std::string out;
    CHECK_EQ(cli(root, &out, {L"test", L"subscribe", L"--server", L"SpanCOM.TestSim.1", L"--items", L"Ramp.Int4",
                              L"--rate", L"100", L"--seconds", L"2"}),
             kOk);
    // Lines "Ramp.Int4 = <n> ..." in rising order, at least 5 of them.
    std::vector<long> values;
    for (std::size_t at = out.find("Ramp.Int4 = "); at != std::string::npos; at = out.find("Ramp.Int4 = ", at + 1)) {
        values.push_back(std::atol(out.c_str() + at + 12));
    }
    std::printf("    changes received: %zu\n", values.size());
    CHECK(values.size() >= 5);
    for (std::size_t i = 1; i < values.size(); ++i) CHECK(values[i] > values[i - 1]);
    CHECK(contains(out, "change(s) in 2 s"));
    opcsim(L"-unregserver");
}

TEST_CASE("cli.test_write") {
    CHECK(opcsim(L"-regserver") == 0);
    // One reference held for the whole test, so that the test server stays
    // running between the commands; Shared.Int4 is the item whose value is
    // one for the whole server process (every other item is per connection).
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    CLSID clsid = {};
    Microsoft::WRL::ComPtr<IUnknown> held;
    if (SUCCEEDED(CLSIDFromProgID(L"SpanCOM.TestSim.1", &clsid))) {
        CHECK(SUCCEEDED(CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER, IID_IUnknown,
                                         reinterpret_cast<void**>(held.GetAddressOf()))));
    }
    CHECK(held);
    DataRoot root;
    std::string out;
    // Not enabled: nothing is written.
    CHECK_EQ(cli(root, &out, {L"test", L"write", L"--server", L"SpanCOM.TestSim.1", L"--item", L"Shared.Int4",
                              L"--value", L"77"}),
             kUsage);
    CHECK(contains(out, "--enable-write"));
    CHECK_EQ(cli(root, &out, {L"test", L"write", L"--server", L"SpanCOM.TestSim.1", L"--item", L"Shared.Int4",
                              L"--value", L"77", L"--enable-write"}),
             kOk);
    CHECK(contains(out, "written"));
    CHECK_EQ(cli(root, &out, {L"test", L"read", L"--server", L"SpanCOM.TestSim.1", L"--items", L"Shared.Int4"}), kOk);
    CHECK(contains(out, "Shared.Int4 = 77"));
    CHECK_EQ(cli(root, &out, {L"test", L"write", L"--server", L"SpanCOM.TestSim.1", L"--item", L"Shared.Int4",
                              L"--value", L"abc", L"--type", L"i4", L"--enable-write"}),
             kUsage);  // not a number
    held.Reset();
    if (SUCCEEDED(com)) CoUninitialize();
    opcsim(L"-unregserver");
}

TEST_CASE("cli.test_inproc32") {
    // The 32-bit in-process test server: loaded directly by the 32-bit build,
    // through the helper (WP-2.10) by the modern build.
    CHECK(regsvr32(true));
    SetEnvironmentVariableW(L"SPANCOM_COM32_HELPER", SPANCOM_COM32_HELPER_PATH);
    DataRoot root;
    std::string out;
    CHECK_EQ(cli(root, &out, {L"test", L"browse", L"--server", L"SpanCOM.TestSim32.1", L"--flat"}), kOk);
    CHECK(contains(out, "Static.Int4"));
    CHECK_EQ(cli(root, &out, {L"test", L"read", L"--server", L"SpanCOM.TestSim32.1", L"--items", L"Static.Int4"}), kOk);
    CHECK(contains(out, "Static.Int4 = 1234"));
    SetEnvironmentVariableW(L"SPANCOM_COM32_HELPER", nullptr);
    CHECK(regsvr32(false));
}

TEST_CASE("cli.licence_show_and_load") {
    // WP-5.1 (LIC-001, TC-601, ADR-0044 point 8): show without a licence;
    // a bad file is refused with the reason and nothing is installed; a good
    // one is installed and shown.
    DataRoot root;
    const std::string fp = spancom::test::make_identity(root, "node-a");
    CHECK(spancom::test::write_config(root, sample("node-a")));
    std::string out;
    CHECK_EQ(cli(root, &out, {L"licence", L"show"}), kOk);
    CHECK(contains(out, "no licence"));
    CHECK(contains(out, "trial"));
    CHECK(contains(out, fp));  // the fingerprint to order a licence with
    const std::string peer(64, 'b');
    const std::string good = spancom::test::test_licence({fp, peer});
    if (good.empty()) {
        std::printf("    this build trusts another licence key: nothing more to check\n");
        return;
    }
    CHECK(contains(out, "test licence key: not for release"));
    const std::wstring file = root.path() + L"\\order.lic";
    const std::wstring installed = root.path() + L"\\licence.lic";
    std::string altered = good;
    altered.replace(altered.find("Example plant"), 13, "Example plbnt");
    CHECK(spancom::test::write_all(file, altered));
    CHECK_EQ(cli(root, &out, {L"licence", L"load", file}), kFailed);
    CHECK(contains(out, "the signature does not match"));
    CHECK(!spancom::test::exists(installed));
    CHECK(spancom::test::write_all(file, spancom::test::test_licence({std::string(64, 'c'), peer})));
    CHECK_EQ(cli(root, &out, {L"licence", L"load", file}), kFailed);
    CHECK(contains(out, "other nodes"));
    CHECK(spancom::test::write_all(file, spancom::test::test_licence({fp}, "DA", "2020-01-31", "2019-01-01")));
    CHECK_EQ(cli(root, &out, {L"licence", L"load", file}), kFailed);
    CHECK(contains(out, "the licence expired on 2020-01-31"));
    CHECK(!spancom::test::exists(installed));
    CHECK(spancom::test::write_all(file, good));
    CHECK_EQ(cli(root, &out, {L"licence", L"load", file}), kOk);
    CHECK(contains(out, "installed"));
    CHECK(spancom::test::read_all(installed) == good);
    CHECK_EQ(cli(root, &out, {L"licence", L"show"}), kOk);
    CHECK(contains(out, "Example plant"));
    CHECK(contains(out, "L-TEST-1"));
    CHECK(contains(out, "DA"));
    CHECK(contains(out, peer));
    CHECK(contains(out, "2099-12-31"));
    CHECK_EQ(cli(root, &out, {L"licence", L"load", root.path() + L"\\missing.lic"}), kFailed);
}
