#include "transport/tcp.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#include <windows.h>

#include <cstring>

namespace spancom {
namespace transport {

// Locks: every object below has one mutex. It is held only to read or change
// state, and while starting calls that return at once without waiting for the
// network (CancelIoEx, shutdown, AcceptEx), so that the socket cannot be
// closed between the check and the call. Callbacks, WSARecv and WSASend are
// never called with it held.

namespace {

const std::uintptr_t kNoSocket = static_cast<std::uintptr_t>(INVALID_SOCKET);

// freeaddrinfo has the __stdcall convention on x86, so it is wrapped.
struct AddrInfoFree {
    void operator()(addrinfo* p) const { freeaddrinfo(p); }
};

// Error for a failed socket operation; resets and aborts get plain words.
Error socket_error(const std::string& what, std::uint32_t code) {
    switch (code) {
    case ERROR_NETNAME_DELETED:
    case WSAECONNRESET:
        return Error(ErrorCode::io_error, what + ": the connection was reset by the peer", code);
    case ERROR_OPERATION_ABORTED:
        return Error(ErrorCode::io_error, what + ": aborted", code);
    case ERROR_CONNECTION_ABORTED:
    case WSAECONNABORTED:
        return Error(ErrorCode::io_error, what + ": the connection was aborted", code);
    default:
        return Error(ErrorCode::io_error, what, code);
    }
}

Error wsa_error(const std::string& what) {
    return Error(ErrorCode::io_error, what, static_cast<std::uint32_t>(WSAGetLastError()));
}

void read_endpoints(SOCKET s, std::string* remote, std::string* local, net::IpAddress* remote_ip,
                    std::uint16_t* local_port) {
    sockaddr_storage peer = {};
    int len = sizeof peer;
    if (getpeername(s, reinterpret_cast<sockaddr*>(&peer), &len) == 0) {
        *remote = net::endpoint_to_string(reinterpret_cast<sockaddr*>(&peer));
        *remote_ip = net::from_sockaddr(reinterpret_cast<sockaddr*>(&peer)).unmapped();
    }
    sockaddr_storage self = {};
    len = sizeof self;
    if (getsockname(s, reinterpret_cast<sockaddr*>(&self), &len) == 0) {
        *local = net::endpoint_to_string(reinterpret_cast<sockaddr*>(&self));
        *local_port = ntohs(self.ss_family == AF_INET
                                ? reinterpret_cast<sockaddr_in*>(&self)->sin_port
                                : reinterpret_cast<sockaddr_in6*>(&self)->sin6_port);
    }
}

}  // namespace

// ------------------------------------------------------------- UniqueSocket

UniqueSocket::UniqueSocket() : s_(kNoSocket) {}

UniqueSocket& UniqueSocket::operator=(UniqueSocket&& o) noexcept {
    if (this != &o) {
        reset();
        s_ = o.release();
    }
    return *this;
}

bool UniqueSocket::valid() const { return s_ != kNoSocket; }

std::uintptr_t UniqueSocket::release() {
    const std::uintptr_t s = s_;
    s_ = kNoSocket;
    return s;
}

void UniqueSocket::reset() {
    if (valid()) {
        closesocket(static_cast<SOCKET>(s_));
        s_ = kNoSocket;
    }
}

void UniqueSocket::reset_hard() {
    if (valid()) {
        linger l = {};
        l.l_onoff = 1;
        l.l_linger = 0;
        setsockopt(static_cast<SOCKET>(s_), SOL_SOCKET, SO_LINGER, reinterpret_cast<char*>(&l),
                   sizeof l);
        closesocket(static_cast<SOCKET>(s_));
        s_ = kNoSocket;
    }
}

// --------------------------------------------------------------- Connection

struct Connection::ReadOp : IoOperation {
    explicit ReadOp(std::shared_ptr<Connection> c) : self(std::move(c)) {}
    void complete(std::uint32_t bytes, std::uint32_t error) override {
        self->on_read(bytes, error);
    }
    std::shared_ptr<Connection> self;
};

struct Connection::WriteOp : IoOperation {
    WriteOp(std::shared_ptr<Connection> c, std::string d) : self(std::move(c)), data(std::move(d)) {}
    void complete(std::uint32_t bytes, std::uint32_t error) override {
        self->on_write(this, bytes, error);
    }
    std::shared_ptr<Connection> self;
    std::string data;
};

Connection::Connection(IoService& io, UniqueSocket socket, const ConnectionLimits& limits)
    : io_(io), limits_(limits), socket_(std::move(socket)),
      read_buffer_(limits.receive_buffer == 0 ? 1 : limits.receive_buffer) {}

Result<std::shared_ptr<Connection>> Connection::adopt(IoService& io, UniqueSocket socket,
                                                      const ConnectionLimits& limits) {
    if (!socket.valid()) {
        return Error(ErrorCode::invalid_argument, "no socket");
    }
    const Error e = io.attach(socket.get());
    if (!e.ok()) {
        return e;
    }
    const SOCKET s = static_cast<SOCKET>(socket.get());
    BOOL nodelay = TRUE;  // small protocol messages must not wait (Part 2, 6.7)
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<char*>(&nodelay), sizeof nodelay);
    std::shared_ptr<Connection> c(new Connection(io, std::move(socket), limits));
    read_endpoints(s, &c->remote_, &c->local_, &c->remote_address_, &c->local_port_);
    return c;
}

Connection::~Connection() {
    // Every operation holds a reference, so none is pending here.
    if (hard_close_) {
        socket_.reset_hard();
    }
}

void Connection::start(Handlers handlers) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (started_) {
            return;
        }
        started_ = true;
        handlers_ = std::make_shared<const Handlers>(std::move(handlers));
    }
    start_read();
    deliver_closed_if_due();  // finished before start
}

