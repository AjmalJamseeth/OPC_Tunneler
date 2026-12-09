#include "link/link.h"

#include <algorithm>
#include <sstream>
#include <thread>

#include "codec/messages.h"
#include "codec/tunnel_errors.h"
#include "core/log.h"
#include "security/crypto.h"

namespace spancom {
namespace link {

// Locks, in the order they may be taken:
//   callback_mutex_ (recursive)  serialises callbacks to the layer above;
//                                 taken through CallbackLock;
//   Conn::send_mutex              keeps frames and sequence numbers in order;
//                                 held while queuing on the TLS session,
//                                 which never waits nor calls back;
//   mutex_                        link state; taken briefly, also inside
//                                 send_mutex (send_on); never held while
//                                 sending, calling back or cancelling a
//                                 timer (a running timer may need it).
// Nothing takes send_mutex while holding mutex_ (review note R-16).

// Holds callback_mutex_ and records which thread holds it, so that stop()
// can tell whether it runs inside a callback (review finding R-05).
class Link::CallbackLock {
public:
    explicit CallbackLock(Link& link) : link_(link) {
        link_.callback_mutex_.lock();
        if (link_.callback_depth_++ == 0) {
            link_.callback_owner_ = std::this_thread::get_id();
        }
    }
    ~CallbackLock() {
        if (--link_.callback_depth_ == 0) {
            link_.callback_owner_ = std::thread::id();
        }
        link_.callback_mutex_.unlock();
    }
    CallbackLock(const CallbackLock&) = delete;
    CallbackLock& operator=(const CallbackLock&) = delete;

private:
    Link& link_;
};

struct Link::Conn {
    bool server = false;
    std::shared_ptr<transport::TlsSession> tls;
    codec::FrameDecoder decoder;  // used only from the session's data callback
    std::mutex send_mutex;
    std::uint32_t next_seq = 0;
    // Guarded by Link::mutex_:
    bool established = false;
    bool hello_received = false;
    bool up = false;
    bool dead = false;
    bool compress = false;            // compression agreed (NET-004)
    bool enrolling = false;           // server: accepted only to enrol (WP-1.6)
    bool awaiting_enrol_ack = false;  // client: ENROL sent, no answer yet
    std::uint16_t version = 0;
    std::uint64_t capabilities = 0;
    std::string peer_node;
    std::string peer_build;
    std::string peer_fingerprint;
    std::int64_t clock_offset_ms = 0;
    std::uint64_t last_heard_ms = 0;
    std::uint64_t last_keepalive_ms = 0;
    std::uint64_t keepalive_token = 0;    // the last token sent
    std::uint64_t keepalive_sent_ms = 0;  // when (steady clock); 0: answered
    TimerService::TimerId handshake_timer = 0;

