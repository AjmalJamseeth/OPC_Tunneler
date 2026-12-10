// The store-and-forward buffer (M-10; REL-006, WP-3.3, ADR-0031; Part 2,
// 5.8): the subscription data changes of a parked session, kept while the
// link is down and delivered in order afterwards.
//
//   - An entry is one data change (a group's items with value, quality and
//     original timestamp), kept in its protocol encoding.
//   - The newest entries are in memory, up to memory_bytes. When that is
//     full, the oldest move to a file, so the file always holds the oldest.
//   - The total is limited to total_bytes. Over it, the oldest entries are
//     dropped and counted, in item changes (Part 2, 5.8: drop oldest).
//   - An entry read back from the file is checked against the protocol's
//     limits before it is trusted; one that is not readable is dropped and
//     counted, and the rest of the file with it.
//
// Not thread-safe: used under its session's outbox lock.
#pragma once

#include <windows.h>

#include <cstdint>
#include <deque>
#include <string>

#include "codec/session.h"

namespace spancom {
namespace connector {

class Buffer {
public:
    struct Limits {
        std::wstring file;                     // created; deleted when the buffer goes
        std::size_t memory_bytes = 4u << 20;   // the memory part
        std::uint64_t total_bytes = 64u << 20; // memory and file together
    };

    explicit Buffer(const Limits& limits);
    ~Buffer();
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;

    // Keeps a data change; drops the oldest when over the limit.
    void append(const codec::ItemValues& m);
    // The oldest entry; false when the buffer is empty.
    bool pop(codec::ItemValues* out);

    std::uint64_t entries() const { return entries_; }
    std::uint64_t dropped() const { return dropped_; }        // item changes
    std::uint64_t disk_bytes() const { return disk_write_ - disk_read_; }
    bool empty() const { return entries_ == 0; }

private:
    struct Entry {
        std::uint32_t items = 0;
        std::string bytes;
    };
    static const std::size_t kHeader = 8;  // u32 length, u32 item count

    std::uint64_t total() const { return memory_bytes_ + disk_bytes(); }
    void spill();                      // memory front -> file end
    bool read_disk(Entry* out);        // the file's oldest entry
    void drop_oldest();
    void reset_file_if_empty();

    Limits limits_;
    HANDLE file_ = INVALID_HANDLE_VALUE;
    std::deque<Entry> memory_;
    std::uint64_t memory_bytes_ = 0;
    std::uint64_t disk_read_ = 0;   // file offset of the oldest entry
    std::uint64_t disk_write_ = 0;  // file offset after the newest entry
    std::uint64_t disk_entries_ = 0;
    std::uint64_t entries_ = 0;
    std::uint64_t dropped_ = 0;
};

}  // namespace connector
}  // namespace spancom
