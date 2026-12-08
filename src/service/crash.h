// Crash dumps (REL-009, WP-2.11). On a crash the process writes a minidump
// into the dump folder, then ends. The watchdog writes one before it ends a
// hung process. At most kKeepDumps are kept, the oldest are deleted.
//
// A dump contains the process memory, the private key included: the dump
// folder carries the key file's access list (Host::start).
#pragma once

#include <string>

namespace spancom {
namespace service {
namespace crash {

const unsigned kKeepDumps = 5;
const int kExitWatchdog = 3;  // process exit code after a watchdog dump

// Installs the handlers (unhandled exception, invalid parameter, pure
// virtual call, abort) for the whole process. Call once, early.
void install(const std::wstring& folder);

// Writes a dump of this process now. tag goes into the file name. Returns
// the file written, or an empty string.
std::wstring write_dump(const std::wstring& folder, const char* tag);

// Deletes the oldest dumps so that at most keep remain.
void prune(const std::wstring& folder, unsigned keep);

}  // namespace crash
}  // namespace service
}  // namespace spancom
