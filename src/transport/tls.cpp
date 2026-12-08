#include "transport/tls.h"

#include <cstdio>
#include <cstring>
#include <vector>

#include "mbedtls/pk.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "security/crypto.h"

namespace spancom {
namespace transport {

namespace {

// Permitted suites (Part 2, 5.9): TLS 1.3 AEAD suites; TLS 1.2 ECDHE-ECDSA
// with AEAD. Zero-terminated, as Mbed TLS expects.
const int kSuites[] = {
    MBEDTLS_TLS1_3_AES_256_GCM_SHA384,
    MBEDTLS_TLS1_3_AES_128_GCM_SHA256,
    MBEDTLS_TLS1_3_CHACHA20_POLY1305_SHA256,
    MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
    MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
    MBEDTLS_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
    0};

// Key exchange groups and signature algorithms, matching the P-256 node keys.
const uint16_t kGroups[] = {MBEDTLS_SSL_IANA_TLS_GROUP_X25519,
                            MBEDTLS_SSL_IANA_TLS_GROUP_SECP256R1,
                            MBEDTLS_SSL_IANA_TLS_GROUP_SECP384R1, MBEDTLS_SSL_IANA_TLS_GROUP_NONE};
const uint16_t kSigAlgs[] = {MBEDTLS_TLS1_3_SIG_ECDSA_SECP256R1_SHA256,
                             MBEDTLS_TLS1_3_SIG_ECDSA_SECP384R1_SHA384, MBEDTLS_TLS1_3_SIG_NONE};

bool suite_permitted(const char* name) {
    if (name == nullptr) {
        return false;
    }
    for (const int* s = kSuites; *s != 0; ++s) {
        const char* n = mbedtls_ssl_get_ciphersuite_name(*s);
        if (n != nullptr && std::strcmp(n, name) == 0) {
            return true;
        }
    }
    return false;
}

std::string code_text(int code) {
    char buf[24];
    std::snprintf(buf, sizeof buf, "-0x%04X", static_cast<unsigned>(-code));
    return buf;
}

}  // namespace

// ----------------------------------------------------------------- context

struct TlsContext::Impl {
    mbedtls_ssl_config conf;
    Impl() { mbedtls_ssl_config_init(&conf); }
    ~Impl() { mbedtls_ssl_config_free(&conf); }
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
};

TlsContext::TlsContext() = default;
TlsContext::~TlsContext() = default;

// Builds the configuration once; it is read-only afterwards and shared by
// all sessions of the role.
static Error configure(mbedtls_ssl_config* conf, TlsRole role,
                       const security::NodeIdentity& identity, TlsVersions versions,
                       bool present_certificate) {
    int ret = mbedtls_ssl_config_defaults(
        conf, role == TlsRole::server ? MBEDTLS_SSL_IS_SERVER : MBEDTLS_SSL_IS_CLIENT,
        MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
    if (ret != 0) {
        return Error(ErrorCode::internal, "TLS configuration failed (" + code_text(ret) + ")");
    }
    mbedtls_ssl_conf_min_tls_version(conf, versions == TlsVersions::tls13_only
                                               ? MBEDTLS_SSL_VERSION_TLS1_3
                                               : MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(conf, versions == TlsVersions::tls12_only
                                               ? MBEDTLS_SSL_VERSION_TLS1_2
                                               : MBEDTLS_SSL_VERSION_TLS1_3);
    mbedtls_ssl_conf_ciphersuites(conf, kSuites);
    mbedtls_ssl_conf_groups(conf, kGroups);
    mbedtls_ssl_conf_sig_algs(conf, kSigAlgs);
    mbedtls_ssl_conf_tls13_key_exchange_modes(conf, MBEDTLS_SSL_TLS1_3_KEY_EXCHANGE_MODE_EPHEMERAL);
    if (role == TlsRole::client) {
        mbedtls_ssl_conf_session_tickets(conf, MBEDTLS_SSL_SESSION_TICKETS_DISABLED);
    }
    if (present_certificate) {
        ret = mbedtls_ssl_conf_own_cert(conf, identity.certificate(), identity.key());
        if (ret != 0) {
            return Error(ErrorCode::internal, "the node certificate cannot be used for TLS (" +
                                                  code_text(ret) + ")");
        }
    }
    // Mbed TLS insists on a trust anchor when verification is required. The
    // node's own certificate serves as a formal one; trust is decided by the
    // peer check on the fingerprint (pinning), which overrides the chain
    // result in the verify callback.
    mbedtls_ssl_conf_ca_chain(conf, identity.certificate(), nullptr);
    mbedtls_ssl_conf_authmode(conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    return Error::success();
}

Result<std::shared_ptr<TlsContext>> TlsContext::create(
    TlsRole role, std::shared_ptr<const security::NodeIdentity> identity, TlsVersions versions) {
    if (!identity) {
        return Error(ErrorCode::invalid_argument, "no node identity");
    }
    std::shared_ptr<TlsContext> c(new TlsContext);
    c->role_ = role;
    c->identity_ = identity;
    c->impl_.reset(new Impl);
    const Error e = configure(&c->impl_->conf, role, *identity, versions, true);
    if (!e.ok()) {
        return e;
    }
    return c;
}

Result<std::shared_ptr<TlsContext>> TlsContext::create_client_without_certificate_for_tests(
    std::shared_ptr<const security::NodeIdentity> identity) {
    if (!identity) {
        return Error(ErrorCode::invalid_argument, "no node identity");
    }
    std::shared_ptr<TlsContext> c(new TlsContext);
    c->role_ = TlsRole::client;
    c->identity_ = identity;
    c->impl_.reset(new Impl);
    const Error e = configure(&c->impl_->conf, TlsRole::client, *identity, TlsVersions::both,
                              false);
    if (!e.ok()) {
        return e;
    }
    return c;
}

PeerCheck pin_fingerprint(const std::string& fingerprint) {
    const std::string expected = security::normalise_fingerprint(fingerprint);
    return [expected](const std::string& seen) { return !expected.empty() && seen == expected; };
}

// ----------------------------------------------------------------- session

struct TlsSession::State {
    mbedtls_ssl_context ssl;
    std::string in;            // received, not yet consumed by the TLS engine
    std::size_t in_offset = 0;
    std::string out;           // produced by the TLS engine, not yet queued
    bool begun = false;
    bool handshake_done = false;
    bool finished = false;     // no more application data in either direction
    bool closing = false;      // close() called or the peer sent close-notify
    bool closed_delivered = false;
    bool peer_rejected = false;
    bool data_received = false;  // application data has arrived since the handshake
    std::string seen_fingerprint;
    Error fail_reason;         // set when the session failed
    std::vector<unsigned char> read_buffer = std::vector<unsigned char>(16384);  // one record
    State() { mbedtls_ssl_init(&ssl); }
    ~State() { mbedtls_ssl_free(&ssl); }
    State(const State&) = delete;
    State& operator=(const State&) = delete;
};

namespace {

// Events collected under the lock and delivered after it is released.
struct Events {
    bool established = false;
    TlsInfo info;
    std::vector<std::string> data;
    bool closed = false;
    Error closed_reason;
};

int bio_send(void* ctx, const unsigned char* buf, size_t len) {
    static_cast<TlsSession::State*>(ctx)->out.append(reinterpret_cast<const char*>(buf), len);
    return static_cast<int>(len);
}

int bio_recv(void* ctx, unsigned char* buf, size_t len) {
    TlsSession::State* st = static_cast<TlsSession::State*>(ctx);
    const std::size_t available = st->in.size() - st->in_offset;
    if (available == 0) {
        return MBEDTLS_ERR_SSL_WANT_READ;
    }
    const std::size_t n = len < available ? len : available;
    std::memcpy(buf, st->in.data() + st->in_offset, n);
    st->in_offset += n;
    if (st->in_offset == st->in.size()) {
        st->in.clear();
        st->in_offset = 0;
    }
    return static_cast<int>(n);
}

struct VerifyContext {
    TlsSession::State* state;
    const PeerCheck* check;
};

int verify_peer(void* ctx, mbedtls_x509_crt* crt, int depth, uint32_t* flags) {
    VerifyContext* vc = static_cast<VerifyContext*>(ctx);
    if (depth != 0) {
        *flags = 0;  // only the peer's own certificate matters
        return 0;
    }
    const std::string fpr = security::sha256_hex(crt->raw.p, crt->raw.len);
    vc->state->seen_fingerprint = fpr;
    if (!fpr.empty() && *vc->check && (*vc->check)(fpr)) {
        *flags = 0;  // pinned: trusted regardless of the chain
    } else {
        vc->state->peer_rejected = true;
        *flags |= MBEDTLS_X509_BADCERT_NOT_TRUSTED;
    }
    return 0;
}

// A failure after the handshake. With TLS 1.3 the client finishes its side of
// the handshake before the server has checked the client's certificate, so a
// refusal reaches the client as a fatal alert or, when the alert cannot be
// decoded with the new keys, as a record that fails authentication.
std::string established_error_text(int code) {
    if (code == MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE) {
        return "the peer closed the TLS link with a fatal alert; right after connecting this "
               "usually means it refused this node's certificate (" +
               code_text(code) + ")";
    }
    if (code == MBEDTLS_ERR_SSL_INVALID_MAC) {
        return "a TLS record failed authentication; right after connecting this usually means "
               "the peer refused this node's certificate (" +
               code_text(code) + ")";
    }
    return "TLS error on an established link (" + code_text(code) + ")";
}

Error handshake_error(const TlsSession::State& st, int code) {
    std::string why;
    if (st.peer_rejected) {
        why = "peer certificate not authorised (fingerprint " + st.seen_fingerprint + ")";
    } else if (code == MBEDTLS_ERR_SSL_NO_CLIENT_CERTIFICATE) {
        why = "the peer presented no certificate";
    } else if (code == MBEDTLS_ERR_SSL_BAD_PROTOCOL_VERSION) {
        why = "the peer offered no permitted TLS version (TLS 1.2 or later is required)";
    } else if (code == MBEDTLS_ERR_SSL_HANDSHAKE_FAILURE) {
        why = "no permitted cipher suite in common (forward-secret, authenticated encryption "
              "only)";
    } else if (code == MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE) {
        why = "the peer refused the handshake (fatal alert)";
    } else if (code == MBEDTLS_ERR_SSL_INVALID_RECORD || code == MBEDTLS_ERR_SSL_DECODE_ERROR ||
               code == MBEDTLS_ERR_SSL_UNEXPECTED_MESSAGE) {
        why = "the peer did not speak TLS";
    } else {
        why = "error";
    }
    // An authentication failure in either direction carries access_denied, so
    // that the link can apply the maximum reconnect delay (review R-12).
    const bool authentication = st.peer_rejected || code == MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE ||
                                code == MBEDTLS_ERR_SSL_NO_CLIENT_CERTIFICATE;
    return Error(authentication ? ErrorCode::access_denied : ErrorCode::io_error,
                 "TLS handshake failed: " + why + " (" + code_text(code) + ")");
}

}  // namespace

std::shared_ptr<TlsSession> TlsSession::create(std::shared_ptr<TlsContext> context,
                                               std::shared_ptr<Connection> connection,
                                               PeerCheck peer_check, Handlers handlers,
                                               const TlsLimits& limits) {
    return std::shared_ptr<TlsSession>(new TlsSession(std::move(context), std::move(connection),
                                                      std::move(peer_check), std::move(handlers),
                                                      limits));
}

TlsSession::TlsSession(std::shared_ptr<TlsContext> context, std::shared_ptr<Connection> connection,
                       PeerCheck peer_check, Handlers handlers, const TlsLimits& limits)
    : context_(std::move(context)), connection_(std::move(connection)),
      peer_check_(std::move(peer_check)), handlers_(std::move(handlers)), limits_(limits),
      state_(new State) {}

TlsSession::~TlsSession() = default;

void TlsSession::begin() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (state_->begun || !context_ || !connection_) {
            return;
        }
        state_->begun = true;
        int ret = mbedtls_ssl_setup(&state_->ssl, &context_->impl()->conf);
        if (ret == 0 && context_->role() == TlsRole::client) {
            // No host-name check: the peer is identified by its pinned
            // fingerprint, not by a name.
            ret = mbedtls_ssl_set_hostname(&state_->ssl, nullptr);
        }
        if (ret != 0) {
            state_->fail_reason =
                Error(ErrorCode::internal, "TLS session setup failed (" + code_text(ret) + ")");
            state_->finished = true;
        } else {
            mbedtls_ssl_set_bio(&state_->ssl, state_.get(), bio_send, bio_recv, nullptr);
        }
    }
    // Connection callbacks hold the session alive until the connection has
    // closed; then the connection drops them.
    std::shared_ptr<TlsSession> self = shared_from_this();
    Connection::Handlers h;
    h.on_data = [self](const std::uint8_t* p, std::size_t n) { self->on_bytes(p, n); };
    h.on_closed = [self](const Error& e) { self->on_connection_closed(e); };
    connection_->start(h);
    bool failed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        failed = state_->finished;
    }
    if (failed) {
        connection_->abort();
        return;
    }
    // A client speaks first: drive the handshake to send its hello.
    on_bytes(nullptr, 0);
}

void TlsSession::on_bytes(const std::uint8_t* data, std::size_t size) {
    Events ev;
    bool close_connection = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        State& st = *state_;
        if (st.finished) {
            return;
        }
        if (size > 0) {
            if (st.in.size() - st.in_offset + size > limits_.max_pending_input) {
                st.fail_reason = Error(ErrorCode::too_large, "too much unprocessed TLS input");
                st.finished = true;
            } else {
                st.in.append(reinterpret_cast<const char*>(data), size);
            }
        }
        // The verify callback refers to the peer check through this context.
        VerifyContext vc;
        vc.state = &st;
        vc.check = &peer_check_;
        mbedtls_ssl_set_verify(&st.ssl, verify_peer, &vc);
        if (!st.finished && !st.handshake_done) {
            const int ret = mbedtls_ssl_handshake(&st.ssl);
            if (ret == 0) {
                st.handshake_done = true;
                const char* version = mbedtls_ssl_get_version(&st.ssl);
                const char* suite = mbedtls_ssl_get_ciphersuite(&st.ssl);
                // Defence in depth: the negotiated result must be inside the
                // policy, whatever the configuration allowed.
                if (st.peer_rejected || st.seen_fingerprint.empty()) {
                    // Defence in depth: the library enforces the verify
                    // callback's verdict today; the session does not rely on
                    // that alone (review finding R-14).
                    st.fail_reason = Error(ErrorCode::access_denied,
                                           "TLS handshake completed without an approved peer "
                                           "certificate");
                    st.finished = true;
                } else if (!suite_permitted(suite) || version == nullptr ||
                    (std::strcmp(version, "TLSv1.2") != 0 &&
                     std::strcmp(version, "TLSv1.3") != 0)) {
                    st.fail_reason = Error(ErrorCode::io_error,
                                           std::string("TLS policy violated by the negotiated "
                                                       "result: ") +
                                               (version ? version : "?") + ", " +
                                               (suite ? suite : "?"));
                    st.finished = true;
                } else {
                    ev.established = true;
                    ev.info.version = version;
                    ev.info.suite = suite;
                    ev.info.peer_fingerprint = st.seen_fingerprint;
                }
            } else if (ret != MBEDTLS_ERR_SSL_WANT_READ && ret != MBEDTLS_ERR_SSL_WANT_WRITE) {
                st.fail_reason = handshake_error(st, ret);
                st.finished = true;
            }
        }
        while (!st.finished && st.handshake_done) {
            const int ret = mbedtls_ssl_read(&st.ssl, st.read_buffer.data(), st.read_buffer.size());
            if (ret > 0) {
                st.data_received = true;
                ev.data.push_back(std::string(reinterpret_cast<const char*>(st.read_buffer.data()),
                                              static_cast<std::size_t>(ret)));
                continue;
            }
            if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
                break;
            }
            if (ret == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) {
                continue;
            }
            if (ret == 0 || ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
                // Orderly close by the peer: answer with ours, then close.
                if (!st.closing) {
                    mbedtls_ssl_close_notify(&st.ssl);
                }
                st.closing = true;
                st.finished = true;
                st.fail_reason = Error(ErrorCode::ok, "closed by the peer");
                close_connection = true;
                break;
            }
            // A fatal alert or a record that fails authentication before any
            // application data: with TLS 1.3, the peer refusing this node's
            // certificate (review finding R-12).
            const bool refused_by_peer =
                !st.data_received && (ret == MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE ||
                                      ret == MBEDTLS_ERR_SSL_INVALID_MAC);
            st.fail_reason = Error(refused_by_peer ? ErrorCode::access_denied : ErrorCode::io_error,
                                   established_error_text(ret));
            st.finished = true;
        }
        mbedtls_ssl_set_verify(&st.ssl, nullptr, nullptr);
        // Queue what the engine produced (handshake messages, alerts). The
        // connection only queues it; it never waits.
        if (!st.out.empty()) {
            std::string out;
            out.swap(st.out);
            connection_->send(std::move(out));
        }
        if (st.finished && !st.fail_reason.ok()) {
            close_connection = true;  // after the alert has been queued
        }
    }
    if (ev.established && handlers_.on_established) {
        handlers_.on_established(ev.info);
    }
    for (const std::string& d : ev.data) {
        if (handlers_.on_data) {
            handlers_.on_data(reinterpret_cast<const std::uint8_t*>(d.data()), d.size());
        }
    }
    if (close_connection) {
        // Sends what is queued (an alert or close-notify), then closes. The
        // closed event follows from the connection.
        connection_->close();
    }
}

