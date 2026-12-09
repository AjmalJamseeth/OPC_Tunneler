// Link between two nodes (M-05; Part 2, 5.5, 5.6, 6.6): connection (dial or
// listen), TLS, HELLO exchange with version and capability negotiation
// (NET-002), keep-alive with round-trip time and loss detection (REL-001),
// reconnection with increasing delay and spread (REL-003).
//
// States: closed → connecting → handshaking → up → down → waiting → … A
// listening link waits for the peer to connect; a dialing link dials again
// after the reconnect delay.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "codec/frame.h"
#include "core/config.h"
#include "core/error.h"
#include "core/net_address.h"
#include "link/reconnect.h"
#include "link/timer.h"
#include "security/identity.h"
#include "security/pairing.h"
#include "transport/io_service.h"
#include "transport/tcp.h"
#include "transport/tls.h"

namespace spancom {
namespace link {

enum class LinkState { closed, connecting, handshaking, up, down, waiting };

// "closed", "connecting", "handshaking", "up", "down", "waiting".
const char* link_state_name(LinkState state);

// The protocol versions this build speaks, and its capability bits.
const std::uint16_t kProtocolVersion = 1;
const std::uint64_t kCapabilityCompression = 0x1;  // WP-1.7

struct LinkSettings {
    std::string name;
    config::LinkMode mode = config::LinkMode::dial;
    std::string address;      // dial: host; listen: local bind address or empty
    std::uint16_t port = 0;   // the effective port (0 when listening: any free port)
    net::AllowList allow;     // listen mode
    transport::PeerCheck peer_check;
    std::uint32_t keepalive_ms = 2000;
    std::uint32_t missed = 3;
    std::uint32_t reconnect_first_ms = 1000;
    std::uint32_t reconnect_max_ms = 30000;
    std::uint32_t dial_timeout_ms = 10000;
    std::uint32_t handshake_timeout_ms = 15000;  // TLS and HELLO together
    // Tests only (TC-406): added to the clock this node announces in HELLO,
    // to simulate nodes whose clocks differ. Never set by the configuration.
    std::int64_t test_clock_skew_ms = 0;
    std::vector<std::uint16_t> versions = std::vector<std::uint16_t>(1, kProtocolVersion);
    std::uint64_t capabilities = 0;
    std::string node_id;
    std::string build;
    std::uint32_t random_seed = 0;  // 0: from the clock
    codec::Limits limits;
    // Pairing (WP-1.6). The authority decides who is authorised and handles
    // enrolment; without one, only peer_check applies (as in WP-1.5).
    std::shared_ptr<security::PeerAuthority> authority;
    // Importer: the token from the pairing file, sent once as ENROL.
    std::string enrol_token;
    // Tests only; empty in the product. Called with no lock held, so a test
    // can hold a thread at that point while it arranges a race (WP-1.9).
    struct TestHooks {
        std::function<void(const codec::Message& m)> before_deliver;  // to the layer above
        std::function<void()> before_lost;  // before a lost connection is reported
        std::function<bool()> fail_accept;  // true: the listener cannot start an accept
    };
    TestHooks test_hooks;
};

// Settings from the configuration of one link (Part 2, Appendix C).
LinkSettings settings_from_config(const config::Link& link, const std::string& node_id,
                                  const std::string& build);

struct LinkStatus {
    LinkState state = LinkState::closed;
    std::string last_error;
    std::uint32_t rtt_last_ms = 0;
    std::uint32_t rtt_avg_ms = 0;
    std::uint32_t reconnects = 0;       // times the link came up again after the first
    std::uint64_t up_since_ms = 0;      // TimerService::now_ms() when it came up
    std::string peer_node_id;
    std::string peer_build;
    std::string peer_fingerprint;
    std::uint16_t version = 0;
    std::uint64_t capabilities = 0;
    std::int64_t clock_offset_ms = 0;   // peer clock minus ours, at connection (REL-010)
    bool compression = false;           // agreed for the current connection (NET-004)
    std::uint64_t frames_sent = 0;
    std::uint64_t compressed_frames_sent = 0;
    std::uint64_t compressed_frames_received = 0;
};

class Link : public std::enable_shared_from_this<Link> {
public:
    // Handlers run on the shared I/O and timer threads, under the link's
    // callback lock, one at a time. They must not block (no COM call, disk
    // write or wait): that would delay keep-alives on every link (ADR-0016).
    struct Handlers {
        // Every change of state, with the reason (empty when there is none).
        std::function<void(LinkState state, const std::string& reason)> on_state;
        // Messages for the layers above: data channels, and control messages
        // the link does not handle itself (CREDIT). Only while up.
        std::function<void(const codec::Message& message)> on_message;
        // A connection refused by the allow-list before any byte was
        // exchanged; remote is "address:port". For the audit log (TC-104).
        std::function<void(const std::string& remote, const std::string& reason)> on_refused;
    };