    explicit Conn(const codec::Limits& l) : decoder(l) {}
};

namespace {

const std::size_t kMaxPendingHandshakes = 8;

// The peer's clock minus ours, in milliseconds, from two FILETIME values.
// Computed without signed overflow and capped at ten years either way: the
// peer chooses its value freely (review finding R-14).
std::int64_t clock_offset_ms(std::uint64_t peer, std::uint64_t ours) {
    const std::uint64_t kCapMs = 10ull * 36525ull * 24ull * 3600ull * 1000ull / 100ull;
    const std::uint64_t diff_ms = (peer >= ours ? peer - ours : ours - peer) / 10000u;
    const std::int64_t capped = static_cast<std::int64_t>(diff_ms < kCapMs ? diff_ms : kCapMs);
    return peer >= ours ? capped : -capped;
}

// Limits for a stranger that may only enrol: ENROL is a few hundred bytes.
codec::Limits enrol_limits(const codec::Limits& full) {
    codec::Limits l = full;
    const std::size_t small = 64u * 1024u;
    l.max_frame_payload = l.max_frame_payload < small ? l.max_frame_payload : small;
    l.max_message = l.max_message < small ? l.max_message : small;
    l.max_reassembly = l.max_reassembly < small ? l.max_reassembly : small;
    l.max_reassembly_channels = 1;
    return l;
}

std::string bytes_to_hex(const std::string& bytes) {
    static const char digits[] = "0123456789abcdef";
    std::string s;
    for (unsigned char c : bytes) {
        s += digits[c >> 4];
        s += digits[c & 15];
    }
    return s;
}

std::string hex_to_bytes(const std::string& hex) {
    auto v = [](char c) {
        return c >= '0' && c <= '9' ? c - '0' : (c >= 'a' && c <= 'f' ? c - 'a' + 10
                                                 : (c >= 'A' && c <= 'F' ? c - 'A' + 10 : 0));
    };
    std::string out;
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
        out += static_cast<char>((v(hex[i]) << 4) | v(hex[i + 1]));
    }
    return out;
}

// How often the link checks keep-alives and silence: a fifth of the
// interval, between 10 ms and 100 ms.
std::uint32_t supervision_tick_ms(const LinkSettings& s) {
    return std::max<std::uint32_t>(10, std::min<std::uint32_t>(100, s.keepalive_ms / 5));
}

std::string list_versions(const std::vector<std::uint16_t>& v) {
    std::ostringstream s;
    for (std::size_t i = 0; i < v.size(); ++i) {
        s << (i ? ", " : "") << v[i];
    }
    return s.str();
}

}  // namespace

const char* link_state_name(LinkState state) {
    switch (state) {
    case LinkState::closed: return "closed";
    case LinkState::connecting: return "connecting";
    case LinkState::handshaking: return "handshaking";
    case LinkState::up: return "up";
    case LinkState::down: return "down";
    case LinkState::waiting: return "waiting";
    }
    return "unknown";
}

LinkSettings settings_from_config(const config::Link& link, const std::string& node_id,
                                  const std::string& build) {
    LinkSettings s;
    s.name = link.name;
    s.mode = link.mode;
    s.address = link.address;
    s.port = config::effective_port(link);
    std::string ignored;
    net::AllowList::parse(link.allow, &s.allow, &ignored);  // validated with the file
    // The configured fingerprint; an unpaired link accepts nobody until the
    // pairing of WP-1.6 adds the authorised-peer list.
    s.peer_check = transport::pin_fingerprint(link.peer_fingerprint);
    s.keepalive_ms = link.keepalive_ms;
    s.missed = link.missed;
    s.reconnect_first_ms = link.reconnect.first_ms;
    s.reconnect_max_ms = link.reconnect.max_ms;
    s.capabilities = link.compression ? kCapabilityCompression : 0;
    s.node_id = node_id;
    s.build = build;
    return s;
}

Link::Link(transport::IoService& io, TimerService& timers,
           std::shared_ptr<const security::NodeIdentity> identity, LinkSettings settings,
           Handlers handlers)
    : io_(io), timers_(timers), identity_(std::move(identity)), settings_(std::move(settings)),
      handlers_(std::move(handlers)), stopped_(false),
      policy_(settings_.reconnect_first_ms, settings_.reconnect_max_ms,
              settings_.random_seed != 0
                  ? settings_.random_seed
                  : static_cast<std::uint32_t>(current_time_utc() ^
                                               reinterpret_cast<std::uintptr_t>(this))) {}

Link::~Link() { stop(); }

// The clock sent in HELLO and HELLO_ACK (REL-010), in FILETIME units.
std::uint64_t Link::announced_clock() const {
    const std::int64_t skew = settings_.test_clock_skew_ms * 10000;
    return static_cast<std::uint64_t>(static_cast<std::int64_t>(current_time_utc()) + skew);
}

std::shared_ptr<Link> Link::create(transport::IoService& io, TimerService& timers,
                                   std::shared_ptr<const security::NodeIdentity> identity,
                                   LinkSettings settings, Handlers handlers) {
    return std::shared_ptr<Link>(
        new Link(io, timers, std::move(identity), std::move(settings), std::move(handlers)));
}

Error Link::start() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (started_) {
            return Error(ErrorCode::invalid_argument, "the link has already been started");
        }
        started_ = true;
    }
    const bool listen = settings_.mode == config::LinkMode::listen;
    Result<std::shared_ptr<transport::TlsContext>> ctx = transport::TlsContext::create(
        listen ? transport::TlsRole::server : transport::TlsRole::client, identity_);
    if (!ctx.ok()) {
        return ctx.error();
    }
    std::weak_ptr<Link> weak = shared_from_this();
    if (listen) {
        tls_server_ = ctx.take();
        const Error le = open_listener();
        if (!le.ok()) {
            return le;
        }
        if (settings_.allow.empty()) {
            // Shown in the status and the overview: nobody can connect until
            // the partner's address is listed (owner decision).
            {
                std::lock_guard<std::mutex> lock(mutex_);
                status_.last_error = transport::kEmptyAllowListText;
            }
            set_state(LinkState::waiting, transport::kEmptyAllowListText);
        } else {
            set_state(LinkState::waiting, "waiting for the peer to connect");
        }
    } else {
        tls_client_ = ctx.take();
        dial();
    }
    const std::uint32_t tick = supervision_tick_ms(settings_);
    struct Ticker {
        static void arm(std::weak_ptr<Link> w, TimerService& t, std::uint32_t ms) {
            if (auto self = w.lock()) {
                const TimerService::TimerId id = t.schedule(ms, [w, &t, ms]() {
                    if (auto s = w.lock()) {
                        if (s->stopped_) {
                            return;
                        }
                        s->supervise();
                        arm(w, t, ms);
                    }
                });
                std::lock_guard<std::mutex> lock(self->mutex_);
                self->supervise_timer_ = id;
            }
        }
    };
    Ticker::arm(weak, timers_, tick);
    return Error::success();
}

Error Link::open_listener() {
    std::weak_ptr<Link> weak = shared_from_this();
    transport::ListenerConfig cfg;
    cfg.bind_address = settings_.address;
    cfg.port = settings_.port;
    cfg.allow = settings_.allow;
    cfg.test_fail_accept = settings_.test_hooks.fail_accept;
    transport::Listener::Handlers h;
    h.on_accept = [weak](std::shared_ptr<transport::Connection> c) {
        if (auto self = weak.lock()) {
            self->adopt(c, true);
        } else {
            c->abort();
        }
    };
    h.on_refused = [weak](const std::string& remote, const std::string& reason) {
        // An address refused by the allow-list (TC-104; review R-13). The
        // audit record itself is written by WP-3.2.
        if (auto self = weak.lock()) {
            CallbackLock cb(*self);
            if (!self->stopped_ && self->handlers_.on_refused) {
                self->handlers_.on_refused(remote, reason);
            }
        }
    };
    h.on_error = [weak](const Error& e) {
        if (auto self = weak.lock()) {
            self->listener_failed(e);
        }
    };
    Result<std::shared_ptr<transport::Listener>> l = transport::Listener::create(io_, cfg, h);
    if (!l.ok()) {
        return l.error();
    }
    std::shared_ptr<transport::Listener> stale;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopped_) {
            stale = l.take();
        } else {
            stale = std::move(listener_);
            listener_ = l.take();
        }
    }
    if (stale) {
        stale->stop();
    }
    return Error::success();
}

