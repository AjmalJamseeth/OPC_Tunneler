#include "connector/buffer.h"

#include "codec/wire.h"

namespace spancom {
namespace connector {

namespace {

void put_u32(char* p, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = static_cast<char>((v >> (8 * i)) & 0xFF);
}
std::uint32_t get_u32(const char* p) {
    std::uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(static_cast<unsigned char>(p[i])) << (8 * i);
    return v;
}

bool write_at(HANDLE h, std::uint64_t offset, const char* data, std::size_t n) {
    LARGE_INTEGER pos;
    pos.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(h, pos, nullptr, FILE_BEGIN)) return false;
    DWORD put = 0;
    return WriteFile(h, data, static_cast<DWORD>(n), &put, nullptr) && put == n;
}

bool read_at(HANDLE h, std::uint64_t offset, char* data, std::size_t n) {
    LARGE_INTEGER pos;
    pos.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(h, pos, nullptr, FILE_BEGIN)) return false;
    DWORD got = 0;
    return ReadFile(h, data, static_cast<DWORD>(n), &got, nullptr) && got == n;
}

}  // namespace

Buffer::Buffer(const Limits& limits) : limits_(limits) {
    // Deleted when closed; readable by tests and diagnostics while open.
    file_ = CreateFileW(limits_.file.c_str(), GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
}

Buffer::~Buffer() {
    if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
}

void Buffer::append(const codec::ItemValues& m) {
    Entry e;
    e.items = static_cast<std::uint32_t>(m.items.size());
    e.bytes = codec::encode(m);
    const std::uint64_t size = e.bytes.size() + kHeader;
    if (size > limits_.total_bytes) {  // larger than the whole buffer: dropped at once
        dropped_ += e.items;
        return;
    }
    while (entries_ > 0 && total() + size > limits_.total_bytes) drop_oldest();
    memory_bytes_ += size;
    memory_.push_back(std::move(e));
    ++entries_;
    while (memory_bytes_ > limits_.memory_bytes && !memory_.empty() && file_ != INVALID_HANDLE_VALUE) spill();
}

void Buffer::spill() {
    Entry& e = memory_.front();
    std::string rec(kHeader, '\0');
    put_u32(&rec[0], static_cast<std::uint32_t>(e.bytes.size()));
    put_u32(&rec[4], e.items);
    rec += e.bytes;
    if (!write_at(file_, disk_write_, rec.data(), rec.size())) {
        // The disk refused: the entry cannot be kept beyond memory. Kept in
        // memory instead; the total limit still applies.
        CloseHandle(file_);
        file_ = INVALID_HANDLE_VALUE;
        return;
    }
    disk_write_ += rec.size();
    ++disk_entries_;
    memory_bytes_ -= e.bytes.size() + kHeader;
    memory_.pop_front();
}

bool Buffer::read_disk(Entry* out) {
    char head[kHeader];
    if (!read_at(file_, disk_read_, head, kHeader)) return false;
    const std::uint32_t len = get_u32(head);
    const std::uint32_t items = get_u32(head + 4);
    if (len > codec::Limits().max_message || disk_read_ + kHeader + len > disk_write_) return false;
    out->items = items;
    out->bytes.resize(len);
    if (len > 0 && !read_at(file_, disk_read_ + kHeader, &out->bytes[0], len)) return false;
    disk_read_ += kHeader + len;
    --disk_entries_;
    return true;
}

// With the file read to its end, it starts again from the beginning.
void Buffer::reset_file_if_empty() {
    if (disk_entries_ != 0 || file_ == INVALID_HANDLE_VALUE) return;
    disk_read_ = 0;
    disk_write_ = 0;
    LARGE_INTEGER zero;
    zero.QuadPart = 0;
    if (SetFilePointerEx(file_, zero, nullptr, FILE_BEGIN)) SetEndOfFile(file_);
}

void Buffer::drop_oldest() {
    if (disk_entries_ > 0) {
        Entry e;
        if (read_disk(&e)) {
            dropped_ += e.items;
        } else {
            // Unreadable: the rest of the file cannot be trusted. Its entries
            // are counted as dropped, one change each at least (their item
            // counts are unknown).
            dropped_ += disk_entries_;
            entries_ -= disk_entries_;
            disk_entries_ = 0;
            reset_file_if_empty();
            return;
        }
        --entries_;
        reset_file_if_empty();
        return;
    }
    if (!memory_.empty()) {
        dropped_ += memory_.front().items;
        memory_bytes_ -= memory_.front().bytes.size() + kHeader;
        memory_.pop_front();
        --entries_;
    }
}

bool Buffer::pop(codec::ItemValues* out) {
    while (entries_ > 0) {
        Entry e;
        if (disk_entries_ > 0) {
            if (!read_disk(&e)) {
                dropped_ += disk_entries_;
                entries_ -= disk_entries_;
                disk_entries_ = 0;
                reset_file_if_empty();
                continue;
            }
            reset_file_if_empty();
        } else {
            e = std::move(memory_.front());
            memory_bytes_ -= e.bytes.size() + kHeader;
            memory_.pop_front();
        }
        --entries_;
        codec::CodecError err;
        if (codec::decode(e.bytes, out, &err)) return true;
        dropped_ += e.items;  // not readable: dropped and counted
    }
    return false;
}

}  // namespace connector
}  // namespace spancom
