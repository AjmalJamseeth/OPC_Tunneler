#include "codec/messages.h"

namespace spancom {
namespace codec {

namespace {

struct Named {
    std::uint16_t type;
    const char* name;
};

const Named kNames[] = {
    {msg::kHello, "HELLO"},
    {msg::kHelloAck, "HELLO_ACK"},
    {msg::kKeepalive, "KEEPALIVE"},
    {msg::kKeepaliveAck, "KEEPALIVE_ACK"},
    {msg::kCredit, "CREDIT"},
    {msg::kError, "ERROR"},
    {msg::kClose, "CLOSE"},
    {msg::kEnrol, "ENROL"},
    {msg::kEnrolAck, "ENROL_ACK"},
    {msg::kListServers, "LIST_SERVERS"},
    {msg::kServerList, "SERVER_LIST"},
    {msg::kOpen, "OPEN"},
    {msg::kOpenAck, "OPEN_ACK"},
    {msg::kCloseSession, "CLOSE_SESSION"},
    {msg::kGetStatus, "GET_STATUS"},
    {msg::kStatus, "STATUS"},
    {msg::kShutdownNotice, "SHUTDOWN_NOTICE"},
    {msg::kAddGroup, "ADD_GROUP"},
    {msg::kAddGroupResult, "ADD_GROUP_RESULT"},
    {msg::kSetGroupState, "SET_GROUP_STATE"},
    {msg::kSetGroupStateResult, "SET_GROUP_STATE_RESULT"},
    {msg::kRemoveGroup, "REMOVE_GROUP"},
    {msg::kRemoveGroupResult, "REMOVE_GROUP_RESULT"},
    {msg::kAddItems, "ADD_ITEMS"},
    {msg::kAddItemsResult, "ADD_ITEMS_RESULT"},
    {msg::kValidateItems, "VALIDATE_ITEMS"},
    {msg::kValidateItemsResult, "VALIDATE_ITEMS_RESULT"},
    {msg::kRemoveItems, "REMOVE_ITEMS"},
    {msg::kRemoveItemsResult, "REMOVE_ITEMS_RESULT"},
    {msg::kSetActive, "SET_ACTIVE"},
    {msg::kSetActiveResult, "SET_ACTIVE_RESULT"},
    {msg::kSetDatatype, "SET_DATATYPE"},
    {msg::kSetDatatypeResult, "SET_DATATYPE_RESULT"},
    {msg::kSetDeadband, "SET_DEADBAND"},
    {msg::kSetDeadbandResult, "SET_DEADBAND_RESULT"},
    {msg::kSetSampling, "SET_SAMPLING"},
    {msg::kSetSamplingResult, "SET_SAMPLING_RESULT"},
    {msg::kItemAttributes, "ITEM_ATTRIBUTES"},
    {msg::kItemAttributesResult, "ITEM_ATTRIBUTES_RESULT"},
    {msg::kRead, "READ"},
    {msg::kReadResult, "READ_RESULT"},
    {msg::kWrite, "WRITE"},
    {msg::kWriteResult, "WRITE_RESULT"},
    {msg::kAsyncRead, "ASYNC_READ"},
    {msg::kAsyncWrite, "ASYNC_WRITE"},
    {msg::kRefresh, "REFRESH"},
    {msg::kCancel, "CANCEL"},
    {msg::kReadComplete, "READ_COMPLETE"},
    {msg::kWriteComplete, "WRITE_COMPLETE"},
    {msg::kCancelComplete, "CANCEL_COMPLETE"},
    {msg::kDataChange, "DATA_CHANGE"},
    {msg::kBrowse, "BROWSE"},
    {msg::kBrowseResult, "BROWSE_RESULT"},
    {msg::kGetProperties, "GET_PROPERTIES"},
    {msg::kProperties, "PROPERTIES"},
    {msg::kReplayBegin, "REPLAY_BEGIN"},
    {msg::kBufferedData, "BUFFERED_DATA"},
    {msg::kReplayEnd, "REPLAY_END"},
};

// Runs a decoder body on the payload and turns its outcome into the result.
template <typename F>
bool decode_with(const std::string& payload, CodecError* e, const Limits& l, F body) {
    Reader r(payload.data(), payload.size(), l);
    const bool ok = body(r) && r.expect_end();
    if (e != nullptr) {
        *e = r.error();
    }
    return ok;
}

}  // namespace

const char* message_name(std::uint16_t type) {
    for (const Named& n : kNames) {
        if (n.type == type) {
            return n.name;
        }
    }
    return nullptr;
}

bool is_known_message(std::uint16_t type) { return message_name(type) != nullptr; }

bool is_request(std::uint16_t type) {
    switch (type) {
    case msg::kOpen: case msg::kListServers: case msg::kGetStatus:
    case msg::kAddGroup: case msg::kSetGroupState: case msg::kRemoveGroup:
    case msg::kAddItems: case msg::kValidateItems: case msg::kRemoveItems:
    case msg::kSetActive: case msg::kSetDatatype: case msg::kSetDeadband: case msg::kSetSampling:
    case msg::kRead: case msg::kWrite: case msg::kBrowse: case msg::kGetProperties:
    case msg::kItemAttributes:
        return true;
    default:
        return false;
    }
}

bool is_response(std::uint16_t type) {
    switch (type) {
    case msg::kOpenAck: case msg::kServerList: case msg::kStatus:
    case msg::kAddGroupResult: case msg::kSetGroupStateResult: case msg::kRemoveGroupResult:
    case msg::kAddItemsResult: case msg::kValidateItemsResult: case msg::kRemoveItemsResult:
    case msg::kSetActiveResult: case msg::kSetDatatypeResult: case msg::kSetDeadbandResult:
    case msg::kSetSamplingResult: case msg::kReadResult: case msg::kWriteResult:
    case msg::kBrowseResult: case msg::kProperties: case msg::kItemAttributesResult:
        return true;
    default:
        return false;
    }
}

std::string encode(const Hello& m) {
    Writer w;
    w.u16(static_cast<std::uint16_t>(m.versions.size()));
    for (std::uint16_t v : m.versions) {
        w.u16(v);
    }
    w.utf8(m.node_id);
    w.utf8(m.build);
    w.u64(m.capabilities);
    w.u64(m.clock_utc);
    return w.take();
}

std::string encode(const HelloAck& m) {
    Writer w;
    w.u16(m.version);
    w.u64(m.capabilities);
    w.u64(m.clock_utc);
    return w.take();
}

std::string encode(const Keepalive& m) {
    Writer w;
    w.u64(m.token);
    return w.take();
}

std::string encode(const Credit& m) {
    Writer w;
    w.u32(m.bytes);
    return w.take();
}

std::string encode(const ErrorMessage& m) {
    Writer w;
    w.u32(m.code);
    w.utf8(m.check);
    w.utf8(m.text);
    return w.take();
}

std::string encode(const Close& m) {
    Writer w;
    w.u32(m.code);
    w.utf8(m.text);
    return w.take();
}

bool decode(const std::string& payload, Hello* m, CodecError* e, const Limits& l) {
    return decode_with(payload, e, l, [m](Reader& r) {
        std::uint16_t n = 0;
        if (!r.u16(&n)) return false;
        if (n == 0) return r.fail("format.versions", "HELLO lists no protocol version");
        if (n > kMaxVersions) {
            return r.fail("limit.versions", std::to_string(n) + " versions exceed " +
                                                std::to_string(kMaxVersions));
        }
        m->versions.resize(n);
        for (std::uint16_t i = 0; i < n; ++i) {
            if (!r.u16(&m->versions[i])) return false;
        }
        return r.utf8(&m->node_id, kMaxNodeIdBytes) && r.utf8(&m->build, kMaxBuildBytes) &&
               r.u64(&m->capabilities) && r.u64(&m->clock_utc);
    });
}

bool decode(const std::string& payload, HelloAck* m, CodecError* e, const Limits& l) {
    return decode_with(payload, e, l, [m](Reader& r) {
        return r.u16(&m->version) && r.u64(&m->capabilities) && r.u64(&m->clock_utc);
    });
}

bool decode(const std::string& payload, Keepalive* m, CodecError* e, const Limits& l) {
    return decode_with(payload, e, l, [m](Reader& r) { return r.u64(&m->token); });
}

bool decode(const std::string& payload, Credit* m, CodecError* e, const Limits& l) {
    return decode_with(payload, e, l, [m](Reader& r) { return r.u32(&m->bytes); });
}

bool decode(const std::string& payload, ErrorMessage* m, CodecError* e, const Limits& l) {
    return decode_with(payload, e, l, [m](Reader& r) {
        return r.u32(&m->code) && r.utf8(&m->check, kMaxCheckBytes) &&
               r.utf8(&m->text, kMaxTextBytes);
    });
}

bool decode(const std::string& payload, Close* m, CodecError* e, const Limits& l) {
    return decode_with(payload, e, l,
                       [m](Reader& r) { return r.u32(&m->code) && r.utf8(&m->text, kMaxTextBytes); });
}

std::string encode(const Enrol& m) {
    Writer w;
    w.bytes(m.token);
    w.utf8(m.node_id);
    return w.take();
}

std::string encode(const EnrolAck& m) {
    Writer w;
    w.u32(m.code);
    w.utf8(m.text);
    return w.take();
}

bool decode(const std::string& payload, Enrol* m, CodecError* e, const Limits& l) {
    return decode_with(payload, e, l, [m](Reader& r) {
        if (!r.bytes(&m->token)) return false;
        if (m->token.size() != 32) {
            return r.fail("format.token", "the enrolment token must be 32 bytes");
        }
        return r.utf8(&m->node_id, kMaxNodeIdBytes);
    });
}

bool decode(const std::string& payload, EnrolAck* m, CodecError* e, const Limits& l) {
    return decode_with(payload, e, l,
                       [m](Reader& r) { return r.u32(&m->code) && r.utf8(&m->text, kMaxTextBytes); });
}

void write_request_id(Writer& w, std::uint32_t id) { w.u32(id); }

bool read_request_id(Reader& r, std::uint32_t* id) { return r.u32(id); }

}  // namespace codec
}  // namespace spancom
