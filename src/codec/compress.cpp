#include "codec/compress.h"

#include <cstdint>
#include <cstring>
#include <vector>

namespace spancom {
namespace codec {

namespace {

const std::size_t kMinMatch = 4;
const std::size_t kMaxOffset = 65535;
const int kHashBits = 14;
const char kLengthMore = static_cast<char>(static_cast<unsigned char>(255));  // "another byte follows"

void put_length(std::string* out, std::size_t extra) {
    while (extra >= 255) {
        out->push_back(kLengthMore);
        extra -= 255;
    }
    out->push_back(static_cast<char>(extra));
}

void emit(std::string* out, const char* literals, std::size_t lit_len, bool has_match,
          std::size_t offset, std::size_t match_len) {
    const std::size_t lit_code = lit_len < 15 ? lit_len : 15;
    const std::size_t m = has_match ? match_len - kMinMatch : 0;
    const std::size_t match_code = m < 15 ? m : 15;
    out->push_back(static_cast<char>((lit_code << 4) | match_code));
    if (lit_len >= 15) {
        put_length(out, lit_len - 15);
    }
    out->append(literals, lit_len);
    if (has_match) {
        out->push_back(static_cast<char>(offset & 0xFF));
        out->push_back(static_cast<char>((offset >> 8) & 0xFF));
        if (m >= 15) {
            put_length(out, m - 15);
        }
    }
}

std::uint32_t read32(const char* p) {
    std::uint32_t v = 0;
    std::memcpy(&v, p, 4);
    return v;
}

std::uint32_t hash(std::uint32_t v) { return (v * 2654435761u) >> (32 - kHashBits); }

// Reads the extra bytes of a length; false if the input ends or the length
// grows beyond limit.
bool read_length(const std::string& in, std::size_t* p, std::size_t* value, std::size_t limit) {
    for (;;) {
        if (*p >= in.size()) {
            return false;
        }
        const unsigned char b = static_cast<unsigned char>(in[(*p)++]);
        *value += b;
        if (*value > limit) {
            return false;
        }
        if (b != 255) {
            return true;
        }
    }
}

}  // namespace

std::string compress(const std::string& data) {
    std::string out;
    const std::size_t n = data.size();
    out.reserve(n / 2 + 16);
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<char>((n >> (8 * i)) & 0xFF));
    }
    if (n == 0) {
        return out;
    }
    const char* d = data.data();
    std::vector<std::int64_t> table(static_cast<std::size_t>(1) << kHashBits, -1);
    std::size_t anchor = 0;
    std::size_t i = 0;
    while (i + kMinMatch <= n) {
        const std::uint32_t v = read32(d + i);
        const std::uint32_t h = hash(v);
        const std::int64_t candidate = table[h];
        table[h] = static_cast<std::int64_t>(i);
        if (candidate >= 0 && i - static_cast<std::size_t>(candidate) <= kMaxOffset &&
            read32(d + candidate) == v) {
            const std::size_t c = static_cast<std::size_t>(candidate);
            std::size_t len = kMinMatch;
            while (i + len < n && d[c + len] == d[i + len]) {
                ++len;
            }
            emit(&out, d + anchor, i - anchor, true, i - c, len);
            i += len;
            anchor = i;
        } else {
            ++i;
        }
    }
    if (anchor < n) {
        emit(&out, d + anchor, n - anchor, false, 0, 0);
    }
    return out;
}

bool decompress(const std::string& in, std::size_t max_size, std::string* out,
                std::string* reason) {
    if (in.size() < 4) {
        *reason = "compressed data truncated (no size)";
        return false;
    }
    std::size_t size = 0;
    for (int i = 0; i < 4; ++i) {
        size |= static_cast<std::size_t>(static_cast<unsigned char>(in[i])) << (8 * i);
    }
    if (size > max_size) {
        *reason = "declared size " + std::to_string(size) + " exceeds the limit " +
                  std::to_string(max_size);
        return false;
    }
    std::string result;
    result.reserve(size);  // bounded by max_size, checked above
    std::size_t p = 4;
    while (result.size() < size) {
        if (p >= in.size()) {
            *reason = "compressed data truncated";
            return false;
        }
        const unsigned char token = static_cast<unsigned char>(in[p++]);
        std::size_t lit = token >> 4;
        if (lit == 15 && !read_length(in, &p, &lit, size)) {
            *reason = "literal count truncated or beyond the declared size";
            return false;
        }
        if (lit > in.size() - p) {
            *reason = "literals run past the end of the compressed data";
            return false;
        }
        if (lit > size - result.size()) {
            *reason = "literals run past the declared size";
            return false;
        }
        result.append(in, p, lit);
        p += lit;
        if (result.size() == size) {
            break;
        }
        if (in.size() - p < 2) {
            *reason = "compressed data truncated (offset)";
            return false;
        }
        const std::size_t offset = static_cast<unsigned char>(in[p]) |
                                   (static_cast<std::size_t>(static_cast<unsigned char>(in[p + 1]))
                                    << 8);
        p += 2;
        if (offset == 0 || offset > result.size()) {
            *reason = "match offset " + std::to_string(offset) + " points before the output";
            return false;
        }
        std::size_t len = token & 15;
        if (len == 15 && !read_length(in, &p, &len, size)) {
            *reason = "match length truncated or beyond the declared size";
            return false;
        }
        len += kMinMatch;
        if (len > size - result.size()) {
            *reason = "match runs past the declared size";
            return false;
        }
        // Byte by byte: the source may overlap what is being written.
        const std::size_t from = result.size() - offset;
        for (std::size_t k = 0; k < len; ++k) {
            result.push_back(result[from + k]);
        }
    }
    if (p != in.size()) {
        *reason = "trailing bytes after the compressed data";
        return false;
    }
    *out = std::move(result);
    return true;
}

}  // namespace codec
}  // namespace spancom
