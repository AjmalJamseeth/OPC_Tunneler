// Licence (M-14, WP-5.1; ADR-0044).
#include "licence/licence.h"

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

#include "core/config_store.h"
#include "core/json.h"
#include "core/log.h"
#include "psa/crypto.h"
#include "security/crypto.h"

namespace spancom {
namespace licence {

namespace {

const char* const kRunsTrial = "the service runs a 2 h trial session from each start";

bool is_hex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return c - 'A' + 10;
}

std::string to_hex(const std::uint8_t* p, std::size_t n) {
    static const char digits[] = "0123456789abcdef";
    std::string s;
    s.reserve(n * 2);
    for (std::size_t i = 0; i < n; ++i) {
        s += digits[p[i] >> 4];
        s += digits[p[i] & 0x0F];
    }
    return s;
}

// Exactly size bytes from 2*size hex digits.
bool from_hex(const std::string& s, std::size_t size, std::vector<std::uint8_t>* out) {
    if (s.size() != size * 2) return false;
    out->assign(size, 0);
    for (std::size_t i = 0; i < size; ++i) {
        if (!is_hex(s[2 * i]) || !is_hex(s[2 * i + 1])) return false;
        (*out)[i] = static_cast<std::uint8_t>(hex_value(s[2 * i]) * 16 + hex_value(s[2 * i + 1]));
    }
    return true;
}

std::string trim(const std::string& s) {
    std::size_t b = 0;
    std::size_t e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t')) ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t')) --e;
    return s.substr(b, e - b);
}

std::string upper(std::string s) {
    for (char& c : s) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    return s;
}

std::vector<std::string> split_commas(const std::string& s) {
    std::vector<std::string> out;
    std::size_t pos = 0;
    while (pos <= s.size()) {
        std::size_t end = s.find(',', pos);
        if (end == std::string::npos) end = s.size();
        const std::string part = trim(s.substr(pos, end - pos));
        if (!part.empty()) out.push_back(part);
        pos = end + 1;
    }
    return out;
}

// Windows line ends read as plain ones (ADR-0044 point 1).
std::string plain_line_ends(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r' && (i + 1 == text.size() || text[i + 1] == '\n')) continue;
        out += text[i];
    }
    return out;
}

// Days since 1970-01-01 (proleptic Gregorian calendar).
long days_from_civil(int y, int m, int d) {
    y -= m <= 2 ? 1 : 0;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const int yoe = y - era * 400;
    const int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return static_cast<long>(era) * 146097L + doe - 719468L;
}

bool parse_date(const std::string& s, int* y, int* m, int* d) {
    if (s.size() != 10 || s[4] != '-' || s[7] != '-') return false;
    for (std::size_t i : {0u, 1u, 2u, 3u, 5u, 6u, 8u, 9u}) {
        if (s[i] < '0' || s[i] > '9') return false;
    }
    *y = std::atoi(s.substr(0, 4).c_str());
    *m = std::atoi(s.substr(5, 2).c_str());
    *d = std::atoi(s.substr(8, 2).c_str());
    if (*y < 2000 || *m < 1 || *m > 12 || *d < 1) return false;
    static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = (*y % 4 == 0 && *y % 100 != 0) || *y % 400 == 0;
    return *d <= days[*m - 1] + (*m == 2 && leap ? 1 : 0);
}

bool is_date(const std::string& s) {
    int y = 0, m = 0, d = 0;
    return parse_date(s, &y, &m, &d);
}

// A PSA key, destroyed with the object.
class KeyHandle {
public:
    KeyHandle() : id_(MBEDTLS_SVC_KEY_ID_INIT) {}
    ~KeyHandle() { psa_destroy_key(id_); }  // a null key is no error
    KeyHandle(const KeyHandle&) = delete;
    KeyHandle& operator=(const KeyHandle&) = delete;
    mbedtls_svc_key_id_t* out() { return &id_; }
    mbedtls_svc_key_id_t get() const { return id_; }

private:
    mbedtls_svc_key_id_t id_;
};

