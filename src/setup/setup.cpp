// Setup program (M-15, WP-5.2). Sub-task 2: empty functions, so that the
// tests written first fail.
#include "setup/setup.h"

namespace spancom {
namespace setup {

Result<std::vector<PackedFile>> read_zip(const std::string&) { return Error(ErrorCode::internal, "not written yet"); }
std::uint32_t crc32(const std::string&) { return 0; }
Result<std::string> own_payload() { return Error(ErrorCode::internal, "not written yet"); }
bool parse_switches(const std::vector<std::wstring>&, Options*, std::string* problem) {
    *problem = "not written yet";
    return false;
}
std::string usage_text() { return std::string(); }
std::wstring default_folder() { return std::wstring(); }
std::wstring default_data_folder() { return std::wstring(); }
std::wstring default_menu_folder() { return std::wstring(); }
Report install(const Options&, const std::string&, const std::wstring&) {
    Report r;
    r.code = kFailed;
    return r;
}
Report uninstall(const Options&, const std::wstring&) {
    Report r;
    r.code = kFailed;
    return r;
}
bool elevated() { return false; }

}  // namespace setup
}  // namespace spancom