void Connection::start_read() {
    std::uintptr_t s = kNoSocket;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!started_ || finished_ || !reading_wanted_ || read_pending_ || delivering_ ||
            !socket_.valid()) {
            return;
        }
        read_pending_ = true;
        s = socket_.get();
    }
    std::unique_ptr<ReadOp> op(new ReadOp(shared_from_this()));
    WSABUF buf;
    buf.buf = reinterpret_cast<char*>(read_buffer_.data());
    buf.len = static_cast<ULONG>(read_buffer_.size());
    DWORD flags = 0;
    io_.begin_operation();
    if (WSARecv(static_cast<SOCKET>(s), &buf, 1, nullptr, &flags,
                static_cast<LPWSAOVERLAPPED>(op->overlapped()), nullptr) == SOCKET_ERROR &&
        WSAGetLastError() != WSA_IO_PENDING) {
        const Error e = wsa_error("receive failed");
        op.reset();
        io_.end_operation();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            read_pending_ = false;
            hard_close_ = true;
        }
        finish(e);
        release_socket_if_idle();
        deliver_closed_if_due();
        return;
    }
    op.release();  // owned by Windows until the completion port returns it
    cancel_if_finished();
}

void Connection::on_read(std::uint32_t bytes, std::uint32_t error) {
    std::shared_ptr<const Handlers> h;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        read_pending_ = false;
        if (error == 0 && bytes > 0 && !finished_) {
            delivering_ = true;
            h = handlers_;
        }
    }
    if (error != 0) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            hard_close_ = true;
        }
        finish(socket_error("receive failed", error));
    } else if (bytes == 0) {
        finish(Error(ErrorCode::ok, "closed by the peer"));
    } else if (h) {
        if (h->on_data) {
            h->on_data(read_buffer_.data(), bytes);
        }
        std::lock_guard<std::mutex> lock(mutex_);
        delivering_ = false;
    }
    deliver_closed_if_due();
    start_read();
    release_socket_if_idle();
}

