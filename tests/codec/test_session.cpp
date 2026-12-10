// WP-2.1: session messages (codec/session.h): round trip of every message,
// and the limits on every count and length (NFR-004).
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "codec/session.h"
#include "testrunner.h"

namespace codec = spancom::codec;

namespace {

codec::Value int_value(std::int32_t v) {
    codec::Value x;
    x.vt = codec::kVtI4;
    x.bits = static_cast<std::uint32_t>(v);
    return x;
}

codec::Value string_value(const std::wstring& s) {
    codec::Value x;
    x.vt = codec::kVtBstr;
    x.str = s;
    return x;
}

codec::ItemValue item_value(std::uint32_t client, std::int32_t v) {
    codec::ItemValue i;
    i.client = client;
    i.error = 0;
    i.quality = 0xC0;
    i.timestamp = 132000000000000000ull + client;
    i.value = int_value(v);
    return i;
}

codec::ServerStatus status() {
    codec::ServerStatus s;
    s.start_time = 1;
    s.current_time = 2;
    s.last_update_time = 3;
    s.state = 1;
    s.group_count = 4;
    s.band_width = 0xFFFFFFFFu;
    s.major = 2;
    s.minor = 5;
    s.build = 17;
    s.vendor_info = L"Vendor é";
    return s;
}

// Encodes, decodes, and encodes again: the bytes must be identical.
template <typename T>
bool round_trip(const T& m, const char* name) {
    const std::string bytes = codec::encode(m);
    T back;
    codec::CodecError e;
    if (!codec::decode(bytes, &back, &e)) {
        std::printf("    %s: decode failed: %s\n", name, e.to_string().c_str());
        return false;
    }
    if (codec::encode(back) != bytes) {
        std::printf("    %s: differs after the round trip\n", name);
        return false;
    }
    return true;
}

}  // namespace

