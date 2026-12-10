// WP-3.3: the store-and-forward buffer (REL-006; Part 2, 5.8).
#include <windows.h>

#include <cstdio>
#include <string>

#include "codec/session.h"
#include "connector/buffer.h"
#include "test_files.h"
#include "testrunner.h"

namespace codec = spancom::codec;
namespace conn = spancom::connector;
using spancom::test::TempDir;

namespace {

// One data change of n items; the first item's value is seq, timestamps
// count up with seq.
codec::ItemValues change(std::uint32_t seq, std::size_t n = 1) {
    codec::ItemValues m;
    m.client_group = 7;
    for (std::size_t i = 0; i < n; ++i) {
        codec::ItemValue v;
        v.client = static_cast<std::uint32_t>(100 + i);
        v.value.vt = codec::kVtI4;
        v.value.bits = seq;
        v.quality = 0xC0;
        v.timestamp = 130000000000000000ull + seq;
        m.items.push_back(v);
    }
    return m;
}

conn::Buffer::Limits limits(const std::wstring& file, std::size_t memory, std::uint64_t total) {
    conn::Buffer::Limits l;
    l.file = file;
    l.memory_bytes = memory;
    l.total_bytes = total;
    return l;
}

}  // namespace

TEST_CASE("buffer.order_in_memory") {
    TempDir dir;
    conn::Buffer buf(limits(dir.path() + L"\\b.dat", 1u << 20, 1u << 20));
    for (std::uint32_t i = 1; i <= 100; ++i) buf.append(change(i));
    CHECK(buf.entries() == 100);
    for (std::uint32_t i = 1; i <= 100; ++i) {
        codec::ItemValues m;
        CHECK(buf.pop(&m));
        CHECK(m.items.size() == 1 && m.items[0].value.bits == i && m.items[0].timestamp == 130000000000000000ull + i);
    }
    codec::ItemValues none;
    CHECK(!buf.pop(&none));
    CHECK(buf.dropped() == 0);
}

TEST_CASE("buffer.order_across_memory_and_disk") {
    // A small memory part: most entries go to the file, and still come back
    // in order.
    TempDir dir;
    conn::Buffer buf(limits(dir.path() + L"\\b.dat", 1024, 64u << 20));
    for (std::uint32_t i = 1; i <= 5000; ++i) buf.append(change(i, 3));
    CHECK(buf.entries() == 5000);
    CHECK(buf.disk_bytes() > 0);
    std::uint32_t next = 1;
    codec::ItemValues m;
    bool in_order = true;
    while (buf.pop(&m)) {
        if (m.items.size() != 3 || m.items[0].value.bits != next) in_order = false;
        ++next;
        if (next == 2500) buf.append(change(5001, 3));  // appended while reading
    }
    std::printf("    5001 entries back, in order: %s\n", in_order ? "yes" : "NO");
    CHECK(in_order);
    CHECK(next == 5002);
    CHECK(buf.dropped() == 0);
    CHECK(buf.disk_bytes() == 0);  // emptied, the file is reset
}

TEST_CASE("buffer.limit_drops_oldest") {
    // TC-410's rule: over the limit, the oldest entries are dropped and
    // counted (in item changes); the newest remain, in order.
    TempDir dir;
    conn::Buffer buf(limits(dir.path() + L"\\b.dat", 2048, 64 * 1024));
    const std::uint32_t n = 20000;
    for (std::uint32_t i = 1; i <= n; ++i) buf.append(change(i, 2));
    std::uint64_t kept = 0;
    std::uint32_t first = 0;
    std::uint32_t last = 0;
    bool in_order = true;
    codec::ItemValues m;
    while (buf.pop(&m)) {
        const std::uint32_t seq = static_cast<std::uint32_t>(m.items[0].value.bits);
        if (first == 0) first = seq;
        if (last != 0 && seq != last + 1) in_order = false;
        last = seq;
        kept += m.items.size();
    }
    std::printf("    %u changes of 2 items: %llu items kept (%u to %u), %llu dropped; in order: %s\n", n,
                static_cast<unsigned long long>(kept), first, last, static_cast<unsigned long long>(buf.dropped()),
                in_order ? "yes" : "NO");
    CHECK(buf.dropped() > 0);
    CHECK(kept + buf.dropped() == 2ull * n);
    CHECK(last == n);
    CHECK(in_order);
}

TEST_CASE("buffer.damaged_file_is_read_safely") {
    // An entry in the file with a length beyond the limits must not be
    // trusted: it is dropped and counted, nothing crashes.
    TempDir dir;
    const std::wstring path = dir.path() + L"\\b.dat";
    conn::Buffer buf(limits(path, 256, 64u << 20));
    for (std::uint32_t i = 1; i <= 200; ++i) buf.append(change(i));
    CHECK(buf.disk_bytes() > 0);
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE);
    if (h != INVALID_HANDLE_VALUE) {
        const unsigned char bad[4] = {0xFF, 0xFF, 0xFF, 0x7F};  // the first entry's length
        DWORD put = 0;
        CHECK(WriteFile(h, bad, 4, &put, nullptr) != FALSE);
        CloseHandle(h);
    }
    codec::ItemValues m;
    std::size_t got = 0;
    while (buf.pop(&m)) ++got;
    std::printf("    after damage: %zu entries read, %llu item changes dropped as unreadable\n", got,
                static_cast<unsigned long long>(buf.dropped()));
    CHECK(buf.dropped() > 0);
    CHECK(got < 200);
}