// The listener can no longer accept (for example the process ran out of
// sockets): record it and open a new listener after a delay, again until it
// succeeds (review finding R-09). Established connections are not touched.
void Link::listener_failed(const Error& e) {
    std::weak_ptr<Link> weak = shared_from_this();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopped_ || reconnect_timer_ != 0) {
            return;
        }
        status_.last_error = e.to_string();
        reconnect_timer_ = timers_.schedule(settings_.reconnect_max_ms, [weak]() {
            auto self = weak.lock();
            if (!self) {
                return;
            }
            {
                std::lock_guard<std::mutex> lock(self->mutex_);
                self->reconnect_timer_ = 0;
                if (self->stopped_) {
                    return;
                }
            }
            const Error again = self->open_listener();
            if (!again.ok()) {
                self->listener_failed(again);
            }
        });
    }
}

void Link::stop() {
    if (stopped_.exchange(true)) {
        return;
    }
    std::shared_ptr<transport::Listener> listener;
    std::shared_ptr<transport::Dialer> dialer;
    std::shared_ptr<Conn> current;
    std::set<std::shared_ptr<Conn>> pending;
    std::vector<TimerService::TimerId> timers;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        listener.swap(listener_);
        dialer.swap(dialer_);
        current.swap(current_);
        pending.swap(pending_);
        timers.push_back(reconnect_timer_);
        timers.push_back(supervise_timer_);
        if (current) {
            timers.push_back(current->handshake_timer);
        }
        for (const auto& c : pending) {
            timers.push_back(c->handshake_timer);
        }
        status_.state = LinkState::closed;
    }
    // Called from inside a callback, stop() must not wait for the timer
    // thread or the dial thread: either may be waiting for the callback lock
    // this thread holds (review finding R-05). Nothing is lost by not
    // waiting: every late callback checks stopped_ under that lock first.
    const bool inside_callback = callback_owner_.load() == std::this_thread::get_id();
    for (TimerService::TimerId id : timers) {
        if (id != 0) {
            if (inside_callback) {
                timers_.cancel_without_wait(id);
            } else {
                timers_.cancel(id);
            }
        }
    }
    if (listener) {
        listener->stop();
    }
    if (inside_callback && dialer) {
        // Released on an I/O thread, which joins the dial thread there.
        std::shared_ptr<transport::Dialer> last = std::move(dialer);
        io_.post([last] {});
    }
    dialer.reset();  // joins the dial thread, outside every lock
    if (current && current->tls) {
        current->tls->abort();
    }
    for (const auto& c : pending) {
        if (c->tls) {
            c->tls->abort();
        }
    }
    // Wait for a callback that started before stop() (none starts after).
    CallbackLock wait_for_callbacks(*this);
}

void Link::set_state(LinkState s, const std::string& reason) {
    // The callback lock first, so the recorded state and the order of the
    // reports always agree (review finding R-03).
    CallbackLock cb(*this);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopped_) {
            return;
        }
        status_.state = s;
        if (s == LinkState::down && !reason.empty()) {
            status_.last_error = reason;
        }
    }
    if (!stopped_ && handlers_.on_state) {
        handlers_.on_state(s, reason);
    }
}

void Link::dial() {
    std::uint64_t generation = 0;
    std::shared_ptr<transport::Dialer> old;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopped_) {
            return;
        }
        reconnect_timer_ = 0;
        generation = ++generation_;
        old.swap(dialer_);
    }
    old.reset();  // a finished attempt's thread is joined outside the lock
    set_state(LinkState::connecting, settings_.address + ":" + std::to_string(settings_.port));
    transport::DialConfig cfg;
    cfg.host = settings_.address;
    cfg.port = settings_.port;
    cfg.timeout_ms = settings_.dial_timeout_ms;
    std::weak_ptr<Link> weak = shared_from_this();
    std::shared_ptr<transport::Dialer> d = transport::Dialer::start(
        io_, cfg, [weak, generation](Result<std::shared_ptr<transport::Connection>> r) {
            if (auto self = weak.lock()) {
                self->on_dialed(generation, std::move(r));
            } else if (r.ok()) {
                r.value()->abort();
            }
        });
    std::lock_guard<std::mutex> lock(mutex_);
    if (!stopped_) {
        dialer_ = d;
    } else {
        // stop() ran meanwhile; the attempt is cancelled by its destructor.
    }
}

void Link::on_dialed(std::uint64_t generation,
                     Result<std::shared_ptr<transport::Connection>> r) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopped_ || generation != generation_) {
            if (r.ok()) {
                r.value()->abort();
            }
            return;
        }
    }
    if (!r.ok()) {
        lost(nullptr, "cannot connect: " + r.error().to_string(), false);
        return;
    }
    adopt(r.take(), false);
}

