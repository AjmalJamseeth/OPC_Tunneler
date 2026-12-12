// Command line (M-12, WP-4.1; CFG-003, CFG-009; Part 2, 7.2; ADR-0033).
//
// One function runs one command, so that the program and the tests share it.
// The caller holds a security::CryptoScope (pairing needs the crypto
// library) for as long as it runs commands.
#pragma once

#include <string>
#include <vector>

namespace spancom {
namespace cli {

// Exit codes (ADR-0033).
const int kExitOk = 0;
const int kExitFailed = 1;   // the reason is in the output
const int kExitUsage = 2;    // wrong command line; the usage is in the output
const int kExitLater = 3;    // the function comes with a later work package

// Runs the command in args (without the program name). Text for the user is
// appended to *out (UTF-8, LF line ends). Returns the exit code.
int run(const std::vector<std::wstring>& args, std::string* out);

// True when args name a command of this module. False for the words the
// program handles itself: console, the bare "service" entry used by
// Windows, and nothing at all.
bool is_command(const std::vector<std::wstring>& args);

}  // namespace cli
}  // namespace spancom