Error TlsSession::send(const std::string& plaintext) {
    bool failed = false;
    const Error e = send_locked(plaintext, &failed);
    if (failed) {
        // Outside the lock. A failed write leaves the session unusable, so
        // the connection is closed rather than left open (review R-02).
        connection_->close();
    }
    return e;
}

Error TlsSession::send_locked(const std::string& plaintext, bool* failed) {
    std::lock_guard<std::mutex> lock(mutex_);
    State& st = *state_;
    if (st.finished || st.closing) {
        return Error(ErrorCode::io_error, "the TLS session is closed");
    }
    if (!st.handshake_done) {
        return Error(ErrorCode::invalid_argument, "the TLS handshake has not completed");
    }
    if (plaintext.empty()) {
        return Error::success();
    }
    if (plaintext.size() > limits_.max_plaintext_send) {
        return Error(ErrorCode::too_large, "more than " +
                                               std::to_string(limits_.max_plaintext_send) +
                                               " bytes in one send");
    }
    // Refuse before encrypting when the connection has no room: encrypted
    // records cannot be taken back. Allowance for record overhead.
    const std::size_t estimate = plaintext.size() + 64u * (plaintext.size() / 16384u + 1u);
    const std::size_t queued = connection_->queued_bytes();
    if (queued + estimate > connection_->send_queue_limit()) {
        return Error(ErrorCode::too_large, "send queue full (" + std::to_string(queued) +
                                               " bytes queued)");
    }
    std::size_t done = 0;
    while (done < plaintext.size()) {
        const int ret = mbedtls_ssl_write(
            &st.ssl, reinterpret_cast<const unsigned char*>(plaintext.data()) + done,
            plaintext.size() - done);
        if (ret > 0) {
            done += static_cast<std::size_t>(ret);
            continue;
        }
        if (ret == MBEDTLS_ERR_SSL_WANT_WRITE || ret == MBEDTLS_ERR_SSL_WANT_READ) {
            continue;  // cannot happen with this transport; retried for safety
        }
        st.fail_reason = Error(ErrorCode::io_error, "TLS write failed (" + code_text(ret) + ")");
        st.finished = true;
        *failed = true;
        break;
    }
    if (!st.out.empty()) {
        std::string out;
        out.swap(st.out);
        const Error e = connection_->send(std::move(out));
        if (!e.ok()) {
            st.fail_reason = e;
            st.finished = true;
            *failed = true;
            return e;
        }
    }
    return st.finished ? st.fail_reason : Error::success();
}

