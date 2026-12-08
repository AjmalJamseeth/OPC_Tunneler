// Stub (WP-1.7 sub-task 2): tests must fail until sub-task 4.
#include "link/mux.h"

namespace spancom {
namespace link {

Mux::Mux(TimerService& timers, Settings settings, Handlers handlers)
    : timers_(timers), settings_(settings), handlers_(std::move(handlers)) {}
Mux::~Mux() {}
std::shared_ptr<Mux> Mux::create(TimerService& timers, Settings settings, Handlers handlers) {
    return std::shared_ptr<Mux>(new Mux(timers, settings, std::move(handlers)));
}
Link::Handlers Mux::link_handlers() { return Link::Handlers(); }
void Mux::attach(std::shared_ptr<Link>, bool) {}
void Mux::detach() {}
std::uint32_t Mux::open_channel() { return 0; }
Error Mux::send(std::uint32_t, std::uint16_t, const std::string&, std::uint64_t) {
    return Error(ErrorCode::internal, "stub");
}
void Mux::request(std::uint32_t, std::uint16_t, const std::string&, Completion done,
                  std::uint32_t) {
    done(0xFFFFFFFFu, std::string());
}
Error Mux::respond(std::uint32_t, std::uint16_t, std::uint32_t, const std::string&) {
    return Error(ErrorCode::internal, "stub");
}
void Mux::set_consuming(std::uint32_t, bool) {}
std::size_t Mux::queued_bytes(std::uint32_t) const { return 0; }
std::size_t Mux::queued_total() const { return 0; }
std::size_t Mux::outstanding() const { return 0; }
Mux::Stats Mux::stats() const { return Stats(); }

}  // namespace link
}  // namespace spancom
