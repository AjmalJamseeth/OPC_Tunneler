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
    std::size_t send_queue_bytes = 8u * 1024u * 1024u;
};

class Connection : public std::enable_shared_from_this<Connection> {
public:
    struct Handlers {
        // Received bytes, in order. The pointer is valid during the call only.
        std::function<void(const std::uint8_t* data, std::size_t size)> on_data;
        // Exactly once: peer closed (code ok), error, or close()/abort().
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
    Error send(std::string bytes);

    // Bytes queued but not yet handed to Windows.
    std::size_t queued_bytes() const;

    // Pauses or resumes receiving (back-pressure). Data already received is
    // still delivered.
    void set_reading(bool reading);

    // Sends what is queued, then closes. on_closed follows.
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
    void start_write_locked_out();
    void on_read(std::uint32_t bytes, std::uint32_t error);
    void on_write(std::uint32_t bytes, std::uint32_t error);
    void finish(const Error& reason);

    IoService& io_;
    ConnectionLimits limits_;
    mutable std::mutex mutex_;
    UniqueSocket socket_;
    Handlers handlers_;
    std::deque<std::string> queue_;
    std::size_t queued_ = 0;
    bool writing_ = false;
    bool reading_wanted_ = true;
    bool read_pending_ = false;
    bool closing_ = false;      // close() called: shut down after the queue drains
    bool finished_ = false;     // on_closed has been or is being delivered
    bool started_ = false;
    std::vector<std::uint8_t> read_buffer_;
    std::string remote_;
    std::string local_;
    net::IpAddress remote_address_;
    std::uint16_t local_port_ = 0;
};

struct ListenerConfig {
    std::string bind_address;  // empty: every local address, IPv4 and IPv6
    std::uint16_t port = 0;    // 0 here means "any free port" (tests); the
                               // configuration's 0 is mapped to the default
                               // port before this point
    net::AllowList allow;
    ConnectionLimits limits;
};

class Listener : public std::enable_shared_from_this<Listener> {
public:
    struct Handlers {
        // An accepted connection from an admitted address, not yet started.
        std::function<void(std::shared_ptr<Connection>)> on_accept;
        // A connection refused by the allow-list, closed before any byte was
        // exchanged. remote is "address:port"; for the audit log (SEC-008).
        std::function<void(const std::string& remote, const std::string& reason)> on_refused;
        // Accepting stopped because of an error (not after stop()).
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
    void post_accept();
    void on_accept(AcceptOp* op, std::uint32_t error);

    IoService& io_;
    ListenerConfig config_;
    Handlers handlers_;
    std::mutex mutex_;
    UniqueSocket socket_;
    int family_ = 0;
    std::uint16_t port_ = 0;
    std::atomic<bool> stopped_;
    void* accept_ex_ = nullptr;        // AcceptEx function (not owned)
    void* get_addresses_ = nullptr;    // GetAcceptExSockaddrs function (not owned)
};

struct DialConfig {
    std::string host;  // IPv4, IPv6 or host name
    std::uint16_t port = 0;
    unsigned timeout_ms = 10000;  // per address tried
    ConnectionLimits limits;
};

// One outgoing connection attempt. The result callback runs exactly once, on
// a worker thread of the I/O service, unless cancel() returned first.
class Dialer : public std::enable_shared_from_this<Dialer> {
public:
    typedef std::function<void(Result<std::shared_ptr<Connection>>)> ResultHandler;

    static std::shared_ptr<Dialer> start(IoService& io, const DialConfig& config,
                                         ResultHandler on_result);
    ~Dialer();
    // Stops the attempt; waits for its thread. No result is delivered after
    // cancel() returns.
    void cancel();

private:
    Dialer(IoService& io, const DialConfig& config, ResultHandler on_result);
    void run();

    IoService& io_;
    DialConfig config_;
    ResultHandler on_result_;
    std::thread thread_;
    std::atomic<bool> cancelled_;
    std::mutex mutex_;
};

}  // namespace transport
}  // namespace spancom
