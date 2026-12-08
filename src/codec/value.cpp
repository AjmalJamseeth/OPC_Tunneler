#include "codec/value.h"

#include <cstring>

namespace spancom {
namespace codec {

namespace {

const std::uint16_t kTypeMask = 0x0FFF;
const std::size_t kStringMinBytes = 4;    // a string is at least its length field
const std::size_t kDecimalBytes = 14;     // scale, sign, hi32, lo64
const std::size_t kValueMinBytes = 2;     // a value is at least its type field

bool element_carried(std::uint16_t element) {
    return fixed_size(element) > 0 || element == kVtBstr || element == kVtDecimal ||
           element == kVtVariant;
}

}  // namespace

std::size_t fixed_size(std::uint16_t vt) {
    switch (vt) {
    case kVtI1: case kVtUi1: return 1;
    case kVtI2: case kVtUi2: case kVtBool: return 2;
    case kVtI4: case kVtUi4: case kVtInt: case kVtUint: case kVtR4: case kVtError: return 4;
    case kVtI8: case kVtUi8: case kVtR8: case kVtCy: case kVtDate: return 8;
    default: return 0;
    }
}

bool is_carried_scalar(std::uint16_t vt) {
    return vt == kVtEmpty || vt == kVtNull || vt == kVtBstr || vt == kVtDecimal ||
           fixed_size(vt) > 0;
}

bool is_carried(std::uint16_t vt) {
    if ((vt & kVtArray) != 0) {
        if ((vt & ~(kVtArray | kTypeMask)) != 0) {
            return false;  // VT_VECTOR, VT_BYREF or reserved bits
        }
        return element_carried(static_cast<std::uint16_t>(vt & kTypeMask));
    }
    return is_carried_scalar(vt);
}

std::size_t ArrayData::element_count() const {
    if (bounds.empty()) {
        return 0;
    }
    std::size_t n = 1;
    for (const ArrayBound& b : bounds) {
        n *= b.count;
    }
    return n;
}

bool Value::operator==(const Value& o) const {
    if (vt != o.vt) {
        return false;
    }
    if (is_array()) {
        if (!array || !o.array) {
            return !array && !o.array;
        }
        const ArrayData& a = *array;
        const ArrayData& b = *o.array;
        return a.element_vt == b.element_vt && a.bounds == b.bounds && a.fixed == b.fixed &&
               a.strings == b.strings && a.string_null == b.string_null &&
               a.decimals == b.decimals && a.variants == b.variants;
    }
    if (vt == kVtBstr) {
        return str_null == o.str_null && (str_null || str == o.str);
    }
    if (vt == kVtDecimal) {
        return dec == o.dec;
    }
    if (fixed_size(vt) > 0) {
        return bits == o.bits;
    }
    return true;  // EMPTY, NULL
}

namespace {

void write_fixed(Writer& w, std::uint64_t bits, std::size_t size) {
    for (std::size_t i = 0; i < size; ++i) {
        w.u8(static_cast<std::uint8_t>((bits >> (8 * i)) & 0xFF));
    }
}

void write_decimal(Writer& w, const Decimal& d) {
    w.u8(d.scale);
    w.u8(d.sign);
    w.u32(d.hi32);
    w.u64(d.lo64);
}

bool read_decimal(Reader& r, Decimal* d) {
    return r.u8(&d->scale) && r.u8(&d->sign) && r.u32(&d->hi32) && r.u64(&d->lo64);
}

}  // namespace

void encode_value(Writer& w, const Value& v) {
    w.u16(v.vt);
    if (v.is_array()) {
        static const ArrayData kEmpty;
        const ArrayData& a = v.array ? *v.array : kEmpty;
        w.u8(static_cast<std::uint8_t>(a.bounds.size()));
        for (const ArrayBound& b : a.bounds) {
            w.u32(b.count);
            w.i32(b.lower);
        }
        const std::uint16_t element = static_cast<std::uint16_t>(v.vt & kTypeMask);
        if (fixed_size(element) > 0) {
            w.raw(a.fixed.data(), a.fixed.size());
        } else if (element == kVtBstr) {
            for (std::size_t i = 0; i < a.strings.size(); ++i) {
                w.string(a.strings[i], i < a.string_null.size() && a.string_null[i] != 0);
            }
        } else if (element == kVtDecimal) {
            for (const Decimal& d : a.decimals) {
                write_decimal(w, d);
            }
        } else if (element == kVtVariant) {
            for (const Value& e : a.variants) {
                encode_value(w, e);
            }
        }
        return;
    }
    if (v.vt == kVtBstr) {
        w.string(v.str, v.str_null);
    } else if (v.vt == kVtDecimal) {
        write_decimal(w, v.dec);
    } else {
        write_fixed(w, v.bits, fixed_size(v.vt));
    }
}

bool decode_value(Reader& r, Value* out, std::size_t depth) {
    const Limits& limits = r.limits();
    if (depth > limits.max_variant_depth) {
        return r.fail("limit.variant_depth", "values nested deeper than " +
                                                 std::to_string(limits.max_variant_depth));
    }
    std::uint16_t vt = 0;
    if (!r.u16(&vt)) {
        return false;
    }
    if (!is_carried(vt)) {
        return r.fail("format.vt", "value type " + std::to_string(vt) + " cannot be carried");
    }
    Value v;
    v.vt = vt;
    if ((vt & kVtArray) == 0) {
        if (vt == kVtBstr) {
            if (!r.string(&v.str, &v.str_null)) return false;
        } else if (vt == kVtDecimal) {
            if (!read_decimal(r, &v.dec)) return false;
        } else {
            const std::size_t size = fixed_size(vt);
            for (std::size_t i = 0; i < size; ++i) {
                std::uint8_t b = 0;
                if (!r.u8(&b)) return false;
                v.bits |= static_cast<std::uint64_t>(b) << (8 * i);
            }
        }
        *out = std::move(v);
        return true;
    }
    std::uint8_t dims = 0;
    if (!r.u8(&dims)) return false;
    if (dims == 0) {
        return r.fail("format.array_dims", "an array has no dimensions");
    }
    if (dims > limits.max_array_dims) {
        return r.fail("limit.array_dims", std::to_string(dims) + " dimensions exceed " +
                                              std::to_string(limits.max_array_dims));
    }
    std::shared_ptr<ArrayData> a = std::make_shared<ArrayData>();
    a->element_vt = static_cast<std::uint16_t>(vt & kTypeMask);
    std::uint64_t count = 1;
    for (std::uint8_t d = 0; d < dims; ++d) {
        ArrayBound b;
        if (!r.u32(&b.count) || !r.i32(&b.lower)) return false;
        // Every index must be a 32-bit signed number, as COM requires
        // (review finding R-14).
        if (b.count > 0 &&
            static_cast<std::int64_t>(b.lower) + static_cast<std::int64_t>(b.count) - 1 >
                2147483647LL) {
            return r.fail("format.array_bounds",
                          "lower bound " + std::to_string(b.lower) + " with " +
                              std::to_string(b.count) + " elements leaves the index range");
        }
        count *= b.count;  // at most 2^32 per step: checked before it can overflow
        if (count > limits.max_array_elements) {
            return r.fail("limit.array_elements", "array of more than " +
                                                      std::to_string(limits.max_array_elements) +
                                                      " elements");
        }
        a->bounds.push_back(b);
    }
    const std::size_t n = static_cast<std::size_t>(count);
    const std::uint16_t element = a->element_vt;
    const std::size_t fixed = fixed_size(element);
    const std::size_t min_each = fixed > 0                ? fixed
                                 : element == kVtBstr    ? kStringMinBytes
                                 : element == kVtDecimal ? kDecimalBytes
                                                         : kValueMinBytes;
    // Nothing is allocated for elements that the input cannot contain.
    if (static_cast<std::uint64_t>(n) * min_each > r.remaining()) {
        return r.fail("format.truncated", std::to_string(n) + " elements cannot fit in " +
                                              std::to_string(r.remaining()) + " bytes");
    }
    // The memory the elements take once decoded, charged before allocating
    // (review finding R-07). String contents are charged as they are read.
    const std::size_t memory_each = fixed > 0                ? fixed
                                    : element == kVtBstr    ? sizeof(std::wstring) + 1
                                    : element == kVtDecimal ? sizeof(Decimal)
                                                            : sizeof(Value);
    if (!r.charge(sizeof(ArrayData) + n * memory_each, "an array")) {
        return false;
    }
    if (fixed > 0) {
        a->fixed.resize(n * fixed);
        if (!r.raw(a->fixed.data(), a->fixed.size())) return false;
    } else if (element == kVtBstr) {
        a->strings.resize(n);
        a->string_null.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            bool is_null = false;
            if (!r.string(&a->strings[i], &is_null)) return false;
            if (!r.charge(a->strings[i].size() * sizeof(wchar_t), "a string")) return false;
            a->string_null[i] = is_null ? 1 : 0;
        }
    } else if (element == kVtDecimal) {
        a->decimals.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            if (!read_decimal(r, &a->decimals[i])) return false;
        }
    } else {
        a->variants.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            if (!decode_value(r, &a->variants[i], depth + 1)) return false;
        }
    }
    v.array = a;
    *out = std::move(v);
    return true;
}

}  // namespace codec
}  // namespace spancom
