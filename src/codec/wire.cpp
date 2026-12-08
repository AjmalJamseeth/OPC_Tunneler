#include "codec/wire.h"

#include <cstring>

namespace spancom {
namespace codec {

namespace {

void put_le(std::string* buf, std::uint64_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) {
        buf->push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
    }
}

void put_utf8(std::string* out, std::uint32_t cp) {
    if (cp < 0x80) {
        out->push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out->push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out->push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out->push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out->push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

// Decodes one UTF-8 (or WTF-8 surrogate) sequence at bytes[i]. Returns the
// code point and advances i, or returns false. Ranges as in RFC 3629,
// section 4, except that ED A0..BF (surrogates) is allowed when
// allow_surrogates is set.
bool next_code_point(const std::string& b, std::size_t* i, std::uint32_t* cp,
                     bool allow_surrogates) {
    const std::size_t n = b.size();
    auto at = [&b](std::size_t k) { return static_cast<unsigned char>(b[k]); };
    auto cont = [&](std::size_t k, unsigned char lo, unsigned char hi) {
        return k < n && at(k) >= lo && at(k) <= hi;
    };
    const std::size_t p = *i;
    const unsigned char c = at(p);
    if (c < 0x80) {
        *cp = c;
        *i = p + 1;
        return true;
    }
    if (c >= 0xC2 && c <= 0xDF && cont(p + 1, 0x80, 0xBF)) {
        *cp = ((c & 0x1Fu) << 6) | (at(p + 1) & 0x3Fu);
        *i = p + 2;
        return true;
    }
    bool three = false;
    if (c == 0xE0) {
        three = cont(p + 1, 0xA0, 0xBF) && cont(p + 2, 0x80, 0xBF);
    } else if ((c >= 0xE1 && c <= 0xEC) || c == 0xEE || c == 0xEF) {
        three = cont(p + 1, 0x80, 0xBF) && cont(p + 2, 0x80, 0xBF);
    } else if (c == 0xED) {
        three = cont(p + 1, 0x80, allow_surrogates ? 0xBF : 0x9F) && cont(p + 2, 0x80, 0xBF);
    }
    if (three) {
        *cp = ((c & 0x0Fu) << 12) | ((at(p + 1) & 0x3Fu) << 6) | (at(p + 2) & 0x3Fu);
        *i = p + 3;
        return true;
    }
    bool four = false;
    if (c == 0xF0) {
        four = cont(p + 1, 0x90, 0xBF) && cont(p + 2, 0x80, 0xBF) && cont(p + 3, 0x80, 0xBF);
    } else if (c >= 0xF1 && c <= 0xF3) {
        four = cont(p + 1, 0x80, 0xBF) && cont(p + 2, 0x80, 0xBF) && cont(p + 3, 0x80, 0xBF);
    } else if (c == 0xF4) {
        four = cont(p + 1, 0x80, 0x8F) && cont(p + 2, 0x80, 0xBF) && cont(p + 3, 0x80, 0xBF);
    }
    if (four) {
        *cp = ((c & 0x07u) << 18) | ((at(p + 1) & 0x3Fu) << 12) | ((at(p + 2) & 0x3Fu) << 6) |
              (at(p + 3) & 0x3Fu);
        *i = p + 4;
        return true;
    }
    return false;
}

bool valid_utf8(const std::string& b) {
    std::size_t i = 0;
    std::uint32_t cp = 0;
    while (i < b.size()) {
        if (!next_code_point(b, &i, &cp, false)) {
            return false;
        }
    }
    return true;
}

}  // namespace

std::string CodecError::to_string() const {
    if (ok()) {
        return "ok";
    }
    return check + ": " + detail + " (offset " + std::to_string(offset) + ")";
}

std::string to_wtf8(const std::wstring& text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const std::uint32_t u = static_cast<std::uint16_t>(text[i]);
        if (u >= 0xD800 && u <= 0xDBFF && i + 1 < text.size()) {
            const std::uint32_t lo = static_cast<std::uint16_t>(text[i + 1]);
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                put_utf8(&out, 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00));
                ++i;
                continue;
            }
        }
        put_utf8(&out, u);  // includes an unpaired surrogate (three bytes)
    }
    return out;
}

