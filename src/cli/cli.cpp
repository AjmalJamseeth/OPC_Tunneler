// Command line (M-12, WP-4.1; CFG-003, CFG-009; Part 2, 7.2; ADR-0033).
#include "cli/cli.h"

#include <windows.h>
#include <objbase.h>
#include <sddl.h>

#include <cstdio>
#include <cwchar>
#include <memory>
#include <string>
#include <vector>

#include "cli/cli_internal.h"
#include "core/config_store.h"
#include "core/json.h"
#include "core/log.h"
#include "core/text.h"
#include "core/version.h"
#include "diag/dcom_check.h"
#include "diag/support_bundle.h"
#include "diag/preflight.h"
#include "discovery/discovery.h"
#include "security/secret_store.h"
#include "service/host.h"
#include "service/service_control.h"

namespace spancom {
namespace cli {

// ------------------------------------------------------------------ helpers

void Command::say(const std::string& line) const {
    out->append(line);
    out->push_back('\n');
}

std::wstring Command::opt(const wchar_t* option) const {
    const auto it = options.find(option);
    return it == options.end() ? std::wstring() : it->second;
}

std::string Command::opt_utf8(const wchar_t* option) const { return to_utf8(opt(option)); }

int fail(const Command& c, const Error& e) {
    c.say("failed: " + e.to_string());
    return kExitFailed;
}

int fail(const Command& c, const std::string& reason) {
    c.say("failed: " + reason);
    return kExitFailed;
}

Error load_config(const Command& c, config::Config* out) {
    const std::string path = to_utf8(c.config_path());
    if (GetFileAttributesW(c.config_path().c_str()) == INVALID_FILE_ATTRIBUTES) {
        return Error(ErrorCode::not_found, "there is no configuration: " + path + " is missing");
    }
    Result<std::string> text = config::read_file(c.config_path(), 4u * 1024u * 1024u);
    if (!text.ok()) {
        return Error(text.error().code(), path + ": " + text.error().to_string());
    }
    config::ConfigError ce;
    if (!config::parse(text.value(), out, &ce)) {
        return Error(ErrorCode::validation_error, path + ": " + ce.to_string());
    }
    return Error::success();
}

Error save_config(const Command& c, const config::Config& config) {
    config::ConfigError ce;
    if (!config::validate(config, &ce)) {
        // Positions mean nothing for a change made here: the field and reason.
        return Error(ErrorCode::validation_error,
                     (ce.path.empty() ? std::string() : ce.path + ": ") + ce.reason);
    }
    config::Store store(c.config_path());
    const Error e = store.save(config);
    if (!e.ok()) {
        return e;
    }
    restart_note(c);
    return Error::success();
}

void restart_note(const Command& c) {
    Result<service::ServiceState> st = service::query_service(c.service_name);
    if (st.ok() && st.value() == service::ServiceState::running) {
        c.say("note: the service " + to_utf8(c.service_name) +
              " is running; it uses this change after a restart (spancom service stop, then "
              "spancom service start)");
    }
}

bool parse_number(const std::wstring& text, std::uint64_t max, std::uint64_t* out) {
    if (text.empty() || text.size() > 19) {
        return false;
    }
    std::uint64_t v = 0;
    for (wchar_t ch : text) {
        if (ch < L'0' || ch > L'9') {
            return false;
        }
        v = v * 10 + static_cast<std::uint64_t>(ch - L'0');
    }
    if (v > max) {
        return false;
    }
    *out = v;
    return true;
}

Result<std::string> secret_reader_sid(const config::Config& config) {
    if (config.service_account.empty()) {
        return security::current_account_sid();
    }
    const std::wstring account = from_utf8(config.service_account);
    DWORD sid_size = 0;
    DWORD domain_size = 0;
    SID_NAME_USE use = SidTypeUnknown;
    LookupAccountNameW(nullptr, account.c_str(), nullptr, &sid_size, nullptr, &domain_size, &use);
    if (sid_size == 0) {
        return last_os_error(ErrorCode::not_found,
                             "the service account \"" + config.service_account + "\" is not known");
    }
    std::vector<unsigned char> sid(sid_size);
    std::vector<wchar_t> domain(domain_size + 1);
    if (!LookupAccountNameW(nullptr, account.c_str(), sid.data(), &sid_size, domain.data(),
                            &domain_size, &use)) {
        return last_os_error(ErrorCode::not_found,
                             "the service account \"" + config.service_account + "\" is not known");
    }
    wchar_t* text = nullptr;
    if (!ConvertSidToStringSidW(sid.data(), &text) || text == nullptr) {
        return last_os_error(ErrorCode::internal, "cannot convert the account's SID");
    }
    const std::string result = to_utf8(text);
    LocalFree(text);
    return result;
}

namespace {

// ------------------------------------------------------------------- usage

struct Group {
    const char* name;
    const char* usage;
};

const Group kGroups[] = {
    {"service",
     "  spancom service install [--account <name> [--password <pw>]] [--name <service>]\n"
     "  spancom service remove|start|stop|status [--name <service>]\n"
     "  spancom service firewall [--link <link>]   (adds the inbound rule; administrator)\n"},
    {"config",
     "  spancom config show\n"
     "  spancom config validate [--file <file>]\n"
     "  spancom config export --file <file>\n"
     "  spancom config import --file <file>\n"
     "  spancom config set <field> <value>\n"
     "      fields: node.name, node.role, service.account, service.log_level,\n"
     "              links.<link>.<field> (also reconnect.first_ms, reconnect.max_ms;\n"
     "              allow as a comma-separated list)\n"},
    {"pair",
     "  spancom pair export --link <link> --address <host> --file <file> [--hours <1-720>]\n"
     "  spancom pair import --file <file> [--link <link>]\n"
     "  spancom pair list\n"
     "  spancom pair revoke --fingerprint <fingerprint>\n"},
    {"expose",
     "  spancom expose list\n"
     "  spancom expose add --link <link> --server <progid> [--read-write] [--buffer-mb <n>]\n"
     "  spancom expose remove --link <link> --server <progid>\n"
     "  spancom expose rule --link <link> --server <progid> --kind browse|read|write\n"
     "                      (--add <pattern> | --remove <pattern> | --clear)\n"},
    {"remote",
     "  spancom remote list\n"
     "  spancom remote add --link <link> --server <progid> [--progid <local progid>]\n"
     "  spancom remote remove --link <link> --server <progid>\n"},
    {"check",
     "  spancom check link [--link <link>]\n"
     "  spancom check preflight\n"
     "  spancom check firewall [--link <link>]\n"
     "  spancom check dcom [--days <1-365>] (DCOM hardening refusals in the System log; 7 days by default)\n"},
    {"test",
     "  spancom test servers\n"
     "  spancom test browse --server <progid> [--branch <a.b>] [--flat]\n"
     "  spancom test read --server <progid> --items <id>[,<id>...] [--cache]\n"
     "  spancom test subscribe --server <progid> --items <id>[,...] [--rate <ms>] [--seconds <n>]\n"
     "  spancom test write --server <progid> --item <id> --value <v> [--type i4|r8|bool|string] --enable-write\n"},
    {"log",
     "  spancom log tail [--lines <n>]     (the last lines of the service log; 50 by default)\n"
     "  spancom log trace <progid> on|off [--link <link>]\n"
     "                                     (the protocol trace of an exposure; applies while running)\n"},
    {"support",
     "  spancom support bundle [--file <zip>]  (configuration, logs, versions and checks; never keys or tokens)\n"},
    {"licence",
     "  spancom licence show               (the licence, this node's fingerprint, the trial time left)\n"
     "  spancom licence load <file>        (checked against this node first; a bad file is refused)\n"},
};

const char* const kCommon =
    "\n"
    "Every command also takes --data <folder> (default: the service's data folder).\n"
    "Exit codes: 0 done, 1 failed, 2 wrong command line, 3 comes with a later work package.\n";

const Group* find_group(const std::wstring& name) {
    for (const Group& g : kGroups) {
        if (from_utf8(g.name) == name) {
            return &g;
        }
    }
    return nullptr;
}

int usage(std::string* out, const std::wstring& group, const std::string& problem) {
    if (!problem.empty()) {
        out->append(problem + "\n");
    }
    out->append("usage:\n");
    const Group* g = find_group(group);
    if (g != nullptr) {
        out->append(g->usage);
    } else {
        out->append("  spancom version\n  spancom console [--data <folder>] [--trial-seconds <n>]\n");
        for (const Group& each : kGroups) {
            out->append(each.usage);
        }
        out->append("  spancom help [<group>]\n");
    }
    out->append(kCommon);
    return kExitUsage;
}

// ------------------------------------------------------- command table

struct Spec {
    const wchar_t* group;
    const wchar_t* sub;
    std::vector<const wchar_t*> required;
    std::vector<const wchar_t*> optional;
    std::vector<const wchar_t*> flags;
    std::size_t positional;
    const char* later;  // the work package that brings it; nullptr when present
};

const std::vector<Spec>& specs() {
    static const std::vector<Spec> s = {
        {L"service", L"install", {}, {L"--account", L"--password"}, {}, 0, nullptr},
        {L"service", L"remove", {}, {}, {}, 0, nullptr},
        {L"service", L"start", {}, {}, {}, 0, nullptr},
        {L"service", L"stop", {}, {}, {}, 0, nullptr},
        {L"service", L"status", {}, {}, {}, 0, nullptr},
        {L"service", L"firewall", {}, {L"--link"}, {}, 0, nullptr},
        {L"config", L"show", {}, {}, {}, 0, nullptr},
        {L"config", L"validate", {}, {L"--file"}, {}, 0, nullptr},
        {L"config", L"export", {L"--file"}, {}, {}, 0, nullptr},
        {L"config", L"import", {L"--file"}, {}, {}, 0, nullptr},
        {L"config", L"set", {}, {}, {}, 2, nullptr},
        {L"pair", L"export", {L"--link", L"--address", L"--file"}, {L"--hours"}, {}, 0, nullptr},
        {L"pair", L"import", {L"--file"}, {L"--link"}, {}, 0, nullptr},
        {L"pair", L"list", {}, {}, {}, 0, nullptr},
        {L"pair", L"revoke", {L"--fingerprint"}, {}, {}, 0, nullptr},
        {L"expose", L"list", {}, {}, {}, 0, nullptr},
        {L"expose", L"add", {L"--link", L"--server"}, {L"--buffer-mb"}, {L"--read-write"}, 0, nullptr},
        {L"expose", L"remove", {L"--link", L"--server"}, {}, {}, 0, nullptr},
        {L"expose", L"rule", {L"--link", L"--server", L"--kind"}, {L"--add", L"--remove"}, {L"--clear"}, 0,
         nullptr},
        {L"remote", L"list", {}, {}, {}, 0, nullptr},
        {L"remote", L"add", {L"--link", L"--server"}, {L"--progid"}, {}, 0, nullptr},
        {L"remote", L"remove", {L"--link", L"--server"}, {}, {}, 0, nullptr},
        {L"check", L"link", {}, {L"--link"}, {}, 0, nullptr},
        {L"check", L"preflight", {}, {}, {}, 0, nullptr},
        {L"check", L"firewall", {}, {L"--link"}, {}, 0, nullptr},
        {L"check", L"dcom", {}, {L"--days"}, {}, 0, nullptr},
        {L"test", L"servers", {}, {}, {}, 0, nullptr},
        {L"test", L"browse", {L"--server"}, {L"--branch"}, {L"--flat"}, 0, nullptr},
        {L"test", L"read", {L"--server", L"--items"}, {}, {L"--cache"}, 0, nullptr},
        {L"test", L"subscribe", {L"--server", L"--items"}, {L"--rate", L"--seconds"}, {}, 0, nullptr},
        {L"test", L"write", {L"--server", L"--item", L"--value"}, {L"--type"}, {L"--enable-write"}, 0, nullptr},
        {L"log", L"tail", {}, {L"--lines"}, {}, 0, nullptr},
        {L"log", L"trace", {}, {L"--link"}, {}, 2, nullptr},
        {L"support", L"bundle", {}, {L"--file"}, {}, 0, nullptr},
        {L"licence", L"show", {}, {}, {}, 0, nullptr},
        {L"licence", L"load", {}, {}, {}, 1, nullptr},
    };
    return s;
}

const Spec* find_spec(const std::wstring& group, const std::wstring& sub) {
    for (const Spec& s : specs()) {
        if (group == s.group && sub == s.sub) {
            return &s;
        }
    }
    return nullptr;
}

bool listed(const std::vector<const wchar_t*>& list, const std::wstring& name) {
    for (const wchar_t* n : list) {
        if (name == n) {
            return true;
        }
    }
    return false;
}

// The older single words (WP-2.11, WP-2.7), kept as synonyms (ADR-0033).
std::vector<std::wstring> synonyms(const std::vector<std::wstring>& args) {
    if (args.empty()) {
        return args;
    }
    std::vector<std::wstring> a = args;
    if (a[0] == L"install") {
        a[0] = L"install";
        a.insert(a.begin(), L"service");
    } else if (a[0] == L"uninstall") {
        a[0] = L"remove";
        a.insert(a.begin(), L"service");
    } else if (a[0] == L"servers") {
        a[0] = L"servers";
        a.insert(a.begin(), L"test");
    }
    return a;
}

// ------------------------------------------------------------- service

int cmd_service(const Command& c) {
    if (c.sub == L"install") {
        if (c.has(L"--password") && !c.has(L"--account")) {
            return usage(c.out, c.group, "--password needs --account");
        }
        const std::wstring data = c.has(L"--data") ? c.opt(L"--data") : std::wstring();
        const Error e = service::install_service(c.service_name, data, c.opt(L"--account"),
                                                 c.opt(L"--password"));
        if (!e.ok()) {
            return fail(c, e);
        }
        c.say("installed: " + to_utf8(c.service_name));
        return kExitOk;
    }
    if (c.sub == L"remove") {
        const Error e = service::uninstall_service(c.service_name);
        if (!e.ok()) {
            return fail(c, e);
        }
        c.say("removed: " + to_utf8(c.service_name));
        // The OPC servers the service registered for the computer (WP-5.2):
        // without the service nothing can start them.
        const Error r = service::remove_recorded_registrations(c.root, true);
        c.say(r.ok() ? std::string("OPC server registrations of the service: removed")
                     : "OPC server registrations of the service: " + r.to_string());
        return kExitOk;
    }
    if (c.sub == L"start" || c.sub == L"stop") {
        const bool start = c.sub == L"start";
        const Error e = start ? service::start_service(c.service_name, 30000)
                              : service::stop_service(c.service_name, 30000);
        if (!e.ok()) {
            return fail(c, e);
        }
        c.say(to_utf8(c.service_name) + (start ? ": running" : ": stopped"));
        return kExitOk;
    }
    // status
    Result<service::ServiceState> st = service::query_service(c.service_name);
    if (!st.ok()) {
        return fail(c, st.error());
    }
    c.say(to_utf8(c.service_name) + ": " + service::service_state_name(st.value()));
    return st.value() == service::ServiceState::running ? kExitOk : kExitFailed;
}

// -------------------------------------------------------------- config

std::vector<std::string> split_list(const std::string& text) {
    std::vector<std::string> parts;
    std::string cur;
    auto flush = [&] {
        const std::size_t b = cur.find_first_not_of(' ');
        const std::size_t e = cur.find_last_not_of(' ');
        if (b != std::string::npos) {
            parts.push_back(cur.substr(b, e - b + 1));
        }
        cur.clear();
    };
    for (char ch : text) {
        if (ch == ',') {
            flush();
        } else {
            cur.push_back(ch);
        }
    }
    flush();
    return parts;
}

// Sets one field of the configuration document from text, by the field's
// present type.
bool set_value(json::Value* target, const std::string& field, const std::string& text,
               std::string* reason) {
    switch (target->type()) {
    case json::Type::string:
        *target = json::Value::make_string(text);
        return true;
    case json::Type::boolean:
        if (text != "true" && text != "false") {
            *reason = field + ": must be true or false";
            return false;
        }
        *target = json::Value::make_bool(text == "true");
        return true;
    case json::Type::number: {
        std::uint64_t v = 0;
        if (!parse_number(from_utf8(text), 0x7FFFFFFFFFFFFFFFull, &v)) {
            *reason = field + ": must be a whole number (found \"" + text + "\")";
            return false;
        }
        *target = json::Value::make_integer(static_cast<std::int64_t>(v));
        return true;
    }
    case json::Type::array: {
        json::Value a = json::Value::make_array();
        for (const std::string& p : split_list(text)) {
            a.push_back(json::Value::make_string(p));
        }
        *target = a;
        return true;
    }
    default:
        *reason = field + ": name a field inside it";
        return false;
    }
}

int cmd_config_set(const Command& c) {
    config::Config current;
    Error e = load_config(c, &current);
    if (!e.ok()) {
        return fail(c, e);
    }
    const std::string field = to_utf8(c.positional[0]);
    const std::string value = to_utf8(c.positional[1]);
    // The document with every field written, so that every field can be set.
    json::Value doc;
    json::ParseError pe;
    if (!json::parse(config::to_json(current), &doc, &pe)) {
        return fail(c, "internal: the configuration cannot be read back (" + pe.reason + ")");
    }
    json::Value* target = nullptr;
    std::string inner;  // the field inside a link
    if (field.compare(0, 6, "links.") == 0) {
        const std::string rest = field.substr(6);
        json::Value* links = nullptr;
        for (json::Member& m : doc.members()) {
            if (m.first == "links") links = &m.second;
        }
        json::Value* link = nullptr;
        if (links != nullptr) {
            for (json::Value& l : links->elements()) {
                const json::Value* n = l.find("name");
                if (n != nullptr && n->is_string() && rest.size() > n->as_string().size() + 1 &&
                    rest.compare(0, n->as_string().size() + 1, n->as_string() + ".") == 0) {
                    link = &l;
                    inner = rest.substr(n->as_string().size() + 1);
                }
            }
        }
        if (link == nullptr) {
            return fail(c, field + ": there is no such link (spancom config show lists them)");
        }
        json::Value* holder = link;
        std::string name = inner;
        const std::size_t dot = inner.find('.');
        if (dot != std::string::npos) {
            holder = nullptr;
            for (json::Member& m : link->members()) {
                if (m.first == inner.substr(0, dot) && m.second.is_object()) holder = &m.second;
            }
            name = inner.substr(dot + 1);
        }
        if (holder != nullptr && name != "name") {
            for (json::Member& m : holder->members()) {
                if (m.first == name) target = &m.second;
            }
        }
    } else if (field.compare(0, 5, "node.") == 0 || field.compare(0, 8, "service.") == 0) {
        const std::size_t dot = field.find('.');
        const std::string object = field.substr(0, dot);
        const std::string name = field.substr(dot + 1);
        for (json::Member& m : doc.members()) {
            if (m.first == object && m.second.is_object()) {
                for (json::Member& f : m.second.members()) {
                    if (f.first == name) target = &f.second;
                }
            }
        }
    }
    if (target == nullptr) {
        return fail(c, field + ": not a field that config set can change (fields: node.name, node.role, "
                               "service.account, service.log_level, links.<link>.<field>; exposures "
                               "and remotes have their own commands)");
    }
    std::string reason;
    if (!set_value(target, field, value, &reason)) {
        return fail(c, reason);
    }
    config::Config changed;
    config::ConfigError ce;
    if (!config::parse(json::write(doc), &changed, &ce)) {
        return fail(c, field + ": " + ce.reason);
    }
    e = save_config(c, changed);
    if (!e.ok()) {
        return fail(c, e);
    }
    c.say(field + " = " + value);
    return kExitOk;
}

int cmd_config(const Command& c) {
    if (c.sub == L"set") {
        return cmd_config_set(c);
    }
    if (c.sub == L"validate" && c.has(L"--file")) {
        Result<std::string> text = config::read_file(c.opt(L"--file"), 4u * 1024u * 1024u);
        if (!text.ok()) {
            return fail(c, c.opt_utf8(L"--file") + ": " + text.error().to_string());
        }
        config::Config parsed;
        config::ConfigError ce;
        if (!config::parse(text.value(), &parsed, &ce)) {
            return fail(c, c.opt_utf8(L"--file") + ": " + ce.to_string());
        }
        c.say(c.opt_utf8(L"--file") + ": valid");
        return kExitOk;
    }
    if (c.sub == L"import") {
        Result<std::string> text = config::read_file(c.opt(L"--file"), 4u * 1024u * 1024u);
        if (!text.ok()) {
            return fail(c, c.opt_utf8(L"--file") + ": " + text.error().to_string());
        }
        config::Config parsed;
        config::ConfigError ce;
        if (!config::parse(text.value(), &parsed, &ce)) {
            return fail(c, c.opt_utf8(L"--file") + ": " + ce.to_string() +
                               " (the configuration is unchanged)");
        }
        const Error e = save_config(c, parsed);
        if (!e.ok()) {
            return fail(c, e);
        }
        c.say("imported " + c.opt_utf8(L"--file") + " into " + to_utf8(c.config_path()));
        return kExitOk;
    }
    config::Config current;
    const Error e = load_config(c, &current);
    if (!e.ok()) {
        return fail(c, e);
    }
    if (c.sub == L"show") {
        c.out->append(config::to_json(current));
        return kExitOk;
    }
    if (c.sub == L"validate") {
        c.say(to_utf8(c.config_path()) + ": valid");
        return kExitOk;
    }
    // export: the configuration with every field (CFG-009). Identity, peers
    // and tokens are bound to this computer and never exported (ADR-0033).
    const Error we = config::write_file_atomic(c.opt(L"--file"), config::to_json(current), std::wstring());
    if (!we.ok()) {
        return fail(c, c.opt_utf8(L"--file") + ": " + we.to_string());
    }
    c.say("exported to " + c.opt_utf8(L"--file"));
    return kExitOk;
}

// ------------------------------------------------------ expose, remote

int find_exposure(const config::Config& cfg, const std::string& link, const std::string& server) {
    for (std::size_t i = 0; i < cfg.exposures.size(); ++i) {
        if (cfg.exposures[i].link == link && cfg.exposures[i].server == server) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

std::string join(const std::vector<std::string>& list) {
    std::string s;
    for (const std::string& p : list) {
        s += (s.empty() ? "" : ", ") + p;
    }
    return s.empty() ? "(nothing)" : s;
}

int cmd_expose(const Command& c) {
    config::Config cfg;
    Error e = load_config(c, &cfg);
    if (!e.ok()) {
        return fail(c, e);
    }
    const std::string link = c.opt_utf8(L"--link");
    const std::string server = c.opt_utf8(L"--server");
    if (c.sub == L"list") {
        for (const config::Exposure& x : cfg.exposures) {
            std::string line = x.link + "  " + x.server + "  " + (x.read_only ? "read-only" : "read-write");
            line += x.buffer.enabled ? "  buffer " + std::to_string(x.buffer.max_mb) + " MiB" : "  no buffer";
            if (x.trace) line += "  trace on";  // WP-4.6
            c.say(line);
            if (x.has_rules) {
                c.say("    browse: " + join(x.rules.browse));
                c.say("    read:   " + join(x.rules.read));
                c.say("    write:  " + join(x.rules.write));
            } else {
                c.say("    no item rules (every item allowed)");
            }
        }
        c.say(std::to_string(cfg.exposures.size()) + " exposure(s)");
        return kExitOk;
    }
    const int at = find_exposure(cfg, link, server);
    if (c.sub == L"add") {
        if (at >= 0) {
            return fail(c, "\"" + server + "\" is already exposed on link \"" + link + "\"");
        }
        config::Exposure x;
        x.link = link;
        x.server = server;
        x.read_only = !c.flag(L"--read-write");  // read-only unless asked (SEC-006)
        if (c.has(L"--buffer-mb")) {
            std::uint64_t mb = 0;
            if (!parse_number(c.opt(L"--buffer-mb"), 0xFFFFFFFFull, &mb)) {
                return fail(c, "--buffer-mb: must be a whole number");
            }
            x.buffer.enabled = true;
            x.buffer.max_mb = static_cast<std::uint32_t>(mb);
        }
        cfg.exposures.push_back(x);
        e = save_config(c, cfg);
        if (!e.ok()) {
            return fail(c, e);
        }
        c.say("exposed " + server + " on link " + link + (x.read_only ? " (read-only)" : " (read-write)"));
        return kExitOk;
    }
    if (at < 0) {
        return fail(c, "\"" + server + "\" is not exposed on link \"" + link + "\"");
    }
    if (c.sub == L"remove") {
        cfg.exposures.erase(cfg.exposures.begin() + at);
        e = save_config(c, cfg);
        if (!e.ok()) {
            return fail(c, e);
        }
        c.say("removed " + server + " from link " + link);
        return kExitOk;
    }
    // rule
    const std::wstring kind = c.opt(L"--kind");
    if (kind != L"browse" && kind != L"read" && kind != L"write") {
        return usage(c.out, c.group, "--kind must be browse, read or write");
    }
    const int actions = (c.has(L"--add") ? 1 : 0) + (c.has(L"--remove") ? 1 : 0) + (c.flag(L"--clear") ? 1 : 0);
    if (actions != 1) {
        return usage(c.out, c.group, "give one of --add, --remove or --clear");
    }
    config::Exposure& x = cfg.exposures[static_cast<std::size_t>(at)];
    if (!x.has_rules) {
        // The first rule: the other lists start as "everything", so that a
        // write rule does not stop browsing and reading (ADR-0028: an empty
        // list allows nothing).
        x.has_rules = true;
        x.rules.browse = std::vector<std::string>(1, "*");
        x.rules.read = std::vector<std::string>(1, "*");
        x.rules.write = std::vector<std::string>(1, "*");
        std::vector<std::string>& first = kind == L"browse" ? x.rules.browse
                                          : kind == L"read" ? x.rules.read
                                                            : x.rules.write;
        first.clear();
        c.say("note: the first item rule of this exposure; the other lists start as \"*\" (everything)");
    }
    std::vector<std::string>& list = kind == L"browse" ? x.rules.browse
                                     : kind == L"read" ? x.rules.read
                                                       : x.rules.write;
    if (c.has(L"--add")) {
        const std::string p = c.opt_utf8(L"--add");
        for (const std::string& have : list) {
            if (have == p) {
                return fail(c, "\"" + p + "\" is already in the " + to_utf8(kind) + " list");
            }
        }
        list.push_back(p);
    } else if (c.has(L"--remove")) {
        const std::string p = c.opt_utf8(L"--remove");
        bool found = false;
        for (std::size_t i = 0; i < list.size(); ++i) {
            if (list[i] == p) {
                list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
                found = true;
                break;
            }
        }
        if (!found) {
            return fail(c, "\"" + p + "\" is not in the " + to_utf8(kind) + " list");
        }
    } else {
        list.clear();
    }
    e = save_config(c, cfg);
    if (!e.ok()) {
        return fail(c, e);
    }
    c.say(to_utf8(kind) + " rules of " + server + " on link " + link + ": " + join(list));
    if (list.empty()) {
        c.say("note: an empty list allows no item for " + to_utf8(kind));
    }
    return kExitOk;
}

int cmd_remote(const Command& c) {
    config::Config cfg;
    Error e = load_config(c, &cfg);
    if (!e.ok()) {
        return fail(c, e);
    }
    const std::string link = c.opt_utf8(L"--link");
    const std::string server = c.opt_utf8(L"--server");
    if (c.sub == L"list") {
        for (const config::Remote& r : cfg.remotes) {
            c.say(r.link + "  " + r.server + "  shown here as " + r.local_progid);
        }
        c.say(std::to_string(cfg.remotes.size()) + " remote server(s)");
        return kExitOk;
    }
    int at = -1;
    for (std::size_t i = 0; i < cfg.remotes.size(); ++i) {
        if (cfg.remotes[i].link == link && cfg.remotes[i].server == server) {
            at = static_cast<int>(i);
        }
    }
    if (c.sub == L"add") {
        if (at >= 0) {
            return fail(c, "\"" + server + "\" of link \"" + link + "\" is already shown here");
        }
        config::Remote r;
        r.link = link;
        r.server = server;
        r.local_progid = c.has(L"--progid") ? c.opt_utf8(L"--progid") : server;
        cfg.remotes.push_back(r);
        e = save_config(c, cfg);
        if (!e.ok()) {
            return fail(c, e);
        }
        c.say("added " + server + " of link " + link + ", shown here as " + r.local_progid);
        return kExitOk;
    }
    if (at < 0) {
        return fail(c, "\"" + server + "\" of link \"" + link + "\" is not configured");
    }
    cfg.remotes.erase(cfg.remotes.begin() + at);
    e = save_config(c, cfg);
    if (!e.ok()) {
        return fail(c, e);
    }
    c.say("removed " + server + " of link " + link);
    return kExitOk;
}

// --------------------------------------------------------------- check

const std::uint64_t kStatusStaleMs = 10000;  // the status file is written every second

int cmd_check_link(const Command& c) {
    const std::wstring path = c.root + L"\\data\\status.json";
    Result<std::string> text = config::read_file(path, 4u * 1024u * 1024u);
    if (!text.ok()) {
        return fail(c, "no status: the service has not run with this data folder (" + to_utf8(path) + ")");
    }
    json::Value doc;
    json::ParseError pe;
    if (!json::parse(text.value(), &doc, &pe) || !doc.is_object()) {
        return fail(c, to_utf8(path) + ": unreadable (" + pe.reason + ")");
    }
    const json::Value* state = doc.find("state");
    const json::Value* written = doc.find("written_utc");
    if (state == nullptr || !state->is_string() || state->as_string() != "running") {
        return fail(c, "the service is not running (its status says \"" +
                           (state != nullptr && state->is_string() ? state->as_string() : std::string("?")) +
                           "\")");
    }
    const std::uint64_t now = current_time_utc();
    const std::uint64_t at = written != nullptr && written->is_integer()
                                 ? static_cast<std::uint64_t>(written->as_integer())
                                 : 0;
    if (at + kStatusStaleMs * 10000ull < now) {
        return fail(c, "the status is " + std::to_string((now - at) / 10000000ull) +
                           " s old: the service is not running, or it is hung");
    }
    const json::Value* links = doc.find("links");
    const std::string want = c.opt_utf8(L"--link");
    std::size_t shown = 0;
    bool all_up = true;
    if (links != nullptr && links->is_array()) {
        for (const json::Value& l : links->elements()) {
            const json::Value* name = l.find("name");
            const json::Value* st = l.find("state");
            const json::Value* peer = l.find("peer_node");
            const json::Value* err = l.find("last_error");
            const std::string n = name != nullptr && name->is_string() ? name->as_string() : "";
            if (!want.empty() && n != want) {
                continue;
            }
            const std::string s = st != nullptr && st->is_string() ? st->as_string() : "?";
            std::string line = n + ": " + s;
            if (peer != nullptr && peer->is_string() && !peer->as_string().empty()) {
                line += ", peer " + peer->as_string();
            }
            if (s != "up" && err != nullptr && err->is_string() && !err->as_string().empty()) {
                line += ", last error: " + err->as_string();
            }
            c.say(line);
            ++shown;
            all_up = all_up && s == "up";
        }
    }
    if (shown == 0) {
        return fail(c, want.empty() ? "no links are configured" : "there is no link named \"" + want + "\"");
    }
    // WP-4.4 (ADR-0036): changes the running service has not taken over.
    const json::Value* waiting = doc.find("restart_needed");
    if (waiting != nullptr && waiting->is_array() && !waiting->elements().empty()) {
        std::string names;
        for (const json::Value& w : waiting->elements()) {
            if (!w.is_string()) continue;
            if (!names.empty()) names += ", ";
            names += w.as_string();
        }
        c.say("restart needed: " + names + " (saved, not yet in force)");
    }
    const json::Value* refused = doc.find("config_error");
    if (refused != nullptr && refused->is_string() && !refused->as_string().empty()) {
        c.say("configuration file refused by the running service: " + refused->as_string());
    }
    return all_up ? kExitOk : kExitFailed;
}

// ---------------------------------------------------------------- test

int cmd_test_servers(const Command& c) {
    // TUN-005: the installed DA servers, as the component categories list
    // them (DA 2.05a 5.1). No server is started.
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(com) && com != RPC_E_CHANGED_MODE) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "COM cannot be started (0x%08lX)", static_cast<unsigned long>(com));
        return fail(c, buf);
    }
    Result<std::vector<discovery::ServerInfo>> found = discovery::list_da_servers();
    int code = kExitOk;
    if (!found.ok()) {
        code = fail(c, found.error());
    } else {
        for (const discovery::ServerInfo& s : found.value()) {
            const bool v1 = (s.versions & discovery::kDa10) != 0;
            const bool v2 = (s.versions & discovery::kDa20) != 0;
            const std::uint32_t views =
                s.versions & (discovery::kView32 | discovery::kView64 | discovery::kViewUser);
            const char* view = views == discovery::kViewUser ? "user"
                               : views == discovery::kView32 ? "32-bit"
                               : views == discovery::kView64 ? "64-bit"
                                                             : "several";
            char buf[160];
            std::snprintf(buf, sizeof buf, "%-50s DA %s%s%-3s %-7s ", to_utf8(s.prog_id).c_str(),
                          v1 ? "1.0" : "", v1 && v2 ? "," : "", v2 ? "2.0" : "", view);
            c.say(buf + to_utf8(s.description));
        }
        c.say(std::to_string(found.value().size()) + " server(s)");
    }
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }
    return code;
}

// CFG-006: the pre-flight check (ADR-0034); 1 when a problem was found.
int cmd_check_preflight(const Command& c) {
    config::Config cfg;
    const Error e = load_config(c, &cfg);
    if (!e.ok()) {
        return fail(c, e);
    }
    Result<std::string> sid = diag::service_account_sid(cfg);
    if (!sid.ok()) {
        return fail(c, sid.error());
    }
    const std::vector<diag::Finding> findings = diag::preflight(cfg, sid.value());
    c.out->append(diag::format(findings));
    return diag::has_problem(findings) ? kExitFailed : kExitOk;
}

// DGN-004, WP-4.7 (ADR-0039): reads the System log and one registry value.
int cmd_check_dcom(const Command& c) {
    std::uint64_t days = 7;
    if (c.has(L"--days") && (!parse_number(c.opt(L"--days"), 365, &days) || days == 0)) {
        return usage(c.out, c.group, "--days must be a whole number from 1 to 365");
    }
    c.say("DCOM hardening check (Microsoft KB5004442), last " + std::to_string(days) + " days:");
    const std::vector<diag::Finding> findings = diag::check_dcom(static_cast<unsigned>(days));
    c.out->append(diag::format(findings));
    return diag::has_problem(findings) ? kExitFailed : kExitOk;
}

// The full path of spancom.exe: this program when it is spancom.exe,
// otherwise the one beside it (the configuration tool, the tests).
std::wstring spancom_program() {
    wchar_t buf[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring self(buf, n < MAX_PATH ? n : 0);
    const std::size_t slash = self.find_last_of(L'\\');
    const std::wstring dir = slash == std::wstring::npos ? std::wstring() : self.substr(0, slash + 1);
    const std::wstring name = slash == std::wstring::npos ? self : self.substr(slash + 1);
    return _wcsicmp(name.c_str(), L"spancom.exe") == 0 ? self : dir + L"spancom.exe";
}

// CFG-005, ADR-0034: check firewall shows the rules and whether they are in
// place (0 when all are); service firewall applies them.
int cmd_firewall(const Command& c, bool apply) {
    config::Config cfg;
    const Error e = load_config(c, &cfg);
    if (!e.ok()) {
        return fail(c, e);
    }
    const std::string want = c.opt_utf8(L"--link");
    std::vector<diag::FirewallRule> rules;
    for (const diag::FirewallRule& r : diag::firewall_rules(cfg, spancom_program())) {
        if (want.empty() || r.link == want) rules.push_back(r);
    }
    if (rules.empty()) {
        if (!want.empty()) {
            return fail(c, "there is no listening link named \"" + want + "\"");
        }
        c.say("no listening link: no inbound rule needed (dialing links connect out, NET-003)");
        return kExitOk;
    }
    int code = kExitOk;
    for (const diag::FirewallRule& r : rules) {
        c.say("link " + r.link + ": " + diag::netsh_command(r));
        if (apply) {
            const Error ae = diag::apply_firewall_rule(r);
            if (!ae.ok()) {
                c.say("  failed: " + ae.to_string());
                code = kExitFailed;
            } else {
                c.say("  applied");
            }
            continue;
        }
        Result<bool> present = diag::firewall_rule_present(r);
        if (!present.ok()) {
            c.say("  cannot be checked: " + present.error().to_string());
            code = kExitFailed;
        } else if (present.value()) {
            c.say("  in place");
        } else {
            c.say("  not in place: apply it with \"spancom service firewall --link " + r.link +
                  "\" (administrator), or type the line above");
            code = kExitFailed;
        }
    }
    return code;
}

// ---------------------------------------------------------------- log (WP-4.6)

int cmd_log_tail(const Command& c) {
    std::uint64_t n = 50;
    if (c.has(L"--lines") && (!parse_number(c.opt(L"--lines"), 100000, &n) || n == 0)) {
        return usage(c.out, c.group, "--lines must be a whole number from 1 to 100000");
    }
    const std::wstring path = c.root + L"\\data\\logs\\spancom.log";
    // The file is at most 10 MiB (ADR-0038); a little more is allowed.
    Result<std::string> text = config::read_file(path, 12u * 1024u * 1024u);
    if (!text.ok()) {
        return fail(c, "no service log yet: " + to_utf8(path) + " (" + text.error().to_string() + ")");
    }
    std::vector<std::string> lines;
    std::string line;
    for (char ch : text.value()) {
        if (ch == '\n') {
            lines.push_back(line);
            line.clear();
        } else if (ch != '\r') {
            line += ch;
        }
    }
    if (!line.empty()) lines.push_back(line);
    const std::size_t from = lines.size() > n ? lines.size() - static_cast<std::size_t>(n) : 0;
    for (std::size_t i = from; i < lines.size(); ++i) c.say(lines[i]);
    return kExitOk;
}

int cmd_log_trace(const Command& c) {
    const std::string server = to_utf8(c.positional[0]);
    const std::wstring state = c.positional[1];
    if (state != L"on" && state != L"off") {
        return usage(c.out, c.group, "the trace is switched \"on\" or \"off\"");
    }
    config::Config cfg;
    Error e = load_config(c, &cfg);
    if (!e.ok()) {
        return fail(c, e);
    }
    const std::string link = c.opt_utf8(L"--link");
    std::vector<std::string> links;
    for (config::Exposure& x : cfg.exposures) {
        if (x.server == server && (link.empty() || x.link == link)) {
            x.trace = state == L"on";
            links.push_back(x.link);
        }
    }
    if (links.empty()) {
        return fail(c, "\"" + server + "\" is not exposed" + (link.empty() ? "" : " on link \"" + link + "\""));
    }
    e = save_config(c, cfg);
    if (!e.ok()) {
        return fail(c, e);
    }
    for (const std::string& l : links) {
        c.say("trace " + to_utf8(state) + " for " + server + " on link " + l +
              " (a running service applies it within a second; the trace is data\\logs\\trace.log)");
    }
    return kExitOk;
}

// DGN-005, WP-4.8 (ADR-0040).
int cmd_support_bundle(const Command& c) {
    Result<diag::BundleReport> r = diag::write_support_bundle(c.root, c.opt(L"--file"), c.service_name);
    if (!r.ok()) {
        return fail(c, r.error());
    }
    c.say("support bundle written: " + to_utf8(r.value().path));
    c.say(std::to_string(r.value().entries.size()) + " file(s) included; left out (listed in about.txt): " +
          std::to_string(r.value().left_out.size()));
    return kExitOk;
}

int dispatch(const Command& c) {
    if (c.group == L"service") return c.sub == L"firewall" ? cmd_firewall(c, true) : cmd_service(c);
    if (c.group == L"config") return cmd_config(c);
    if (c.group == L"pair") return pair_command(c);
    if (c.group == L"expose") return cmd_expose(c);
    if (c.group == L"remote") return cmd_remote(c);
    if (c.group == L"log") return c.sub == L"tail" ? cmd_log_tail(c) : cmd_log_trace(c);
    if (c.group == L"support") return cmd_support_bundle(c);
    if (c.group == L"licence") return licence_command(c);  // WP-5.1
    if (c.group == L"check") {
        if (c.sub == L"preflight") return cmd_check_preflight(c);
        if (c.sub == L"firewall") return cmd_firewall(c, false);
        if (c.sub == L"dcom") return cmd_check_dcom(c);
        return cmd_check_link(c);
    }
    if (c.group == L"test" && c.sub != L"servers") return test_client_command(c);  // WP-4.9
    return cmd_test_servers(c);
}

const wchar_t* const kFlagNames[] = {L"--read-write", L"--clear", L"--flat", L"--cache", L"--enable-write"};

bool is_flag(const std::wstring& w) {
    for (const wchar_t* f : kFlagNames) {
        if (w == f) return true;
    }
    return false;
}

}  // namespace

int usage_error(const Command& c, const std::string& problem) { return usage(c.out, c.group, problem); }

bool is_command(const std::vector<std::wstring>& args) {
    const std::vector<std::wstring> a = synonyms(args);
    if (a.empty()) {
        return false;
    }
    if (a[0] == L"service") {
        // The bare "service" is the entry Windows uses (ADR-0033, point 4).
        return a.size() > 1 && (a[1] == L"install" || a[1] == L"remove" || a[1] == L"start" ||
                                a[1] == L"stop" || a[1] == L"status" || a[1] == L"firewall");
    }
    return a[0] == L"help" || find_group(a[0]) != nullptr;
}

int run(const std::vector<std::wstring>& args_in, std::string* out) {
    const std::vector<std::wstring> args = synonyms(args_in);
    if (args.empty()) {
        return usage(out, std::wstring(), std::string());
    }
    if (args[0] == L"help") {
        if (args.size() == 1) {
            usage(out, std::wstring(), std::string());
            return kExitOk;
        }
        if (find_group(args[1]) == nullptr || args.size() > 2) {
            return usage(out, std::wstring(), "unknown group: " + to_utf8(args[1]));
        }
        usage(out, args[1], std::string());
        return kExitOk;
    }
    Command c;
    c.out = out;
    c.group = args[0];
    if (find_group(c.group) == nullptr) {
        return usage(out, std::wstring(), "unknown command: " + to_utf8(c.group));
    }
    if (args.size() < 2 || args[1].compare(0, 2, L"--") == 0) {
        return usage(out, c.group, "spancom " + to_utf8(c.group) + " needs a sub-command");
    }
    c.sub = args[1];
    const Spec* spec = find_spec(c.group, c.sub);
    if (spec == nullptr) {
        return usage(out, c.group, "unknown sub-command: " + to_utf8(c.group) + " " + to_utf8(c.sub));
    }
    for (std::size_t i = 2; i < args.size(); ++i) {
        const std::wstring& w = args[i];
        if (w.compare(0, 2, L"--") != 0) {
            c.positional.push_back(w);
            continue;
        }
        if (is_flag(w)) {
            c.flags.insert(w);
            continue;
        }
        if (i + 1 >= args.size()) {
            return usage(out, c.group, to_utf8(w) + " needs a value");
        }
        if (c.options.count(w) != 0) {
            return usage(out, c.group, to_utf8(w) + " is given twice");
        }
        c.options[w] = args[++i];
    }
    if (spec->later != nullptr) {
        // ADR-0033: present, and names the package that brings it.
        out->append("spancom " + to_utf8(c.group) + " " + to_utf8(c.sub) + " comes with " +
                    spec->later + "; it is not in this build yet\n");
        return kExitLater;
    }
    for (const auto& o : c.options) {
        if (o.first != L"--data" && o.first != L"--name" && !listed(spec->required, o.first) &&
            !listed(spec->optional, o.first)) {
            return usage(out, c.group, "unknown option for " + to_utf8(c.group) + " " + to_utf8(c.sub) +
                                           ": " + to_utf8(o.first));
        }
    }
    for (const std::wstring& f : c.flags) {
        if (!listed(spec->flags, f)) {
            return usage(out, c.group, "unknown option for " + to_utf8(c.group) + " " + to_utf8(c.sub) +
                                           ": " + to_utf8(f));
        }
    }
    for (const wchar_t* r : spec->required) {
        if (!c.has(r)) {
            return usage(out, c.group, to_utf8(c.group) + " " + to_utf8(c.sub) + " needs " + to_utf8(r));
        }
    }
    if (c.positional.size() != spec->positional) {
        return usage(out, c.group, spec->positional == 0
                                       ? "unexpected word: " + to_utf8(c.positional[0])
                                       : to_utf8(c.group) + " " + to_utf8(c.sub) + " needs " +
                                             std::to_string(spec->positional) + " values");
    }
    c.root = c.has(L"--data") ? c.opt(L"--data") : service::Host::default_data_root();
    c.service_name = c.has(L"--name") ? c.opt(L"--name") : std::wstring(service::kServiceName);
    return dispatch(c);
}

}  // namespace cli
}  // namespace spancom
