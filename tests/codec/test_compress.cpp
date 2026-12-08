// WP-1.7: frame compression (NET-004; ADR-0013), including hostile input.
#include <cstdio>
#include <string>
#include <vector>

#include "codec/compress.h"
#include "codec/frame.h"
#include "testrunner.h"

namespace codec = spancom::codec;

namespace {

std::string random_bytes(std::size_t n, unsigned seed) {
    std::string s(n, '\0');
    unsigned x = seed;
    for (std::size_t i = 0; i < n; ++i) {
        x = x * 1664525u + 1013904223u;
        s[i] = static_cast<char>(x >> 24);
    }
    return s;
}

bool round_trip(const std::string& data, const char* what, std::size_t* compressed_size) {
    const std::string c = codec::compress(data);
    std::string back;
    std::string why;
    const bool ok = codec::decompress(c, data.size(), &back, &why) && back == data;
    if (!ok) {
        std::printf("    %s: failed (%s)\n", what, why.c_str());
    }
    if (compressed_size != nullptr) {
        *compressed_size = c.size();
    }
    return ok;
}

}  // namespace

TEST_CASE("codec.compress_round_trip") {
    std::size_t size = 0;
    CHECK(round_trip("", "empty", &size));
    CHECK(round_trip("x", "one byte", &size));
    CHECK(round_trip("abcd", "four bytes", &size));
    CHECK(round_trip(std::string(100000, 'A'), "long run", &size));
    std::printf("    100 000 x 'A' -> %u bytes\n", static_cast<unsigned>(size));
    CHECK(size < 1000);
    std::string text;
    for (int i = 0; i < 2000; ++i) {
        text += "Area1.Pump" + std::to_string(i % 37) + ".Speed=" + std::to_string(i * 7 % 100) +
                ";";
    }
    CHECK(round_trip(text, "item text", &size));
    std::printf("    item text %u -> %u bytes\n", static_cast<unsigned>(text.size()),
                static_cast<unsigned>(size));
    CHECK(size < text.size() / 2);
    const std::string noise = random_bytes(100000, 42);
    CHECK(round_trip(noise, "random", &size));
    std::printf("    random 100 000 -> %u bytes\n", static_cast<unsigned>(size));
    // Overlapping matches (offset shorter than the length).
    CHECK(round_trip("abcabcabcabcabcabcabcabcabcabcX", "overlap", &size));
    // Matches far back (near the 64 KiB window).
    const std::string block = random_bytes(1000, 7);
    CHECK(round_trip(block + random_bytes(64000, 8) + block, "far match", &size));
    // Every length near the token boundaries.
    for (std::size_t n = 10; n < 300; n += 7) {
        CHECK(round_trip(random_bytes(n, static_cast<unsigned>(n)) + std::string(n, 'z'),
                         "boundary lengths", &size));
    }
}

TEST_CASE("codec.compress_hostile_input") {
    const std::string data = std::string(5000, 'a') + random_bytes(3000, 3) + std::string(5000, 'b');
    const std::string good = codec::compress(data);
    std::string out;
    std::string why;
    // Declared size over the limit.
    CHECK(!codec::decompress(good, data.size() - 1, &out, &why));
    CHECK(why.find("size") != std::string::npos);
    // Every truncation is refused.
    int refused = 0;
    for (std::size_t n = 0; n < good.size(); n += 13) {
        if (!codec::decompress(good.substr(0, n), data.size(), &out, &why)) {
            ++refused;
        } else {
            std::printf("    truncation at %u accepted\n", static_cast<unsigned>(n));
        }
    }
    CHECK(refused == static_cast<int>((good.size() + 12) / 13));
    // Trailing bytes.
    CHECK(!codec::decompress(good + "x", data.size(), &out, &why));
    // Corrupted bytes: never a crash; either refused or some output of the
    // declared size (a flipped literal is not detectable here; the frame
    // layers above are protected by TLS).
    for (std::size_t i = 4; i < good.size(); i += 5) {
        std::string bad = good;
        bad[i] = static_cast<char>(bad[i] ^ 0xA5);
        if (codec::decompress(bad, data.size(), &out, &why)) {
            CHECK(out.size() == data.size());
        }
    }
    // Hand-made: an offset reaching before the start of the output.
    std::string evil;
    evil += std::string("\x10\x00\x00\x00", 4);  // size 16
    evil += '\x10';                               // 1 literal, match length 4
    evil += 'a';
    evil += std::string("\x05\x00", 2);           // offset 5 > 1 byte of output
    CHECK(!codec::decompress(evil, 16, &out, &why));
    CHECK(why.find("offset") != std::string::npos);
    // A literal count running past the input.
    std::string runaway = std::string("\x10\x00\x00\x00", 4) + '\xF0' + '\xFF' + '\xFF' + "abc";
    CHECK(!codec::decompress(runaway, 16, &out, &why));
    // A match running past the declared size.
    std::string over = std::string("\x08\x00\x00\x00", 4) + '\x1F' + 'a' +
                       std::string("\x01\x00", 2) + '\x10';
    CHECK(!codec::decompress(over, 8, &out, &why));
}

TEST_CASE("codec.frame_compressed_fragments") {
    std::string text;
    for (int i = 0; i < 4000; ++i) {
        text += "value " + std::to_string(i % 10) + "; ";
    }
    std::uint32_t seq = 0;
    std::size_t compressed = 0;
    const std::vector<std::string> frames =
        codec::encode_message(0x0701, 9, text, &seq, 1024, true, &compressed);
    std::printf("    %u frames, %u compressed\n", static_cast<unsigned>(frames.size()),
                static_cast<unsigned>(compressed));
    CHECK(compressed == frames.size());
    codec::FrameDecoder d;
    d.set_compression_allowed(true);
    std::vector<codec::Message> out;
    for (const std::string& f : frames) {
        CHECK(d.feed(f.data(), f.size(), &out));
    }
    CHECK(out.size() == 1 && out[0].payload == text);
    CHECK(d.compressed_frames() == frames.size());
    // Incompressible data goes uncompressed.
    std::size_t none = 99;
    const std::vector<std::string> plain =
        codec::encode_message(0x0701, 9, random_bytes(5000, 1), &seq, 1024, true, &none);
    CHECK(none == 0);
}