const psa_algorithm_t kAlg = PSA_ALG_ECDSA(PSA_ALG_SHA_256);

struct Name {
    const char* text;
    std::uint32_t flag;
};
const Name kFeatures[] = {{"DA", kDA},         {"HDA", kHDA},        {"AE", kAE},
                          {"REDUNDANCY", kRedundancy}, {"ONE-WAY", kOneWay}, {"UA", kUA}};

Error refused(const std::string& why) { return Error(ErrorCode::validation_error, why); }

}  // namespace

bool Licence::lists(const std::string& fingerprint) const {
    const std::string fp = security::normalise_fingerprint(fingerprint);
    if (fp.empty()) return false;
    for (const std::string& n : nodes) {
        if (n == fp) return true;
    }
    return false;
}

std::string feature_text(std::uint32_t features) {
    std::string s;
    for (const Name& n : kFeatures) {
        if ((features & n.flag) != 0) {
            if (!s.empty()) s += ", ";
            s += n.text;
        }
    }
    return s.empty() ? std::string("none") : s;
}

std::uint32_t parse_features(const std::string& list, std::vector<std::string>* unknown) {
    std::uint32_t flags = 0;
    for (const std::string& part : split_commas(list)) {
        const std::string u = upper(part);
        if (u == "NONE") continue;
        bool known = false;
        for (const Name& n : kFeatures) {
            if (u == n.text) {
                flags |= n.flag;
                known = true;
            }
        }
        if (!known && unknown != nullptr) unknown->push_back(part);
    }
    return flags;
}