void Link::adopt(std::shared_ptr<transport::Connection> c, bool server) {
    std::shared_ptr<Conn> conn = std::make_shared<Conn>(settings_.limits);
    conn->server = server;
    std::weak_ptr<Link> weak = shared_from_this();
    std::weak_ptr<Conn> weak_conn = conn;
    transport::TlsSession::Handlers h;
    h.on_established = [weak, weak_conn](const transport::TlsInfo& info) {
        auto self = weak.lock();
        auto cn = weak_conn.lock();
        if (self && cn) {
            self->on_tls_established(cn, info);
        }
    };
    h.on_data = [weak, weak_conn](const std::uint8_t* p, std::size_t n) {
        auto self = weak.lock();
        auto cn = weak_conn.lock();
        if (self && cn) {
            self->on_tls_data(cn, p, n);
        }
    };
    h.on_closed = [weak, weak_conn](const Error& e) {
        auto self = weak.lock();
        auto cn = weak_conn.lock();
        if (self && cn) {
            self->on_tls_closed(cn, e);
        }
    };
    transport::TlsLimits tl;
    tl.max_plaintext_send = settings_.limits.max_frame_payload + 1024;  // one whole frame
    // Who may connect: the configured fingerprint, the authorised-peer list,
    // or (listening side only) anybody while an enrolment is open; such a
    // connection must then enrol before anything else (WP-1.6).
    transport::PeerCheck check = [weak, server](const std::string& fp) {
        auto self = weak.lock();
        return self && self->peer_allowed(fp, server);
    };
    conn->tls = transport::TlsSession::create(server ? tls_server_ : tls_client_, c, check, h,
                                              tl);
    std::shared_ptr<Conn> evicted;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!stopped_ && server && pending_.size() >= kMaxPendingHandshakes) {
            // The table is full: make room by dropping the oldest connection
            // that has not finished TLS, rather than refusing the newcomer.
            // Idle connections then cannot lock out the real peer, whose TLS
            // completes in milliseconds (review finding R-08).
            for (const auto& p : pending_) {
                if (!p->established && !p->dead &&
                    (!evicted || p->last_heard_ms < evicted->last_heard_ms)) {
                    evicted = p;
                }
            }
        }
        if (stopped_ || (server && pending_.size() >= kMaxPendingHandshakes && !evicted)) {
            conn->dead = true;
        } else {
            pending_.insert(conn);
            conn->last_heard_ms = TimerService::now_ms();
        }
    }
    if (evicted) {
        fail_conn(evicted, "dropped: the handshake table was full", std::string(), false, false);
    }
    if (conn->dead) {
        c->abort();
        return;
    }
    const TimerService::TimerId t = timers_.schedule(
        settings_.handshake_timeout_ms, [weak, weak_conn, this]() {
            auto self = weak.lock();
            auto cn = weak_conn.lock();
            if (self && cn) {
                self->fail_conn(cn,
                                "the handshake did not complete within " +
                                    std::to_string(settings_.handshake_timeout_ms) + " ms",
                                std::string(), false, false);
            }
        });
    {
        std::lock_guard<std::mutex> lock(mutex_);
        conn->handshake_timer = t;
    }
    if (!server) {
        set_state(LinkState::handshaking, std::string());
    }
    conn->tls->begin();
}

void Link::on_tls_established(const std::shared_ptr<Conn>& conn,
                              const transport::TlsInfo& info) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopped_ || conn->dead) {
            return;
        }
        conn->established = true;
        conn->peer_fingerprint = info.peer_fingerprint;
        conn->last_heard_ms = TimerService::now_ms();
    }
    const bool known = peer_known(info.peer_fingerprint);
    std::string token;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (conn->server && !known) {
            conn->enrolling = true;  // wait for ENROL; nothing else is accepted
        } else if (!conn->server && !settings_.enrol_token.empty()) {
            conn->awaiting_enrol_ack = true;
            token = settings_.enrol_token;
        }
    }
    if (conn->enrolling) {
        // A stranger admitted only to enrol may send nothing but a small
        // ENROL until it has enrolled: small limits until then (R-08). This
        // runs before any of the connection's data is decoded.
        conn->decoder.set_limits(enrol_limits(settings_.limits));
        return;
    }
    if (!token.empty()) {
        codec::Enrol en;
        en.token = hex_to_bytes(token);
        en.node_id = settings_.node_id;
        send_on(conn, codec::msg::kEnrol, 0, codec::encode(en));
        return;  // HELLO follows ENROL_ACK
    }
    send_hello(conn);
}

void Link::enrol_acknowledged(const std::shared_ptr<Conn>& conn) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        conn->awaiting_enrol_ack = false;
        settings_.enrol_token.clear();  // one-time: never sent again
    }
    if (settings_.authority) {
        const Error e = settings_.authority->enrolled_with(settings_.name, conn->peer_fingerprint,
                                                           std::string());
        if (!e.ok()) {
            // This connection goes on (the exporter's certificate is pinned
            // from the pairing file), but the next one will not be accepted
            // without it: make it visible in the status.
            std::lock_guard<std::mutex> lock(mutex_);
            status_.last_error = "the exporter could not be added to the peer list: " +
                                 e.to_string();
        }
    }
    send_hello(conn);
}

void Link::send_hello(const std::shared_ptr<Conn>& conn) {
    codec::Hello hello;
    hello.versions = settings_.versions;
    hello.node_id = settings_.node_id;
    hello.build = settings_.build;
    hello.capabilities = settings_.capabilities;
    hello.clock_utc = announced_clock();
    send_on(conn, codec::msg::kHello, 0, codec::encode(hello));
}

bool Link::peer_known(const std::string& fp) {
    if (settings_.peer_check && settings_.peer_check(fp)) {
        return true;
    }
    return settings_.authority && settings_.authority->authorised(settings_.name, fp);
}

bool Link::peer_allowed(const std::string& fp, bool server) {
    if (peer_known(fp)) {
        return true;
    }
    if (settings_.authority) {
        if (server && settings_.authority->enrolment_open(settings_.name)) {
            return true;  // must enrol before anything else
        }
        settings_.authority->refused(settings_.name, fp, "not in the authorised-peer list");
    }
    return false;
}