Error Connection::send(std::string bytes) {
    std::uintptr_t s = kNoSocket;
    std::string first;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (finished_ || closing_ || !socket_.valid()) {
            return Error(ErrorCode::io_error, "the connection is closed");
        }
        if (bytes.empty()) {
            return Error::success();
        }
        if (bytes.size() > limits_.send_queue_bytes - queued_ ||
            queued_ > limits_.send_queue_bytes) {
            return Error(ErrorCode::too_large,
                         "send queue full (" + std::to_string(queued_) + " of " +
                             std::to_string(limits_.send_queue_bytes) + " bytes queued)");
        }
        queued_ += bytes.size();
        if (writing_) {
            queue_.push_back(std::move(bytes));
            return Error::success();
        }
        writing_ = true;
        in_flight_ = bytes.size();
        first = std::move(bytes);
        s = socket_.get();
    }
    start_write(s, std::move(first), true);
    return Error::success();
}

void Connection::start_write(std::uintptr_t s, std::string data, bool from_send) {
    std::unique_ptr<WriteOp> op(new WriteOp(shared_from_this(), std::move(data)));
    WSABUF buf;
    buf.buf = &op->data[0];
    buf.len = static_cast<ULONG>(op->data.size());
    io_.begin_operation();
    if (WSASend(static_cast<SOCKET>(s), &buf, 1, nullptr, 0,
                static_cast<LPWSAOVERLAPPED>(op->overlapped()), nullptr) == SOCKET_ERROR &&
        WSAGetLastError() != WSA_IO_PENDING) {
        const Error e = wsa_error("send failed");
        op.reset();
        io_.end_operation();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            writing_ = false;
            queued_ -= in_flight_;
            in_flight_ = 0;
            hard_close_ = true;
        }
        finish(e);
        release_socket_if_idle();
        if (from_send) {
            // send() never calls a handler on the caller's thread: the caller
            // may hold locks that on_closed needs (review finding R-04).
            std::shared_ptr<Connection> self = shared_from_this();
            io_.post([self] { self->deliver_closed_if_due(); });
        } else {
            deliver_closed_if_due();
        }
        return;
    }
    op.release();  // owned by Windows until the completion port returns it
    cancel_if_finished();
}

void Connection::on_write(WriteOp* op, std::uint32_t bytes, std::uint32_t error) {
    if (error != 0 || bytes == 0) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            writing_ = false;
            queued_ -= in_flight_;
            in_flight_ = 0;
            hard_close_ = true;
        }
        finish(socket_error("send failed", error));
        release_socket_if_idle();
        deliver_closed_if_due();
        return;
    }
    std::uintptr_t s = kNoSocket;
    std::string next;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        queued_ -= bytes;
        in_flight_ -= bytes;
        if (bytes < op->data.size() && !finished_) {
            next = op->data.substr(bytes);  // the rest of a partial send
        } else {
            in_flight_ = 0;
            if (!finished_ && !queue_.empty()) {
                next = std::move(queue_.front());
                queue_.pop_front();
                in_flight_ = next.size();
            }
        }
        if (!next.empty()) {
            s = socket_.get();
        } else {
            writing_ = false;
            shutdown_send_if_due_locked();
        }
    }
    if (!next.empty()) {
        start_write(s, std::move(next), false);
    }
    release_socket_if_idle();
}

std::size_t Connection::queued_bytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return queued_;
}

void Connection::set_reading(bool reading) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        reading_wanted_ = reading;
    }
    if (reading) {
        start_read();
    }
}

void Connection::shutdown_send_if_due_locked() {
    if (closing_ && !shutdown_sent_ && !writing_ && queue_.empty() && socket_.valid() &&
        !finished_) {
        shutdown(static_cast<SOCKET>(socket_.get()), SD_SEND);  // returns at once
        shutdown_sent_ = true;
    }
}