bool from_wtf8(const std::string& bytes, std::wstring* out) {
    std::wstring result;
    result.reserve(bytes.size());
    std::size_t i = 0;
    bool previous_high = false;  // the previous code point was a high surrogate
    while (i < bytes.size()) {
        std::uint32_t cp = 0;
        if (!next_code_point(bytes, &i, &cp, true)) {
            return false;
        }
        const bool high = cp >= 0xD800 && cp <= 0xDBFF;
        const bool low = cp >= 0xDC00 && cp <= 0xDFFF;
        // A pair must be written as one four-byte sequence, never as two
        // surrogate forms (that would make two encodings of the same text).
        if (previous_high && low) {
            return false;
        }
        previous_high = high;
        if (cp >= 0x10000) {
            result.push_back(static_cast<wchar_t>(0xD800 + ((cp - 0x10000) >> 10)));
            result.push_back(static_cast<wchar_t>(0xDC00 + ((cp - 0x10000) & 0x3FF)));
        } else {
            result.push_back(static_cast<wchar_t>(cp));
        }
    }
    *out = std::move(result);
    return true;
}

void Writer::u8(std::uint8_t v) { buf_.push_back(static_cast<char>(v)); }
void Writer::u16(std::uint16_t v) { put_le(&buf_, v, 2); }
void Writer::u32(std::uint32_t v) { put_le(&buf_, v, 4); }
void Writer::u64(std::uint64_t v) { put_le(&buf_, v, 8); }

void Writer::f32(float v) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &v, 4);
    u32(bits);
}

void Writer::f64(double v) {
    std::uint64_t bits = 0;
    std::memcpy(&bits, &v, 8);
    u64(bits);
}

void Writer::raw(const void* data, std::size_t size) {
    if (size > 0) {
        buf_.append(static_cast<const char*>(data), size);
    }
}

void Writer::bytes(const std::string& data) {
    u32(static_cast<std::uint32_t>(data.size()));
    raw(data.data(), data.size());
}

void Writer::utf8(const std::string& text) { bytes(text); }

void Writer::string(const std::wstring& text, bool is_null) {
    if (is_null) {
        u32(kNullStringLength);
        return;
    }
    bytes(to_wtf8(text));
}

Reader::Reader(const void* data, std::size_t size, const Limits& limits)
    : data_(static_cast<const std::uint8_t*>(data)), size_(size), pos_(0), limits_(limits) {}

bool Reader::charge(std::size_t bytes, const char* what) {
    if (bytes > limits_.max_decoded_bytes - charged_) {
        return fail("limit.memory", std::string(what) + " would need more than " +
                                        std::to_string(limits_.max_decoded_bytes) +
                                        " bytes of memory");
    }
    charged_ += bytes;
    return true;
}

bool Reader::fail(const char* check, const std::string& detail) {
    if (error_.ok()) {
        error_.check = check;
        error_.detail = detail;
        error_.offset = pos_;
    }
    return false;
}

bool Reader::need(std::size_t n) {
    if (!error_.ok()) {
        return false;
    }
    if (n > remaining()) {
        return fail("format.truncated", "need " + std::to_string(n) + " bytes, " +
                                            std::to_string(remaining()) + " left");
    }
    return true;
}

namespace {
std::uint64_t get_le(const std::uint8_t* p, int bytes) {
    std::uint64_t v = 0;
    for (int i = bytes - 1; i >= 0; --i) {
        v = (v << 8) | p[i];
    }
    return v;
}
}  // namespace

bool Reader::u8(std::uint8_t* v) {
    if (!need(1)) return false;
    *v = data_[pos_];
    pos_ += 1;
    return true;
}

bool Reader::u16(std::uint16_t* v) {
    if (!need(2)) return false;
    *v = static_cast<std::uint16_t>(get_le(data_ + pos_, 2));
    pos_ += 2;
    return true;
}

bool Reader::u32(std::uint32_t* v) {
    if (!need(4)) return false;
    *v = static_cast<std::uint32_t>(get_le(data_ + pos_, 4));
    pos_ += 4;
    return true;
}

bool Reader::u64(std::uint64_t* v) {
    if (!need(8)) return false;
    *v = get_le(data_ + pos_, 8);
    pos_ += 8;
    return true;
}