void Link::on_tls_data(const std::shared_ptr<Conn>& conn, const std::uint8_t* data,
                       std::size_t n) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopped_ || conn->dead) {
            return;
        }
        conn->last_heard_ms = TimerService::now_ms();  // any bytes are a sign of life
    }
    std::vector<codec::Message> messages;
    const std::size_t compressed_before = conn->decoder.compressed_frames();
    if (!conn->decoder.feed(data, n, &messages)) {
        const codec::CodecError& e = conn->decoder.error();
        fail_conn(conn, "protocol error: " + e.to_string(), e.check, true, false);
        return;
    }
    if (conn->decoder.compressed_frames() != compressed_before) {
        std::lock_guard<std::mutex> lock(mutex_);
        status_.compressed_frames_received += conn->decoder.compressed_frames() - compressed_before;
    }
    for (const codec::Message& m : messages) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopped_ || conn->dead) {
                return;
            }
        }
        handle(conn, m);
    }
}

void Link::handle(const std::shared_ptr<Conn>& conn, const codec::Message& m) {
    codec::CodecError ce;
    auto protocol_error = [this, &conn](const std::string& check, const std::string& text) {
        fail_conn(conn, "protocol error: " + check + ": " + text, check, true, false);
    };
    bool enrolling = false;
    bool awaiting_ack = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        enrolling = conn->enrolling;
        awaiting_ack = conn->awaiting_enrol_ack;
    }
    // A connection accepted only to enrol must present its token first.
    if (enrolling && !(m.channel == 0 && m.type == codec::msg::kEnrol)) {
        fail_conn(conn,
                  "enrol.required: an unknown peer must present its enrolment token before "
                  "anything else",
                  "enrol.required", true, false);
        return;
    }
    if (m.channel == 0 && m.type == codec::msg::kEnrol) {
        if (!enrolling && settings_.authority && conn->server) {
            bool before_up = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                before_up = !conn->up && !conn->hello_received;
            }
            if (before_up) {
                // An authorised peer enrolling again: its ENROL_ACK was lost
                // after this node had stored it. Nothing is granted (it is
                // authenticated by its certificate already) and no token is
                // used; the HELLO this node has sent serves as the answer
                // (review finding R-10).
                return;
            }
        }
        if (!enrolling || !settings_.authority) {
            protocol_error("state.unexpected", "ENROL from a peer that is already authorised");
            return;
        }
        codec::Enrol en;
        if (!codec::decode(m.payload, &en, &ce, settings_.limits)) {
            protocol_error(ce.check, ce.detail);
            return;
        }
        const security::EnrolResult r = settings_.authority->enrol(
            settings_.name, conn->peer_fingerprint, en.node_id, bytes_to_hex(en.token));
        if (r != security::EnrolResult::ok) {
            const std::string check = security::enrol_check(r);
            const std::string text =
                r == security::EnrolResult::used      ? "the enrolment token has already been used"
                : r == security::EnrolResult::expired ? "the enrolment token has expired"
                                                      : "the enrolment token is not valid";
            fail_conn(conn, check + ": " + text, check, true, false);
            return;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            conn->enrolling = false;
        }
        // Enrolled: full limits. The importer sends nothing more before it
        // has received ENROL_ACK, so no buffered frame was judged by the
        // small limits.
        conn->decoder.set_limits(settings_.limits);
        codec::EnrolAck ack;
        ack.code = 0;
        ack.text = "enrolled";
        send_on(conn, codec::msg::kEnrolAck, 0, codec::encode(ack));
        send_hello(conn);
        return;
    }
    if (m.channel == 0 && m.type == codec::msg::kEnrolAck) {
        if (!awaiting_ack) {
            protocol_error("state.unexpected", "ENROL_ACK without ENROL");
            return;
        }
        codec::EnrolAck ack;
        if (!codec::decode(m.payload, &ack, &ce, settings_.limits)) {
            protocol_error(ce.check, ce.detail);
            return;
        }
        if (ack.code != 0) {
            fail_conn(conn, "enrolment refused: " + ack.text, std::string(), false, false);
            return;
        }
        enrol_acknowledged(conn);
        return;
    }
    if (awaiting_ack && m.channel == 0 && m.type == codec::msg::kHello) {
        // HELLO instead of ENROL_ACK: the exporter already authorises this
        // node, as it sends HELLO only to an authorised peer, and its own
        // certificate was checked against the pairing file in TLS. An earlier
        // ENROL_ACK was lost (review finding R-10). Take it as the answer and
        // handle the HELLO below.
        enrol_acknowledged(conn);
        awaiting_ack = false;
    }
    if (awaiting_ack && !(m.channel == 0 && (m.type == codec::msg::kError ||
                                             m.type == codec::msg::kClose))) {
        protocol_error("state.unexpected", "a message before ENROL_ACK");
        return;
    }
    if (m.channel == 0) {
        switch (m.type) {
        case codec::msg::kHello: {
            codec::Hello h;
            if (!codec::decode(m.payload, &h, &ce, settings_.limits)) {
                protocol_error(ce.check, ce.detail);
                return;
            }
            std::uint16_t common = 0;
            for (std::uint16_t v : settings_.versions) {
                if (std::find(h.versions.begin(), h.versions.end(), v) != h.versions.end()) {
                    common = std::max(common, v);
                }
            }
            bool duplicate = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                duplicate = conn->hello_received;
                if (!duplicate && common != 0) {
                    conn->hello_received = true;
                    conn->version = common;
                    conn->capabilities = settings_.capabilities & h.capabilities;
                    conn->compress = (conn->capabilities & kCapabilityCompression) != 0;
                    conn->peer_node = h.node_id;
                    conn->peer_build = h.build;
                    conn->clock_offset_ms = clock_offset_ms(h.clock_utc, current_time_utc());
                }
            }
            if (duplicate) {
                protocol_error("state.duplicate", "a second HELLO on the same connection");
                return;
            }
            if (common != 0 && (settings_.capabilities & h.capabilities & kCapabilityCompression)) {
                // The peer compresses from now on; this thread owns the decoder.
                conn->decoder.set_compression_allowed(true);
            }
            if (common == 0) {
                const std::string text = "no common protocol version: this node supports " +
                                         list_versions(settings_.versions) +
                                         ", the peer supports " + list_versions(h.versions);
                fail_conn(conn, "version.none: " + text, "version.none", true, false);
                return;
            }
            codec::HelloAck ack;
            ack.version = common;
            ack.capabilities = settings_.capabilities & h.capabilities;
            ack.clock_utc = announced_clock();
            send_on(conn, codec::msg::kHelloAck, 0, codec::encode(ack));
            return;
        }
        case codec::msg::kHelloAck: {
            codec::HelloAck ack;
            if (!codec::decode(m.payload, &ack, &ce, settings_.limits)) {
                protocol_error(ce.check, ce.detail);
                return;
            }
            bool expected = false;
            bool same = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                expected = conn->hello_received && !conn->up;
                same = ack.version == conn->version;
            }
            if (!expected) {
                protocol_error("state.unexpected", "HELLO_ACK out of order");
                return;
            }
            if (!same) {
                protocol_error("version.mismatch", "the peer adopted version " +
                                                       std::to_string(ack.version));
                return;
            }
            went_up(conn);
            return;
        }
        case codec::msg::kKeepalive: {
            codec::Keepalive k;
            if (!codec::decode(m.payload, &k, &ce, settings_.limits)) {
                protocol_error(ce.check, ce.detail);
                return;
            }
            send_on(conn, codec::msg::kKeepaliveAck, 0, codec::encode(k));
            return;
        }
        case codec::msg::kKeepaliveAck: {
            codec::Keepalive k;
            if (!codec::decode(m.payload, &k, &ce, settings_.limits)) {
                protocol_error(ce.check, ce.detail);
                return;
            }
            // Only the echo of the last keep-alive this node sent counts, and
            // it is timed on the steady clock (review finding R-14).
            std::lock_guard<std::mutex> lock(mutex_);
            if (k.token != conn->keepalive_token || conn->keepalive_sent_ms == 0) {
                return;
            }
            const std::uint64_t elapsed = TimerService::now_ms() - conn->keepalive_sent_ms;
            conn->keepalive_sent_ms = 0;
            const std::uint32_t rtt =
                static_cast<std::uint32_t>(elapsed < 0xFFFFFFFFu ? elapsed : 0xFFFFFFFFu);
            if (current_ == conn) {
                status_.rtt_last_ms = rtt;
                status_.rtt_avg_ms = status_.rtt_avg_ms == 0
                                         ? rtt
                                         : (status_.rtt_avg_ms * 7 + rtt) / 8;
            }
            return;
        }
        case codec::msg::kError: {
            codec::ErrorMessage e;
            if (!codec::decode(m.payload, &e, &ce, settings_.limits)) {
                protocol_error(ce.check, ce.detail);
                return;
            }
            // The text usually starts with the check already; do not repeat it.
            const bool named = !e.check.empty() && e.text.compare(0, e.check.size(), e.check) == 0;
            fail_conn(conn, "the peer reported: " + (named ? e.text : e.check + ": " + e.text),
                      std::string(), false, false);
            return;
        }
        case codec::msg::kClose: {
            codec::Close c;
            if (!codec::decode(m.payload, &c, &ce, settings_.limits)) {
                protocol_error(ce.check, ce.detail);
                return;
            }
            fail_conn(conn, "closed by the peer: " + c.text, std::string(), false, false);
            return;
        }
        default:
            break;
        }
    }
    bool up = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        up = conn->up;
    }
    if (!up) {
        protocol_error("state.unexpected",
                       std::string(codec::message_name(m.type) ? codec::message_name(m.type)
                                                               : "a message") +
                           " before the link was up");
        return;
    }
    if (!codec::is_known_message(m.type)) {
        protocol_error("format.type", "unknown message type " + std::to_string(m.type));
        return;
    }
    if (settings_.test_hooks.before_deliver) {
        settings_.test_hooks.before_deliver(m);
    }
    CallbackLock cb(*this);
    {
        // Checked again under the callback lock: a connection that failed or
        // was replaced meanwhile delivers nothing more (review finding R-03).
        std::lock_guard<std::mutex> lock(mutex_);
        if (conn->dead || current_ != conn) {
            return;
        }
    }
    if (!stopped_ && handlers_.on_message) {
        std::shared_ptr<Conn> outer = delivering_;
        delivering_ = conn;
        handlers_.on_message(m);
        delivering_ = outer;
    }
}

