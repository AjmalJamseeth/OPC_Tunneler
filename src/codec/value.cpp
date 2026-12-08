// Stub (WP-1.4 sub-task 2): tests must fail until sub-task 4.
#include "codec/value.h"

namespace spancom {
namespace codec {

std::size_t fixed_size(std::uint16_t) { return 0; }
bool is_carried_scalar(std::uint16_t) { return false; }
bool is_carried(std::uint16_t) { return false; }
std::size_t ArrayData::element_count() const { return 0; }
bool Value::operator==(const Value&) const { return false; }
void encode_value(Writer&, const Value&) {}
bool decode_value(Reader& r, Value*, std::size_t) { return r.fail("stub", ""); }

}  // namespace codec
}  // namespace spancom
