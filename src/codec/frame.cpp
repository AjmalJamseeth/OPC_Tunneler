#include "codec/frame.h"

#include "codec/compress.h"

namespace spancom {
namespace codec {

namespace {

void put_le(std::string* buf, std::uint64_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) {
        buf->push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
    }
}

std::uint32_t get_le(const unsigned char* p, int bytes) {
    std::uint32_t v = 0;
    for (int i = bytes - 1; i >= 0; --i) {
        v = (v << 8) | p[i];
    }
    return v;
}

}  // namespace

std::string encode_frame(const FrameHeader& header, const std::string& payload) {
    std::string f;
    f.reserve(kFrameHeaderBytes + payload.size());
    put_le(&f, payload.size(), 4);
    put_le(&f, header.type, 2);
    put_le(&f, header.flags, 2);
    put_le(&f, header.channel, 4);
    put_le(&f, header.sequence, 4);
    f += payload;
    return f;
}

std::vector<std::string> encode_message(std::uint16_t type, std::uint32_t channel,
                                        const std::string& payload, std::uint32_t* next_sequence,
                                        std::size_t max_frame_payload, bool compress,
                                        std::size_t* compressed_frames) {
    std::vector<std::string> frames;
    const std::size_t chunk = max_frame_payload == 0 ? 1 : max_frame_payload;
    std::size_t pos = 0;
    if (compressed_frames != nullptr) {
        *compressed_frames = 0;
    }
    do {
        const std::size_t n = (payload.size() - pos) < chunk ? (payload.size() - pos) : chunk;
        FrameHeader h;
        h.type = type;
        h.channel = channel;
        h.sequence = (*next_sequence)++;
        std::string body = payload.substr(pos, n);
        bool compressed = false;
        if (compress && !body.empty()) {
            // Sent compressed only when that makes the frame smaller (TC-113).
            std::string c = codec::compress(body);
            if (c.size() < body.size()) {
                body.swap(c);
                compressed = true;
                if (compressed_frames != nullptr) {
                    ++*compressed_frames;
                }
            }
        }
        h.flags = static_cast<std::uint16_t>((compressed ? kFlagCompressed : 0) |
                                             (pos + n < payload.size() ? kFlagMoreFollows : 0));
        frames.push_back(encode_frame(h, body));
        pos += n;
    } while (pos < payload.size());
    return frames;
}

FrameDecoder::FrameDecoder(const Limits& limits) : limits_(limits) {}

bool FrameDecoder::fail(const char* check, const std::string& detail) {
    if (error_.ok()) {
        error_.check = check;
        error_.detail = detail;
        error_.offset = total_offset_;
    }
    return false;
}

std::size_t FrameDecoder::buffered() const { return pending_.size() + partial_bytes_; }

bool FrameDecoder::feed(const void* data, std::size_t size, std::vector<Message>* out) {
    if (!error_.ok()) {
        return false;
    }
    pending_.append(static_cast<const char*>(data), size);
    std::size_t pos = 0;
    while (pending_.size() - pos >= kFrameHeaderBytes) {
        const unsigned char* p = reinterpret_cast<const unsigned char*>(pending_.data()) + pos;
        FrameHeader h;
        h.payload_length = get_le(p, 4);
        h.type = static_cast<std::uint16_t>(get_le(p + 4, 2));
        h.flags = static_cast<std::uint16_t>(get_le(p + 6, 2));
        h.channel = get_le(p + 8, 4);
        h.sequence = get_le(p + 12, 4);
        // Every header field is checked as soon as the header is complete,
        // before any payload is waited for or kept.
        if (h.payload_length > limits_.max_frame_payload) {
            return fail("limit.frame_payload", "frame payload " + std::to_string(h.payload_length) +
                                                   " exceeds " +
                                                   std::to_string(limits_.max_frame_payload));
        }
        if ((h.flags & ~(kFlagCompressed | kFlagMoreFollows)) != 0) {
            return fail("format.flags", "unknown frame flags " + std::to_string(h.flags));
        }
        if (h.sequence != next_sequence_) {
            return fail("format.sequence", "frame sequence " + std::to_string(h.sequence) +
                                               ", expected " + std::to_string(next_sequence_));
        }
        if ((h.flags & kFlagCompressed) != 0 && !compression_allowed_) {
            return fail("format.compression", "compressed frame, but compression was not agreed");
        }
        if (pending_.size() - pos < kFrameHeaderBytes + h.payload_length) {
            break;  // wait for the rest of the payload
        }
        if (!take_frame(h, p + kFrameHeaderBytes, out)) {
            return false;
        }
        pos += kFrameHeaderBytes + h.payload_length;
        total_offset_ += kFrameHeaderBytes + h.payload_length;
        ++next_sequence_;
    }
    pending_.erase(0, pos);
    return true;
}

bool FrameDecoder::take_frame(const FrameHeader& h, const std::uint8_t* payload,
                              std::vector<Message>* out) {
    const bool more = (h.flags & kFlagMoreFollows) != 0;
    const bool compressed = (h.flags & kFlagCompressed) != 0;
    std::size_t len = h.payload_length;
    std::string expanded;
    if (compressed) {
        // Each frame is decompressed on its own, before joining; its
        // decompressed size is limited like any frame payload.
        std::string why;
        if (!decompress(std::string(reinterpret_cast<const char*>(payload), len),
                        limits_.max_frame_payload, &expanded, &why)) {
            return fail("format.compressed_data", why);
        }
        payload = reinterpret_cast<const std::uint8_t*>(expanded.data());
        len = expanded.size();
        ++compressed_frames_;
    }
    auto it = partial_.find(h.channel);
    if (it == partial_.end() && !more) {
        Message m;
        m.type = h.type;
        m.channel = h.channel;
        m.compressed = compressed;
        m.payload.assign(reinterpret_cast<const char*>(payload), len);
        out->push_back(std::move(m));
        return true;
    }
    if (it == partial_.end()) {
        if (partial_.size() >= limits_.max_reassembly_channels) {
            return fail("limit.reassembly_channels",
                        "more than " + std::to_string(limits_.max_reassembly_channels) +
                            " channels reassembling at once");
        }
        if (partial_bytes_ + len > limits_.max_reassembly) {
            return fail("limit.reassembly", "reassembly exceeds " +
                                                std::to_string(limits_.max_reassembly) +
                                                " bytes across channels");
        }
        Message m;
        m.type = h.type;
        m.channel = h.channel;
        m.compressed = compressed;
        m.payload.assign(reinterpret_cast<const char*>(payload), len);
        partial_bytes_ += len;
        partial_.insert(std::make_pair(h.channel, std::move(m)));
        return true;
    }
    Message& m = it->second;
    if (m.type != h.type) {
        return fail("format.fragment_type", "a fragment on channel " + std::to_string(h.channel) +
                                                " changes the message type");
    }
    if (m.payload.size() + len > limits_.max_message) {
        return fail("limit.message", "message exceeds " + std::to_string(limits_.max_message) +
                                         " bytes");
    }
    if (partial_bytes_ + len > limits_.max_reassembly) {
        return fail("limit.reassembly", "reassembly exceeds " +
                                            std::to_string(limits_.max_reassembly) +
                                            " bytes across channels");
    }
    m.payload.append(reinterpret_cast<const char*>(payload), len);
    m.compressed = m.compressed || compressed;
    partial_bytes_ += len;
    if (!more) {
        partial_bytes_ -= m.payload.size();
        out->push_back(std::move(m));
        partial_.erase(it);
    }
    return true;
}

}  // namespace codec
}  // namespace spancom