void Connection::close() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (finished_ || closing_) {
            return;
        }
        closing_ = true;
        reading_wanted_ = true;  // read until the peer's close arrives
        shutdown_send_if_due_locked();
    }
    arm_linger();
    start_read();
}

namespace {

// One-shot timer bounding close(). Windows owns it from creation until the
// callback runs (like the I/O operations); it refers to the connection only
// weakly, so it never keeps a connection alive.
struct LingerTimer {
    std::weak_ptr<Connection> connection;
    std::mutex mutex;  // held during creation, until the handle is stored
    HANDLE handle = nullptr;
};

VOID CALLBACK linger_expired(PVOID parameter, BOOLEAN) {
    std::unique_ptr<LingerTimer> timer(static_cast<LingerTimer*>(parameter));
    {
        std::lock_guard<std::mutex> lock(timer->mutex);
        if (timer->handle != nullptr) {
            // From inside the callback, without waiting: Windows removes the
            // timer once this callback returns, and reports ERROR_IO_PENDING
            // for that. Any other failure leaves a one-shot timer that has
            // already fired; nothing more can be done about it here.
            if (!DeleteTimerQueueTimer(nullptr, timer->handle, nullptr) &&
                GetLastError() != ERROR_IO_PENDING) {
                timer->handle = nullptr;
            }
        }
    }
    if (std::shared_ptr<Connection> c = timer->connection.lock()) {
        c->abort();  // does nothing when the connection has finished already
    }
}

}  // namespace

void Connection::arm_linger() {
    if (limits_.close_linger_ms == 0) {
        return;
    }
    std::unique_ptr<LingerTimer> timer(new LingerTimer);
    timer->connection = shared_from_this();
    std::lock_guard<std::mutex> lock(timer->mutex);
    HANDLE handle = nullptr;
    if (CreateTimerQueueTimer(&handle, nullptr, &linger_expired, timer.get(),
                              limits_.close_linger_ms, 0, WT_EXECUTEONLYONCE)) {
        timer->handle = handle;
        timer.release();  // owned by the timer until its callback runs
    }
    // If the timer cannot be created, close() still completes when the peer
    // closes, as before.
}

void Connection::abort() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (finished_) {
            return;
        }
        hard_close_ = true;
    }
    finish(Error(ErrorCode::ok, "closed locally"));
    release_socket_if_idle();
    deliver_closed_if_due();
}

void Connection::finish(const Error& reason) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (finished_) {
        return;
    }
    finished_ = true;
    finish_reason_ = reason;
    queue_.clear();
    queued_ = in_flight_;
    if ((read_pending_ || writing_) && socket_.valid()) {
        // Pending operations complete at once with "aborted"; the last one
        // closes the socket. CancelIoEx returns at once.
        CancelIoEx(reinterpret_cast<HANDLE>(socket_.get()), nullptr);
    }
}

// The operation was started outside the lock. If the connection finished in
// the meantime, finish() found nothing to cancel, so cancel it now; the
// socket stays open because an operation is pending.
void Connection::cancel_if_finished() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (finished_ && socket_.valid()) {
        CancelIoEx(reinterpret_cast<HANDLE>(socket_.get()), nullptr);  // returns at once
    }
}

void Connection::release_socket_if_idle() {
    UniqueSocket s;
    bool hard = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!finished_ || read_pending_ || writing_ || !socket_.valid()) {
            return;
        }
        s = std::move(socket_);
        hard = hard_close_;
    }
    if (hard) {
        s.reset_hard();
    } else {
        s.reset();
    }
}

void Connection::deliver_closed_if_due() {
    std::shared_ptr<const Handlers> h;
    Error reason;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!started_ || !finished_ || closed_delivered_ || read_pending_ || delivering_) {
            return;
        }
        closed_delivered_ = true;
        h = std::move(handlers_);  // drop the handlers afterwards: no cycles
        reason = finish_reason_;
    }
    if (h && h->on_closed) {
        h->on_closed(reason);
    }
}

