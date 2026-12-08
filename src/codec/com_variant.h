// Conversion between COM VARIANTs and codec values (M-04, DA-004). Used by
// the facade and the connector (Phase 2); bit-exact both ways for every type
// the codec carries (tests/citations/variant-types.md).
#pragma once

#include <windows.h>
#include <oaidl.h>

#include <cstdint>

#include "codec/value.h"

namespace spancom {
namespace codec {

// VARIANT to value. Returns S_OK, or TUNNEL_E_TYPE_NOT_SUPPORTED for
// interfaces, records, by-reference values and unknown types, or
// TUNNEL_E_TOO_LARGE for arrays over the limits.
HRESULT to_value(const VARIANT& in, Value* out, const Limits& limits = Limits());

// Value to VARIANT. *out must be empty or cleared; the caller owns the result
// and calls VariantClear. Returns S_OK, E_OUTOFMEMORY or
// TUNNEL_E_TYPE_NOT_SUPPORTED.
HRESULT to_variant(const Value& in, VARIANT* out);

}  // namespace codec
}  // namespace spancom
