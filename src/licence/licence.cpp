// Licence (M-14, WP-5.1). Sub-task 2: empty functions, so that the tests
// written first fail.
#include "licence/licence.h"

namespace spancom {
namespace licence {

bool Licence::lists(const std::string&) const { return false; }
std::string feature_text(std::uint32_t) { return std::string(); }
std::uint32_t parse_features(const std::string&, std::vector<std::string>*) { return 0; }
Result<Licence> read(const std::string&, const std::string&) {
    return Error(ErrorCode::internal, "not written yet");
}
std::string refusal(const Licence&, const std::string&, const std::string&) { return "not written yet"; }
int days_between(const std::string&, const std::string&) { return 0; }
std::string today_utc() { return std::string(); }
std::string product_public_key() { return SPANCOM_LICENCE_PUBLIC_KEY; }
bool product_key_is_test_key() { return false; }
Result<std::string> certificate_fingerprint(const std::wstring&) {
    return Error(ErrorCode::internal, "not written yet");
}
Result<KeyPair> generate_key() { return Error(ErrorCode::internal, "not written yet"); }
std::string body_text(const Licence&) { return std::string(); }
Result<std::string> sign(const std::string&, const std::string&) {
    return Error(ErrorCode::internal, "not written yet");
}
NodeLicence check_node(const std::wstring&, const std::string&, const std::string&, const std::string&) {
    return NodeLicence();
}
bool link_covered(const NodeLicence&, const std::vector<std::string>&) { return false; }
std::uint32_t features_in_force(const NodeLicence&, bool) { return 0; }
std::string duration_text(std::uint64_t) { return std::string(); }
std::string link_state_text(const NodeLicence&, bool, const Trial&, std::uint64_t) { return std::string(); }
std::string trial_ended_message(const Trial&) { return std::string(); }
std::vector<std::string> show_lines(const NodeLicence&) { return std::vector<std::string>(); }

}  // namespace licence
}  // namespace spancom
