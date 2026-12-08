// Stub (WP-1.3 sub-task 2): tests must fail until sub-task 4.
#include "transport/tls.h"

namespace spancom {
namespace transport {

struct TlsContext::Impl {};
struct TlsSession::State {};

TlsContext::TlsContext() {}
TlsContext::~TlsContext() {}
Result<std::shared_ptr<TlsContext>> TlsContext::create(
    TlsRole, std::shared_ptr<const security::NodeIdentity>, TlsVersions) {
    return Error(ErrorCode::internal, "stub");
}
Result<std::shared_ptr<TlsContext>> TlsContext::create_client_without_certificate_for_tests(
    std::shared_ptr<const security::NodeIdentity>) {
    return Error(ErrorCode::internal, "stub");
}
PeerCheck pin_fingerprint(const std::string&) {
    return [](const std::string&) { return false; };
}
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
      peer_check_(std::move(peer_check)), handlers_(std::move(handlers)), limits_(limits) {}
TlsSession::~TlsSession() {}
void TlsSession::begin() {}
Error TlsSession::send(const std::string&) { return Error(ErrorCode::internal, "stub"); }
void TlsSession::close() {}
void TlsSession::abort() {}
bool TlsSession::established() const { return false; }
void TlsSession::on_bytes(const std::uint8_t*, std::size_t) {}
void TlsSession::on_connection_closed(const Error&) {}
void TlsSession::fail(const Error&) {}
void TlsSession::deliver_closed(const Error&) {}

}  // namespace transport
}  // namespace spancom
