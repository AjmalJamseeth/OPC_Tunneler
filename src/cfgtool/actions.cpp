// Configuration tool, action layer (M-13, WP-4.2; CFG-002; Part 2, 7.1).
#include "cfgtool/actions.h"

#include <windows.h>

#include <string>
#include <vector>

#include "cli/cli.h"
#include "core/config_store.h"
#include "core/json.h"
#include "core/log.h"
#include "core/text.h"
#include "licence/licence.h"
#include "security/pairing.h"
#include "service/host.h"
#include "service/service_control.h"

namespace spancom {
namespace cfgtool {

// ---------------------------------------------------------------- quoting

std::wstring quote_arg(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\"") == std::wstring::npos) {
        return arg;
    }
    // The rules of CommandLineToArgvW: backslashes are literal unless they
    // come before a quote; there they are doubled, and the quote escaped.
    std::wstring q = L"\"";
    std::size_t slashes = 0;
    for (wchar_t ch : arg) {
        if (ch == L'\\') {
            ++slashes;
            continue;
        }
        if (ch == L'"') {
            q.append(slashes * 2 + 1, L'\\');
            q.push_back(L'"');
        } else {
            q.append(slashes, L'\\');
            q.push_back(ch);
        }
        slashes = 0;
    }
    q.append(slashes * 2, L'\\');  // before the closing quote
    q.push_back(L'"');
    return q;
}

std::wstring command_text(const Words& words) {
    std::wstring t = L"spancom";
    for (const std::wstring& w : words) {
        t += L" " + quote_arg(w);
    }
    return t;
}

Words with_data(Words words, const std::wstring& root) {
    if (!root.empty()) {
        words.push_back(L"--data");
        words.push_back(root);
    }
    return words;
}

// ---------------------------------------------------------------- actions

namespace {

std::wstring w(const std::string& s) { return from_utf8(s); }

std::string join(const std::vector<std::string>& list) {
    std::string s;
    for (const std::string& p : list) {
        s += (s.empty() ? "" : ",") + p;
    }
    return s;
}

}  // namespace

Words config_set(const std::string& field, const std::string& value) {
    return {L"config", L"set", w(field), w(value)};
}

Words service_action(const std::wstring& verb, const std::wstring& service_name) {
    Words words = {L"service", verb};
    if (!service_name.empty()) {
        words.push_back(L"--name");
        words.push_back(service_name);
    }
    return words;
}

Words pair_export(const std::string& link, const std::string& address, unsigned hours,
                  const std::wstring& file) {
    return {L"pair", L"export", L"--link", w(link), L"--address", w(address),
            L"--file", file, L"--hours", std::to_wstring(hours)};
}

Words pair_import(const std::wstring& file, const std::string& link) {
    Words words = {L"pair", L"import", L"--file", file};
    if (!link.empty()) {
        words.push_back(L"--link");
        words.push_back(w(link));
    }
    return words;
}

Words pair_revoke(const std::string& fingerprint) {
    return {L"pair", L"revoke", L"--fingerprint", w(fingerprint)};
}

Words expose_add(const std::string& link, const std::string& server, bool read_write,
                 unsigned buffer_mb) {
    Words words = {L"expose", L"add", L"--link", w(link), L"--server", w(server)};
    if (read_write) {
        words.push_back(L"--read-write");
    }
    if (buffer_mb != 0) {
        words.push_back(L"--buffer-mb");
        words.push_back(std::to_wstring(buffer_mb));
    }
    return words;
}

Words expose_remove(const std::string& link, const std::string& server) {
    return {L"expose", L"remove", L"--link", w(link), L"--server", w(server)};
}

Words expose_rule(const std::string& link, const std::string& server, const std::string& kind,
                  const std::string& action, const std::string& pattern) {
    Words words = {L"expose", L"rule", L"--link", w(link), L"--server", w(server), L"--kind", w(kind)};
    if (action == "clear") {
        words.push_back(L"--clear");
    } else {
        words.push_back(L"--" + w(action));
        words.push_back(w(pattern));
    }
    return words;
}

Words remote_add(const std::string& link, const std::string& server, const std::string& local_progid) {
    Words words = {L"remote", L"add", L"--link", w(link), L"--server", w(server)};
    if (!local_progid.empty()) {
        words.push_back(L"--progid");
        words.push_back(w(local_progid));
    }
    return words;
}

