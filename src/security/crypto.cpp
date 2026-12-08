#include "security/crypto.h"

#include "psa/crypto.h"
#include "spancom_tls_threading.h"

namespace spancom {
namespace security {

CryptoScope::CryptoScope() {
    spancom_tls_threading_init();  // before any other library call
    const psa_status_t st = psa_crypto_init();
    if (st != PSA_SUCCESS) {
        status_ = Error(ErrorCode::internal,
                        "the crypto library did not start (PSA status " + std::to_string(st) +
                            "; is the system random-number source available?)");
    }
}

CryptoScope::~CryptoScope() {
    mbedtls_psa_crypto_free();
    spancom_tls_threading_free();
}

std::string sha256_hex(const std::uint8_t* data, std::size_t size) {
    unsigned char hash[32];
    size_t len = 0;
    if (psa_hash_compute(PSA_ALG_SHA_256, data, size, hash, sizeof hash, &len) != PSA_SUCCESS ||
        len != sizeof hash) {
        return std::string();
    }
    static const char digits[] = "0123456789abcdef";
    std::string s;
    s.reserve(64);
    for (unsigned char b : hash) {
        s += digits[b >> 4];
        s += digits[b & 0x0F];
    }
    return s;
}

std::string normalise_fingerprint(const std::string& text) {
    auto hex = [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    };
    std::string out;
    if (text.size() == 64) {
        out = text;
    } else if (text.size() == 95) {
        for (std::size_t i = 0; i < text.size(); ++i) {
            if (i % 3 == 2) {
                if (text[i] != ':') {
                    return std::string();
                }
            } else {
                out += text[i];
            }
        }
    } else {
        return std::string();
    }
    for (char& c : out) {
        if (!hex(c)) {
            return std::string();
        }
        if (c >= 'A' && c <= 'F') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

Error random_bytes(std::uint8_t* out, std::size_t size) {
    if (psa_generate_random(out, size) != PSA_SUCCESS) {
        return Error(ErrorCode::internal, "no random numbers available");
    }
    return Error::success();
}

}  // namespace security
}  // namespace spancom
