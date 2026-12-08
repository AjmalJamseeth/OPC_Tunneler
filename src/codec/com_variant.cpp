// Stub (WP-1.4 sub-task 2): tests must fail until sub-task 4.
#include "codec/com_variant.h"

namespace spancom {
namespace codec {

HRESULT to_value(const VARIANT&, Value*, const Limits&) { return E_NOTIMPL; }
HRESULT to_variant(const Value&, VARIANT*) { return E_NOTIMPL; }

}  // namespace codec
}  // namespace spancom
