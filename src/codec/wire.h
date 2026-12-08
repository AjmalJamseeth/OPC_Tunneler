// Wire primitives of the AJTP protocol (M-04; ADR-0012). Little-endian
// integers, IEEE 754 reals copied bit for bit, length-prefixed byte strings
// and strings. The reader checks every length and count against a limit and
// against the bytes actually left before it allocates (NFR-004); a failure
// names the check that failed.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace spancom {
namespace codec {

// Limits on everything a peer can make the decoder allocate. Defaults from
// the WP-1.4 brief.
struct Limits {
    std::size_t max_frame_payload = 1u * 1024u * 1024u;
    std::size_t max_message = 16u * 1024u * 1024u;
    std::size_t max_reassembly = 32u * 1024u * 1024u;   // all channels together
    std::size_t max_reassembly_channels = 256;
    std::size_t max_string_bytes = 1u * 1024u * 1024u;
    std::size_t max_bytes = 16u * 1024u * 1024u;        // byte strings
    std::size_t max_array_elements = 4000000;
    std::size_t max_array_dims = 8;
    std::size_t max_variant_depth = 4;
    std::size_t max_list_count = 100000;
    // Memory one decode may allocate for decoded values, counted before it
    // is allocated (limit.memory). The wire size alone does not bound it: a
    // 2-byte VARIANT on the wire takes about 80 bytes in memory (R-07).
    std::size_t max_decoded_bytes = 64u * 1024u * 1024u;
};

// Why decoding stopped. check is a stable name such as "limit.string" or
// "format.truncated"; empty means no error.
struct CodecError {
    std::string check;
    std::string detail;
    std::size_t offset = 0;

    bool ok() const { return check.empty(); }
    // "limit.string: length 70000 exceeds 65536 (offset 12)"
    std::string to_string() const;
};

// UTF-16 to UTF-8, encoding an unpaired surrogate like any other code point
// (three bytes), so that every UTF-16 string round-trips (ADR-0012).
std::string to_wtf8(const std::wstring& text);
// The reverse. Refuses byte sequences that are not UTF-8 (other than the
// surrogate forms above); returns false then.
bool from_wtf8(const std::string& bytes, std::wstring* out);

const std::uint32_t kNullStringLength = 0xFFFFFFFFu;

class Writer {
public:
    void u8(std::uint8_t v);
    void u16(std::uint16_t v);
    void u32(std::uint32_t v);
    void u64(std::uint64_t v);
    void i8(std::int8_t v) { u8(static_cast<std::uint8_t>(v)); }
    void i16(std::int16_t v) { u16(static_cast<std::uint16_t>(v)); }
    void i32(std::int32_t v) { u32(static_cast<std::uint32_t>(v)); }
    void i64(std::int64_t v) { u64(static_cast<std::uint64_t>(v)); }
    void f32(float v);
    void f64(double v);
    // Bytes without a length.
    void raw(const void* data, std::size_t size);
    // u32 length, then the bytes.
    void bytes(const std::string& data);
    // u32 length, then UTF-8 bytes (the text is already UTF-8).
    void utf8(const std::string& text);
    // u32 length, then WTF-8 of the UTF-16 text; or the null-string marker.
    void string(const std::wstring& text, bool is_null = false);

    const std::string& data() const { return buf_; }
    std::string take() { return std::move(buf_); }
    std::size_t size() const { return buf_.size(); }

private:
    std::string buf_;
};

class Reader {
public:
    Reader(const void* data, std::size_t size, const Limits& limits);

    bool u8(std::uint8_t* v);
    bool u16(std::uint16_t* v);
    bool u32(std::uint32_t* v);
    bool u64(std::uint64_t* v);
    bool i8(std::int8_t* v);
    bool i16(std::int16_t* v);
    bool i32(std::int32_t* v);
    bool i64(std::int64_t* v);
    bool f32(float* v);
    bool f64(double* v);
    bool raw(void* out, std::size_t size);
    // A byte string (limit.bytes).
    bool bytes(std::string* out);
    // A UTF-8 string of at most max_bytes (limit.string or the given limit).
    bool utf8(std::string* out, std::size_t max_bytes = 0);
    // A string as written by Writer::string (limit.string, format.utf8).
    bool string(std::wstring* out, bool* is_null);
    // A count of items that follow, each at least min_item_bytes long:
    // refused above max_list_count or above what the remaining input can
    // hold (limit.count).
    bool count(std::uint32_t* out, std::size_t min_item_bytes, const char* what);

    // Counts memory about to be allocated for decoded data against
    // max_decoded_bytes (limit.memory). Call before allocating.
    bool charge(std::size_t bytes, const char* what);

    // Refuses trailing bytes (format.trailing).
    bool expect_end();

    std::size_t remaining() const { return size_ - pos_; }
    std::size_t offset() const { return pos_; }
    const Limits& limits() const { return limits_; }
    const CodecError& error() const { return error_; }
    bool ok() const { return error_.ok(); }

    // Records the first failure; always returns false.
    bool fail(const char* check, const std::string& detail);

private:
    bool need(std::size_t n);

    const std::uint8_t* data_;
    std::size_t size_;
    std::size_t pos_;
    const Limits limits_;  // a copy: callers may pass a temporary
    std::size_t charged_ = 0;  // charge()
    CodecError error_;
};

}  // namespace codec
}  // namespace spancom
