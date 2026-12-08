// WP-1.4: wire primitives and frames (Part 2, 5.5; ADR-0012); TC-112.
#include <windows.h>
#include <psapi.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "codec/compress.h"
#include "codec/frame.h"
#include "codec/value.h"
#include "codec/wire.h"
#include "testrunner.h"

namespace codec = spancom::codec;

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

std::string frame(std::uint16_t type, std::uint16_t flags, std::uint32_t channel,
                  std::uint32_t seq, const std::string& payload) {
    codec::FrameHeader h;
    h.type = type;
    h.flags = flags;
    h.channel = channel;
    h.sequence = seq;
    return codec::encode_frame(h, payload);
}

// Feeds bytes; returns the decoder's error check ("" if accepted).
std::string feed_all(codec::FrameDecoder& d, const std::string& bytes,
                     std::vector<codec::Message>* out) {
    if (d.feed(bytes.data(), bytes.size(), out)) {
        return std::string();
    }
    return d.error().check;
}

}  // namespace

TEST_CASE("codec.wire_primitives") {
    codec::Writer w;
    w.u16(0x1234);
    w.u32(0x11223344u);
    w.u64(0x0102030405060708ull);
    w.i16(-2);
    CHECK_STR_EQ(hex(w.data()), "34 12 44 33 22 11 08 07 06 05 04 03 02 01 FE FF");

    // Reals are copied bit for bit, NaN payload and the sign of zero included.
    codec::Writer r;
    std::uint32_t nan_bits = 0x7FC12345u;
    float nan_f;
    std::memcpy(&nan_f, &nan_bits, 4);
    r.f32(nan_f);
    r.f64(-0.0);
    CHECK_STR_EQ(hex(r.data()), "45 23 C1 7F 00 00 00 00 00 00 00 80");
    codec::Reader rr(r.data().data(), r.size(), codec::Limits());
    float f = 0;
    double d = 1;
    CHECK(rr.f32(&f) && rr.f64(&d) && rr.expect_end());
    std::uint32_t back = 0;
    std::memcpy(&back, &f, 4);
    CHECK(back == nan_bits);
    std::uint64_t dbits = 0;
    std::memcpy(&dbits, &d, 8);
    CHECK(dbits == 0x8000000000000000ull);

    // Strings: UTF-8 with length; null marker; unpaired surrogate; NUL inside.
    codec::Writer s;
    s.string(L"Aé");
    s.string(L"", true);
    s.string(std::wstring(1, static_cast<wchar_t>(0xD800)));
    s.string(std::wstring(L"a\0b", 3));
    CHECK_STR_EQ(hex(s.data()),
                 "03 00 00 00 41 C3 A9 FF FF FF FF 03 00 00 00 ED A0 80 03 00 00 00 61 00 62");
    codec::Reader sr(s.data().data(), s.size(), codec::Limits());
    std::wstring t;
    bool is_null = true;
    CHECK(sr.string(&t, &is_null) && t == L"Aé" && !is_null);
    CHECK(sr.string(&t, &is_null) && is_null && t.empty());
    CHECK(sr.string(&t, &is_null) && t.size() == 1 && t[0] == 0xD800 && !is_null);
    CHECK(sr.string(&t, &is_null) && t == std::wstring(L"a\0b", 3));
    CHECK(sr.expect_end());

    // Truncation is named.
    const char three[] = {1, 2, 3};
    codec::Reader tr(three, 3, codec::Limits());
    std::uint32_t v = 0;
    CHECK(!tr.u32(&v));
    CHECK_STR_EQ(tr.error().check, "format.truncated");
}

TEST_CASE("codec.wire_wtf8") {
    // Surrogate pair becomes one 4-byte sequence; lone surrogates 3 bytes.
    std::wstring pair;
    pair += static_cast<wchar_t>(0xD83D);
    pair += static_cast<wchar_t>(0xDE00);
    CHECK_STR_EQ(hex(codec::to_wtf8(pair)), "F0 9F 98 80");
    std::wstring lone_low(1, static_cast<wchar_t>(0xDC00));
    CHECK_STR_EQ(hex(codec::to_wtf8(lone_low)), "ED B0 80");
    std::wstring out;
    CHECK(codec::from_wtf8("\xF0\x9F\x98\x80", &out) && out == pair);
    CHECK(codec::from_wtf8("\xED\xB0\x80", &out) && out == lone_low);
    // Not UTF-8: refused.
    for (const char* bad : {"\xC0\xAF", "\xFF", "\xE2\x82", "\x80", "\xF8\x88\x80\x80\x80",
                            "\xF4\x90\x80\x80"}) {
        CHECK(!codec::from_wtf8(bad, &out));
    }
    // A surrogate pair written as two 3-byte forms is not a valid encoding
    // of a pair (it must be the 4-byte form): refused.
    CHECK(!codec::from_wtf8("\xED\xA0\xBD\xED\xB8\x80", &out));
}

