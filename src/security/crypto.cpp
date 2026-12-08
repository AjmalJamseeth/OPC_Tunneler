// Stub (WP-1.3 sub-task 2): tests must fail until sub-task 3.
#include "security/crypto.h"

namespace spancom {
namespace security {

CryptoScope::CryptoScope() {}
CryptoScope::~CryptoScope() {}
std::string sha256_hex(const std::uint8_t*, std::size_t) { return std::string(); }
std::string normalise_fingerprint(const std::string&) { return std::string(); }
Error random_bytes(std::uint8_t*, std::size_t) { return Error(ErrorCode::internal, "stub"); }

}  // namespace security
}  // namespace spancom
