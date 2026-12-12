// licence show|load (M-12 with M-14, WP-5.1, ADR-0044 point 8).
#include <windows.h>

#include "cli/cli.h"
#include "cli/cli_internal.h"
#include "core/config_store.h"
#include "core/text.h"
#include "licence/licence.h"

namespace spancom {
namespace cli {

namespace {

int cmd_show(const Command& c) {
    for (const std::string& line : licence::report_lines(c.root)) c.say(line);
    return kExitOk;
}

// Checks the file against this node first; only a good one replaces the
// installed licence.
int cmd_load(const Command& c) {
    const std::wstring file = c.positional[0];
    Result<std::string> fp = licence::certificate_fingerprint(c.identity_folder() + L"\\node.crt");
    if (!fp.ok()) {
        return fail(c, "this node has no identity yet: start the service once (it makes one), then load the "
                       "licence");
    }
    if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return fail(c, to_utf8(file) + ": the file does not exist");
    }
    const licence::NodeLicence n =
        licence::check_node(file, fp.value(), licence::today_utc(), licence::product_public_key());
    if (!n.valid) {
        return fail(c, "the licence is refused: " + n.problem + ". The installed licence, if any, is kept.");
    }
    Result<std::string> bytes = config::read_file(file, licence::kMaxFileBytes);
    if (!bytes.ok()) return fail(c, bytes.error());
    const std::wstring target = c.root + L"\\licence.lic";
    const Error e = config::write_file_atomic(target, bytes.value(), std::wstring());
    if (!e.ok()) return fail(c, to_utf8(target) + ": " + e.to_string());
    c.say("licence installed: " + to_utf8(target));
    for (const std::string& line : licence::show_lines(n)) c.say("  " + line);
    c.say("A running service takes it up within a second. Links stopped at the end of a trial session start "
          "again when the service is restarted.");
    return kExitOk;
}

}  // namespace

int licence_command(const Command& c) { return c.sub == L"show" ? cmd_show(c) : cmd_load(c); }

}  // namespace cli
}  // namespace spancom
