// TCP connections, listener and dialer on the I/O service (M-03; NET-001,
// NET-003, NET-006, SEC-004).
//
// Callbacks run on worker threads of the I/O service. The callbacks of one
// connection never run at the same time as each other, and no lock of this
// module is held while a callback runs.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/error.h"
#include "core/net_address.h"
#include "transport/io_service.h"

struct addrinfo;  // Winsock

namespace spancom {
namespace transport {

// Owner of a socket; closes it in the destructor.
class UniqueSocket {
public:
    UniqueSocket();
    explicit UniqueSocket(std::uintptr_t s) : s_(s) {}
    ~UniqueSocket() { reset(); }
    UniqueSocket(UniqueSocket&& o) noexcept : s_(o.release()) {}
    UniqueSocket& operator=(UniqueSocket&& o) noexcept;
    UniqueSocket(const UniqueSocket&) = delete;
    UniqueSocket& operator=(const UniqueSocket&) = delete;

    bool valid() const;
    std::uintptr_t get() const { return s_; }
    std::uintptr_t release();
    void reset();
    // Closes with a reset instead of a graceful close (no TIME_WAIT, peer sees
    // "connection reset").
    void reset_hard();

private:
    std::uintptr_t s_;
};

struct ConnectionLimits {
    std::size_t receive_buffer = 64u * 1024u;
    // Must hold one largest protocol message (16 MiB) with its framing, or
    // such a message could never be sent (review finding R-06).
    std::size_t send_queue_bytes = 24u * 1024u * 1024u;
    // close() waits this long for the peer's own close, then aborts (review
    // finding R-02: a peer that never closes must not hold the connection).
    unsigned close_linger_ms = 2000;
};

class Connection : public std::enable_shared_from_this<Connection> {
public:
    struct Handlers {
        // Received bytes, in order. The pointer is valid during the call only.
        std::function<void(const std::uint8_t* data, std::size_t size)> on_data;
        // Exactly once: peer closed (code ok), error, or close()/abort(). It can
        // arrive after abort() has returned (a pending receive is cancelled
        // first), so whatever the handlers refer to must stay alive until then.
        std::function<void(const Error& reason)> on_closed;
    };

    // Takes ownership of a connected socket and attaches it to the service.
    static Result<std::shared_ptr<Connection>> adopt(IoService& io, UniqueSocket socket,
                                                     const ConnectionLimits& limits =
                                                         ConnectionLimits());
    ~Connection();

    // Starts receiving. Call once, after setting up whatever the handlers use.
    void start(Handlers handlers);

    // Queues bytes for sending. Refused with too_large when the queue would
    // exceed its limit, and with io_error after the connection has closed.
    // Never calls a handler on the caller's thread, so it may be called with
    // a lock held that the handlers also take.
    Error send(std::string bytes);

    // Bytes queued but not yet confirmed sent by Windows, and the limit.
    std::size_t queued_bytes() const;
    std::size_t send_queue_limit() const { return limits_.send_queue_bytes; }

    // Pauses or resumes receiving (back-pressure). Data already received is
    // still delivered.
    void set_reading(bool reading);

    // Sends what is queued, then closes. on_closed follows. If the peer has
    // not closed within close_linger_ms, the connection aborts.
    void close();
    // Closes at once with a reset; queued data is dropped. on_closed follows.
    void abort();

    std::string remote_endpoint() const { return remote_; }
    std::string local_endpoint() const { return local_; }
    net::IpAddress remote_address() const { return remote_address_; }
    std::uint16_t local_port() const { return local_port_; }

private:
    struct ReadOp;
    struct WriteOp;
    friend struct ReadOp;
    friend struct WriteOp;

    Connection(IoService& io, UniqueSocket socket, const ConnectionLimits& limits);
    void start_read();
    void start_write(std::uintptr_t socket, std::string data, bool from_send);
    void on_read(std::uint32_t bytes, std::uint32_t error);
    void on_write(WriteOp* op, std::uint32_t bytes, std::uint32_t error);
    void finish(const Error& reason);
    void release_socket_if_idle();
    void cancel_if_finished();
    void deliver_closed_if_due();
    void shutdown_send_if_due_locked();
    void arm_linger();