Result<Licence> read(const std::string& text_in, const std::string& public_key_hex) {
    if (text_in.empty()) return refused("the licence file is empty");
    if (text_in.size() > kMaxFileBytes) {
        return refused("the file is larger than 16 KiB: it is not a SpanCOM licence");
    }
    std::string text = plain_line_ends(text_in);
    if (text.empty()) return refused("the licence file is empty");
    if (text.back() != '\n') text += '\n';
    // The lines, with where each starts.
    std::vector<std::string> lines;
    std::vector<std::size_t> starts;
    for (std::size_t pos = 0; pos < text.size();) {
        const std::size_t end = text.find('\n', pos);
        starts.push_back(pos);
        lines.push_back(text.substr(pos, end - pos));
        pos = end + 1;
        if (lines.size() > kMaxLines) return refused("the file has more than 64 lines: it is not a SpanCOM licence");
    }
    if (lines[0] != kTitle) {
        return refused(std::string("the first line is not \"") + kTitle + "\": it is not a SpanCOM licence file");
    }
    std::size_t sig_line = 0;
    for (std::size_t i = 1; i < lines.size(); ++i) {
        if (lines[i].compare(0, 10, "signature:") == 0) {
            sig_line = i;
            break;
        }
    }
    if (sig_line == 0) return refused("there is no signature line: the file is incomplete");
    for (std::size_t i = sig_line + 1; i < lines.size(); ++i) {
        if (!trim(lines[i]).empty()) {
            return refused("line " + std::to_string(i + 1) + " comes after the signature, which does not cover it");
        }
    }
    std::vector<std::uint8_t> sig;
    if (!from_hex(trim(lines[sig_line].substr(10)), 64, &sig)) {
        return refused("the signature is not 128 hexadecimal digits");
    }
    // The signature, before anything in the file is believed.
    std::vector<std::uint8_t> pub;
    if (!from_hex(public_key_hex, 65, &pub) || pub[0] != 0x04) {
        return refused("the public key this build trusts is not valid (130 hexadecimal digits expected)");
    }
    {
        psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
        psa_set_key_type(&attr, PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1));
        psa_set_key_bits(&attr, 256);
        psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_VERIFY_MESSAGE);
        psa_set_key_algorithm(&attr, kAlg);
        KeyHandle key;
        if (psa_import_key(&attr, pub.data(), pub.size(), key.out()) != PSA_SUCCESS) {
            return refused("the public key this build trusts is not valid (not a point on the P-256 curve)");
        }
        const std::size_t body_size = starts[sig_line];
        if (psa_verify_message(key.get(), kAlg, reinterpret_cast<const std::uint8_t*>(text.data()), body_size,
                               sig.data(), sig.size()) != PSA_SUCCESS) {
            return refused(
                "the signature does not match: the file was changed after it was signed, or it was signed with "
                "another key");
        }
    }
    // The fields.
    std::vector<std::pair<std::string, std::string>> fields;
    for (std::size_t i = 1; i < sig_line; ++i) {
        if (trim(lines[i]).empty()) continue;
        const std::size_t colon = lines[i].find(':');
        if (colon == std::string::npos || colon == 0) {
            return refused("line " + std::to_string(i + 1) + " is not \"name: value\"");
        }
        const std::string name = trim(lines[i].substr(0, colon));
        for (const auto& f : fields) {
            if (f.first == name) {
                return refused("line " + std::to_string(i + 1) + ": \"" + name + "\" appears twice");
            }
        }
        fields.push_back(std::make_pair(name, trim(lines[i].substr(colon + 1))));
    }
    std::string value[7];
    const char* const required[7] = {"format", "id", "licensee", "features", "nodes", "issued", "expires"};
    for (int r = 0; r < 7; ++r) {
        bool found = false;
        for (const auto& f : fields) {
            if (f.first == required[r]) {
                value[r] = f.second;
                found = true;
            }
        }
        if (!found) return refused(std::string("\"") + required[r] + "\" is missing");
    }
    if (value[0] != "1") {
        const int n = std::atoi(value[0].c_str());
        if (n > 1) {
            return refused("this licence uses format " + value[0] +
                           ", newer than this product understands: update the product");
        }
        return refused("format: \"" + value[0] + "\" is not 1");
    }
    Licence l;
    l.id = value[1];
    l.licensee = value[2];
    if (l.id.empty()) return refused("\"id\" is empty");
    if (l.licensee.empty()) return refused("\"licensee\" is empty");
    l.features = parse_features(value[3], &l.unknown_features);
    const std::vector<std::string> nodes = split_commas(value[4]);
    if (nodes.empty()) return refused("nodes: none listed");
    if (nodes.size() > kMaxNodes) return refused("nodes: more than 64 nodes");
    for (const std::string& n : nodes) {
        const std::string fp = security::normalise_fingerprint(n);
        if (fp.empty()) return refused("nodes: \"" + n + "\" is not a fingerprint (64 hexadecimal digits)");
        l.nodes.push_back(fp);
    }
    if (!is_date(value[5])) return refused("issued: \"" + value[5] + "\" is not a date (YYYY-MM-DD)");
    l.issued = value[5];
    if (value[6] != "never") {
        if (!is_date(value[6])) return refused("expires: \"" + value[6] + "\" is not a date (YYYY-MM-DD) or never");
        l.expires = value[6];
    }
    return l;
}

std::string refusal(const Licence& l, const std::string& today, const std::string& node_fingerprint) {
    if (!l.lists(node_fingerprint)) {
        return "this licence is for other nodes (this node's fingerprint " + node_fingerprint + " is not listed)";
    }
    if (!l.expires.empty() && today > l.expires) return "the licence expired on " + l.expires;
    return std::string();
}

int days_between(const std::string& a, const std::string& b) {
    int ya = 0, ma = 0, da = 0, yb = 0, mb = 0, db = 0;
    if (!parse_date(a, &ya, &ma, &da) || !parse_date(b, &yb, &mb, &db)) return 0;
    return static_cast<int>(days_from_civil(yb, mb, db) - days_from_civil(ya, ma, da));
}

std::string today_utc() {
    SYSTEMTIME st;
    GetSystemTime(&st);
    char buf[16];
    std::snprintf(buf, sizeof buf, "%04u-%02u-%02u", st.wYear, st.wMonth, st.wDay);
    return buf;
}

std::string product_public_key() { return SPANCOM_LICENCE_PUBLIC_KEY; }

bool product_key_is_test_key() {
    return std::strcmp(SPANCOM_LICENCE_PUBLIC_KEY, SPANCOM_LICENCE_TEST_PUBLIC_KEY) == 0;
}

