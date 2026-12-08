// Crypto start-up and helpers (M-09).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "core/error.h"

namespace spancom {
namespace security {

// Starts the TLS and crypto library for the lifetime of the object: thread
// safety first (ADR-0005 addendum), then PSA crypto. Exactly one per
// program, created on the main thread before any other crypto use.
class CryptoScope {
public:
    CryptoScope();
    ~CryptoScope();
    CryptoScope(const CryptoScope&) = delete;
    CryptoScope& operator=(const CryptoScope&) = delete;
    const Error& status() const { return status_; }

private:
    Error status_;
};

// SHA-256 as 64 lower-case hexadecimal digits; empty on failure.
std::string sha256_hex(const std::uint8_t* data, std::size_t size);

// Normalises a fingerprint written with or without ':' and in any case to
// 64 lower-case hexadecimal digits; empty if it is not one.
std::string normalise_fingerprint(const std::string& text);

// Random bytes from the crypto library.
Error random_bytes(std::uint8_t* out, std::size_t size);

}  // namespace security
}  // namespace spancom