void Link::went_up(const std::shared_ptr<Conn>& conn) {
    std::shared_ptr<Conn> old;
    TimerService::TimerId handshake_timer = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopped_ || conn->dead) {
            return;
        }
        old = current_;
        current_ = conn;
        pending_.erase(conn);
        conn->up = true;
        conn->last_heard_ms = TimerService::now_ms();
        conn->last_keepalive_ms = 0;
        handshake_timer = conn->handshake_timer;
        conn->handshake_timer = 0;
        status_.version = conn->version;
        status_.capabilities = conn->capabilities;
        status_.compression = conn->compress;
        status_.peer_node_id = conn->peer_node;
        status_.peer_build = conn->peer_build;
        status_.peer_fingerprint = conn->peer_fingerprint;
        status_.clock_offset_ms = conn->clock_offset_ms;
        status_.up_since_ms = TimerService::now_ms();
        status_.rtt_last_ms = 0;
        status_.rtt_avg_ms = 0;
        if (ever_up_) {
            ++status_.reconnects;
        }
        ever_up_ = true;
        policy_.reset();
        if (old && old != conn) {
            old->dead = true;
        } else {
            old.reset();
        }
    }
    if (handshake_timer != 0) {
        timers_.cancel(handshake_timer);  // may wait for a running time-out
    }
    if (old && old->tls) {
        old->tls->abort();  // the peer connected again: the old one is dead to it
    }
    // Report under the callback lock, and only if this connection is still
    // the live one: the handshake time-out may have failed it meanwhile, and
    // has then reported the loss itself (review finding R-03).
    CallbackLock cb(*this);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopped_ || conn->dead || current_ != conn) {
            return;
        }
    }
    if (old) {
        set_state(LinkState::down, "replaced by a new connection from the peer");
    }
    set_state(LinkState::up, std::string());
}

