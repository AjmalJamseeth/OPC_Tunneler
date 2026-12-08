// Stub (WP-1.6 sub-task 2): tests must fail until sub-task 3.
#include "security/pairing.h"

namespace spancom {
namespace security {

std::string format_utc(std::uint64_t) { return std::string(); }
std::string write_pairing_file(const PairingFile&) { return std::string(); }
bool read_pairing_file(const std::string&, std::uint64_t, PairingFile*, std::string* reason) {
    *reason = "stub";
    return false;
}
const char* enrol_check(EnrolResult) { return ""; }
EnrolmentStore::EnrolmentStore(std::wstring path, std::string reader_sid)
    : path_(std::move(path)), reader_sid_(std::move(reader_sid)) {}
Error EnrolmentStore::load() { return Error(ErrorCode::internal, "stub"); }
Result<std::string> EnrolmentStore::create(const std::string&, std::uint64_t, std::uint64_t) {
    return Error(ErrorCode::internal, "stub");
}
bool EnrolmentStore::open_for(const std::string&, std::uint64_t) const { return false; }
EnrolResult EnrolmentStore::consume(const std::string&, const std::string&, std::uint64_t) {
    return EnrolResult::invalid;
}
std::size_t EnrolmentStore::size() const { return 0; }
Error EnrolmentStore::save_locked() { return Error(ErrorCode::internal, "stub"); }
PeerStore::PeerStore(std::wstring path, std::string reader_sid)
    : path_(std::move(path)), reader_sid_(std::move(reader_sid)) {}
Error PeerStore::load() { return Error(ErrorCode::internal, "stub"); }
bool PeerStore::contains(const std::string&, const std::string&) const { return false; }
Error PeerStore::add(const AuthorisedPeer&) { return Error(ErrorCode::internal, "stub"); }
Error PeerStore::remove(const std::string&) { return Error(ErrorCode::internal, "stub"); }
std::vector<AuthorisedPeer> PeerStore::list() const { return std::vector<AuthorisedPeer>(); }
Error PeerStore::save_locked() { return Error(ErrorCode::internal, "stub"); }
NodeAuthority::NodeAuthority(PeerStore& peers, EnrolmentStore& enrolments,
                             RefusedHandler on_refused)
    : peers_(peers), enrolments_(enrolments), on_refused_(std::move(on_refused)) {}
bool NodeAuthority::authorised(const std::string&, const std::string&) { return false; }
bool NodeAuthority::enrolment_open(const std::string&) { return false; }
EnrolResult NodeAuthority::enrol(const std::string&, const std::string&, const std::string&,
                                 const std::string&) {
    return EnrolResult::invalid;
}
void NodeAuthority::enrolled_with(const std::string&, const std::string&, const std::string&) {}
void NodeAuthority::refused(const std::string&, const std::string&, const std::string&) {}

}  // namespace security
}  // namespace spancom