// ----------------------------------------------------------------- Listener

namespace {

const DWORD kAddressSpace = sizeof(sockaddr_in6) + 16;
const int kAcceptsOutstanding = 4;

}  // namespace

struct Listener::AcceptOp : IoOperation {
    explicit AcceptOp(std::shared_ptr<Listener> l) : self(std::move(l)) {}
    void complete(std::uint32_t, std::uint32_t error) override { self->on_accept(this, error); }
    std::shared_ptr<Listener> self;
    UniqueSocket socket;
    char addresses[2 * kAddressSpace] = {};
};

Listener::Listener(IoService& io, const ListenerConfig& config, Handlers handlers)
    : io_(io), config_(config), handlers_(std::move(handlers)), stopped_(false) {}

Result<std::shared_ptr<Listener>> Listener::create(IoService& io, const ListenerConfig& config,
                                                   Handlers handlers) {
    std::shared_ptr<Listener> l(new Listener(io, config, std::move(handlers)));
    const Error e = l->open();
    if (!e.ok()) {
        return e;
    }
    l->refill();
    return l;
}

Listener::~Listener() { stop(); }

Error Listener::open() {
    const std::string where = "port " + std::to_string(config_.port);
    SOCKET s = INVALID_SOCKET;
    sockaddr_storage addr = {};
    int addr_len = 0;
    if (config_.bind_address.empty()) {
        // One dual-stack socket: IPv6 and IPv4 on the same port.
        s = WSASocketW(AF_INET6, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED);
        if (s != INVALID_SOCKET) {
            DWORD v6only = 0;
            setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<char*>(&v6only),
                       sizeof v6only);
            sockaddr_in6* a6 = reinterpret_cast<sockaddr_in6*>(&addr);
            a6->sin6_family = AF_INET6;
            a6->sin6_port = htons(config_.port);
            a6->sin6_addr = in6addr_any;
            addr_len = sizeof(sockaddr_in6);
            family_ = AF_INET6;
        } else {
            // No IPv6 on this system: IPv4 only.
            s = WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED);
            sockaddr_in* a4 = reinterpret_cast<sockaddr_in*>(&addr);
            a4->sin_family = AF_INET;
            a4->sin_port = htons(config_.port);
            a4->sin_addr.s_addr = htonl(INADDR_ANY);
            addr_len = sizeof(sockaddr_in);
            family_ = AF_INET;
        }
    } else {
        net::IpAddress ip;
        if (!net::parse_ip(config_.bind_address, &ip)) {
            return Error(ErrorCode::invalid_argument,
                         "cannot listen: \"" + config_.bind_address + "\" is not an IP address");
        }
        if (ip.family() == net::IpAddress::Family::v4) {
            sockaddr_in* a4 = reinterpret_cast<sockaddr_in*>(&addr);
            a4->sin_family = AF_INET;
            a4->sin_port = htons(config_.port);
            std::memcpy(&a4->sin_addr, ip.bytes().data(), 4);
            addr_len = sizeof(sockaddr_in);
            family_ = AF_INET;
        } else {
            sockaddr_in6* a6 = reinterpret_cast<sockaddr_in6*>(&addr);
            a6->sin6_family = AF_INET6;
            a6->sin6_port = htons(config_.port);
            std::memcpy(&a6->sin6_addr, ip.bytes().data(), 16);
            addr_len = sizeof(sockaddr_in6);
            family_ = AF_INET6;
        }
        s = WSASocketW(family_, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED);
    }
    if (s == INVALID_SOCKET) {
        return wsa_error("cannot create the listening socket for " + where);
    }
    UniqueSocket owned(static_cast<std::uintptr_t>(s));
    // No other program may bind the same port while we hold it.
    BOOL exclusive = TRUE;
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<char*>(&exclusive),
               sizeof exclusive);
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), addr_len) == SOCKET_ERROR) {
        const int code = WSAGetLastError();
        return Error(code == WSAEADDRINUSE || code == WSAEACCES ? ErrorCode::access_denied
                                                                : ErrorCode::io_error,
                     "cannot listen on " + where +
                         (code == WSAEADDRINUSE || code == WSAEACCES
                              ? ": the port is in use by another program or reserved"
                              : std::string()),
                     static_cast<std::uint32_t>(code));
    }
    if (listen(s, SOMAXCONN) == SOCKET_ERROR) {
        return wsa_error("cannot listen on " + where);
    }
    sockaddr_storage bound = {};
    int bound_len = sizeof bound;
    getsockname(s, reinterpret_cast<sockaddr*>(&bound), &bound_len);
    port_ = ntohs(bound.ss_family == AF_INET
                      ? reinterpret_cast<sockaddr_in*>(&bound)->sin_port
                      : reinterpret_cast<sockaddr_in6*>(&bound)->sin6_port);
    const Error attached = io_.attach(owned.get());
    if (!attached.ok()) {
        return attached;
    }
    GUID accept_guid = WSAID_ACCEPTEX;
    GUID addrs_guid = WSAID_GETACCEPTEXSOCKADDRS;
    DWORD got = 0;
    LPFN_ACCEPTEX accept_ex = nullptr;
    LPFN_GETACCEPTEXSOCKADDRS get_addrs = nullptr;
    if (WSAIoctl(s, SIO_GET_EXTENSION_FUNCTION_POINTER, &accept_guid, sizeof accept_guid,
                 &accept_ex, sizeof accept_ex, &got, nullptr, nullptr) == SOCKET_ERROR ||
        WSAIoctl(s, SIO_GET_EXTENSION_FUNCTION_POINTER, &addrs_guid, sizeof addrs_guid,
                 &get_addrs, sizeof get_addrs, &got, nullptr, nullptr) == SOCKET_ERROR) {
        return wsa_error("cannot load the accept functions");
    }
    accept_ex_ = reinterpret_cast<void*>(accept_ex);
    get_addresses_ = reinterpret_cast<void*>(get_addrs);
    std::lock_guard<std::mutex> lock(mutex_);
    socket_ = std::move(owned);
    return Error::success();
}

