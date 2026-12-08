// TLS session on a transport connection (M-03, SEC-001; policy of Part 2,
// 5.9). The policy is fixed in code and cannot be configured:
//   - TLS 1.2 and TLS 1.3 only;
//   - TLS 1.2: ECDHE-ECDSA with AES-GCM or ChaCha20-Poly1305;
//   - TLS 1.3: AES-GCM and ChaCha20-Poly1305, ephemeral key exchange only;
//   - no renegotiation, no session tickets;
//   - both sides present a certificate; the peer certificate is accepted only
//     when the caller's peer check approves its fingerprint (pinning).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

#include "core/error.h"
#include "security/identity.h"
#include "transport/tcp.h"

namespace spancom {
namespace transport {

enum class TlsRole { client, server };

// Restriction of the policy, for tests: both (default), or one version only.
enum class TlsVersions { both, tls12_only, tls13_only };

// Shared settings for all sessions of one role on one node.
class TlsContext {
public:
    static Result<std::shared_ptr<TlsContext>> create(
        TlsRole role, std::shared_ptr<const security::NodeIdentity> identity,
        TlsVersions versions = TlsVersions::both);
    ~TlsContext();
    TlsContext(const TlsContext&) = delete;
    TlsContext& operator=(const TlsContext&) = delete;

    TlsRole role() const { return role_; }
    // Test hook: a client that presents no certificate (to prove that the
    // server refuses it). Never used by the product.
    static Result<std::shared_ptr<TlsContext>> create_client_without_certificate_for_tests(
        std::shared_ptr<const security::NodeIdentity> identity);

    struct Impl;
    Impl* impl() const { return impl_.get(); }

private:
    TlsContext();
    TlsRole role_ = TlsRole::client;
    std::shared_ptr<const security::NodeIdentity> identity_;
    std::unique_ptr<Impl> impl_;
};

// Decides whether a peer certificate is acceptable, by its fingerprint (64
// lower-case hexadecimal digits). Runs during the handshake on a worker
// thread; must return quickly and must not call the network or COM.
typedef std::function<bool(const std::string& fingerprint)> PeerCheck;

// A peer check that accepts exactly one fingerprint (any case, with or
// without ':').
PeerCheck pin_fingerprint(const std::string& fingerprint);

struct TlsInfo {
    std::string version;           // "TLSv1.2" or "TLSv1.3"
    std::string suite;             // cipher suite name
    std::string peer_fingerprint;  // 64 hexadecimal digits
};

struct TlsLimits {
    std::size_t max_pending_input = 256u * 1024u;  // received, not yet processed
    std::size_t max_plaintext_send = 1024u * 1024u;
};

class TlsSession : public std::enable_shared_from_this<TlsSession> {
public:
    struct Handlers {
        // Handshake complete and the peer approved. Called once, before any
        // on_data.
        std::function<void(const TlsInfo& info)> on_established;
        // Decrypted bytes, in order; valid during the call only.
        std::function<void(const std::uint8_t* data, std::size_t size)> on_data;
        // Exactly once. ok: orderly close by the peer or by close(). It can
        // arrive after abort() has returned, so whatever the handlers refer
        // to must stay alive until then.
        std::function<void(const Error& reason)> on_closed;
    };

    // Takes over a connection that has not been started. Nothing happens
    // until begin(), so the caller can store the session first.
    static std::shared_ptr<TlsSession> create(std::shared_ptr<TlsContext> context,
                                              std::shared_ptr<Connection> connection,
                                              PeerCheck peer_check, Handlers handlers,
                                              const TlsLimits& limits = TlsLimits());
    ~TlsSession();

    // Starts the connection and the handshake. Call once.
    void begin();

    // Encrypts and sends. Refused with invalid_argument before the handshake
    // has completed, too_large when the connection's send queue has no room
    // (nothing is sent then), io_error after the session has closed.
    Error send(const std::string& plaintext);

    // Sends close-notify, then closes the connection after the queue drains.
    void close();
    // Closes at once.
    void abort();

    bool established() const;
    std::shared_ptr<Connection> connection() const { return connection_; }

    struct State;

private:
    Error send_locked(const std::string& plaintext, bool* failed);
    TlsSession(std::shared_ptr<TlsContext> context, std::shared_ptr<Connection> connection,
               PeerCheck peer_check, Handlers handlers, const TlsLimits& limits);
    void on_bytes(const std::uint8_t* data, std::size_t size);
    void on_connection_closed(const Error& reason);
    void fail(const Error& reason);
    void deliver_closed(const Error& reason);

    std::shared_ptr<TlsContext> context_;
    std::shared_ptr<Connection> connection_;
    PeerCheck peer_check_;
    Handlers handlers_;
    TlsLimits limits_;
    mutable std::mutex mutex_;
    std::unique_ptr<State> state_;
};

}  // namespace transport
}  // namespace spancom
