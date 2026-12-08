// AJTP frames (M-04; Part 2, 5.5; ADR-0012). A frame is a 16-byte header
// followed by the payload:
//
//   offset  size  field
//   0       4     payload length (bytes after the header)
//   4       2     message type
//   6       2     flags: bit 0 compressed, bit 1 more follows; others zero
//   8       4     channel (0 = control)
//   12      4     sequence number: 0 for the first frame in each direction of
//                 a link, then +1 per frame (wrapping)
//
// All little-endian. A message longer than the frame limit is sent as several
// frames of the same type and channel; all but the last carry "more follows".
// Frames of different channels may interleave.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "codec/wire.h"

namespace spancom {
namespace codec {

const std::size_t kFrameHeaderBytes = 16;
const std::uint16_t kFlagCompressed = 0x0001;
const std::uint16_t kFlagMoreFollows = 0x0002;

struct FrameHeader {
    std::uint32_t payload_length = 0;
    std::uint16_t type = 0;
    std::uint16_t flags = 0;
    std::uint32_t channel = 0;
    std::uint32_t sequence = 0;
};

// One frame: header (payload_length taken from payload) and payload.
std::string encode_frame(const FrameHeader& header, const std::string& payload);

// A whole message as frames of at most max_frame_payload bytes each, numbered
// from *next_sequence (which is advanced). An empty payload gives one frame.
// With compress set, each frame's payload is compressed when that makes it
// smaller, and the frame is then flagged as compressed (NET-004).
std::vector<std::string> encode_message(std::uint16_t type, std::uint32_t channel,
                                        const std::string& payload, std::uint32_t* next_sequence,
                                        std::size_t max_frame_payload, bool compress = false,
                                        std::size_t* compressed_frames = nullptr);

struct Message {
    std::uint16_t type = 0;
    std::uint32_t channel = 0;
    bool compressed = false;
    std::string payload;
};

// Cuts frames out of a byte stream and joins fragments into messages.
class FrameDecoder {
public:
    explicit FrameDecoder(const Limits& limits = Limits());

    // Compressed frames are refused until compression has been negotiated.
    void set_compression_allowed(bool allowed) { compression_allowed_ = allowed; }
    // Changes the limits for the frames that follow. Call only between
    // feed() calls, and only to raise limits that the buffered data met.
    void set_limits(const Limits& limits) { limits_ = limits; }

    // Adds received bytes; complete messages are appended to *out. Returns
    // false at the first violation; error() names it, and the decoder stays
    // failed (the link must be closed).
    bool feed(const void* data, std::size_t size, std::vector<Message>* out);

    const CodecError& error() const { return error_; }
    // Bytes held: an incomplete frame plus messages being reassembled.
    std::size_t buffered() const;
    // Frames received compressed so far.
    std::size_t compressed_frames() const { return compressed_frames_; }

private:
    bool fail(const char* check, const std::string& detail);
    bool take_frame(const FrameHeader& h, const std::uint8_t* payload,
                    std::vector<Message>* out);

    Limits limits_;
    bool compression_allowed_ = false;
    std::string pending_;              // bytes of the frame being received
    std::uint32_t next_sequence_ = 0;
    std::size_t total_offset_ = 0;     // stream offset, for error messages
    std::map<std::uint32_t, Message> partial_;  // per channel, more follows
    std::size_t partial_bytes_ = 0;
    std::size_t compressed_frames_ = 0;
    CodecError error_;
};

}  // namespace codec
}  // namespace spancom