// Starts accepts until kAcceptsOutstanding are outstanding. A slot whose
// start failed is retried at the next completion; when none is outstanding
// at all, accepting has stopped and on_error says so (review finding R-09).
void Listener::refill() {
    for (;;) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopped_ || accepts_ >= kAcceptsOutstanding) {
                break;
            }
        }
        if (!post_accept()) {
            break;
        }
    }
    bool dead = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        dead = !stopped_ && accepts_ == 0 && !error_reported_;
        if (dead) {
            error_reported_ = true;
        }
    }
    if (dead && handlers_.on_error) {
        handlers_.on_error(Error(ErrorCode::io_error,
                                 "the listener on port " + std::to_string(port_) +
                                     " cannot accept connections: no accept could be started"));
    }
}

bool Listener::post_accept() {
    if (config_.test_fail_accept && config_.test_fail_accept()) {
        return false;
    }
    std::unique_ptr<AcceptOp> op(new AcceptOp(shared_from_this()));
    const SOCKET a = WSASocketW(family_, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED);
    if (a == INVALID_SOCKET) {
        return false;  // out of sockets; retried at the next completion
    }
    op->socket = UniqueSocket(static_cast<std::uintptr_t>(a));
    bool started = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!stopped_ && socket_.valid()) {
            LPFN_ACCEPTEX accept_ex = reinterpret_cast<LPFN_ACCEPTEX>(accept_ex_);
            DWORD received = 0;
            io_.begin_operation();
            // No data is received with the accept: the allow-list is checked
            // before the first byte (SEC-004). AcceptEx returns at once.
            if (accept_ex(static_cast<SOCKET>(socket_.get()), a, op->addresses, 0, kAddressSpace,
                          kAddressSpace, &received,
                          static_cast<LPOVERLAPPED>(op->overlapped())) ||
                WSAGetLastError() == ERROR_IO_PENDING) {
                op.release();  // owned by Windows until the completion port returns it
                ++accepts_;
                started = true;
            } else {
                io_.end_operation();
            }
        }
    }
    // An operation that was not started is destroyed here, after the lock is
    // released: it may hold the last reference to this listener.
    op.reset();
    return started;
}

