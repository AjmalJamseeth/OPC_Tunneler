// Stub (WP-1.4 sub-task 2): tests must fail until sub-task 5.
#include "codec/messages.h"

namespace spancom {
namespace codec {

const char* message_name(std::uint16_t) { return nullptr; }
bool is_known_message(std::uint16_t) { return false; }
std::string encode(const Hello&) { return std::string(); }
std::string encode(const HelloAck&) { return std::string(); }
std::string encode(const Keepalive&) { return std::string(); }
std::string encode(const Credit&) { return std::string(); }
std::string encode(const ErrorMessage&) { return std::string(); }
std::string encode(const Close&) { return std::string(); }
bool decode(const std::string&, Hello*, CodecError*, const Limits&) { return false; }
bool decode(const std::string&, HelloAck*, CodecError*, const Limits&) { return false; }
bool decode(const std::string&, Keepalive*, CodecError*, const Limits&) { return false; }
bool decode(const std::string&, Credit*, CodecError*, const Limits&) { return false; }
bool decode(const std::string&, ErrorMessage*, CodecError*, const Limits&) { return false; }
bool decode(const std::string&, Close*, CodecError*, const Limits&) { return false; }
void write_request_id(Writer&, std::uint32_t) {}
bool read_request_id(Reader& r, std::uint32_t*) { return r.fail("stub", ""); }

}  // namespace codec
}  // namespace spancom
