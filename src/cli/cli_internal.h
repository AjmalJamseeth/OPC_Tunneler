// Shared parts of the command line (M-12, WP-4.1): the parsed command and
// the helpers the command files use. Not used outside src/cli.
#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/error.h"

namespace spancom {
namespace cli {

// One parsed command line.
struct Command {
    std::wstring group;                         // "config"
    std::wstring sub;                           // "set"
    std::vector<std::wstring> positional;       // words after the sub-command
    std::map<std::wstring, std::wstring> options;  // "--link" -> "to-client"
    std::set<std::wstring> flags;               // "--read-write", "--clear"
    std::wstring root;                          // the data root
    std::wstring service_name;                  // --name, or the product's service name
    std::string* out = nullptr;

    void say(const std::string& line) const;
    bool has(const wchar_t* option) const { return options.count(option) != 0; }
    std::wstring opt(const wchar_t* option) const;
    std::string opt_utf8(const wchar_t* option) const;
    bool flag(const wchar_t* f) const { return flags.count(f) != 0; }

    std::wstring config_path() const { return root + L"\\config.json"; }
    std::wstring identity_folder() const { return root + L"\\identity"; }
};

// Prints the error and returns kExitFailed.
int fail(const Command& c, const Error& e);
int fail(const Command& c, const std::string& reason);

// The configuration in config.json, validated. A missing or invalid file is
// an error naming the file and, for an invalid one, the line and reason.
Error load_config(const Command& c, config::Config* out);

// Saves atomically (the old file kept as .bak) after validation, then says
// when a running service takes the change up (ADR-0033, point 5).
Error save_config(const Command& c, const config::Config& config);

// When the service is running: says the change applies at its next start.
void restart_note(const Command& c);

// A whole decimal number in [0, max]; false for anything else.
bool parse_number(const std::wstring& text, std::uint64_t max, std::uint64_t* out);

// The account allowed to read the node's secret files besides SYSTEM and
// Administrators: the configured service account, or this process's own
// account when none is configured (ADR-0019: LocalSystem by default).
Result<std::string> secret_reader_sid(const config::Config& config);

// The pairing commands (cli_pair.cpp).
int pair_command(const Command& c);
// The usage of the command's group with the problem; the usage exit code.
int usage_error(const Command& c, const std::string& problem);
// test browse|read|subscribe|write (WP-4.9, cli_test.cpp).
int test_client_command(const Command& c);
// licence show|load (WP-5.1, cli_licence.cpp).
int licence_command(const Command& c);

}  // namespace cli
}  // namespace spancom