void Listener::on_accept(AcceptOp* op, std::uint32_t error) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        --accepts_;
    }
    if (stopped_) {
        return;  // the accepted socket (if any) closes with the operation
    }
    if (error != 0) {
        // A client that gave up before the accept completed; keep listening.
        refill();
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (socket_.valid()) {
            const SOCKET ls = static_cast<SOCKET>(socket_.get());
            setsockopt(static_cast<SOCKET>(op->socket.get()), SOL_SOCKET,
                       SO_UPDATE_ACCEPT_CONTEXT, reinterpret_cast<const char*>(&ls), sizeof ls);
        }
    }
    sockaddr* local = nullptr;
    sockaddr* remote = nullptr;
    int local_len = 0;
    int remote_len = 0;
    reinterpret_cast<LPFN_GETACCEPTEXSOCKADDRS>(get_addresses_)(
        op->addresses, 0, kAddressSpace, kAddressSpace, &local, &local_len, &remote, &remote_len);
    const net::IpAddress peer = net::from_sockaddr(remote).unmapped();
    const std::string peer_text = net::endpoint_to_string(remote);
    if (!config_.allow.admits(peer)) {
        // Closed with a reset before any byte was read or written.
        op->socket.reset_hard();
        refill();
        if (handlers_.on_refused) {
            handlers_.on_refused(peer_text, config_.allow.empty()
                                                ? kEmptyAllowListText
                                                : "source address not in the allow-list");
        }
        return;
    }
    Result<std::shared_ptr<Connection>> c =
        Connection::adopt(io_, std::move(op->socket), config_.limits);
    refill();
    if (c.ok() && handlers_.on_accept) {
        handlers_.on_accept(c.take());
    }
}

void Listener::stop() {
    std::lock_guard<std::mutex> lock(mutex_);
    stopped_ = true;
    // Closing the listening socket completes the pending accepts with an
    // error; their sockets are closed with them.
    socket_.reset();
}

// ------------------------------------------------------------------- Dialer

std::shared_ptr<Dialer> Dialer::start(IoService& io, const DialConfig& config,
                                      ResultHandler on_result) {
    std::shared_ptr<Dialer> d(new Dialer(io, config, std::move(on_result)));
    Dialer* raw = d.get();  // not owning: the destructor joins the thread
    std::lock_guard<std::mutex> lock(d->mutex_);
    d->thread_ = std::thread([raw]() { raw->run(); });
    return d;
}

Dialer::Dialer(IoService& io, const DialConfig& config, ResultHandler on_result)
    : io_(io), config_(config), on_result_(std::move(on_result)), cancelled_(false) {}

Dialer::~Dialer() { cancel(); }

void Dialer::cancel() {
    cancelled_ = true;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!thread_.joinable()) {
        return;
    }
    if (thread_.get_id() == std::this_thread::get_id()) {
        thread_.detach();  // called from the result callback: it is ending anyway
    } else {
        thread_.join();
    }
}