    // State, all guarded by mutex_. The socket is closed only when no
    // receive or send is pending, so its handle can never be reused while
    // Windows still refers to it.
    IoService& io_;
    ConnectionLimits limits_;
    mutable std::mutex mutex_;
    UniqueSocket socket_;
    std::shared_ptr<const Handlers> handlers_;
    std::deque<std::string> queue_;
    std::size_t queued_ = 0;      // queue plus the send in flight
    std::size_t in_flight_ = 0;   // bytes of the send in flight
    bool writing_ = false;        // a send is pending
    bool reading_wanted_ = true;  // set_reading()
    bool read_pending_ = false;   // a receive is pending
    bool delivering_ = false;     // on_data is running
    bool closing_ = false;        // close(): shut down after the queue drains
    bool shutdown_sent_ = false;
    bool finished_ = false;       // no more data in either direction
    bool closed_delivered_ = false;
    bool hard_close_ = false;     // close with a reset (abort, errors)
    bool started_ = false;
    Error finish_reason_;
    std::vector<std::uint8_t> read_buffer_;
    std::string remote_;
    std::string local_;
    net::IpAddress remote_address_;
    std::uint16_t local_port_ = 0;
};

// Why a listener with an empty allow-list refuses every connection.
const char* const kEmptyAllowListText = "allow-list empty: no partner can connect";

struct ListenerConfig {
    std::string bind_address;  // empty: every local address, IPv4 and IPv6
    std::uint16_t port = 0;    // 0 here means "any free port" (tests); the
                               // configuration's 0 is mapped to the default
                               // port before this point
    net::AllowList allow;
    ConnectionLimits limits;
    // Tests only; empty in the product. Returning true makes the start of an
    // accept fail, as when the process is out of sockets (WP-1.9, R-09).
    std::function<bool()> test_fail_accept;
};

class Listener : public std::enable_shared_from_this<Listener> {
public:
    struct Handlers {
        // An accepted connection from an admitted address, not yet started.
        std::function<void(std::shared_ptr<Connection>)> on_accept;
        // A connection refused by the allow-list, closed before any byte was
        // exchanged. remote is "address:port"; for the audit log (SEC-008).
        std::function<void(const std::string& remote, const std::string& reason)> on_refused;
        // Accepting stopped: no accept could be started (not after stop()).
        // Reported once; the listener is then of no further use.
        std::function<void(const Error& error)> on_error;
    };

    static Result<std::shared_ptr<Listener>> create(IoService& io, const ListenerConfig& config,
                                                    Handlers handlers);
    ~Listener();

    // The port actually listened on (useful when the configuration said 0).
    std::uint16_t port() const { return port_; }
    void stop();

private:
    struct AcceptOp;
    friend struct AcceptOp;
    Listener(IoService& io, const ListenerConfig& config, Handlers handlers);
    Error open();
    bool post_accept();
    void refill();
    void on_accept(AcceptOp* op, std::uint32_t error);

    IoService& io_;
    ListenerConfig config_;
    Handlers handlers_;
    std::mutex mutex_;
    UniqueSocket socket_;
    int family_ = 0;
    std::uint16_t port_ = 0;
    std::atomic<bool> stopped_;
    int accepts_ = 0;             // accepts outstanding; guarded by mutex_
    bool error_reported_ = false;  // guarded by mutex_
    void* accept_ex_ = nullptr;        // AcceptEx function (not owned)
    void* get_addresses_ = nullptr;    // GetAcceptExSockaddrs function (not owned)
};

struct DialConfig {
    std::string host;  // IPv4, IPv6 or host name
    std::uint16_t port = 0;
    unsigned timeout_ms = 10000;  // per address tried
    ConnectionLimits limits;
};

// One outgoing connection attempt, on a short-lived thread of its own (name
// resolution on the legacy systems can only block). The result callback runs
// exactly once on that thread, unless cancel() came first. The connection it
// delivers is attached to the I/O service and not yet started.
class Dialer {
public:
    typedef std::function<void(Result<std::shared_ptr<Connection>>)> ResultHandler;

    static std::shared_ptr<Dialer> start(IoService& io, const DialConfig& config,
                                         ResultHandler on_result);
    ~Dialer();  // cancels
    Dialer(const Dialer&) = delete;
    Dialer& operator=(const Dialer&) = delete;

    // Stops the attempt and waits for its thread, so no result is delivered
    // after cancel() returns. Called from the result callback itself, it only
    // marks the attempt as cancelled.
    void cancel();

private:
    Dialer(IoService& io, const DialConfig& config, ResultHandler on_result);
    void run();
    Result<std::shared_ptr<Connection>> attempt();
    Result<UniqueSocket> connect_one(const addrinfo* ai, const std::string& target);

    IoService& io_;
    DialConfig config_;
    ResultHandler on_result_;
    std::thread thread_;
    std::atomic<bool> cancelled_;
    std::mutex mutex_;  // guards thread_ (join or detach once)
};

}  // namespace transport
}  // namespace spancom
