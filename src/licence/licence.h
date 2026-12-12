// Licence (M-14, WP-5.1; LIC-001..003; ADR-0044): the offline signed licence
// file, its feature flags, and the trial session.
//
// The file is text, one "name: value" per line after a fixed title line; the
// last line is "signature: <128 hex digits>", ECDSA P-256 with SHA-256 over
// every byte before it (Windows line ends read as plain ones). The product
// holds only the public key; nothing is checked over the network.
//
// The program must hold a security::CryptoScope while these functions run.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/error.h"

namespace spancom {
namespace licence {

// Feature groups (LIC-003). Only DA exists in Release 1.
enum Feature : std::uint32_t {
    kDA = 1u,
    kHDA = 2u,
    kAE = 4u,
    kRedundancy = 8u,
    kOneWay = 16u,
    kUA = 32u,
};
const std::uint32_t kAllFeatures = 63u;

const std::size_t kMaxFileBytes = 16u * 1024u;
const std::size_t kMaxLines = 64;
const std::size_t kMaxNodes = 64;
const char* const kTitle = "SpanCOM OPC Tunneler licence";

// The trial session (LIC-002): from the service start, every feature.
const std::uint64_t kTrialMs = 2ull * 3600ull * 1000ull;
// A licence expiring within this many days is warned about (ADR-0044, 7).
const int kWarnDays = 30;

struct Licence {
    std::string id;
    std::string licensee;
    std::uint32_t features = 0;
    std::vector<std::string> unknown_features;  // shown, ignored
    std::vector<std::string> nodes;             // 64 lower-case hex digits each
    std::string issued;                         // YYYY-MM-DD
    std::string expires;                        // YYYY-MM-DD; empty: never

    bool lists(const std::string& fingerprint) const;
};

// "DA, HDA"; "none" for 0.
std::string feature_text(std::uint32_t features);
// "DA, hda,UA" -> the flags; names not known are added to unknown (case is
// kept; empty entries are skipped).
std::uint32_t parse_features(const std::string& list, std::vector<std::string>* unknown);

// Reads a licence file's text and checks its signature with the public key
// (130 hex digits: the uncompressed P-256 point). The error's message is the
// reason, for a person: "the signature does not match: ...".
Result<Licence> read(const std::string& text, const std::string& public_key_hex);

// Whether a licence that read well is in force on this node today
// (YYYY-MM-DD): empty when it is, otherwise the reason ("the licence expired
// on 2026-11-30", "this licence is for other nodes ...").
std::string refusal(const Licence& l, const std::string& today, const std::string& node_fingerprint);

// Days from a to b (YYYY-MM-DD each); 0 if either is not a date.
int days_between(const std::string& a, const std::string& b);
// Today's date in UTC, YYYY-MM-DD.
std::string today_utc();

// The public key this build trusts (SPANCOM_LICENCE_PUBLIC_KEY), and whether
// it is the test key (ADR-0044, 4).
std::string product_public_key();
bool product_key_is_test_key();
const char* const kTestKeyWarning = "test licence key: not for release";

// The SHA-256 fingerprint of a node certificate file (identity\node.crt).
Result<std::string> certificate_fingerprint(const std::wstring& path);

// ---------------------------------------------------------------- signing
// For the signing tool and the tests only; a node never signs.

struct KeyPair {
    std::string private_hex;  // 64 hex digits
    std::string public_hex;   // 130 hex digits
};
Result<KeyPair> generate_key();
// The lines of a licence without the signature line, ending in a line end.
std::string body_text(const Licence& l);
// The complete file: the body (line ends made plain) and its signature line.
Result<std::string> sign(const std::string& body, const std::string& private_key_hex);

// ---------------------------------------------------------------- the node

// The licence in force on a node, as the host and the command line see it.
struct NodeLicence {
    bool present = false;  // a licence.lic exists
    bool valid = false;    // it is in force on this node
    Licence licence;       // when valid (and, as far as it read, when not)
    std::string problem;   // why not valid; empty when valid or absent
    bool test_key = false; // the build trusts the test key
    int days_left = -1;    // to the expiry; -1: never expires or not valid
};
NodeLicence check_node(const std::wstring& licence_path, const std::string& node_fingerprint,
                       const std::string& today, const std::string& public_key_hex);

// The trial clock of one service run.
class Trial {
public:
    Trial(std::uint64_t started_ms, std::uint64_t length_ms) : started_(started_ms), length_(length_ms) {}
    bool ended(std::uint64_t now_ms) const { return now_ms - started_ >= length_; }
    std::uint64_t left_ms(std::uint64_t now_ms) const {
        return ended(now_ms) ? 0 : length_ - (now_ms - started_);
    }
    std::uint64_t length_ms() const { return length_; }

private:
    std::uint64_t started_;
    std::uint64_t length_;
};

// A link is covered when the node's licence is valid and lists the peer
// (one licence per tunnel pair, ADR-0044 point 2). peer_fingerprints: the
// link's current peer, or its authorised peers while it is down.
bool link_covered(const NodeLicence& n, const std::vector<std::string>& peer_fingerprints);

// The features in force: the licence's when valid; every feature while the
// trial runs; none after it.
std::uint32_t features_in_force(const NodeLicence& n, bool trial_ended);

// "2 h", "1 h 59 min", "45 s".
std::string duration_text(std::uint64_t ms);

// What a link's status and the LicenceState item say:
//   "licensed to <licensee> (DA), until 2027-12-31"
//   "trial: 1 h 59 min left"
//   "trial ended"
std::string link_state_text(const NodeLicence& n, bool covered, const Trial& trial, std::uint64_t now_ms);

// The message of a link stopped at the end of the trial (TC-602).
std::string trial_ended_message(const Trial& trial);

// The lines of "spancom licence show" (and the tool's Licence tab).
std::vector<std::string> show_lines(const NodeLicence& n);

// ------------------------------------------------- a data folder's view
// For the command line, the tool and the support bundle: the licence in
// root\licence.lic as this node checks it (its fingerprint from
// identity\node.crt), and what the running service says in
// data\status.json when that is fresh (written in the last 10 s).

// show_lines, then "This node: <fingerprint>" and "Service: ...".
std::vector<std::string> report_lines(const std::wstring& root);
// One line for the overview: "licensed to X (DA), until D", "trial: 1 h
// left", "trial ended: ...", "no licence: ...".
std::string summary_text(const std::wstring& root);

}  // namespace licence
}  // namespace spancom
