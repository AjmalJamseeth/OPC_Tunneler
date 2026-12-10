// WP-1.4: link-level messages, message codes, tunnel error codes (ADR-0012).
#include <windows.h>

#include <cstdio>
#include <string>

#include "codec/messages.h"
#include "codec/tunnel_errors.h"
#include "testrunner.h"

namespace codec = spancom::codec;
namespace msg = spancom::codec::msg;

namespace {

std::string hex(const std::string& s) {
    static const char d[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (!out.empty()) {
            out += ' ';
        }
        out += d[c >> 4];
        out += d[c & 15];
    }
    return out;
}

}  // namespace

TEST_CASE("codec.messages_link_level") {
    codec::CodecError e;

    codec::Hello h;
    h.versions = {1, 2};
    h.node_id = "plant-gw-1";
    h.build = "SpanCOM OPC Tunneler 0.1.0 (modern, x64)";
    h.capabilities = 0x0000000000000005ull;
    h.clock_utc = 0x01DB4A1234567890ull;
    codec::Hello h2;
    CHECK(codec::decode(codec::encode(h), &h2, &e));
    CHECK(h2 == h);

    codec::HelloAck a;
    a.version = 2;
    a.capabilities = 1;
    a.clock_utc = 42;
    codec::HelloAck a2;
    CHECK(codec::decode(codec::encode(a), &a2, &e) && a2 == a);

    codec::Keepalive k;
    k.token = 0x1122334455667788ull;
    CHECK_STR_EQ(hex(codec::encode(k)), "88 77 66 55 44 33 22 11");
    codec::Keepalive k2;
    CHECK(codec::decode(codec::encode(k), &k2, &e) && k2.token == k.token);

    codec::Credit c;
    c.bytes = 65536;
    CHECK_STR_EQ(hex(codec::encode(c)), "00 00 01 00");

    codec::ErrorMessage em;
    em.code = codec::TUNNEL_E_PROTOCOL;
    em.check = "limit.string";
    em.text = "string length 70000 exceeds 65536";
    codec::ErrorMessage em2;
    CHECK(codec::decode(codec::encode(em), &em2, &e));
    CHECK(em2.code == em.code && em2.check == em.check && em2.text == em.text);

    codec::Close cl;
    cl.code = 0;
    cl.text = "service stopping";
    codec::Close cl2;
    CHECK(codec::decode(codec::encode(cl), &cl2, &e) && cl2.text == cl.text);

    // Field limits and format checks.
    codec::Hello many;
    for (int i = 0; i < 17; ++i) {
        many.versions.push_back(static_cast<std::uint16_t>(i + 1));
    }
    CHECK(!codec::decode(codec::encode(many), &h2, &e));
    CHECK_STR_EQ(e.check, "limit.versions");
    codec::Hello none;
    CHECK(!codec::decode(codec::encode(none), &h2, &e));
    CHECK_STR_EQ(e.check, "format.versions");
    codec::Hello long_id = h;
    long_id.node_id = std::string(65, 'n');
    CHECK(!codec::decode(codec::encode(long_id), &h2, &e));
    CHECK_STR_EQ(e.check, "limit.string");
    CHECK(!codec::decode(codec::encode(k) + "x", &k2, &e));
    CHECK_STR_EQ(e.check, "format.trailing");
    CHECK(!codec::decode(std::string("\x01\x02", 2), &k2, &e));
    CHECK_STR_EQ(e.check, "format.truncated");
    codec::ErrorMessage long_text = em;
    long_text.text = std::string(1025, 't');
    CHECK(!codec::decode(codec::encode(long_text), &em2, &e));
    CHECK_STR_EQ(e.check, "limit.string");
}

