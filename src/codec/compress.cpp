// Stub (WP-1.7 sub-task 2): tests must fail until sub-task 3.
#include "codec/compress.h"

namespace spancom {
namespace codec {

std::string compress(const std::string&) { return std::string(); }
bool decompress(const std::string&, std::size_t, std::string*, std::string* reason) {
    *reason = "stub";
    return false;
}

}  // namespace codec
}  // namespace spancom
