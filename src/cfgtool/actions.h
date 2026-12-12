// Configuration tool, action layer (M-13, WP-4.2; CFG-002; Part 2, 7.1).
//
// Every action of the tool is a command of the command line (M-12, WP-4.1):
// the forms build the words, the tool shows them as the "equivalent command"
// and runs them through cli::run. Nothing here draws a window, so all of it
// is tested without a screen.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/config.h"

namespace spancom {
namespace cfgtool {

typedef std::vector<std::wstring> Words;

// One argument quoted the way the Windows command prompt and
// CommandLineToArgvW read it back (spaces, tabs, quotes, backslashes).
std::wstring quote_arg(const std::wstring& arg);

// "spancom expose add --link to-plant ..." for showing and copying.
std::wstring command_text(const Words& words);

// Adds "--data <root>" when root is not empty (the default data folder
// otherwise).
Words with_data(Words words, const std::wstring& root);

// ---- The actions of the tabs.
Words config_set(const std::string& field, const std::string& value);
Words service_action(const std::wstring& verb, const std::wstring& service_name);  // install, start, ...
Words pair_export(const std::string& link, const std::string& address, unsigned hours,
                  const std::wstring& file);
Words pair_import(const std::wstring& file, const std::string& link);  // link may be empty
Words pair_revoke(const std::string& fingerprint);
Words expose_add(const std::string& link, const std::string& server, bool read_write,
                 unsigned buffer_mb);  // 0: no buffer
Words expose_remove(const std::string& link, const std::string& server);
// action: "add", "remove" or "clear" (pattern ignored for clear).
Words expose_rule(const std::string& link, const std::string& server, const std::string& kind,
                  const std::string& action, const std::string& pattern);
Words remote_add(const std::string& link, const std::string& server, const std::string& local_progid);
Words remote_remove(const std::string& link, const std::string& server);

// The pairing wizard's steps (WP-4.3, CFG-004 to CFG-006).
Words check_preflight();
Words check_dcom();  // WP-4.7
Words support_bundle();  // WP-4.8
Words log_trace(const std::string& server, bool on);  // WP-4.6, the Monitor tab
Words check_firewall(const std::string& link);    // link may be empty: all
Words service_firewall(const std::string& link);  // link may be empty: all
Words check_link(const std::string& link);
Words licence_load(const std::wstring& file);  // WP-5.1

// The Link settings tab: one "config set" per field that differs between
// before and after (name and mode are not changed here).
std::vector<Words> link_changes(const config::Link& before, const config::Link& after);

// Runs one command through the command line.
struct Outcome {
    int code = 0;
    std::string output;
    std::wstring command;  // as shown to the user
};
Outcome run(const Words& words, const std::wstring& root);

// ---- The Overview tab, and the wizard's summary of a pairing file.
struct Row {
    std::string label;
    std::string value;
};
// From config.json and data\status.json under root (the default data folder
// when empty) and the service's state: role, service, links, exposures,
// remotes. Problems are rows too ("Configuration: refused: ...").
std::vector<Row> overview(const std::wstring& root, const std::wstring& service_name);
// The Monitor tab (DGN-007, WP-4.10, ADR-0042): per link its state and
// numbers from data\status.json, the local clients' and the peer's sessions,
// and each exposure's trace switch. "not running" when the file is stale.
std::vector<Row> monitor(const std::wstring& root);

// The Licence tab (WP-5.1, ADR-0044): the installed licence as this node
// checks it (Licence, Licensee, Id, Features, Nodes, Expires, This node,
// Warning), and the running service's trial state (Service).
std::vector<Row> licence_rows(const std::wstring& root);

// What a pairing file says, for confirmation before import: Peer, Address,
// Port, Fingerprint, Valid until. False with the reason (damaged, expired).
bool pairing_summary(const std::wstring& file, std::vector<Row>* rows, std::string* reason);

}  // namespace cfgtool
}  // namespace spancom