TEST_CASE("codec.message_codes") {
    CHECK_STR_EQ(codec::message_name(msg::kHello), "HELLO");
    CHECK_STR_EQ(codec::message_name(msg::kReadResult), "READ_RESULT");
    CHECK_STR_EQ(codec::message_name(msg::kDataChange), "DATA_CHANGE");
    CHECK_STR_EQ(codec::message_name(msg::kReplayEnd), "REPLAY_END");
    CHECK(codec::message_name(0x7777) == nullptr);
    CHECK(codec::is_known_message(msg::kEnrolAck));
    CHECK(!codec::is_known_message(0));
    // Every code of Part 2, Appendix B has a name, and names are unique.
    const std::uint16_t all[] = {
        msg::kHello, msg::kHelloAck, msg::kKeepalive, msg::kKeepaliveAck, msg::kCredit,
        msg::kError, msg::kClose, msg::kEnrol, msg::kEnrolAck, msg::kListServers,
        msg::kServerList, msg::kOpen, msg::kOpenAck, msg::kCloseSession, msg::kGetStatus,
        msg::kStatus, msg::kShutdownNotice, msg::kAddGroup, msg::kAddGroupResult,
        msg::kSetGroupState, msg::kSetGroupStateResult, msg::kRemoveGroup,
        msg::kRemoveGroupResult, msg::kAddItems, msg::kAddItemsResult, msg::kValidateItems,
        msg::kValidateItemsResult, msg::kRemoveItems, msg::kRemoveItemsResult, msg::kSetActive,
        msg::kSetActiveResult, msg::kSetDatatype, msg::kSetDatatypeResult, msg::kSetDeadband,
        msg::kSetDeadbandResult, msg::kSetSampling, msg::kSetSamplingResult, msg::kItemAttributes,
        msg::kItemAttributesResult, msg::kRead,
        msg::kReadResult, msg::kWrite, msg::kWriteResult, msg::kAsyncRead, msg::kAsyncWrite,
        msg::kRefresh, msg::kCancel, msg::kReadComplete, msg::kWriteComplete,
        msg::kCancelComplete, msg::kDataChange, msg::kBrowse, msg::kBrowseResult,
        msg::kGetProperties, msg::kProperties, msg::kReplayBegin, msg::kBufferedData,
        msg::kReplayEnd};
    for (std::size_t i = 0; i < sizeof all / sizeof all[0]; ++i) {
        const char* n = codec::message_name(all[i]);
        CHECK(n != nullptr);
        for (std::size_t j = 0; j < i && n != nullptr; ++j) {
            CHECK(all[i] != all[j]);
            const char* m = codec::message_name(all[j]);
            CHECK(m == nullptr || std::string(m) != n);
        }
    }
    // The request identifier envelope.
    codec::Writer w;
    codec::write_request_id(w, 0xDEADBEEFu);
    CHECK_STR_EQ(hex(w.data()), "EF BE AD DE");
    codec::Reader r(w.data().data(), w.size(), codec::Limits());
    std::uint32_t id = 0;
    CHECK(codec::read_request_id(r, &id) && id == 0xDEADBEEFu);
}

TEST_CASE("codec.tunnel_errors") {
    const std::uint32_t codes[] = {
        codec::TUNNEL_E_LINK_DOWN,       codec::TUNNEL_E_TIMEOUT,
        codec::TUNNEL_E_INTERRUPTED,     codec::TUNNEL_E_NOT_EXPOSED,
        codec::TUNNEL_E_READ_ONLY,       codec::TUNNEL_E_RULE_DENIED,
        codec::TUNNEL_E_AUDIT_FAILED,    codec::TUNNEL_E_NOT_LICENSED,
        codec::TUNNEL_E_PROTOCOL,        codec::TUNNEL_E_SERVER_UNAVAILABLE,
        codec::TUNNEL_E_TYPE_NOT_SUPPORTED, codec::TUNNEL_E_TOO_LARGE,
        codec::TUNNEL_E_BUSY};
    for (std::uint32_t c : codes) {
        CHECK((c & 0x80000000u) != 0);              // severity: error
        CHECK((c & 0x20000000u) != 0);              // customer-defined
        CHECK(((c >> 16) & 0x7FFu) == 0x0A5u);      // facility
        CHECK(FAILED(static_cast<HRESULT>(c)));
        CHECK(codec::is_tunnel_error(c));
        const char* t = codec::tunnel_error_text(c);
        CHECK(t != nullptr && std::string(t).size() > 10);
    }
    CHECK_STR_EQ(codec::tunnel_error_text(0xA0A5FFFFu), "unknown tunnel error");
    CHECK(codec::tunnel_error_text(0x80004005u) == nullptr);  // E_FAIL: not ours
    CHECK(!codec::is_tunnel_error(0x80004005u));
    CHECK(!codec::is_tunnel_error(0x00A50001u));  // success code, same facility number
}

TEST_CASE("codec.messages_enrol") {
    codec::CodecError e;
    codec::Enrol en;
    en.token = std::string(32, '\x5A');
    en.node_id = "importer";
    codec::Enrol en2;
    CHECK(codec::decode(codec::encode(en), &en2, &e));
    CHECK(en2.token == en.token && en2.node_id == en.node_id);
    // The token is exactly 32 bytes.
    codec::Enrol short_token = en;
    short_token.token = std::string(31, 'x');
    CHECK(!codec::decode(codec::encode(short_token), &en2, &e));
    CHECK_STR_EQ(e.check, "format.token");
    codec::EnrolAck ack;
    ack.code = 0;
    ack.text = "welcome";
    codec::EnrolAck ack2;
    CHECK(codec::decode(codec::encode(ack), &ack2, &e) && ack2.code == 0 && ack2.text == "welcome");
}