TEST_CASE("codec.wire_limits") {
    codec::Limits small;
    small.max_string_bytes = 10;
    small.max_bytes = 10;
    small.max_list_count = 5;

    codec::Writer w;
    w.utf8("0123456789A");  // 11 bytes
    codec::Reader r1(w.data().data(), w.size(), small);
    std::string s;
    CHECK(!r1.utf8(&s));
    CHECK_STR_EQ(r1.error().check, "limit.string");

    codec::Writer w2;
    w2.utf8("0123456789");  // exactly 10
    codec::Reader r2(w2.data().data(), w2.size(), small);
    CHECK(r2.utf8(&s) && s == "0123456789");

    codec::Writer w3;
    w3.bytes(std::string(11, 'x'));
    codec::Reader r3(w3.data().data(), w3.size(), small);
    CHECK(!r3.bytes(&s));
    CHECK_STR_EQ(r3.error().check, "limit.bytes");

    // A length larger than what is left is refused before allocating.
    codec::Writer w4;
    w4.u32(8);
    w4.raw("abc", 3);
    codec::Reader r4(w4.data().data(), w4.size(), small);
    CHECK(!r4.utf8(&s));
    CHECK_STR_EQ(r4.error().check, "format.truncated");

    // Counts: over the list limit, and over what the input can hold.
    codec::Writer w5;
    w5.u32(6);
    codec::Reader r5(w5.data().data(), w5.size(), small);
    std::uint32_t n = 0;
    CHECK(!r5.count(&n, 1, "items"));
    CHECK_STR_EQ(r5.error().check, "limit.count");
    codec::Writer w6;
    w6.u32(4);
    w6.raw("12345678", 8);  // 4 items of 4 bytes need 16
    codec::Reader r6(w6.data().data(), w6.size(), small);
    CHECK(!r6.count(&n, 4, "items"));
    CHECK_STR_EQ(r6.error().check, "format.truncated");

    // Invalid UTF-8 in a string.
    codec::Writer w7;
    w7.u32(1);
    w7.u8(0xFF);
    codec::Reader r7(w7.data().data(), w7.size(), small);
    std::wstring ws;
    bool is_null = false;
    CHECK(!r7.string(&ws, &is_null));
    CHECK_STR_EQ(r7.error().check, "format.utf8");

    // Trailing bytes.
    codec::Writer w8;
    w8.u16(1);
    w8.u8(0);
    codec::Reader r8(w8.data().data(), w8.size(), small);
    std::uint16_t x = 0;
    CHECK(r8.u16(&x) && !r8.expect_end());
    CHECK_STR_EQ(r8.error().check, "format.trailing");
    // The error text names the place.
    CHECK(r8.error().to_string().find("format.trailing") == 0);
}

TEST_CASE("codec.frame_round_trip") {
    const std::string f = frame(0x0601, 0, 7, 0, "abc");
    CHECK_STR_EQ(hex(f), "03 00 00 00 01 06 00 00 07 00 00 00 00 00 00 00 61 62 63");
    // Byte by byte: one message.
    codec::FrameDecoder d;
    std::vector<codec::Message> out;
    for (char c : f) {
        CHECK(d.feed(&c, 1, &out));
    }
    CHECK(out.size() == 1);
    if (out.size() == 1) {
        CHECK(out[0].type == 0x0601 && out[0].channel == 7 && out[0].payload == "abc" &&
              !out[0].compressed);
    }
    // Several frames in one feed, including an empty payload.
    const std::string two = frame(1, 0, 0, 1, "") + frame(2, 0, 3, 2, "xyz");
    out.clear();
    CHECK(d.feed(two.data(), two.size(), &out));
    CHECK(out.size() == 2 && out[0].type == 1 && out[0].payload.empty() && out[1].type == 2 &&
          out[1].channel == 3);
    CHECK(d.buffered() == 0);
}

