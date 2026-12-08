// Stub (WP-1.4 sub-task 2): tests must fail until sub-task 3.
#include "codec/wire.h"

namespace spancom {
namespace codec {

std::string CodecError::to_string() const { return check; }
std::string to_wtf8(const std::wstring&) { return std::string(); }
bool from_wtf8(const std::string&, std::wstring*) { return false; }
void Writer::u8(std::uint8_t) {}
void Writer::u16(std::uint16_t) {}
void Writer::u32(std::uint32_t) {}
void Writer::u64(std::uint64_t) {}
void Writer::f32(float) {}
void Writer::f64(double) {}
void Writer::raw(const void*, std::size_t) {}
void Writer::bytes(const std::string&) {}
void Writer::utf8(const std::string&) {}
void Writer::string(const std::wstring&, bool) {}
Reader::Reader(const void* data, std::size_t size, const Limits& limits)
    : data_(static_cast<const std::uint8_t*>(data)), size_(size), pos_(0), limits_(limits) {}
bool Reader::fail(const char* check, const std::string& detail) {
    if (error_.ok()) {
        error_.check = check;
        error_.detail = detail;
        error_.offset = pos_;
    }
    return false;
}
bool Reader::need(std::size_t) { return fail("stub", ""); }
bool Reader::u8(std::uint8_t*) { return fail("stub", ""); }
bool Reader::u16(std::uint16_t*) { return fail("stub", ""); }
bool Reader::u32(std::uint32_t*) { return fail("stub", ""); }
bool Reader::u64(std::uint64_t*) { return fail("stub", ""); }
bool Reader::i8(std::int8_t*) { return fail("stub", ""); }
bool Reader::i16(std::int16_t*) { return fail("stub", ""); }
bool Reader::i32(std::int32_t*) { return fail("stub", ""); }
bool Reader::i64(std::int64_t*) { return fail("stub", ""); }
bool Reader::f32(float*) { return fail("stub", ""); }
bool Reader::f64(double*) { return fail("stub", ""); }
bool Reader::raw(void*, std::size_t) { return fail("stub", ""); }
bool Reader::bytes(std::string*) { return fail("stub", ""); }
bool Reader::utf8(std::string*, std::size_t) { return fail("stub", ""); }
bool Reader::string(std::wstring*, bool*) { return fail("stub", ""); }
bool Reader::count(std::uint32_t*, std::size_t, const char*) { return fail("stub", ""); }
bool Reader::expect_end() { return fail("stub", ""); }

}  // namespace codec
}  // namespace spancom
