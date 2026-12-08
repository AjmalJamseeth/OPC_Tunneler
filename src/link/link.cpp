// Stub (WP-1.5 sub-task 2): tests must fail until sub-task 4.
#include "link/link.h"

namespace spancom {
namespace link {

struct Link::Conn {};

const char* link_state_name(LinkState) { return ""; }
LinkSettings settings_from_config(const config::Link&, const std::string&, const std::string&) {
    return LinkSettings();
}
Link::Link(transport::IoService& io, TimerService& timers,
           std::shared_ptr<const security::NodeIdentity> identity, LinkSettings settings,
           Handlers handlers)
    : io_(io), timers_(timers), identity_(std::move(identity)), settings_(std::move(settings)),
      handlers_(std::move(handlers)), stopped_(false), policy_(1000, 30000, 1) {}
Link::~Link() {}
std::shared_ptr<Link> Link::create(transport::IoService& io, TimerService& timers,
                                   std::shared_ptr<const security::NodeIdentity> identity,
                                   LinkSettings settings, Handlers handlers) {
    return std::shared_ptr<Link>(
        new Link(io, timers, std::move(identity), std::move(settings), std::move(handlers)));
}
Error Link::start() { return Error(ErrorCode::internal, "stub"); }
void Link::stop() {}
Error Link::send(std::uint16_t, std::uint32_t, const std::string&) {
    return Error(ErrorCode::internal, "stub");
}
LinkStatus Link::status() const { return LinkStatus(); }
std::uint16_t Link::listen_port() const { return 0; }
Error Link::send_raw_for_tests(const std::string&) { return Error(ErrorCode::internal, "stub"); }

}  // namespace link
}  // namespace spancom
