// Pairing commands (M-12, WP-4.1; SEC-002, SEC-003; Part 2, 5.5 step 2;
// ADR-0033 points 5 and 6).
//
//   pair export  the exporting (listening) node: a new one-time token and the
//                pairing file with this node's address, port and fingerprint
//   pair import  the importing node: a dial link pinned to the exporter, and
//                the token kept in identity\pending.dat for the first connection
//   pair list    authorised peers and waiting tokens
//   pair revoke  removes a peer (and any pin of it in the configuration)
#include <windows.h>

#include <memory>
#include <string>
#include <vector>

#include "cli/cli.h"
#include "cli/cli_internal.h"
#include "core/config_store.h"
#include "core/log.h"
#include "core/text.h"
#include "security/crypto.h"
#include "security/identity.h"
#include "security/pairing.h"

namespace spancom {
namespace cli {

namespace {

const std::uint64_t kMaxValidityHours = 720;  // 30 days

bool file_exists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

Error ensure_folder(const std::wstring& path) {
    if (file_exists(path) || CreateDirectoryW(path.c_str(), nullptr) ||
        GetLastError() == ERROR_ALREADY_EXISTS) {
        return Error::success();
    }
    return last_os_error(ErrorCode::access_denied, "cannot create the folder " + to_utf8(path));
}

// The stores of this node, loaded from the identity folder.
struct Stores {
    std::string reader_sid;
    std::unique_ptr<security::PeerStore> peers;
    std::unique_ptr<security::PendingStore> pending;
};

Error open_stores(const Command& c, const config::Config& cfg, Stores* s) {
    Result<std::string> sid = secret_reader_sid(cfg);
    if (!sid.ok()) {
        return sid.error();
    }
    s->reader_sid = sid.value();
    Error e = ensure_folder(c.root);
    if (e.ok()) e = ensure_folder(c.identity_folder());
    if (!e.ok()) {
        return e;
    }
    const std::wstring peers = c.identity_folder() + L"\\peers.dat";
    const std::wstring pending = c.identity_folder() + L"\\pending.dat";
    s->peers.reset(new security::PeerStore(peers, s->reader_sid));
    s->pending.reset(new security::PendingStore(pending, s->reader_sid));
    if (file_exists(peers)) {
        e = s->peers->load();
        if (!e.ok()) return e;
    }
    if (file_exists(pending)) {
        e = s->pending->load();
        if (!e.ok()) return e;
    }
    return Error::success();
}

int pair_export(const Command& c, const config::Config& cfg) {
    const std::string link_name = c.opt_utf8(L"--link");
    const config::Link* link = nullptr;
    for (const config::Link& l : cfg.links) {
        if (l.name == link_name) link = &l;
    }
    if (link == nullptr) {
        return fail(c, "there is no link named \"" + link_name + "\"");
    }
    if (link->mode != config::LinkMode::listen) {
        return fail(c, "the link \"" + link_name +
                           "\" dials out; a pairing file is made on the listening node");
    }
    std::uint64_t hours = 24;
    if (c.has(L"--hours") && !parse_number(c.opt(L"--hours"), kMaxValidityHours, &hours)) {
        return fail(c, "--hours: must be a whole number between 1 and 720");
    }
    if (hours == 0) {
        return fail(c, "--hours: must be a whole number between 1 and 720");
    }
    Stores stores;
    Error e = open_stores(c, cfg, &stores);
    if (!e.ok()) {
        return fail(c, e);
    }
    // The node identity: the service creates it at its first start; made
    // here when the file is exported first (the same way, WP-2.11).
    std::shared_ptr<security::NodeIdentity> id;
    if (file_exists(c.identity_folder() + L"\\node.crt") || file_exists(c.identity_folder() + L"\\node.key")) {
        Result<std::shared_ptr<security::NodeIdentity>> loaded = security::NodeIdentity::load(c.identity_folder());
        if (!loaded.ok()) {
            return fail(c, "the node identity cannot be loaded: " + loaded.error().to_string());
        }
        id = loaded.take();
    } else {
        Result<std::shared_ptr<security::NodeIdentity>> made = security::NodeIdentity::create(cfg.node_name);
        if (!made.ok()) {
            return fail(c, made.error());
        }
        id = made.take();
        e = id->save(c.identity_folder(), stores.reader_sid);
        if (!e.ok()) {
            return fail(c, e);
        }
    }
    const std::wstring enrol_path = c.identity_folder() + L"\\enrolments.dat";
    security::EnrolmentStore enrolments(enrol_path, stores.reader_sid);
    if (file_exists(enrol_path)) {
        e = enrolments.load();
        if (!e.ok()) {
            return fail(c, e);
        }
    }
    const std::uint64_t now = current_time_utc();
    Result<std::string> token =
        enrolments.create(link_name, now, hours * 3600ull * 1000ull * security::kHundredNsPerMs);
    if (!token.ok()) {
        return fail(c, token.error());
    }
    security::PairingFile pf;
    pf.node_name = cfg.node_name;
    pf.link = "to-" + cfg.node_name;  // a suggestion for the importer
    pf.address = c.opt_utf8(L"--address");
    pf.port = config::effective_port(*link);
    pf.fingerprint = id->fingerprint();
    pf.token = token.value();
    pf.expires_utc = now + hours * 3600ull * 1000ull * security::kHundredNsPerMs;
    e = config::write_file_atomic(c.opt(L"--file"), security::write_pairing_file(pf), std::wstring());
    if (!e.ok()) {
        return fail(c, c.opt_utf8(L"--file") + ": " + e.to_string());
    }
    c.say("pairing file written: " + c.opt_utf8(L"--file"));
    c.say("  link " + link_name + ", address " + pf.address + ", port " + std::to_string(pf.port));
    c.say("  this node's fingerprint: " + pf.fingerprint);
    c.say("  valid until " + security::format_utc(pf.expires_utc) + ", for one use");
    c.say("note: the file holds a one-time token; carry it to the other node, import it there, "
          "then delete it");
    restart_note(c);
    return kExitOk;
}

int pair_import(const Command& c, config::Config cfg) {
    Result<std::string> text = config::read_file(c.opt(L"--file"), security::kMaxPairingFileBytes);
    if (!text.ok()) {
        return fail(c, c.opt_utf8(L"--file") + ": " + text.error().to_string());
    }
    security::PairingFile pf;
    std::string reason;
    if (!security::read_pairing_file(text.value(), current_time_utc(), &pf, &reason)) {
        return fail(c, c.opt_utf8(L"--file") + ": " + reason);
    }
    const std::string name = c.has(L"--link") ? c.opt_utf8(L"--link") : pf.link;
    config::Link* link = nullptr;
    for (config::Link& l : cfg.links) {
        if (l.name == name) link = &l;
    }
    if (link != nullptr && link->mode != config::LinkMode::dial) {
        return fail(c, "the link \"" + name + "\" listens; an imported pairing needs a dial link "
                                              "(choose another name with --link)");
    }
    if (link == nullptr) {
        config::Link l;
        l.name = name;
        l.mode = config::LinkMode::dial;
        cfg.links.push_back(l);
        link = &cfg.links.back();
    }
    link->address = pf.address;
    link->port = pf.port;
    link->peer_fingerprint = pf.fingerprint;
    config::ConfigError ce;
    if (!config::validate(cfg, &ce)) {
        return fail(c, (ce.path.empty() ? std::string() : ce.path + ": ") + ce.reason);
    }
    Stores stores;
    Error e = open_stores(c, cfg, &stores);
    if (!e.ok()) {
        return fail(c, e);
    }
    security::PendingEnrolment pe;
    pe.link = name;
    pe.fingerprint = pf.fingerprint;
    pe.token = pf.token;
    pe.expires_utc = pf.expires_utc;
    e = stores.pending->put(pe);
    if (!e.ok()) {
        return fail(c, e);
    }
    e = save_config(c, cfg);
    if (!e.ok()) {
        stores.pending->remove(name);
        return fail(c, e);
    }
    c.say("imported the pairing with " + pf.node_name + " as link " + name + " (dial " + pf.address +
          ", port " + std::to_string(pf.port) + ")");
    c.say("  the other node's fingerprint: " + pf.fingerprint);
    c.say("  compare it with the one shown where the file was made; the token is sent at the first "
          "connection, before " + security::format_utc(pf.expires_utc));
    return kExitOk;
}

int pair_list(const Command& c, const config::Config& cfg) {
    Stores stores;
    const Error e = open_stores(c, cfg, &stores);
    if (!e.ok()) {
        return fail(c, e);
    }
    const std::vector<security::AuthorisedPeer> peers = stores.peers->list();
    for (const security::AuthorisedPeer& p : peers) {
        c.say(p.fingerprint + "  " + (p.name.empty() ? std::string("(no name)") : p.name) + "  link " + p.link +
              "  since " + security::format_utc(p.added_utc));
    }
    c.say(std::to_string(peers.size()) + " authorised peer(s)");
    const std::uint64_t now = current_time_utc();
    for (const security::PendingEnrolment& p : stores.pending->list()) {
        c.say("link " + p.link + ": token " + (now < p.expires_utc ? "waiting" : "expired") +
              " for the first connection to " + p.fingerprint + " (until " +
              security::format_utc(p.expires_utc) + ")");
    }
    return kExitOk;
}

int pair_revoke(const Command& c, config::Config cfg) {
    const std::string fp = security::normalise_fingerprint(c.opt_utf8(L"--fingerprint"));
    if (fp.empty()) {
        return fail(c, "--fingerprint: not a certificate fingerprint (64 hexadecimal digits)");
    }
    Stores stores;
    Error e = open_stores(c, cfg, &stores);
    if (!e.ok()) {
        return fail(c, e);
    }
    e = stores.peers->remove(fp);
    if (!e.ok()) {
        return fail(c, e.code() == ErrorCode::not_found ? Error(e.code(), fp + " is not an authorised peer") : e);
    }
    // A pin in the configuration would still admit it (link.peer_fingerprint).
    bool pinned = false;
    for (config::Link& l : cfg.links) {
        if (!l.peer_fingerprint.empty() && security::normalise_fingerprint(l.peer_fingerprint) == fp) {
            l.peer_fingerprint.clear();
            pinned = true;
            c.say("removed the pin of link " + l.name);
        }
    }
    for (const security::PendingEnrolment& p : stores.pending->list()) {
        if (p.fingerprint == fp) {
            stores.pending->remove(p.link);
        }
    }
    if (pinned) {
        e = save_config(c, cfg);
        if (!e.ok()) {
            return fail(c, e);
        }
    } else {
        restart_note(c);
    }
    c.say("revoked " + fp);
    return kExitOk;
}

}  // namespace

int pair_command(const Command& c) {
    config::Config cfg;
    const Error e = load_config(c, &cfg);
    if (!e.ok()) {
        return fail(c, e);
    }
    if (c.sub == L"export") return pair_export(c, cfg);
    if (c.sub == L"import") return pair_import(c, cfg);
    if (c.sub == L"list") return pair_list(c, cfg);
    return pair_revoke(c, cfg);
}

}  // namespace cli
}  // namespace spancom
