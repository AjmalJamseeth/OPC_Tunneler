// Stub (WP-1.2 sub-task 2): tests must fail until sub-tasks 4 and 5.
#include "transport/tcp.h"

namespace spancom {
namespace transport {

UniqueSocket::UniqueSocket() : s_(~static_cast<std::uintptr_t>(0)) {}
UniqueSocket& UniqueSocket::operator=(UniqueSocket&& o) noexcept {
    s_ = o.release();
    return *this;
}
bool UniqueSocket::valid() const { return false; }
std::uintptr_t UniqueSocket::release() {
    const std::uintptr_t s = s_;
    s_ = ~static_cast<std::uintptr_t>(0);
    return s;
}
void UniqueSocket::reset() {}
void UniqueSocket::reset_hard() {}

Result<std::shared_ptr<Connection>> Connection::adopt(IoService&, UniqueSocket,
                                                      const ConnectionLimits&) {
    return Error(ErrorCode::internal, "stub");
}
Connection::~Connection() {}
void Connection::start(Handlers) {}
Error Connection::send(std::string) { return Error(ErrorCode::internal, "stub"); }
std::size_t Connection::queued_bytes() const { return 0; }
void Connection::set_reading(bool) {}
void Connection::close() {}
void Connection::abort() {}

Result<std::shared_ptr<Listener>> Listener::create(IoService&, const ListenerConfig&, Handlers) {
    return Error(ErrorCode::internal, "stub");
}
Listener::~Listener() {}
void Listener::stop() {}

std::shared_ptr<Dialer> Dialer::start(IoService& io, const DialConfig& config,
                                      ResultHandler on_result) {
    return std::shared_ptr<Dialer>(new Dialer(io, config, std::move(on_result)));
}
Dialer::Dialer(IoService& io, const DialConfig& config, ResultHandler on_result)
    : io_(io), config_(config), on_result_(std::move(on_result)), cancelled_(false) {}
Dialer::~Dialer() {}
void Dialer::cancel() {}
void Dialer::run() {}

}  // namespace transport
}  // namespace spancom