TEST_CASE("codec.frame_fragments") {
    std::uint32_t seq = 0;
    const std::vector<std::string> frames =
        codec::encode_message(0x0602, 5, "0123456789", &seq, 4);
    CHECK(frames.size() == 3 && seq == 3);
    if (frames.size() == 3) {
        CHECK_STR_EQ(hex(frames[0].substr(0, 16)),
                     "04 00 00 00 02 06 02 00 05 00 00 00 00 00 00 00");
        CHECK_STR_EQ(hex(frames[2].substr(0, 16)),
                     "02 00 00 00 02 06 00 00 05 00 00 00 02 00 00 00");
    }
    codec::FrameDecoder d;
    std::vector<codec::Message> out;
    for (const std::string& f : frames) {
        CHECK(d.feed(f.data(), f.size(), &out));
    }
    CHECK(out.size() == 1 && out[0].payload == "0123456789" && out[0].channel == 5);

    // Interleaved across channels: A1 B1 A2 B2.
    codec::FrameDecoder d2;
    out.clear();
    const std::string stream = frame(9, codec::kFlagMoreFollows, 1, 0, "A1") +
                               frame(8, codec::kFlagMoreFollows, 2, 1, "B1") +
                               frame(9, 0, 1, 2, "A2") + frame(8, 0, 2, 3, "B2");
    CHECK(d2.feed(stream.data(), stream.size(), &out));
    CHECK(out.size() == 2);
    if (out.size() == 2) {
        CHECK(out[0].channel == 1 && out[0].payload == "A1A2" && out[0].type == 9);
        CHECK(out[1].channel == 2 && out[1].payload == "B1B2" && out[1].type == 8);
    }
    // A fragment that changes the message type is refused.
    codec::FrameDecoder d3;
    const std::string bad = frame(9, codec::kFlagMoreFollows, 1, 0, "A1") + frame(7, 0, 1, 1, "A2");
    CHECK_STR_EQ(feed_all(d3, bad, &out), "format.fragment_type");
}

TEST_CASE("codec.tc112_frame_limits") {
    codec::Limits l;
    l.max_frame_payload = 8;
    l.max_message = 20;
    l.max_reassembly = 30;
    l.max_reassembly_channels = 2;
    std::vector<codec::Message> out;

    {   // Frame payload over the limit: refused on the header alone.
        codec::FrameDecoder d(l);
        const std::string f = frame(1, 0, 0, 0, std::string(9, 'x'));
        CHECK_STR_EQ(feed_all(d, f.substr(0, 16), &out), "limit.frame_payload");
        // The decoder stays failed.
        const std::string ok = frame(1, 0, 0, 1, "x");
        CHECK(!d.feed(ok.data(), ok.size(), &out));
    }
    {   // Exactly at the limit: accepted.
        codec::FrameDecoder d(l);
        CHECK_STR_EQ(feed_all(d, frame(1, 0, 0, 0, std::string(8, 'x')), &out), "");
    }
    {   // Reassembled message over the limit.
        codec::FrameDecoder d(l);
        const std::string s = frame(1, codec::kFlagMoreFollows, 3, 0, std::string(8, 'a')) +
                              frame(1, codec::kFlagMoreFollows, 3, 1, std::string(8, 'b')) +
                              frame(1, 0, 3, 2, std::string(5, 'c'));
        CHECK_STR_EQ(feed_all(d, s, &out), "limit.message");
    }
    {   // Exactly 20: accepted.
        codec::FrameDecoder d(l);
        out.clear();
        const std::string s = frame(1, codec::kFlagMoreFollows, 3, 0, std::string(8, 'a')) +
                              frame(1, codec::kFlagMoreFollows, 3, 1, std::string(8, 'b')) +
                              frame(1, 0, 3, 2, std::string(4, 'c'));
        CHECK_STR_EQ(feed_all(d, s, &out), "");
        CHECK(out.size() == 1 && out[0].payload.size() == 20);
    }
    {   // Too many channels reassembling at once.
        codec::FrameDecoder d(l);
        const std::string s = frame(1, codec::kFlagMoreFollows, 1, 0, "a") +
                              frame(1, codec::kFlagMoreFollows, 2, 1, "b") +
                              frame(1, codec::kFlagMoreFollows, 3, 2, "c");
        CHECK_STR_EQ(feed_all(d, s, &out), "limit.reassembly_channels");
    }
    {   // Too many bytes reassembling across channels.
        codec::Limits l2 = l;
        l2.max_reassembly_channels = 8;
        codec::FrameDecoder d(l2);
        const std::string s = frame(1, codec::kFlagMoreFollows, 1, 0, std::string(8, 'a')) +
                              frame(1, codec::kFlagMoreFollows, 2, 1, std::string(8, 'b')) +
                              frame(1, codec::kFlagMoreFollows, 3, 2, std::string(8, 'c')) +
                              frame(1, codec::kFlagMoreFollows, 4, 3, std::string(8, 'd'));
        CHECK_STR_EQ(feed_all(d, s, &out), "limit.reassembly");
    }
    {   // Unknown flag bits.
        codec::FrameDecoder d(l);
        CHECK_STR_EQ(feed_all(d, frame(1, 0x0004, 0, 0, "x"), &out), "format.flags");
    }
    {   // Sequence gap.
        codec::FrameDecoder d(l);
        CHECK_STR_EQ(feed_all(d, frame(1, 0, 0, 0, "x") + frame(1, 0, 0, 2, "y"), &out),
                     "format.sequence");
    }
    {   // Compressed frame before compression was negotiated.
        codec::FrameDecoder d(l);
        CHECK_STR_EQ(feed_all(d, frame(1, codec::kFlagCompressed, 0, 0, "x"), &out),
                     "format.compression");
        codec::FrameDecoder d2(l);
        d2.set_compression_allowed(true);
        out.clear();
        // Since WP-1.7 a compressed payload must be real compressed data (the
        // placeholder "x" of WP-1.4 is now malformed and refused, below).
        CHECK_STR_EQ(feed_all(d2, frame(1, codec::kFlagCompressed, 0, 0, codec::compress("x")),
                              &out),
                     "");
        CHECK(out.size() == 1 && out[0].compressed && out[0].payload == "x");
        codec::FrameDecoder d3(l);
        d3.set_compression_allowed(true);
        CHECK_STR_EQ(feed_all(d3, frame(1, codec::kFlagCompressed, 0, 0, "x"), &out),
                     "format.compressed_data");
    }
}