Words remote_remove(const std::string& link, const std::string& server) {
    return {L"remote", L"remove", L"--link", w(link), L"--server", w(server)};
}

std::vector<Words> link_changes(const config::Link& b, const config::Link& a) {
    std::vector<Words> out;
    const std::string p = "links." + b.name + ".";
    auto num = [&](const char* field, std::uint64_t before, std::uint64_t after) {
        if (before != after) out.push_back(config_set(p + field, std::to_string(after)));
    };
    auto text = [&](const char* field, const std::string& before, const std::string& after) {
        if (before != after) out.push_back(config_set(p + field, after));
    };
    text("address", b.address, a.address);
    num("port", b.port, a.port);
    text("peer_fingerprint", b.peer_fingerprint, a.peer_fingerprint);
    text("allow", join(b.allow), join(a.allow));
    num("keepalive_ms", b.keepalive_ms, a.keepalive_ms);
    num("missed", b.missed, a.missed);
    num("call_timeout_ms", b.call_timeout_ms, a.call_timeout_ms);
    num("reconnect.first_ms", b.reconnect.first_ms, a.reconnect.first_ms);
    num("reconnect.max_ms", b.reconnect.max_ms, a.reconnect.max_ms);
    if (b.compression != a.compression) {
        out.push_back(config_set(p + "compression", a.compression ? "true" : "false"));
    }
    return out;
}

Words check_preflight() { return {L"check", L"preflight"}; }
Words check_dcom() { return {L"check", L"dcom"}; }
Words support_bundle() { return {L"support", L"bundle"}; }
Words log_trace(const std::string& server, bool on) { return {L"log", L"trace", w(server), on ? L"on" : L"off"}; }

namespace {
Words with_link(Words words, const std::string& link) {
    if (!link.empty()) {
        words.push_back(L"--link");
        words.push_back(from_utf8(link));
    }
    return words;
}
}  // namespace

Words check_firewall(const std::string& link) { return with_link({L"check", L"firewall"}, link); }
Words service_firewall(const std::string& link) { return with_link({L"service", L"firewall"}, link); }
Words check_link(const std::string& link) { return with_link({L"check", L"link"}, link); }
Words licence_load(const std::wstring& file) { return {L"licence", L"load", file}; }

bool pairing_summary(const std::wstring& file, std::vector<Row>* rows, std::string* reason) {
    rows->clear();
    Result<std::string> text = config::read_file(file, security::kMaxPairingFileBytes);
    if (!text.ok()) {
        *reason = text.error().to_string();
        return false;
    }
    security::PairingFile pf;
    if (!security::read_pairing_file(text.value(), current_time_utc(), &pf, reason)) {
        return false;
    }
    rows->push_back({"Peer", pf.node_name});
    rows->push_back({"Address", pf.address});
    rows->push_back({"Port", std::to_string(pf.port)});
    rows->push_back({"Fingerprint", pf.fingerprint});
    rows->push_back({"Valid until", security::format_utc(pf.expires_utc)});
    rows->push_back({"Suggested link", pf.link});
    return true;
}

Outcome run(const Words& words, const std::wstring& root) {
    Outcome o;
    const Words full = with_data(words, root);
    o.command = command_text(full);
    o.code = cli::run(full, &o.output);
    return o;
}

// --------------------------------------------------------------- overview

namespace {

const std::uint64_t kStaleHundredNs = 10ull * 1000ull * 10000ull;  // 10 s

std::string field(const json::Value& o, const char* key) {
    const json::Value* v = o.find(key);
    return v != nullptr && v->is_string() ? v->as_string() : std::string();
}

}  // namespace

