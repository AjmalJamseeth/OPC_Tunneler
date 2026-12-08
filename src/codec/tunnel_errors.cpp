// Stub (WP-1.4 sub-task 2): tests must fail until sub-task 5.
#include "codec/tunnel_errors.h"

namespace spancom {
namespace codec {

bool is_tunnel_error(std::uint32_t) { return false; }
const char* tunnel_error_text(std::uint32_t) { return nullptr; }

}  // namespace codec
}  // namespace spancom
