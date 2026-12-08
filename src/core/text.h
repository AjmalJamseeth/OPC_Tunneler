// Conversions between UTF-8 (used inside the product and on the wire) and
// UTF-16 (used by Windows and COM).
#pragma once

#include <string>

namespace spancom {

// Invalid UTF-16 (a lone surrogate) becomes U+FFFD.
std::string to_utf8(const std::wstring& text);
// Invalid UTF-8 becomes U+FFFD.
std::wstring from_utf8(const std::string& text);

}  // namespace spancom
