// Stub (WP-1.3 sub-task 2): tests must fail until sub-task 3.
#include "security/secret_store.h"

namespace spancom {
namespace security {

const char* const kSidLocalSystem = "S-1-5-18";
const char* const kSidLocalService = "S-1-5-19";
const char* const kSidNetworkService = "S-1-5-20";

Result<std::string> protect(const std::string&) { return Error(ErrorCode::internal, "stub"); }
Result<std::string> unprotect(const std::string&) { return Error(ErrorCode::internal, "stub"); }
Result<std::string> current_account_sid() { return Error(ErrorCode::internal, "stub"); }
Error write_secret_file(const std::wstring&, const std::string&, const std::string&) {
    return Error(ErrorCode::internal, "stub");
}
Result<std::string> read_secret_file(const std::wstring&) {
    return Error(ErrorCode::internal, "stub");
}
Result<std::string> file_access_list(const std::wstring&) {
    return Error(ErrorCode::internal, "stub");
}

}  // namespace security
}  // namespace spancom