bool Reader::i8(std::int8_t* v) {
    std::uint8_t u = 0;
    if (!u8(&u)) return false;
    *v = static_cast<std::int8_t>(u);
    return true;
}

bool Reader::i16(std::int16_t* v) {
    std::uint16_t u = 0;
    if (!u16(&u)) return false;
    *v = static_cast<std::int16_t>(u);
    return true;
}

bool Reader::i32(std::int32_t* v) {
    std::uint32_t u = 0;
    if (!u32(&u)) return false;
    *v = static_cast<std::int32_t>(u);
    return true;
}

bool Reader::i64(std::int64_t* v) {
    std::uint64_t u = 0;
    if (!u64(&u)) return false;
    *v = static_cast<std::int64_t>(u);
    return true;
}

bool Reader::f32(float* v) {
    std::uint32_t bits = 0;
    if (!u32(&bits)) return false;
    std::memcpy(v, &bits, 4);
    return true;
}

bool Reader::f64(double* v) {
    std::uint64_t bits = 0;
    if (!u64(&bits)) return false;
    std::memcpy(v, &bits, 8);
    return true;
}

bool Reader::raw(void* out, std::size_t size) {
    if (!need(size)) return false;
    if (size > 0) {
        std::memcpy(out, data_ + pos_, size);
    }
    pos_ += size;
    return true;
}

bool Reader::bytes(std::string* out) {
    std::uint32_t len = 0;
    if (!u32(&len)) return false;
    if (len > limits_.max_bytes) {
        return fail("limit.bytes", "length " + std::to_string(len) + " exceeds " +
                                       std::to_string(limits_.max_bytes));
    }
    if (!need(len)) return false;
    out->assign(reinterpret_cast<const char*>(data_ + pos_), len);
    pos_ += len;
    return true;
}

bool Reader::utf8(std::string* out, std::size_t max_bytes) {
    const std::size_t limit = max_bytes != 0 ? max_bytes : limits_.max_string_bytes;
    std::uint32_t len = 0;
    if (!u32(&len)) return false;
    if (len > limit) {
        return fail("limit.string",
                    "length " + std::to_string(len) + " exceeds " + std::to_string(limit));
    }
    if (!need(len)) return false;
    std::string s(reinterpret_cast<const char*>(data_ + pos_), len);
    if (!valid_utf8(s)) {
        return fail("format.utf8", "a text field is not UTF-8");
    }
    pos_ += len;
    *out = std::move(s);
    return true;
}

bool Reader::string(std::wstring* out, bool* is_null) {
    std::uint32_t len = 0;
    if (!u32(&len)) return false;
    if (len == kNullStringLength) {
        out->clear();
        *is_null = true;
        return true;
    }
    if (len > limits_.max_string_bytes) {
        return fail("limit.string", "length " + std::to_string(len) + " exceeds " +
                                        std::to_string(limits_.max_string_bytes));
    }
    if (!need(len)) return false;
    const std::string bytes(reinterpret_cast<const char*>(data_ + pos_), len);
    if (!from_wtf8(bytes, out)) {
        return fail("format.utf8", "a string is not UTF-8");
    }
    pos_ += len;
    *is_null = false;
    return true;
}

bool Reader::count(std::uint32_t* out, std::size_t min_item_bytes, const char* what) {
    std::uint32_t n = 0;
    if (!u32(&n)) return false;
    if (n > limits_.max_list_count) {
        return fail("limit.count", std::string(what) + ": " + std::to_string(n) + " exceeds " +
                                       std::to_string(limits_.max_list_count));
    }
    if (min_item_bytes > 0 &&
        static_cast<std::uint64_t>(n) * min_item_bytes > static_cast<std::uint64_t>(remaining())) {
        return fail("format.truncated", std::string(what) + ": " + std::to_string(n) +
                                            " items cannot fit in " +
                                            std::to_string(remaining()) + " bytes");
    }
    *out = n;
    return true;
}

bool Reader::expect_end() {
    if (!error_.ok()) return false;
    if (remaining() != 0) {
        return fail("format.trailing", std::to_string(remaining()) + " unexpected bytes");
    }
    return true;
}

}  // namespace codec
}  // namespace spancom
