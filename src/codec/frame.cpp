// Stub (WP-1.4 sub-task 2): tests must fail until sub-task 3.
#include "codec/frame.h"

namespace spancom {
namespace codec {

std::string encode_frame(const FrameHeader&, const std::string&) { return std::string(); }
std::vector<std::string> encode_message(std::uint16_t, std::uint32_t, const std::string&,
                                        std::uint32_t*, std::size_t, bool) {
    return std::vector<std::string>();
}
FrameDecoder::FrameDecoder(const Limits& limits) : limits_(limits) {}
bool FrameDecoder::feed(const void*, std::size_t, std::vector<Message>*) {
    return fail("stub", "");
}
std::size_t FrameDecoder::buffered() const { return 0; }
bool FrameDecoder::fail(const char* check, const std::string& detail) {
    error_.check = check;
    error_.detail = detail;
    return false;
}
bool FrameDecoder::take_frame(const FrameHeader&, const std::uint8_t*, std::vector<Message>*) {
    return false;
}

}  // namespace codec
}  // namespace spancom