void Link::fail_conn(const std::shared_ptr<Conn>& conn, const std::string& reason,
                     const std::string& check, bool send_error, bool auth_failure) {
    bool was_current = false;
    bool was_pending = false;
    bool authenticated = false;
    bool enrolling = false;
    TimerService::TimerId handshake_timer = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (conn->dead) {
            return;
        }
        conn->dead = true;
        enrolling = conn->enrolling;
        was_current = current_ == conn;
        was_pending = pending_.erase(conn) > 0;
        authenticated = conn->established;
        handshake_timer = conn->handshake_timer;
        conn->handshake_timer = 0;
    }
    if (handshake_timer != 0) {
        timers_.cancel(handshake_timer);
    }
    if (enrolling && settings_.authority) {
        // An unknown certificate admitted only to enrol, and the enrolment
        // failed (wrong, used or expired token, anything but ENROL, time-out):
        // reported as refused, for the audit log (TC-206; review R-13).
        settings_.authority->refused(settings_.name, conn->peer_fingerprint,
                                     check.empty() ? reason : check);
    }
    if (conn->tls) {
        if (send_error) {
            // Name the failed check to the peer (Part 2, 5.5 "Robustness"),
            // then close after it has been sent.
            codec::ErrorMessage e;
            e.code = codec::TUNNEL_E_PROTOCOL;
            e.check = check.substr(0, codec::kMaxCheckBytes);
            e.text = reason.substr(0, codec::kMaxTextBytes);
            {
                // The connection is already marked dead; send directly.
                std::lock_guard<std::mutex> lock(conn->send_mutex);
                std::uint32_t seq = conn->next_seq;
                const std::vector<std::string> frames = codec::encode_message(
                    codec::msg::kError, 0, codec::encode(e), &seq,
                    settings_.limits.max_frame_payload);
                for (const std::string& f : frames) {
                    conn->tls->send(f);
                }
                conn->next_seq = seq;
            }
            conn->tls->close();
        } else {
            conn->tls->abort();
        }
    }
    // Reported as a state change: the connection that was up; any attempt of
    // a dialing link; and, on a listening link, a connection from the
    // authenticated peer that failed before coming up (for example no common
    // version, which both sides must report). Failed connections from
    // unauthenticated strangers change nothing here (audit: WP-3.2).
    const bool dial_mode = settings_.mode == config::LinkMode::dial;
    bool another_up = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        another_up = current_ && current_ != conn && current_->up;
    }
    if (was_current || (was_pending && (dial_mode || (authenticated && !another_up)))) {
        if (settings_.test_hooks.before_lost) {
            settings_.test_hooks.before_lost();
        }
        lost(conn, reason, auth_failure);
    }
}

void Link::lost(const std::shared_ptr<Conn>& conn, const std::string& reason, bool auth_failure) {
    // Decide and report under the callback lock, so that a connection coming
    // up meanwhile is reported either before (and then nothing is lost) or
    // after this (review finding R-03).
    CallbackLock cb(*this);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopped_) {
            return;
        }
        if (conn && current_ == conn) {
            current_.reset();
        }
        if (current_ && current_ != conn && current_->up && !current_->dead) {
            return;  // another connection is up and has been reported
        }
        status_.last_error = reason;
    }
    set_state(LinkState::down, reason);
    if (settings_.mode == config::LinkMode::dial) {
        schedule_reconnect(auth_failure);
    } else {
        set_state(LinkState::waiting, "waiting for the peer to connect");
    }
}

void Link::schedule_reconnect(bool auth_failure) {
    std::uint32_t delay = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopped_ || reconnect_timer_ != 0) {
            return;
        }
        delay = policy_.next_delay_ms(auth_failure);
        reconnect_timer_ = 1;  // reserved until the real identifier is known
    }
    std::weak_ptr<Link> weak = shared_from_this();
    const TimerService::TimerId id = timers_.schedule(delay, [weak]() {
        if (auto self = weak.lock()) {
            self->dial();
        }
    });
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (reconnect_timer_ == 1) {
            reconnect_timer_ = id;
        }
    }
    set_state(LinkState::waiting, "next attempt in " + std::to_string(delay) + " ms");
}