std::vector<Row> overview(const std::wstring& root_in, const std::wstring& service_name) {
    const std::wstring root = root_in.empty() ? service::Host::default_data_root() : root_in;
    std::vector<Row> rows;
    const std::wstring path = root + L"\\config.json";
    config::Config cfg;
    bool have = false;
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        rows.push_back({"Configuration", to_utf8(path) + " is missing: start with Role and service"});
    } else {
        Result<std::string> text = config::read_file(path, 4u * 1024u * 1024u);
        config::ConfigError ce;
        if (!text.ok()) {
            rows.push_back({"Configuration", "cannot be read: " + text.error().to_string()});
        } else if (!config::parse(text.value(), &cfg, &ce)) {
            rows.push_back({"Configuration", "refused: " + ce.to_string() +
                                                 " (fix the file; the service keeps its last good one)"});
        } else {
            have = true;
            rows.push_back({"Configuration", to_utf8(path)});
        }
    }
    if (have) {
        rows.push_back({"Node", cfg.node_name});
        rows.push_back({"Role", config::role_name(cfg.role)});
    }
    Result<service::ServiceState> st = service::query_service(service_name);
    rows.push_back({"Service", to_utf8(service_name) + ": " +
                                   (st.ok() ? service::service_state_name(st.value())
                                            : "unknown (" + st.error().to_string() + ")")});
    if (!have) {
        return rows;
    }
    // Live link states from the service's status file, when it is fresh.
    json::Value status;
    bool live = false;
    {
        Result<std::string> text = config::read_file(root + L"\\data\\status.json", 4u * 1024u * 1024u);
        json::ParseError pe;
        if (text.ok() && json::parse(text.value(), &status, &pe) && status.is_object() &&
            field(status, "state") == "running") {
            const json::Value* at = status.find("written_utc");
            live = at != nullptr && at->is_integer() &&
                   static_cast<std::uint64_t>(at->as_integer()) + kStaleHundredNs >= current_time_utc();
        }
    }
    for (const config::Link& l : cfg.links) {
        std::string value = l.name + " (" + config::link_mode_name(l.mode) +
                            (l.address.empty() ? std::string() : " " + l.address) + ", port " +
                            std::to_string(config::effective_port(l)) + "): ";
        const json::Value* found = nullptr;
        const json::Value* links = live ? status.find("links") : nullptr;
        if (links != nullptr && links->is_array()) {
            for (const json::Value& s : links->elements()) {
                if (field(s, "name") == l.name) found = &s;
            }
        }
        if (found == nullptr) {
            value += "not running";
        } else {
            const std::string state = field(*found, "state");
            value += state;
            if (!field(*found, "peer_node").empty()) value += ", peer " + field(*found, "peer_node");
            if (state != "up" && !field(*found, "last_error").empty()) {
                value += ", last error: " + field(*found, "last_error");
            }
        }
        rows.push_back({"Link", value});
    }
    for (const config::Exposure& x : cfg.exposures) {
        std::string value = x.server + " on " + x.link + ", " + (x.read_only ? "read-only" : "read-write");
        if (x.buffer.enabled) value += ", buffer " + std::to_string(x.buffer.max_mb) + " MiB";
        if (x.has_rules) value += ", item rules";
        if (x.trace) value += ", trace on";  // WP-4.6
        rows.push_back({"Exposure", value});
    }
    for (const config::Remote& r : cfg.remotes) {
        rows.push_back({"Remote", r.server + " on " + r.link + ", shown here as " + r.local_progid});
    }
    // WP-4.4 (ADR-0036): what the running service could not take over.
    if (live) {
        const json::Value* waiting = status.find("restart_needed");
        if (waiting != nullptr && waiting->is_array() && !waiting->elements().empty()) {
            std::string names;
            for (const json::Value& w : waiting->elements()) {
                if (!w.is_string()) continue;
                if (!names.empty()) names += ", ";
                names += w.as_string();
            }
            rows.push_back({"Restart needed", names + ": saved, not yet in force; restart the service to apply"});
        }
        const std::string refused = field(status, "config_error");
        if (!refused.empty()) {
            rows.push_back({"Running configuration",
                            "the saved file was refused; the service runs on with the previous one: " + refused});
        }
    }
    rows.push_back({"Licence", licence::summary_text(root)});  // WP-5.1
    return rows;
}

std::vector<Row> licence_rows(const std::wstring& root_in) {
    const std::wstring root = root_in.empty() ? service::Host::default_data_root() : root_in;
    std::vector<Row> rows;
    // "Label:   value" lines of "spancom licence show" (one source for both).
    for (const std::string& line : licence::report_lines(root)) {
        const std::size_t colon = line.find(':');
        if (colon == std::string::npos) {
            rows.push_back({"", line});
            continue;
        }
        std::size_t v = colon + 1;
        while (v < line.size() && line[v] == ' ') ++v;
        rows.push_back({line.substr(0, colon), line.substr(v)});
    }
    return rows;
}

