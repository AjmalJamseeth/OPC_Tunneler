// Frame compression (M-04; NET-004; ADR-0013): an own LZ77-style byte
// compressor. Format:
//
//   u32 original size (little-endian), then sequences of
//     token        high 4 bits: literal count (15 = more bytes follow);
//                  low 4 bits: match length - 4 (15 = more bytes follow)
//     [length bytes for the literal count: each adds 0..255; 255 = another]
//     literals
//     -- the sequence ends here when the output is complete --
//     u16 offset   1..65535 bytes back into the output
//     [length bytes for the match length, as above]
//
// The decompressor checks every count and offset against the input that is
// left and the declared size before it writes anything.
#pragma once

#include <cstddef>
#include <string>

namespace spancom {
namespace codec {

std::string compress(const std::string& data);

// Decompresses data whose declared size is at most max_size. Returns false
// with a reason for anything malformed.
bool decompress(const std::string& data, std::size_t max_size, std::string* out,
                std::string* reason);

}  // namespace codec
}  // namespace spancom