void Link::supervise() {
    std::shared_ptr<Conn> conn;
    bool timed_out = false;
    bool send_keepalive = false;
    std::uint64_t silent_ms = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopped_ || !current_ || !current_->up || current_->dead) {
            return;
        }
        conn = current_;
        const std::uint64_t now = TimerService::now_ms();
        silent_ms = now - conn->last_heard_ms;
        const std::uint64_t limit =
            static_cast<std::uint64_t>(settings_.keepalive_ms) * settings_.missed;
        if (silent_ms > limit) {
            timed_out = true;
        } else if (now - conn->last_keepalive_ms + supervision_tick_ms(settings_) >=
                   settings_.keepalive_ms) {
            // Sent up to one tick early, so that the gap between keep-alives
            // never exceeds the interval: the peer's detection window then
            // holds exactly (Part 3, TC-106: 4 s to 6.5 s for 2 s x 3).
            send_keepalive = true;
            conn->last_keepalive_ms = now;
        }
    }
    if (timed_out) {
        fail_conn(conn,
                  "no data from the peer for " + std::to_string(silent_ms) + " ms (keep-alive " +
                      std::to_string(settings_.keepalive_ms) + " ms x " +
                      std::to_string(settings_.missed) + ")",
                  std::string(), false, false);
    } else if (send_keepalive) {
        codec::Keepalive k;
        k.token = current_time_utc();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            conn->keepalive_token = k.token;
            conn->keepalive_sent_ms = TimerService::now_ms();
        }
        send_on(conn, codec::msg::kKeepalive, 0, codec::encode(k));
    }
}

Error Link::send_on(const std::shared_ptr<Conn>& conn, std::uint16_t type, std::uint32_t channel,
                    const std::string& payload) {
    if (!conn->tls) {
        return Error(ErrorCode::io_error, "no connection");
    }
    std::lock_guard<std::mutex> lock(conn->send_mutex);
    bool compress = false;
    {
        std::lock_guard<std::mutex> state(mutex_);
        compress = conn->compress && conn->up;  // only after both sides agreed
    }
    std::uint32_t seq = conn->next_seq;
    std::size_t compressed = 0;
    const std::vector<std::string> frames = codec::encode_message(
        type, channel, payload, &seq, settings_.limits.max_frame_payload, compress, &compressed);
    std::size_t total = 0;
    for (const std::string& f : frames) {
        total += f.size() + 64u * (f.size() / 16384u + 1u);
    }
    const std::shared_ptr<transport::Connection> c = conn->tls->connection();
    if (c && c->queued_bytes() + total > c->send_queue_limit()) {
        return Error(ErrorCode::too_large, "the link's send queue is full");
    }
    for (const std::string& f : frames) {
        const Error e = conn->tls->send(f);
        if (!e.ok()) {
            return e;  // the session has failed; its close event follows
        }
    }
    conn->next_seq = seq;
    {
        std::lock_guard<std::mutex> state(mutex_);
        status_.frames_sent += frames.size();
        status_.compressed_frames_sent += compressed;
    }
    return Error::success();
}

Error Link::send(std::uint16_t type, std::uint32_t channel, const std::string& payload) {
    std::shared_ptr<Conn> conn;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopped_ || !current_ || !current_->up || current_->dead) {
            return Error(ErrorCode::io_error, "the link is down");
        }
        conn = current_;
    }
    if (channel == 0 && type <= codec::msg::kClose && type != codec::msg::kCredit) {
        return Error(ErrorCode::invalid_argument, "link control messages are sent by the link");
    }
    if (payload.size() > settings_.limits.max_message) {
        // Refused here: the peer would close the link for it (R-06).
        return Error(ErrorCode::invalid_argument,
                     "TUNNEL_E_TOO_LARGE: more than the maximum message size");
    }
    return send_on(conn, type, channel, payload);
}

LinkStatus Link::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

std::uint16_t Link::listen_port() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return listener_ ? listener_->port() : 0;
}

Error Link::send_raw_for_tests(const std::string& bytes) {
    std::shared_ptr<Conn> conn;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        conn = current_;
    }
    if (!conn || !conn->tls) {
        return Error(ErrorCode::io_error, "the link is down");
    }
    std::lock_guard<std::mutex> lock(conn->send_mutex);
    return conn->tls->send(bytes);
}

void Link::on_tls_closed(const std::shared_ptr<Conn>& conn, const Error& reason) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopped_ || conn->dead) {
            return;
        }
    }
    // An authentication failure, in either direction, waits the maximum
    // delay before the next attempt (Part 2, 6.6). The TLS layer marks it
    // with access_denied (review finding R-12).
    const bool auth = reason.code() == ErrorCode::access_denied;
    fail_conn(conn, "TLS: " + reason.to_string(), std::string(), false, auth);
}

}  // namespace link
}  // namespace spancom

namespace spancom {
namespace link {

void Link::drop_peer(const std::string& fingerprint, const std::string& reason) {
    const std::string fp = security::normalise_fingerprint(fingerprint);
    std::vector<std::shared_ptr<Conn>> victims;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (current_ && current_->peer_fingerprint == fp) {
            victims.push_back(current_);
        }
        for (const auto& c : pending_) {
            if (c->peer_fingerprint == fp) {
                victims.push_back(c);
            }
        }
    }
    for (const auto& c : victims) {
        fail_conn(c, reason, std::string(), false, false);
    }
}

}  // namespace link
}  // namespace spancom

namespace spancom {
namespace link {

void Link::protocol_error(const std::string& check, const std::string& text) {
    std::shared_ptr<Conn> conn;
    {
        // During a delivery, the error concerns the connection whose message
        // is being delivered, not whichever is current by now (R-03).
        CallbackLock cb(*this);
        conn = delivering_;
    }
    if (!conn) {
        std::lock_guard<std::mutex> lock(mutex_);
        conn = current_;
    }
    if (conn) {
        fail_conn(conn, "protocol error: " + check + ": " + text, check, true, false);
    }
}

}  // namespace link
}  // namespace spancom