Result<std::string> certificate_fingerprint(const std::wstring& path) {
    Result<std::string> der = config::read_file(path, 16u * 1024u);
    if (!der.ok()) return der.error();
    if (der.value().empty()) return Error(ErrorCode::validation_error, "the certificate file is empty");
    const std::string fp =
        security::sha256_hex(reinterpret_cast<const std::uint8_t*>(der.value().data()), der.value().size());
    if (fp.empty()) return Error(ErrorCode::internal, "the fingerprint cannot be computed");
    return fp;
}

Result<KeyPair> generate_key() {
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attr, 256);
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_EXPORT | PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&attr, kAlg);
    KeyHandle key;
    psa_status_t st = psa_generate_key(&attr, key.out());
    if (st != PSA_SUCCESS) {
        return Error(ErrorCode::internal, "key generation failed (PSA status " + std::to_string(st) + ")");
    }
    std::uint8_t priv[32];
    std::uint8_t pub[65];
    std::size_t n = 0;
    std::size_t m = 0;
    st = psa_export_key(key.get(), priv, sizeof priv, &n);
    if (st == PSA_SUCCESS) st = psa_export_public_key(key.get(), pub, sizeof pub, &m);
    if (st != PSA_SUCCESS || n != sizeof priv || m != sizeof pub) {
        SecureZeroMemory(priv, sizeof priv);
        return Error(ErrorCode::internal, "the key cannot be exported (PSA status " + std::to_string(st) + ")");
    }
    KeyPair k;
    k.private_hex = to_hex(priv, sizeof priv);
    k.public_hex = to_hex(pub, sizeof pub);
    SecureZeroMemory(priv, sizeof priv);
    return k;
}

std::string body_text(const Licence& l) {
    std::string features = l.features == 0 && !l.unknown_features.empty() ? std::string() : feature_text(l.features);
    for (const std::string& u : l.unknown_features) features += (features.empty() ? "" : ", ") + u;
    std::string nodes;
    for (const std::string& n : l.nodes) nodes += (nodes.empty() ? "" : ", ") + n;
    return std::string(kTitle) + "\nformat: 1\nid: " + l.id + "\nlicensee: " + l.licensee + "\nfeatures: " + features +
           "\nnodes: " + nodes + "\nissued: " + l.issued + "\nexpires: " + (l.expires.empty() ? "never" : l.expires) +
           "\n";
}

Result<std::string> sign(const std::string& body_in, const std::string& private_key_hex) {
    std::string body = plain_line_ends(body_in);
    if (body.empty() || body.back() != '\n') body += '\n';
    std::vector<std::uint8_t> priv;
    if (!from_hex(private_key_hex, 32, &priv)) {
        return Error(ErrorCode::invalid_argument, "the private key is not 64 hexadecimal digits");
    }
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attr, 256);
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&attr, kAlg);
    KeyHandle key;
    psa_status_t st = psa_import_key(&attr, priv.data(), priv.size(), key.out());
    SecureZeroMemory(priv.data(), priv.size());
    if (st != PSA_SUCCESS) {
        return Error(ErrorCode::invalid_argument, "the private key is not valid (PSA status " + std::to_string(st) + ")");
    }
    std::uint8_t sig[64];
    std::size_t n = 0;
    st = psa_sign_message(key.get(), kAlg, reinterpret_cast<const std::uint8_t*>(body.data()), body.size(), sig,
                          sizeof sig, &n);
    if (st != PSA_SUCCESS || n != sizeof sig) {
        return Error(ErrorCode::internal, "signing failed (PSA status " + std::to_string(st) + ")");
    }
    return body + "signature: " + to_hex(sig, sizeof sig) + "\n";
}