    static std::shared_ptr<Link> create(transport::IoService& io, TimerService& timers,
                                        std::shared_ptr<const security::NodeIdentity> identity,
                                        LinkSettings settings, Handlers handlers);
    ~Link();

    // Listen: opens the listening port. Dial: starts the first attempt.
    Error start();
    // Closes everything. No callback starts after stop() has returned. It may
    // be called from inside a callback; it then waits for nothing. Called
    // from elsewhere, it waits for a running timer callback and for the dial
    // thread, which can take as long as a name lookup that is under way.
    void stop();

    // Sends one message while the link is up. Refused when down
    // (io_error), or when the connection's queue has no room (too_large).
    Error send(std::uint16_t type, std::uint32_t channel, const std::string& payload);

    LinkStatus status() const;
    // The listening port actually used (tests listen on port 0).
    std::uint16_t listen_port() const;

    // The layer above found a protocol violation: the link closes with ERROR
    // naming the check (Part 2, 5.5 "Robustness").
    void protocol_error(const std::string& check, const std::string& text);

    // Closes the link if it is up with this peer (after a revoke). Later
    // attempts by the peer are refused by the authority.
    void drop_peer(const std::string& fingerprint, const std::string& reason);

    // Test hook: bytes sent as they are on the current TLS session, bypassing
    // the frame encoder (to provoke protocol errors in the peer).
    Error send_raw_for_tests(const std::string& bytes);

    struct Conn;

private:
    std::uint64_t announced_clock() const;
    Link(transport::IoService& io, TimerService& timers,
         std::shared_ptr<const security::NodeIdentity> identity, LinkSettings settings,
         Handlers handlers);

    void dial();
    void on_dialed(std::uint64_t generation, Result<std::shared_ptr<transport::Connection>> r);
    void adopt(std::shared_ptr<transport::Connection> c, bool server);
    Error open_listener();
    void enrol_acknowledged(const std::shared_ptr<Conn>& conn);
    void listener_failed(const Error& e);
    void on_tls_established(const std::shared_ptr<Conn>& conn, const transport::TlsInfo& info);
    void on_tls_data(const std::shared_ptr<Conn>& conn, const std::uint8_t* data, std::size_t n);
    void on_tls_closed(const std::shared_ptr<Conn>& conn, const Error& reason);
    void handle(const std::shared_ptr<Conn>& conn, const codec::Message& m);
    void went_up(const std::shared_ptr<Conn>& conn);
    void send_hello(const std::shared_ptr<Conn>& conn);
    bool peer_known(const std::string& fingerprint);
    bool peer_allowed(const std::string& fingerprint, bool server);
    void fail_conn(const std::shared_ptr<Conn>& conn, const std::string& reason,
                   const std::string& check, bool send_error, bool auth_failure);
    void lost(const std::shared_ptr<Conn>& conn, const std::string& reason, bool auth_failure);
    void schedule_reconnect(bool auth_failure);
    void supervise();
    Error send_on(const std::shared_ptr<Conn>& conn, std::uint16_t type, std::uint32_t channel,
                  const std::string& payload);
    void set_state(LinkState s, const std::string& reason);

    transport::IoService& io_;
    TimerService& timers_;
    std::shared_ptr<const security::NodeIdentity> identity_;
    LinkSettings settings_;
    Handlers handlers_;
    std::shared_ptr<transport::TlsContext> tls_client_;
    std::shared_ptr<transport::TlsContext> tls_server_;

    mutable std::mutex mutex_;
    std::shared_ptr<Conn> delivering_;  // guarded by callback_mutex_: whose message is being delivered
    LinkStatus status_;
    bool started_ = false;
    std::atomic<bool> stopped_;
    std::shared_ptr<Conn> current_;            // the connection that is up
    std::set<std::shared_ptr<Conn>> pending_;  // connections still handshaking
    std::shared_ptr<transport::Listener> listener_;
    std::shared_ptr<transport::Dialer> dialer_;
    std::uint64_t generation_ = 0;
    ReconnectPolicy policy_;
    TimerService::TimerId reconnect_timer_ = 0;
    TimerService::TimerId supervise_timer_ = 0;
    bool ever_up_ = false;
    class CallbackLock;
    std::recursive_mutex callback_mutex_;  // one callback at a time; stop() may be called from one
    int callback_depth_ = 0;                // guarded by callback_mutex_
    std::atomic<std::thread::id> callback_owner_;  // the thread holding callback_mutex_
};

}  // namespace link
}  // namespace spancom
