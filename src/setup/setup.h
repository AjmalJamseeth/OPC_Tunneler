// Setup program (M-15, WP-5.2; PLT-006, CFG-009; ADR-0045): installs,
// upgrades, removes and unpacks a build of the product.
//
// The build's files travel as one stored ZIP in the program's resource
// (RCDATA 1), written at build time by spancom-pack. The service and the
// configuration are handled by running the installed spancom.exe, so the
// command line stays the only implementation of those steps.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/error.h"

namespace spancom {
namespace setup {

const int kOk = 0;
const int kFailed = 1;
const int kUsage = 2;
const int kRestart = 3;  // done; a file goes at the next restart of Windows

const wchar_t* const kProductName = L"SpanCOM OPC Tunneler";
const wchar_t* const kUninstallKey =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\SpanCOM OPC Tunneler";
const wchar_t* const kManifestName = L"install.lst";  // the files an install wrote
const wchar_t* const kSetupName = L"spancom-setup.exe";
const std::size_t kMaxEntries = 256;

// ---------------------------------------------------------------- payload

struct PackedFile {
    std::string name;  // forward slashes; no "..", no drive, no leading slash
    std::string data;
};

// Reads a ZIP of stored entries; every entry's CRC-32 and size are checked,
// names are checked to stay inside the target folder.
Result<std::vector<PackedFile>> read_zip(const std::string& zip);
// CRC-32 (the ZIP polynomial).
std::uint32_t crc32(const std::string& bytes);
// The payload in this program's resource; an error when there is none.
Result<std::string> own_payload();

// ---------------------------------------------------------------- switches

struct Options {
    enum class Mode { install, uninstall, portable };
    Mode mode = Mode::install;
    bool silent = false;      // /S
    bool no_service = false;  // /NOSERVICE
    bool keep_data = false;   // /KEEPDATA (uninstall)
    bool test_reg = false;    // /TESTREG: the entry under the current user
    std::wstring dir;         // /D=
    std::wstring config;      // /CONFIG=
    std::wstring account;     // /ACCOUNT=
    std::wstring password;    // /PASSWORD=
    std::wstring data;        // /DATA=: another data folder
    std::wstring menu;        // /MENU=: another Start-menu folder
    std::wstring log;         // /LOG=: where the report goes
};

// False with the problem for a switch it does not know or a bad value.
bool parse_switches(const std::vector<std::wstring>& args, Options* out, std::string* problem);
std::string usage_text();

// ---------------------------------------------------------------- the work

struct Report {
    int code = kOk;
    std::vector<std::string> lines;  // what was done, for the window and the log
};

// %ProgramFiles%\SpanCOM OPC Tunneler (the native Program Files folder of
// this build: x86 on a 32-bit build).
std::wstring default_folder();
// %ProgramData%\SpanCOM OPC Tunneler, as the service uses it.
std::wstring default_data_folder();
// The common Start-menu programs folder.
std::wstring default_menu_folder();

// Install or upgrade (mode install), or unpack only (mode portable).
// self: this program's path (copied into the folder as the uninstaller).
Report install(const Options& o, const std::string& payload, const std::wstring& self);
// Uninstall. self: this program's path; when it lies in the installed
// folder it moves itself out first (a running program cannot be deleted).
Report uninstall(const Options& o, const std::wstring& self);

// Whether this process runs with administrator rights.
bool elevated();

}  // namespace setup
}  // namespace spancom