NodeLicence check_node(const std::wstring& licence_path, const std::string& node_fingerprint,
                       const std::string& today, const std::string& public_key_hex) {
    NodeLicence n;
    n.test_key = product_key_is_test_key();
    if (GetFileAttributesW(licence_path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        n.problem = "no licence file";
        return n;
    }
    n.present = true;
    Result<std::string> text = config::read_file(licence_path, kMaxFileBytes + 1);
    if (!text.ok()) {
        n.problem = text.error().code() == ErrorCode::too_large
                        ? std::string("the file is larger than 16 KiB: it is not a SpanCOM licence")
                        : "the licence file cannot be read: " + text.error().to_string();
        return n;
    }
    Result<Licence> l = read(text.value(), public_key_hex);
    if (!l.ok()) {
        n.problem = l.error().message();
        return n;
    }
    n.licence = l.value();
    n.problem = refusal(n.licence, today, node_fingerprint);
    n.valid = n.problem.empty();
    if (n.valid && !n.licence.expires.empty()) n.days_left = days_between(today, n.licence.expires);
    return n;
}

bool link_covered(const NodeLicence& n, const std::vector<std::string>& peer_fingerprints) {
    if (!n.valid) return false;
    for (const std::string& p : peer_fingerprints) {
        if (!p.empty() && n.licence.lists(p)) return true;
    }
    return false;
}

std::uint32_t features_in_force(const NodeLicence& n, bool trial_ended) {
    if (n.valid) return n.licence.features;
    return trial_ended ? 0u : kAllFeatures;
}

std::string duration_text(std::uint64_t ms) {
    const std::uint64_t s = ms / 1000;
    if (s < 60) return std::to_string(s) + " s";
    const std::uint64_t minutes = s / 60;
    const std::uint64_t h = minutes / 60;
    const std::uint64_t m = minutes % 60;
    std::string out;
    if (h > 0) out = std::to_string(h) + " h";
    if (m > 0) out += (out.empty() ? "" : " ") + std::to_string(m) + " min";
    return out;
}

std::string link_state_text(const NodeLicence& n, bool covered, const Trial& trial, std::uint64_t now_ms) {
    if (n.valid && covered) {
        return "licensed to " + n.licence.licensee + " (" + feature_text(n.licence.features) + "), " +
               (n.licence.expires.empty() ? std::string("no expiry") : "until " + n.licence.expires);
    }
    if (trial.ended(now_ms)) return "trial ended";
    return "trial: " + duration_text(trial.left_ms(now_ms)) + " left" +
           (n.valid ? " (the licence does not list this link's peer)" : "");
}

std::string trial_ended_message(const Trial& trial) {
    return "The trial session ended after " + duration_text(trial.length_ms()) +
           ": this link is not covered by a licence. Load a licence (spancom licence load <file>) and restart the "
           "service, or restart the service for a new trial session.";
}

std::vector<std::string> show_lines(const NodeLicence& n) {
    std::vector<std::string> out;
    if (n.valid) {
        out.push_back("Licence:    valid");
    } else if (!n.present) {
        out.push_back(std::string("Licence:    no licence installed: ") + kRunsTrial);
    } else {
        out.push_back("Licence:    refused: " + n.problem + "; " + kRunsTrial);
    }
    const Licence& l = n.licence;
    if (!l.id.empty()) {
        out.push_back("Licensee:   " + l.licensee);
        out.push_back("Id:         " + l.id);
        std::string f = feature_text(l.features);
        if (!l.unknown_features.empty()) {
            std::string u;
            for (const std::string& x : l.unknown_features) u += (u.empty() ? "" : ", ") + x;
            f += " (not known to this version, ignored: " + u + ")";
        }
        out.push_back("Features:   " + f);
        std::string nodes;
        for (const std::string& x : l.nodes) nodes += (nodes.empty() ? "" : ", ") + x;
        out.push_back("Nodes:      " + nodes);
        out.push_back("Issued:     " + l.issued);
        std::string exp = l.expires.empty() ? std::string("never") : l.expires;
        if (n.valid && n.days_left >= 0 && n.days_left <= kWarnDays) {
            exp += " (expires in " + std::to_string(n.days_left) + " days: order a new licence)";
        }
        out.push_back("Expires:    " + exp);
    }
    if (n.test_key) out.push_back(std::string("Warning:    ") + kTestKeyWarning);
    return out;
}

namespace {

// The running service's licence object from data\status.json, when the file
// is fresh; null otherwise.
bool service_licence(const std::wstring& root, json::Value* out) {
    Result<std::string> text = config::read_file(root + L"\\data\\status.json", 4u * 1024u * 1024u);
    json::Value doc;
    json::ParseError pe;
    if (!text.ok() || !json::parse(text.value(), &doc, &pe) || !doc.is_object()) return false;
    const json::Value* state = doc.find("state");
    const json::Value* at = doc.find("written_utc");
    const json::Value* lic = doc.find("licence");
    if (state == nullptr || !state->is_string() || state->as_string() != "running" || at == nullptr ||
        !at->is_integer() || lic == nullptr || !lic->is_object()) {
        return false;
    }
    const std::uint64_t stale = 10ull * 1000ull * 10000ull;  // 10 s in 100 ns units
    if (static_cast<std::uint64_t>(at->as_integer()) + stale < current_time_utc()) return false;
    *out = *lic;
    return true;
}

std::string text_field(const json::Value& v, const char* name) {
    const json::Value* f = v.find(name);
    return f != nullptr && f->is_string() ? f->as_string() : std::string();
}

std::int64_t int_field(const json::Value& v, const char* name) {
    const json::Value* f = v.find(name);
    return f != nullptr && f->is_integer() ? f->as_integer() : 0;
}

const char* const kEnded =
    "trial ended: links no licence covers are stopped; load a licence and restart the service";

NodeLicence node_view(const std::wstring& root, std::string* fingerprint) {
    Result<std::string> fp = certificate_fingerprint(root + L"\\identity\\node.crt");
    *fingerprint = fp.ok() ? fp.value() : std::string();
    return check_node(root + L"\\licence.lic", *fingerprint, today_utc(), product_public_key());
}

std::string licensed_text(const Licence& l) {
    return "licensed to " + l.licensee + " (" + feature_text(l.features) + "), " +
           (l.expires.empty() ? std::string("no expiry") : "until " + l.expires);
}

}  // namespace

std::vector<std::string> report_lines(const std::wstring& root) {
    std::string fp;
    const NodeLicence n = node_view(root, &fp);
    std::vector<std::string> out = show_lines(n);
    out.push_back("This node:  " + (fp.empty() ? std::string("no identity yet (the service makes it at its first start)")
                                               : fp + " (give this fingerprint when ordering a licence)"));
    json::Value lic;
    if (!service_licence(root, &lic)) {
        out.push_back("Service:    not running");
    } else {
        const std::string state = text_field(lic, "state");
        if (state == "licensed") {
            out.push_back("Service:    running; the licence is in force");
        } else if (state == "trial ended") {
            out.push_back(std::string("Service:    running; ") + kEnded);
        } else {
            out.push_back("Service:    running; trial: " +
                          duration_text(static_cast<std::uint64_t>(int_field(lic, "trial_left_s")) * 1000u) +
                          " left");
        }
    }
    return out;
}

std::string summary_text(const std::wstring& root) {
    json::Value lic;
    if (service_licence(root, &lic)) {
        const std::string state = text_field(lic, "state");
        if (state == "licensed") {
            const std::string exp = text_field(lic, "expires");
            return "licensed to " + text_field(lic, "licensee") + " (" + text_field(lic, "features") + "), " +
                   (exp == "never" ? std::string("no expiry") : "until " + exp);
        }
        if (state == "trial ended") return kEnded;
        const std::string problem = text_field(lic, "problem");
        return "trial: " + duration_text(static_cast<std::uint64_t>(int_field(lic, "trial_left_s")) * 1000u) +
               " left" + (problem.empty() ? std::string() : " (" + problem + ")");
    }
    std::string fp;
    const NodeLicence n = node_view(root, &fp);
    if (n.valid) return licensed_text(n.licence);
    return (n.present ? "refused: " + n.problem : std::string("no licence")) + "; " + kRunsTrial;
}

}  // namespace licence
}  // namespace spancom