Result<std::shared_ptr<Connection>> Dialer::attempt() {
    const std::string target = config_.host + ":" + std::to_string(config_.port);
    addrinfo hints = {};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    hints.ai_flags = AI_NUMERICSERV;
    addrinfo* found = nullptr;
    const std::string port_text = std::to_string(config_.port);
    const int rc = getaddrinfo(config_.host.c_str(), port_text.c_str(), &hints, &found);
    if (rc != 0) {
        const bool unknown = rc == WSAHOST_NOT_FOUND || rc == WSANO_DATA || rc == EAI_NONAME;
        return Error(unknown ? ErrorCode::not_found : ErrorCode::io_error,
                     "cannot resolve \"" + config_.host + "\"" +
                         (unknown ? ": no such host" : std::string()),
                     static_cast<std::uint32_t>(rc));
    }
    std::unique_ptr<addrinfo, AddrInfoFree> list(found);
    Error last(ErrorCode::not_found, "cannot connect to " + target + ": no address");
    int tried = 0;
    for (addrinfo* ai = list.get(); ai != nullptr && tried < 16; ai = ai->ai_next, ++tried) {
        // Windows sometimes picks a local port for the outgoing connection
        // that collides with a listening socket (WSAEADDRINUSE). That is not
        // the peer's fault: the same address is tried again with a new
        // socket, and so a new local port, a few times.
        for (int attempt_no = 0; attempt_no < 6; ++attempt_no) {
            if (cancelled_) {
                return Error(ErrorCode::io_error, "cancelled");
            }
            Result<UniqueSocket> s = connect_one(ai, target);
            if (s.ok()) {
                return Connection::adopt(io_, s.take(), config_.limits);
            }
            last = s.error();
            if (last.os_error() != static_cast<std::uint32_t>(WSAEADDRINUSE)) {
                break;
            }
        }
    }
    return last;
}

Result<UniqueSocket> Dialer::connect_one(const addrinfo* ai, const std::string& target) {
    const SOCKET s =
        WSASocketW(ai->ai_family, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED);
    if (s == INVALID_SOCKET) {
        return wsa_error("cannot create a socket for " + target);
    }
    UniqueSocket owned(static_cast<std::uintptr_t>(s));
    u_long nonblocking = 1;
    ioctlsocket(s, FIONBIO, &nonblocking);
    const std::string where =
        "cannot connect to " + target + " (" + net::endpoint_to_string(ai->ai_addr) + ")";
    if (connect(s, ai->ai_addr, static_cast<int>(ai->ai_addrlen)) == SOCKET_ERROR &&
        WSAGetLastError() != WSAEWOULDBLOCK) {
        return wsa_error(where);
    }
    // Wait for the result in short slices so that cancel() is noticed.
    bool connected = false;
    int so_error = 0;
    const ULONGLONG end = GetTickCount64() + config_.timeout_ms;
    while (!cancelled_ && GetTickCount64() < end) {
        fd_set writable;
        fd_set failed;
        FD_ZERO(&writable);
        FD_ZERO(&failed);
        FD_SET(s, &writable);
        FD_SET(s, &failed);
        timeval slice = {0, 100000};
        const int n = select(0, nullptr, &writable, &failed, &slice);
        if (n == SOCKET_ERROR) {
            so_error = WSAGetLastError();
            break;
        }
        if (n > 0) {
            int len = sizeof so_error;
            getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&so_error), &len);
            connected = FD_ISSET(s, &writable) && so_error == 0;
            break;
        }
    }
    if (cancelled_) {
        return Error(ErrorCode::io_error, "cancelled");
    }
    if (!connected) {
        if (so_error != 0) {
            return Error(ErrorCode::io_error, where, static_cast<std::uint32_t>(so_error));
        }
        return Error(ErrorCode::io_error,
                     where + ": no answer within " + std::to_string(config_.timeout_ms) + " ms",
                     static_cast<std::uint32_t>(WSAETIMEDOUT));
    }
    u_long blocking = 0;
    ioctlsocket(s, FIONBIO, &blocking);
    return Result<UniqueSocket>(std::move(owned));
}

void Dialer::run() {
    Result<std::shared_ptr<Connection>> r = attempt();
    if (cancelled_) {
        if (r.ok()) {
            r.value()->abort();
        }
        return;
    }
    if (on_result_) {
        on_result_(std::move(r));
    }
}

}  // namespace transport
}  // namespace spancom