void TlsSession::close() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        State& st = *state_;
        if (st.finished || st.closing) {
            return;
        }
        st.closing = true;
        if (st.handshake_done) {
            mbedtls_ssl_close_notify(&st.ssl);
            if (!st.out.empty()) {
                std::string out;
                out.swap(st.out);
                connection_->send(std::move(out));
            }
        }
    }
    connection_->close();
}

void TlsSession::abort() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!state_->finished) {
            state_->finished = true;
            state_->fail_reason = Error(ErrorCode::ok, "closed locally");
        }
    }
    // Outside the lock: the connection reports its close synchronously.
    connection_->abort();
}

bool TlsSession::established() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_->handshake_done && !state_->finished;
}

void TlsSession::on_connection_closed(const Error& reason) {
    Error final_reason;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        State& st = *state_;
        if (st.closed_delivered) {
            return;
        }
        st.closed_delivered = true;
        if (st.finished) {
            final_reason = st.fail_reason;  // failure, abort, or peer close-notify
        } else if (st.closing) {
            final_reason = Error(ErrorCode::ok, "closed");
        } else if (!st.handshake_done) {
            final_reason = Error(ErrorCode::io_error,
                                 "TLS handshake failed: the connection closed during the "
                                 "handshake (" + reason.to_string() + ")");
        } else if (reason.ok()) {
            final_reason = Error(ErrorCode::io_error,
                                 "the connection closed without TLS close-notify");
        } else {
            final_reason = reason;
        }
        st.finished = true;
    }
    deliver_closed(final_reason);
}

void TlsSession::fail(const Error& reason) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (state_->finished) {
            return;
        }
        state_->finished = true;
        state_->fail_reason = reason;
    }
    connection_->close();
}

void TlsSession::deliver_closed(const Error& reason) {
    if (handlers_.on_closed) {
        handlers_.on_closed(reason);
    }
}

}  // namespace transport
}  // namespace spancom
