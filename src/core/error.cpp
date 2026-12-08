// Stub (WP-1.1 sub-task 2): tests must fail until sub-task 3.
#include "core/error.h"

namespace spancom {

const char* error_code_name(ErrorCode) { return ""; }
std::string Error::to_string() const { return std::string(); }
std::string format_os_error(std::uint32_t) { return std::string(); }
Error last_os_error(ErrorCode code, const std::string& context) { return Error(code, context); }

}  // namespace spancom