TEST_CASE("codec.session_round_trip") {
    codec::Open open;
    open.exposure = L"Plant.Server.1";
    open.client_name = L"client";
    open.lcid = 0x409;
    CHECK(round_trip(open, "OPEN"));
    codec::OpenAck ack;
    ack.status = status();
    CHECK(round_trip(ack, "OPEN_ACK"));
    codec::CloseSession cs;
    cs.reason = 5;
    CHECK(round_trip(cs, "CLOSE_SESSION"));
    codec::StatusResult st;
    st.result = 0x80004005u;
    st.status = status();
    CHECK(round_trip(st, "STATUS"));
    codec::ShutdownNotice sn;
    sn.reason = L"server stopping";
    CHECK(round_trip(sn, "SHUTDOWN_NOTICE"));

    codec::AddGroup ag;
    ag.name = L"group 1";
    ag.update_rate = 500;
    ag.client_group = 9;
    ag.has_deadband = true;
    ag.deadband = 2.5f;
    ag.has_time_bias = true;
    ag.time_bias = -60;
    CHECK(round_trip(ag, "ADD_GROUP"));
    codec::AddGroupResult agr;
    agr.result = 0x0004000Du;
    agr.server_group = 3;
    agr.revised_rate = 1000;
    CHECK(round_trip(agr, "ADD_GROUP_RESULT"));
    codec::SetGroupState sgs;
    sgs.server_group = 3;
    sgs.has_active = true;
    sgs.active = false;
    sgs.has_update_rate = true;
    sgs.update_rate = 250;
    CHECK(round_trip(sgs, "SET_GROUP_STATE"));
    codec::SetGroupStateResult sgr;
    sgr.revised_rate = 250;
    CHECK(round_trip(sgr, "SET_GROUP_STATE_RESULT"));
    codec::RemoveGroup rg;
    rg.server_group = 3;
    rg.force = true;
    CHECK(round_trip(rg, "REMOVE_GROUP"));
    codec::ResultOnly ro;
    ro.result = 0x80070057u;
    CHECK(round_trip(ro, "REMOVE_GROUP_RESULT"));

    codec::AddItems ai;
    ai.server_group = 3;
    for (std::uint32_t i = 0; i < 3; ++i) {
        codec::ItemDef d;
        d.item_id = L"Device.Tag" + std::to_wstring(i);
        d.access_path = i == 1 ? L"path" : L"";
        d.client = 100 + i;
        d.requested_type = i == 2 ? 5 : 0;
        d.blob = i == 0 ? std::string("\x01\x02", 2) : std::string();
        ai.items.push_back(d);
    }
    CHECK(round_trip(ai, "ADD_ITEMS"));
    codec::AddItemsResult air;
    air.result = 1;
    codec::ItemResult r1;
    r1.server = 55;
    r1.canonical_type = 3;
    r1.access_rights = 3;
    air.items.push_back(r1);
    codec::ItemResult r2;
    r2.error = 0xC0040007u;
    air.items.push_back(r2);
    CHECK(round_trip(air, "ADD_ITEMS_RESULT"));
    codec::ItemHandles ih;
    ih.server_group = 3;
    ih.active = true;
    ih.handles = {55, 56, 57};
    CHECK(round_trip(ih, "REMOVE_ITEMS / SET_ACTIVE"));
    codec::SetDatatypes sd;
    sd.server_group = 3;
    sd.handles = {55, 56};
    sd.types = {5, 8};
    CHECK(round_trip(sd, "SET_DATATYPE"));
    codec::ItemErrors ie;
    ie.result = 1;
    ie.errors = {0, 0xC0040006u};
    CHECK(round_trip(ie, "item errors"));

    codec::Read rd;
    rd.server_group = 3;
    rd.source = 2;
    rd.handles = {55};
    CHECK(round_trip(rd, "READ"));
    codec::ReadResult rr;
    rr.items.push_back(item_value(100, 1234));
    codec::ItemValue sv = item_value(101, 0);
    sv.value = string_value(L"text");
    rr.items.push_back(sv);
    CHECK(round_trip(rr, "READ_RESULT"));
    codec::Write wr;
    wr.server_group = 3;
    wr.handles = {55, 56};
    wr.values = {int_value(7), string_value(L"x")};
    CHECK(round_trip(wr, "WRITE"));
    wr.account = L"SITE\\operator";  // ADR-0030
    CHECK(round_trip(wr, "WRITE with account"));
    codec::AsyncRead ar;
    ar.server_group = 3;
    ar.transaction = 42;
    ar.handles = {55};
    CHECK(round_trip(ar, "ASYNC_READ"));
    codec::AsyncWrite aw;
    aw.server_group = 3;
    aw.transaction = 43;
    aw.handles = {56};
    aw.values = {int_value(9)};
    CHECK(round_trip(aw, "ASYNC_WRITE"));
    aw.account = L"SITE\\operator";
    CHECK(round_trip(aw, "ASYNC_WRITE with account"));
    codec::Refresh rf;
    rf.server_group = 3;
    rf.transaction = 44;
    rf.source = 1;
    CHECK(round_trip(rf, "REFRESH"));
    codec::Cancel cn;
    cn.server_group = 3;
    cn.transaction = 44;
    CHECK(round_trip(cn, "CANCEL"));
    codec::ItemValues dc;
    dc.client_group = 9;
    dc.items.push_back(item_value(100, 1));
    dc.items.push_back(item_value(102, 2));
    CHECK(round_trip(dc, "DATA_CHANGE / READ_COMPLETE"));
    codec::WriteComplete wc;
    wc.client_group = 9;
    wc.transaction = 43;
    wc.clients = {101};
    wc.errors = {0};
    CHECK(round_trip(wc, "WRITE_COMPLETE"));
    codec::CancelComplete cc;
    cc.client_group = 9;
    cc.transaction = 44;
    CHECK(round_trip(cc, "CANCEL_COMPLETE"));
}

