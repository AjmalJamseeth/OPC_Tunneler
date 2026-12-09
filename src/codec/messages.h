// AJTP message codes and the link-level messages (M-04; Part 2, Appendix B;
// ADR-0012). Codes are grouped by range. The layouts of the OPC messages
// (sessions, groups, items, input/output, browse) are added in Phase 2.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "codec/wire.h"

namespace spancom {
namespace codec {

namespace msg {
// Control (channel 0)
const std::uint16_t kHello = 0x0001;
const std::uint16_t kHelloAck = 0x0002;
const std::uint16_t kKeepalive = 0x0003;
const std::uint16_t kKeepaliveAck = 0x0004;
const std::uint16_t kCredit = 0x0005;
const std::uint16_t kError = 0x0006;
const std::uint16_t kClose = 0x0007;
// Pairing
const std::uint16_t kEnrol = 0x0101;
const std::uint16_t kEnrolAck = 0x0102;
// Discovery
const std::uint16_t kListServers = 0x0201;
const std::uint16_t kServerList = 0x0202;
// Session
const std::uint16_t kOpen = 0x0301;
const std::uint16_t kOpenAck = 0x0302;
const std::uint16_t kCloseSession = 0x0303;
const std::uint16_t kGetStatus = 0x0304;
const std::uint16_t kStatus = 0x0305;
const std::uint16_t kShutdownNotice = 0x0306;
// Group (requests odd, results even)
const std::uint16_t kAddGroup = 0x0401;
const std::uint16_t kAddGroupResult = 0x0402;
const std::uint16_t kSetGroupState = 0x0403;
const std::uint16_t kSetGroupStateResult = 0x0404;
const std::uint16_t kRemoveGroup = 0x0405;
const std::uint16_t kRemoveGroupResult = 0x0406;
// Item
const std::uint16_t kAddItems = 0x0501;
const std::uint16_t kAddItemsResult = 0x0502;
const std::uint16_t kValidateItems = 0x0503;
const std::uint16_t kValidateItemsResult = 0x0504;
const std::uint16_t kRemoveItems = 0x0505;
const std::uint16_t kRemoveItemsResult = 0x0506;
const std::uint16_t kSetActive = 0x0507;
const std::uint16_t kSetActiveResult = 0x0508;
const std::uint16_t kSetDatatype = 0x0509;
const std::uint16_t kSetDatatypeResult = 0x050A;
const std::uint16_t kSetDeadband = 0x050B;
const std::uint16_t kSetDeadbandResult = 0x050C;
const std::uint16_t kSetSampling = 0x050D;
const std::uint16_t kSetSamplingResult = 0x050E;
const std::uint16_t kItemAttributes = 0x050F;        // ADR-0024
const std::uint16_t kItemAttributesResult = 0x0510;
// Input/output
const std::uint16_t kRead = 0x0601;
const std::uint16_t kReadResult = 0x0602;
const std::uint16_t kWrite = 0x0603;
const std::uint16_t kWriteResult = 0x0604;
const std::uint16_t kAsyncRead = 0x0605;
const std::uint16_t kAsyncWrite = 0x0606;
const std::uint16_t kRefresh = 0x0607;
const std::uint16_t kCancel = 0x0608;
const std::uint16_t kReadComplete = 0x0609;
const std::uint16_t kWriteComplete = 0x060A;
const std::uint16_t kCancelComplete = 0x060B;
// Notification
const std::uint16_t kDataChange = 0x0701;
// Browse
const std::uint16_t kBrowse = 0x0801;
const std::uint16_t kBrowseResult = 0x0802;
const std::uint16_t kGetProperties = 0x0803;
const std::uint16_t kProperties = 0x0804;
// Replay
const std::uint16_t kReplayBegin = 0x0901;
const std::uint16_t kBufferedData = 0x0902;
const std::uint16_t kReplayEnd = 0x0903;
}  // namespace msg

// "HELLO", "READ_RESULT", ...; null for an unassigned code.
const char* message_name(std::uint16_t type);
bool is_known_message(std::uint16_t type);

// Requests start with a request identifier and get exactly one response
// (Part 2, 5.5): OPEN, LIST_SERVERS, GET_STATUS, the group and item requests,
// READ, WRITE, BROWSE, GET_PROPERTIES. Responses: OPEN_ACK, SERVER_LIST,
// STATUS, the *_RESULT messages, BROWSE_RESULT, PROPERTIES.
bool is_request(std::uint16_t type);
bool is_response(std::uint16_t type);

// Field limits of the link-level messages.
const std::size_t kMaxVersions = 16;
const std::size_t kMaxNodeIdBytes = 64;
const std::size_t kMaxBuildBytes = 128;
const std::size_t kMaxCheckBytes = 64;
const std::size_t kMaxTextBytes = 1024;

// HELLO: protocol versions supported, node identifier, build, capability
// bits, clock (100 ns units since 1601-01-01 UTC). Part 2, 5.5 step 3.
struct Hello {
    std::vector<std::uint16_t> versions;
    std::string node_id;
    std::string build;
    std::uint64_t capabilities = 0;
    std::uint64_t clock_utc = 0;
    bool operator==(const Hello& o) const {
        return versions == o.versions && node_id == o.node_id && build == o.build &&
               capabilities == o.capabilities && clock_utc == o.clock_utc;
    }
};

// HELLO_ACK: the version adopted and the agreed capabilities.
struct HelloAck {
    std::uint16_t version = 0;
    std::uint64_t capabilities = 0;
    std::uint64_t clock_utc = 0;
    bool operator==(const HelloAck& o) const {
        return version == o.version && capabilities == o.capabilities && clock_utc == o.clock_utc;
    }
};

// KEEPALIVE and KEEPALIVE_ACK: the ACK returns the token unchanged, so the
// sender can measure the round-trip time.
struct Keepalive {
    std::uint64_t token = 0;
};

// CREDIT: bytes the receiver grants on the frame's channel.
struct Credit {
    std::uint32_t bytes = 0;
};

// ERROR: a tunnel error code, the named check, plain-language text. The
// sender closes the link after it (Part 2, 5.5 "Robustness").
struct ErrorMessage {
    std::uint32_t code = 0;
    std::string check;
    std::string text;
};

// CLOSE: an orderly close with a reason.
struct Close {
    std::uint32_t code = 0;
    std::string text;
};

// ENROL (pairing, WP-1.6): the one-time token (exactly 32 bytes) and the
// importer's node identifier. Sent by the importer as the first message.
struct Enrol {
    std::string token;
    std::string node_id;
};

// ENROL_ACK: code 0 when the token was accepted; otherwise the link closes.
struct EnrolAck {
    std::uint32_t code = 0;
    std::string text;
};

std::string encode(const Enrol& m);
std::string encode(const EnrolAck& m);
bool decode(const std::string& payload, Enrol* m, CodecError* e, const Limits& l = Limits());
bool decode(const std::string& payload, EnrolAck* m, CodecError* e, const Limits& l = Limits());

std::string encode(const Hello& m);
std::string encode(const HelloAck& m);
std::string encode(const Keepalive& m);
std::string encode(const Credit& m);
std::string encode(const ErrorMessage& m);
std::string encode(const Close& m);

bool decode(const std::string& payload, Hello* m, CodecError* e, const Limits& l = Limits());
bool decode(const std::string& payload, HelloAck* m, CodecError* e, const Limits& l = Limits());
bool decode(const std::string& payload, Keepalive* m, CodecError* e, const Limits& l = Limits());
bool decode(const std::string& payload, Credit* m, CodecError* e, const Limits& l = Limits());
bool decode(const std::string& payload, ErrorMessage* m, CodecError* e,
            const Limits& l = Limits());
bool decode(const std::string& payload, Close* m, CodecError* e, const Limits& l = Limits());

// Every OPC request and its response start with a u32 request identifier
// (Part 2, 5.5 "Request and response").
void write_request_id(Writer& w, std::uint32_t id);
bool read_request_id(Reader& r, std::uint32_t* id);

}  // namespace codec
}  // namespace spancom
