// Values: a platform-neutral form of a COM VARIANT, encoded bit-exact
// (M-04, DA-004; types cited in tests/citations/variant-types.md).
//
// Encoding of a value:
//   u16 vt, then
//     VT_EMPTY, VT_NULL            nothing
//     fixed-size types             the value's bytes, little-endian
//     VT_BSTR                      string (Writer::string, null marker kept)
//     VT_DECIMAL                   u8 scale, u8 sign, u32 hi32, u64 lo64
//     VT_ARRAY | element type      u8 dimensions, per dimension u32 count and
//                                  i32 lower bound, then the elements in
//                                  safe-array order: fixed-size ones as one
//                                  block, strings and decimals one after the
//                                  other, VARIANT elements as values
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "codec/wire.h"

namespace spancom {
namespace codec {

// VARENUM values (wtypes.h).
const std::uint16_t kVtEmpty = 0;
const std::uint16_t kVtNull = 1;
const std::uint16_t kVtI2 = 2;
const std::uint16_t kVtI4 = 3;
const std::uint16_t kVtR4 = 4;
const std::uint16_t kVtR8 = 5;
const std::uint16_t kVtCy = 6;
const std::uint16_t kVtDate = 7;
const std::uint16_t kVtBstr = 8;
const std::uint16_t kVtError = 10;
const std::uint16_t kVtBool = 11;
const std::uint16_t kVtVariant = 12;
const std::uint16_t kVtDecimal = 14;
const std::uint16_t kVtI1 = 16;
const std::uint16_t kVtUi1 = 17;
const std::uint16_t kVtUi2 = 18;
const std::uint16_t kVtUi4 = 19;
const std::uint16_t kVtI8 = 20;
const std::uint16_t kVtUi8 = 21;
const std::uint16_t kVtInt = 22;
const std::uint16_t kVtUint = 23;
const std::uint16_t kVtArray = 0x2000;

// Size in bytes of a fixed-size scalar type; 0 for others.
std::size_t fixed_size(std::uint16_t vt);
// A scalar type the codec carries.
bool is_carried_scalar(std::uint16_t vt);
// A type the codec carries: a carried scalar, or VT_ARRAY with a carried
// element type (not EMPTY or NULL) or VARIANT.
bool is_carried(std::uint16_t vt);

struct Decimal {
    std::uint8_t scale = 0;
    std::uint8_t sign = 0;
    std::uint32_t hi32 = 0;
    std::uint64_t lo64 = 0;
    bool operator==(const Decimal& o) const {
        return scale == o.scale && sign == o.sign && hi32 == o.hi32 && lo64 == o.lo64;
    }
};

struct ArrayBound {
    std::uint32_t count = 0;
    std::int32_t lower = 0;
    bool operator==(const ArrayBound& o) const { return count == o.count && lower == o.lower; }
};

class Value;

struct ArrayData {
    std::uint16_t element_vt = 0;
    std::vector<ArrayBound> bounds;           // one per dimension, safe-array order
    std::vector<std::uint8_t> fixed;          // fixed-size elements, little-endian
    std::vector<std::wstring> strings;        // VT_BSTR elements
    std::vector<std::uint8_t> string_null;    // 1 where the BSTR element is null
    std::vector<Decimal> decimals;            // VT_DECIMAL elements
    std::vector<Value> variants;              // VT_VARIANT elements

    // Product of the dimension counts (0 for an empty array).
    std::size_t element_count() const;
};

class Value {
public:
    Value() = default;

    std::uint16_t vt = kVtEmpty;
    // Fixed-size scalars: the value's bits, low bytes first (a VT_I2 uses the
    // low 16 bits, VT_R8 all 64 bits of the IEEE 754 pattern, and so on).
    std::uint64_t bits = 0;
    std::wstring str;          // VT_BSTR
    bool str_null = false;     // VT_BSTR: a null BSTR
    Decimal dec;               // VT_DECIMAL
    std::shared_ptr<ArrayData> array;  // VT_ARRAY

    bool is_array() const { return (vt & kVtArray) != 0; }

    // Bit-exact equality, arrays compared element by element.
    bool operator==(const Value& o) const;
    bool operator!=(const Value& o) const { return !(*this == o); }
};

void encode_value(Writer& w, const Value& v);
// Decodes one value; depth counts VARIANT nesting (0 at the top).
bool decode_value(Reader& r, Value* out, std::size_t depth = 0);

}  // namespace codec
}  // namespace spancom
