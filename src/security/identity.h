// Node identity (M-09; Part 2, 5.9 "Node identity"): an elliptic-curve key
// pair (P-256) and a self-signed certificate, created once at installation,
// never shipped and never shared between nodes. The fingerprint (SHA-256 of
// the certificate) is what the paired node pins.
//
// Files in the identity folder:
//   node.key  the private key, as a protected secret file (SEC-010)
//   node.crt  the certificate (DER), not secret
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "core/error.h"

// Mbed TLS types, kept out of this header.
struct mbedtls_pk_context;
struct mbedtls_x509_crt;

namespace spancom {
namespace security {

class NodeIdentity {
public:
    ~NodeIdentity();
    NodeIdentity(const NodeIdentity&) = delete;
    NodeIdentity& operator=(const NodeIdentity&) = delete;

    // A new key and certificate. name goes into the certificate subject
    // (letters, digits, '.', '_' and '-' are kept; others become '-').
    static Result<std::shared_ptr<NodeIdentity>> create(const std::string& name);

    // Loads node.key and node.crt from the folder; checks that the key
    // belongs to the certificate.
    static Result<std::shared_ptr<NodeIdentity>> load(const std::wstring& folder);

    // Writes node.key (protected, readable by reader_sid besides SYSTEM and
    // Administrators) and node.crt into the folder, which must exist.
    Error save(const std::wstring& folder, const std::string& reader_sid) const;

    // 64 lower-case hexadecimal digits.
    const std::string& fingerprint() const { return fingerprint_; }
    const std::vector<unsigned char>& certificate_der() const { return cert_der_; }
    std::string subject() const;

    // For the TLS layer. The objects live as long as the identity.
    mbedtls_pk_context* key() const { return key_.get(); }
    mbedtls_x509_crt* certificate() const { return cert_.get(); }

private:
    NodeIdentity();
    struct PkDeleter {
        void operator()(mbedtls_pk_context* p) const;
    };
    struct CrtDeleter {
        void operator()(mbedtls_x509_crt* p) const;
    };
    static Result<std::shared_ptr<NodeIdentity>> from_parts(const std::string& key_der,
                                                            const std::vector<unsigned char>& cert);

    std::unique_ptr<mbedtls_pk_context, PkDeleter> key_;
    std::unique_ptr<mbedtls_x509_crt, CrtDeleter> cert_;
    std::vector<unsigned char> cert_der_;
    std::string fingerprint_;
};

}  // namespace security
}  // namespace spancom