TEST_CASE("codec.tc112_no_allocation_on_hostile_counts") {
    PROCESS_MEMORY_COUNTERS before = {};
    before.cb = sizeof before;
    GetProcessMemoryInfo(GetCurrentProcess(), &before, sizeof before);

    // A frame header claiming almost 4 GiB of payload.
    {
        codec::FrameDecoder d;
        std::vector<codec::Message> out;
        const std::string h = frame(1, 0, 0, 0, "").substr(0, 16);
        std::string hostile = h;
        hostile[0] = '\xF0';
        hostile[1] = hostile[2] = hostile[3] = '\xFF';
        CHECK_STR_EQ(feed_all(d, hostile, &out), "limit.frame_payload");
    }
    // An array claiming 2 000 000 000 doubles in 20 bytes.
    {
        codec::Writer w;
        w.u16(codec::kVtArray | codec::kVtR8);
        w.u8(1);
        w.u32(2000000000u);
        w.i32(0);
        w.raw("12345678", 8);
        codec::Reader r(w.data().data(), w.size(), codec::Limits());
        codec::Value v;
        CHECK(!codec::decode_value(r, &v));
        CHECK_STR_EQ(r.error().check, "limit.array_elements");
    }
    // Under the element limit (3 000 000 doubles = 24 MB) but not in the input.
    {
        codec::Writer w;
        w.u16(codec::kVtArray | codec::kVtR8);
        w.u8(1);
        w.u32(3000000u);
        w.i32(0);
        w.raw("12345678", 8);
        codec::Reader r(w.data().data(), w.size(), codec::Limits());
        codec::Value v;
        CHECK(!codec::decode_value(r, &v));
        CHECK_STR_EQ(r.error().check, "format.truncated");
    }
    // Strings: a length of 2 GiB, and an array of 1 000 000 strings in 8 bytes.
    {
        codec::Writer w;
        w.u32(0x7FFFFFFFu);
        codec::Reader r(w.data().data(), w.size(), codec::Limits());
        std::wstring s;
        bool is_null = false;
        CHECK(!r.string(&s, &is_null));
        CHECK_STR_EQ(r.error().check, "limit.string");
        codec::Writer w2;
        w2.u16(codec::kVtArray | codec::kVtBstr);
        w2.u8(1);
        w2.u32(1000000u);
        w2.i32(0);
        codec::Reader r2(w2.data().data(), w2.size(), codec::Limits());
        codec::Value v;
        CHECK(!codec::decode_value(r2, &v));
        CHECK_STR_EQ(r2.error().check, "format.truncated");
    }
    PROCESS_MEMORY_COUNTERS after = {};
    after.cb = sizeof after;
    GetProcessMemoryInfo(GetCurrentProcess(), &after, sizeof after);
    const long long grown = static_cast<long long>(after.PeakPagefileUsage) -
                            static_cast<long long>(before.PeakPagefileUsage);
    std::printf("    peak private memory grew by %lld bytes\n", grown);
    CHECK(grown < 4 * 1024 * 1024);
}