TEST_CASE("codec.session_limits") {
    // Each refusal names the check (NFR-004, TC-112 style).
    auto check_of = [](const std::string& bytes, const std::function<bool(const std::string&,
                                                                          codec::CodecError*)>& f) {
        codec::CodecError e;
        f(bytes, &e);
        return e.check;
    };
    // A count larger than the input can hold: refused before allocating.
    codec::Writer w1;
    w1.u32(3);           // server group
    w1.u32(1000000);     // items announced
    auto add_items = [](const std::string& b, codec::CodecError* e) {
        codec::AddItems m;
        return codec::decode(b, &m, e);
    };
    const std::string c1 = check_of(w1.take(), add_items);
    std::printf("    a million items in 8 bytes: %s\n", c1.c_str());
    CHECK(c1 == "format.truncated" || c1 == "limit.count");
    // More items than the list limit.
    codec::Writer w2;
    w2.u32(3);
    w2.u8(0);
    w2.u32(200000);  // handles announced, above max_list_count
    auto handles = [](const std::string& b, codec::CodecError* e) {
        codec::ItemHandles m;
        return codec::decode(b, &m, e);
    };
    CHECK_STR_EQ(check_of(w2.take(), handles), "limit.count");
    // An item ID longer than the limit.
    codec::AddItems big;
    codec::ItemDef d;
    d.item_id = std::wstring(codec::kMaxItemIdChars + 1, L'x');
    big.items.push_back(d);
    CHECK_STR_EQ(check_of(codec::encode(big), add_items), "limit.string");
    // The account of a write is limited (ADR-0030).
    codec::Write long_account;
    long_account.handles = {1};
    long_account.values = {int_value(1)};
    long_account.account = std::wstring(codec::kMaxAccountBytes + 1, L'a');
    auto write_check = [](const std::string& bytes, codec::CodecError* e) {
        codec::Write m;
        return codec::decode(bytes, &m, e);
    };
    CHECK_STR_EQ(check_of(codec::encode(long_account), write_check), "limit.string");
    // Values and handles must agree in number.
    codec::Writer w3;
    w3.u32(3);
    w3.u32(2);
    w3.u32(55);
    w3.u32(56);
    w3.u32(1);  // one value for two handles
    w3.u16(codec::kVtI4);
    w3.u32(7);
    auto write = [](const std::string& b, codec::CodecError* e) {
        codec::Write m;
        return codec::decode(b, &m, e);
    };
    CHECK_STR_EQ(check_of(w3.take(), write), "format.count");
    // A flag must be 0 or 1.
    codec::RemoveGroup rg;
    std::string bad = codec::encode(rg);
    bad[4] = 7;
    auto remove = [](const std::string& b, codec::CodecError* e) {
        codec::RemoveGroup m;
        return codec::decode(b, &m, e);
    };
    CHECK_STR_EQ(check_of(bad, remove), "format.bool");
    // The null-string marker is refused (found by the fuzzer).
    codec::Writer w4;
    w4.string(std::wstring(), true);  // exposure: null
    w4.string(L"client");
    w4.u32(0);
    auto open = [](const std::string& b, codec::CodecError* e) {
        codec::Open m;
        return codec::decode(b, &m, e);
    };
    CHECK_STR_EQ(check_of(w4.take(), open), "format.null");
    // Trailing bytes.
    codec::Cancel cn;
    CHECK_STR_EQ(check_of(codec::encode(cn) + "x",
                          [](const std::string& b, codec::CodecError* e) {
                              codec::Cancel m;
                              return codec::decode(b, &m, e);
                          }),
                 "format.trailing");
}

TEST_CASE("codec.session_browse_properties_round_trip") {
    codec::Browse b;
    b.op = codec::kBrowseItemIds;
    b.kind = 2;
    b.text = L"Static*";
    b.data_type = 3;
    b.access_rights = 1;
    CHECK(round_trip(b, "BROWSE"));
    codec::BrowseResult br;
    br.result = 1;
    br.value = 1;
    br.item_id = L"Static.Int4";
    br.strings = {L"Int4", L"R8", L""};
    CHECK(round_trip(br, "BROWSE_RESULT"));
    codec::GetProperties gp;
    gp.op = codec::kPropertiesGet;
    gp.item_id = L"Static.Int4";
    gp.ids = {1, 2, 5001};
    CHECK(round_trip(gp, "GET_PROPERTIES"));
    codec::Properties pr;
    codec::PropertyEntry e1;
    e1.id = 1;
    e1.description = L"Item Canonical DataType";
    e1.data_type = 2;
    e1.value = int_value(3);
    pr.items.push_back(e1);
    codec::PropertyEntry e2;
    e2.id = 2;
    e2.error = 0xC0040203u;
    e2.item_id = L"x";
    pr.items.push_back(e2);
    CHECK(round_trip(pr, "PROPERTIES"));
    codec::ItemAttributesRequest ia;
    ia.server_group = 7;
    CHECK(round_trip(ia, "ITEM_ATTRIBUTES"));
    codec::ItemAttributesResult iar;
    codec::ItemAttribute at;
    at.access_path = L"path";
    at.item_id = L"Static.R8";
    at.active = true;
    at.client = 12;
    at.access_rights = 3;
    at.blob = "ab";
    at.requested_type = 5;
    at.canonical_type = 5;
    at.eu_type = 1;
    at.eu_info = int_value(100);
    iar.items.push_back(at);
    iar.items.push_back(codec::ItemAttribute());
    CHECK(round_trip(iar, "ITEM_ATTRIBUTES_RESULT"));
    codec::OpenAck oa;
    oa.interfaces = codec::kInterfaceBrowse;
    CHECK(round_trip(oa, "OPEN_ACK with interfaces"));
    // An unknown operation is refused with a named check.
    codec::Browse bad;
    bad.op = 9;
    codec::Browse back;
    codec::CodecError e;
    CHECK(!codec::decode(codec::encode(bad), &back, &e));
    CHECK_STR_EQ(e.check, "format.value");
}