std::vector<Row> monitor(const std::wstring& root_in) {
    const std::wstring root = root_in.empty() ? service::Host::default_data_root() : root_in;
    std::vector<Row> rows;
    // The service's status file, written every second (ADR-0042).
    json::Value status;
    bool have_status = false;
    std::uint64_t written = 0;
    {
        Result<std::string> text = config::read_file(root + L"\\data\\status.json", 4u * 1024u * 1024u);
        json::ParseError pe;
        if (text.ok() && json::parse(text.value(), &status, &pe) && status.is_object()) {
            have_status = true;
            const json::Value* at = status.find("written_utc");
            if (at != nullptr && at->is_integer()) written = static_cast<std::uint64_t>(at->as_integer());
        }
    }
    const std::uint64_t now = current_time_utc();
    const bool live = have_status && field(status, "state") == "running" && written + kStaleHundredNs >= now;
    auto num = [](const json::Value& o, const char* key, std::int64_t* out) {
        const json::Value* v = o.find(key);
        if (v == nullptr || !v->is_integer()) return false;
        *out = v->as_integer();
        return true;
    };
    if (!live) {
        std::string why = "not running";
        if (have_status && written != 0 && now > written) {
            why += " (the status is " + std::to_string((now - written) / 10000000ull) + " s old)";
        }
        rows.push_back({"Service", why});
    } else {
        rows.push_back({"Service", "running"});
        const json::Value* links = status.find("links");
        for (std::size_t i = 0; links != nullptr && links->is_array() && i < links->elements().size(); ++i) {
            const json::Value& l = links->elements()[i];
            const std::string name = field(l, "name");
            std::string value = name + ": " + field(l, "state");
            if (!field(l, "peer_node").empty()) value += ", peer " + field(l, "peer_node");
            std::int64_t n = 0;
            if (num(l, "rtt_ms", &n) && n >= 0) value += ", round trip " + std::to_string(n) + " ms";
            if (num(l, "reconnects", &n)) value += ", reconnects " + std::to_string(n);
            if (num(l, "queue_bytes", &n)) value += ", waiting " + std::to_string(n) + " bytes";
            if (num(l, "up_time_s", &n) && n > 0) value += ", up " + std::to_string(n) + " s";
            if (field(l, "state") != "up" && !field(l, "last_error").empty()) {
                value += ", last error: " + field(l, "last_error");
            }
            rows.push_back({"Link", value});
            std::int64_t sessions = 0;
            std::int64_t groups = 0;
            std::int64_t items = 0;
            std::int64_t rate = 0;
            if (num(l, "sessions", &sessions) && num(l, "groups", &groups) && num(l, "items", &items) &&
                num(l, "update_rate", &rate)) {
                rows.push_back({"Local clients", name + ": " + std::to_string(sessions) + " session(s), " +
                                                     std::to_string(groups) + " group(s), " + std::to_string(items) +
                                                     " item(s), " + std::to_string(rate) + " change(s)/s"});
            }
            std::int64_t parked = 0;
            std::int64_t buffered = 0;
            if (num(l, "peer_sessions", &sessions) && num(l, "parked", &parked) && num(l, "buffered", &buffered)) {
                rows.push_back({"Peer sessions", name + ": " + std::to_string(sessions) + " session(s), " +
                                                     std::to_string(parked) + " parked, " + std::to_string(buffered) +
                                                     " buffered value(s)"});
            }
        }
    }
    // The trace switch of each exposure, from the configuration (WP-4.6).
    Result<std::string> text = config::read_file(root + L"\\config.json", 4u * 1024u * 1024u);
    config::Config cfg;
    config::ConfigError ce;
    if (text.ok() && config::parse(text.value(), &cfg, &ce)) {
        for (const config::Exposure& x : cfg.exposures) {
            rows.push_back({"Trace", x.server + " on " + x.link + ": " + (x.trace ? "on" : "off")});
        }
    }
    return rows;
}

}  // namespace cfgtool
}  // namespace spancom
