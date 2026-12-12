#include "security/pairing.h"

#include <windows.h>

#include <cstdio>

#include "core/json.h"
#include "core/net_address.h"
#include "security/crypto.h"
#include "security/secret_store.h"

namespace spancom {
namespace security {

namespace {

const std::uint64_t kPurgeAfterExpiry = 24ull * 3600ull * 1000ull * kHundredNsPerMs;

int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// 64 hexadecimal digits to 32 bytes; false if the text is not that.
bool token_bytes(const std::string& hex, std::string* out) {
    if (hex.size() != 2 * kTokenBytes) {
        return false;
    }
    std::string bytes;
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        const int hi = hex_value(hex[i]);
        const int lo = hex_value(hex[i + 1]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        bytes += static_cast<char>((hi << 4) | lo);
    }
    *out = bytes;
    return true;
}

std::string to_hex(const std::uint8_t* p, std::size_t n) {
    static const char digits[] = "0123456789abcdef";
    std::string s;
    for (std::size_t i = 0; i < n; ++i) {
        s += digits[p[i] >> 4];
        s += digits[p[i] & 15];
    }
    return s;
}

// Compares two strings of equal length in time that does not depend on where
// they differ.
bool constant_time_equal(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) {
        return false;
    }
    unsigned char diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        diff = static_cast<unsigned char>(diff | (a[i] ^ b[i]));
    }
    return diff == 0;
}

std::string iso_utc(std::uint64_t filetime) {
    FILETIME ft;
    ft.dwLowDateTime = static_cast<DWORD>(filetime & 0xFFFFFFFFu);
    ft.dwHighDateTime = static_cast<DWORD>(filetime >> 32);
    SYSTEMTIME st = {};
    FileTimeToSystemTime(&ft, &st);
    char buf[32];
    std::snprintf(buf, sizeof buf, "%04u-%02u-%02uT%02u:%02u:%02uZ", st.wYear, st.wMonth, st.wDay,
                  st.wHour, st.wMinute, st.wSecond);
    return buf;
}

bool parse_iso_utc(const std::string& s, std::uint64_t* out) {
    // Exactly "YYYY-MM-DDTHH:MM:SSZ".
    static const char kShape[] = "dddd-dd-ddTdd:dd:ddZ";
    if (s.size() != 20) {
        return false;
    }
    for (std::size_t i = 0; i < 20; ++i) {
        const bool ok = kShape[i] == 'd' ? (s[i] >= '0' && s[i] <= '9') : s[i] == kShape[i];
        if (!ok) {
            return false;
        }
    }
    auto num = [&s](std::size_t pos, std::size_t len) {
        unsigned v = 0;
        for (std::size_t i = pos; i < pos + len; ++i) {
            v = v * 10 + static_cast<unsigned>(s[i] - '0');
        }
        return v;
    };
    const unsigned y = num(0, 4), mo = num(5, 2), d = num(8, 2);
    const unsigned h = num(11, 2), mi = num(14, 2), se = num(17, 2);
    SYSTEMTIME st = {};
    st.wYear = static_cast<WORD>(y);
    st.wMonth = static_cast<WORD>(mo);
    st.wDay = static_cast<WORD>(d);
    st.wHour = static_cast<WORD>(h);
    st.wMinute = static_cast<WORD>(mi);
    st.wSecond = static_cast<WORD>(se);
    FILETIME ft;
    if (!SystemTimeToFileTime(&st, &ft)) {
        return false;
    }
    *out = (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    return true;
}

bool link_name_ok(const std::string& s) {
    if (s.empty() || s.size() > 64) {
        return false;
    }
    for (char c : s) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

// Reads a whole protected store file as JSON; a missing file is "absent".
Error read_store(const std::wstring& path, json::Value* doc, bool* absent) {
    *absent = false;
    Result<std::string> text = read_secret_file(path);
    if (!text.ok()) {
        if (text.error().code() == ErrorCode::not_found) {
            *absent = true;
            return Error::success();
        }
        return text.error();
    }
    json::ParseError pe;
    if (!json::parse(text.value(), doc, &pe) || !doc->is_array()) {
        return Error(ErrorCode::validation_error, "the store file is damaged");
    }
    return Error::success();
}

const json::Value* field(const json::Value& o, const char* key, json::Type type) {
    const json::Value* v = o.find(key);
    return (v != nullptr && v->type() == type) ? v : nullptr;
}

}  // namespace

std::string format_utc(std::uint64_t filetime) {
    std::string s = iso_utc(filetime);  // YYYY-MM-DDTHH:MM:SSZ
    s[10] = ' ';
    s.pop_back();
    return s + " UTC";
}

std::string write_pairing_file(const PairingFile& f) {
    json::Value o = json::Value::make_object();
    o.set("spancom_pairing", json::Value::make_integer(f.version));
    o.set("node", json::Value::make_string(f.node_name));
    o.set("link", json::Value::make_string(f.link));
    o.set("address", json::Value::make_string(f.address));
    o.set("port", json::Value::make_integer(f.port));
    o.set("fingerprint", json::Value::make_string(f.fingerprint));
    o.set("token", json::Value::make_string(f.token));
    o.set("expires", json::Value::make_string(iso_utc(f.expires_utc)));
    return json::write(o);
}

bool read_pairing_file(const std::string& text, std::uint64_t now_utc, PairingFile* out,
                       std::string* reason) {
    if (text.size() > kMaxPairingFileBytes) {
        *reason = "not a SpanCOM pairing file (too large)";
        return false;
    }
    json::Value doc;
    json::ParseError pe;
    if (!json::parse(text, &doc, &pe)) {
        *reason = "not valid JSON: line " + std::to_string(pe.line) + ", column " +
                  std::to_string(pe.column) + ": " + pe.reason;
        return false;
    }
    const json::Value* version = doc.is_object() ? doc.find("spancom_pairing") : nullptr;
    if (version == nullptr || !version->is_integer()) {
        *reason = "not a SpanCOM pairing file";
        return false;
    }
    if (version->as_integer() != 1) {
        *reason = version->as_integer() > 1
                      ? "the pairing file was written by a newer version of the product"
                      : "not a SpanCOM pairing file (unknown version)";
        return false;
    }
    for (const json::Member& m : doc.members()) {
        static const char* const known[] = {"spancom_pairing", "node", "link", "address",
                                            "port", "fingerprint", "token", "expires"};
        bool ok = false;
        for (const char* k : known) {
            ok = ok || m.first == k;
        }
        if (!ok) {
            *reason = "unknown key \"" + m.first + "\" in the pairing file";
            return false;
        }
    }
    PairingFile f;
    const json::Value* node = field(doc, "node", json::Type::string);
    const json::Value* link = field(doc, "link", json::Type::string);
    const json::Value* address = field(doc, "address", json::Type::string);
    const json::Value* port = doc.find("port");
    const json::Value* fpr = field(doc, "fingerprint", json::Type::string);
    const json::Value* token = field(doc, "token", json::Type::string);
    const json::Value* expires = field(doc, "expires", json::Type::string);
    if (node == nullptr || node->as_string().empty() || node->as_string().size() > 64) {
        *reason = "the node name is missing or too long";
        return false;
    }
    if (link == nullptr || !link_name_ok(link->as_string())) {
        *reason = "the link name is missing or not valid";
        return false;
    }
    if (address == nullptr || !net::is_valid_address(address->as_string())) {
        *reason = "the address is missing or not an IP address or host name";
        return false;
    }
    if (port == nullptr || !port->is_integer() || port->as_integer() < 1 ||
        port->as_integer() > 65535) {
        *reason = "the port must be 1 to 65535";
        return false;
    }
    if (fpr == nullptr || normalise_fingerprint(fpr->as_string()).empty()) {
        *reason = "the fingerprint is missing or not 64 hexadecimal digits";
        return false;
    }
    std::string raw;
    if (token == nullptr || !token_bytes(token->as_string(), &raw)) {
        *reason = "the token is missing or not 64 hexadecimal digits";
        return false;
    }
    if (expires == nullptr || !parse_iso_utc(expires->as_string(), &f.expires_utc)) {
        *reason = "the expiry time is missing or not in the form YYYY-MM-DDTHH:MM:SSZ";
        return false;
    }
    if (f.expires_utc <= now_utc) {
        *reason = "the pairing file expired at " + format_utc(f.expires_utc) +
                  "; ask the other node for a new one";
        return false;
    }
    f.node_name = node->as_string();
    f.link = link->as_string();
    f.address = address->as_string();
    f.port = static_cast<std::uint16_t>(port->as_integer());
    f.fingerprint = normalise_fingerprint(fpr->as_string());
    f.token = token->as_string();
    for (char& c : f.token) {
        if (c >= 'A' && c <= 'F') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    *out = f;
    return true;
}

const char* enrol_check(EnrolResult r) {
    switch (r) {
    case EnrolResult::ok: return "ok";
    case EnrolResult::invalid: return "enrol.invalid";
    case EnrolResult::used: return "enrol.used";
    case EnrolResult::expired: return "enrol.expired";
    }
    return "enrol.invalid";
}

// ------------------------------------------------------------ enrolments

EnrolmentStore::EnrolmentStore(std::wstring path, std::string reader_sid)
    : path_(std::move(path)), reader_sid_(std::move(reader_sid)) {}

Error EnrolmentStore::load() {
    std::lock_guard<std::mutex> lock(mutex_);
    entries_.clear();
    if (path_.empty()) {
        return Error::success();
    }
    json::Value doc;
    bool absent = false;
    const Error e = read_store(path_, &doc, &absent);
    if (!e.ok() || absent) {
        return e;
    }
    for (const json::Value& v : doc.elements()) {
        const json::Value* link = field(v, "link", json::Type::string);
        const json::Value* hash = field(v, "hash", json::Type::string);
        const json::Value* expires = v.find("expires");
        const json::Value* used = field(v, "used", json::Type::boolean);
        if (link == nullptr || hash == nullptr || expires == nullptr || !expires->is_integer() ||
            used == nullptr) {
            entries_.clear();
            return Error(ErrorCode::validation_error, "the enrolment store is damaged");
        }
        Entry en;
        en.link = link->as_string();
        en.hash = hash->as_string();
        en.expires_utc = static_cast<std::uint64_t>(expires->as_integer());
        en.used = used->as_bool();
        entries_.push_back(en);
    }
    return Error::success();
}

Error EnrolmentStore::save_locked() {
    if (path_.empty()) {
        return Error::success();
    }
    json::Value a = json::Value::make_array();
    for (const Entry& en : entries_) {
        json::Value o = json::Value::make_object();
        o.set("link", json::Value::make_string(en.link));
        o.set("hash", json::Value::make_string(en.hash));
        o.set("expires", json::Value::make_integer(static_cast<std::int64_t>(en.expires_utc)));
        o.set("used", json::Value::make_bool(en.used));
        a.push_back(std::move(o));
    }
    return write_secret_file(path_, json::write(a), reader_sid_);
}

Result<std::string> EnrolmentStore::create(const std::string& link, std::uint64_t now_utc,
                                           std::uint64_t validity) {
    std::lock_guard<std::mutex> lock(mutex_);
    // Forget tokens a day after they expired. Used tokens are kept until
    // then too, so that a second use is refused as "used" (TC-204).
    std::vector<Entry> kept;
    for (const Entry& en : entries_) {
        if (now_utc < en.expires_utc + kPurgeAfterExpiry) {
            kept.push_back(en);
        }
    }
    entries_.swap(kept);
    if (entries_.size() >= kMaxOpenEnrolments) {
        return Error(ErrorCode::too_large, "too many open enrolments");
    }
    std::uint8_t raw[kTokenBytes];
    const Error r = random_bytes(raw, sizeof raw);
    if (!r.ok()) {
        return r;
    }
    Entry en;
    en.link = link;
    en.hash = sha256_hex(raw, sizeof raw);
    en.expires_utc = now_utc + validity;
    entries_.push_back(en);
    const std::string token = to_hex(raw, sizeof raw);
    SecureZeroMemory(raw, sizeof raw);
    const Error saved = save_locked();
    if (!saved.ok()) {
        entries_.pop_back();
        return saved;
    }
    return token;
}

bool EnrolmentStore::open_for(const std::string& link, std::uint64_t now_utc) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const Entry& en : entries_) {
        // An expired token stays listed for a day, so that a late importer is
        // told "expired" rather than refused without a reason.
        if (en.link == link && !en.used && now_utc < en.expires_utc + kPurgeAfterExpiry) {
            return true;
        }
    }
    return false;
}

EnrolResult EnrolmentStore::consume(const std::string& link, const std::string& token,
                                    std::uint64_t now_utc) {
    std::string raw;
    if (!token_bytes(token, &raw)) {
        return EnrolResult::invalid;
    }
    const std::string hash =
        sha256_hex(reinterpret_cast<const std::uint8_t*>(raw.data()), raw.size());
    std::lock_guard<std::mutex> lock(mutex_);
    Entry* match = nullptr;
    for (Entry& en : entries_) {
        // Every entry is compared, in constant time, before choosing.
        const bool same = constant_time_equal(en.hash, hash);
        if (same && en.link == link) {
            match = &en;
        }
    }
    if (match == nullptr) {
        return EnrolResult::invalid;
    }
    if (match->used) {
        return EnrolResult::used;
    }
    if (now_utc >= match->expires_utc) {
        return EnrolResult::expired;
    }
    match->used = true;
    if (!save_locked().ok()) {
        match->used = false;
        return EnrolResult::invalid;  // not recorded as used: refuse it
    }
    return EnrolResult::ok;
}

std::size_t EnrolmentStore::size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return entries_.size();
}

// ----------------------------------------------------------------- peers

PeerStore::PeerStore(std::wstring path, std::string reader_sid)
    : path_(std::move(path)), reader_sid_(std::move(reader_sid)) {}

Error PeerStore::load() {
    std::lock_guard<std::mutex> lock(mutex_);
    peers_.clear();
    if (path_.empty()) {
        return Error::success();
    }
    json::Value doc;
    bool absent = false;
    const Error e = read_store(path_, &doc, &absent);
    if (!e.ok() || absent) {
        return e;
    }
    for (const json::Value& v : doc.elements()) {
        const json::Value* fpr = field(v, "fingerprint", json::Type::string);
        const json::Value* name = field(v, "name", json::Type::string);
        const json::Value* link = field(v, "link", json::Type::string);
        const json::Value* added = v.find("added");
        if (fpr == nullptr || name == nullptr || link == nullptr || added == nullptr ||
            !added->is_integer() || normalise_fingerprint(fpr->as_string()).empty()) {
            peers_.clear();  // a damaged list accepts nobody
            return Error(ErrorCode::validation_error, "the authorised-peer list is damaged");
        }
        AuthorisedPeer p;
        p.fingerprint = normalise_fingerprint(fpr->as_string());
        p.name = name->as_string();
        p.link = link->as_string();
        p.added_utc = static_cast<std::uint64_t>(added->as_integer());
        peers_.push_back(p);
    }
    return Error::success();
}

Error PeerStore::save_locked() {
    if (path_.empty()) {
        return Error::success();
    }
    json::Value a = json::Value::make_array();
    for (const AuthorisedPeer& p : peers_) {
        json::Value o = json::Value::make_object();
        o.set("fingerprint", json::Value::make_string(p.fingerprint));
        o.set("name", json::Value::make_string(p.name));
        o.set("link", json::Value::make_string(p.link));
        o.set("added", json::Value::make_integer(static_cast<std::int64_t>(p.added_utc)));
        a.push_back(std::move(o));
    }
    return write_secret_file(path_, json::write(a), reader_sid_);
}

bool PeerStore::contains(const std::string& link, const std::string& fingerprint) const {
    const std::string fp = normalise_fingerprint(fingerprint);
    std::lock_guard<std::mutex> lock(mutex_);
    for (const AuthorisedPeer& p : peers_) {
        if (p.link == link && p.fingerprint == fp) {
            return true;
        }
    }
    return false;
}

Error PeerStore::add(const AuthorisedPeer& peer) {
    AuthorisedPeer p = peer;
    p.fingerprint = normalise_fingerprint(peer.fingerprint);
    if (p.fingerprint.empty()) {
        return Error(ErrorCode::invalid_argument, "not a certificate fingerprint");
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const std::vector<AuthorisedPeer> before = peers_;
    bool replaced = false;
    for (AuthorisedPeer& q : peers_) {
        if (q.link == p.link && q.fingerprint == p.fingerprint) {
            q = p;
            replaced = true;
        }
    }
    if (!replaced) {
        if (peers_.size() >= kMaxAuthorisedPeers) {
            return Error(ErrorCode::too_large, "the authorised-peer list is full");
        }
        peers_.push_back(p);
    }
    const Error e = save_locked();
    if (!e.ok()) {
        peers_ = before;
    }
    return e;
}

Error PeerStore::remove(const std::string& fingerprint) {
    const std::string fp = normalise_fingerprint(fingerprint);
    std::lock_guard<std::mutex> lock(mutex_);
    const std::vector<AuthorisedPeer> before = peers_;
    std::vector<AuthorisedPeer> kept;
    for (const AuthorisedPeer& p : peers_) {
        if (p.fingerprint != fp) {
            kept.push_back(p);
        }
    }
    if (kept.size() == peers_.size()) {
        return Error(ErrorCode::not_found, "the peer is not in the list");
    }
    peers_.swap(kept);
    const Error e = save_locked();
    if (!e.ok()) {
        peers_ = before;
    }
    return e;
}

std::vector<AuthorisedPeer> PeerStore::list() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return peers_;
}

// ------------------------------------------------------------ PendingStore

PendingStore::PendingStore(std::wstring path, std::string reader_sid)
    : path_(std::move(path)), reader_sid_(std::move(reader_sid)) {}

Error PendingStore::load() {
    std::lock_guard<std::mutex> lock(mutex_);
    entries_.clear();
    if (path_.empty()) {
        return Error::success();
    }
    json::Value doc;
    bool absent = false;
    const Error e = read_store(path_, &doc, &absent);
    if (!e.ok() || absent) {
        return e;
    }
    std::string bytes;
    for (const json::Value& v : doc.elements()) {
        const json::Value* link = field(v, "link", json::Type::string);
        const json::Value* fpr = field(v, "fingerprint", json::Type::string);
        const json::Value* token = field(v, "token", json::Type::string);
        const json::Value* expires = v.find("expires");
        if (link == nullptr || fpr == nullptr || token == nullptr || expires == nullptr ||
            !expires->is_integer() || normalise_fingerprint(fpr->as_string()).empty() ||
            !token_bytes(token->as_string(), &bytes) || entries_.size() >= kMaxPendingEnrolments) {
            entries_.clear();
            return Error(ErrorCode::validation_error, "the list of waiting pairing tokens is damaged");
        }
        PendingEnrolment p;
        p.link = link->as_string();
        p.fingerprint = normalise_fingerprint(fpr->as_string());
        p.token = token->as_string();
        p.expires_utc = static_cast<std::uint64_t>(expires->as_integer());
        entries_.push_back(p);
    }
    return Error::success();
}

Error PendingStore::save_locked() {
    if (path_.empty()) {
        return Error::success();
    }
    json::Value a = json::Value::make_array();
    for (const PendingEnrolment& p : entries_) {
        json::Value o = json::Value::make_object();
        o.set("link", json::Value::make_string(p.link));
        o.set("fingerprint", json::Value::make_string(p.fingerprint));
        o.set("token", json::Value::make_string(p.token));
        o.set("expires", json::Value::make_integer(static_cast<std::int64_t>(p.expires_utc)));
        a.push_back(std::move(o));
    }
    return write_secret_file(path_, json::write(a), reader_sid_);
}

Error PendingStore::put(const PendingEnrolment& entry) {
    PendingEnrolment p = entry;
    p.fingerprint = normalise_fingerprint(entry.fingerprint);
    std::string bytes;
    if (p.fingerprint.empty() || !token_bytes(p.token, &bytes) || p.link.empty()) {
        return Error(ErrorCode::invalid_argument, "not a usable pairing token");
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const std::vector<PendingEnrolment> before = entries_;
    bool replaced = false;
    for (PendingEnrolment& q : entries_) {
        if (q.link == p.link) {
            q = p;
            replaced = true;
        }
    }
    if (!replaced) {
        if (entries_.size() >= kMaxPendingEnrolments) {
            return Error(ErrorCode::too_large, "too many waiting pairing tokens");
        }
        entries_.push_back(p);
    }
    const Error e = save_locked();
    if (!e.ok()) {
        entries_ = before;
    }
    return e;
}

Error PendingStore::remove(const std::string& link) {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::vector<PendingEnrolment> before = entries_;
    bool found = false;
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].link == link) {
            entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(i));
            found = true;
            break;
        }
    }
    if (!found) {
        return Error::success();
    }
    const Error e = save_locked();
    if (!e.ok()) {
        entries_ = before;
    }
    return e;
}

bool PendingStore::find(const std::string& link, std::uint64_t now_utc, PendingEnrolment* out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const PendingEnrolment& p : entries_) {
        if (p.link == link && now_utc < p.expires_utc) {
            *out = p;
            return true;
        }
    }
    return false;
}

std::vector<PendingEnrolment> PendingStore::list() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return entries_;
}

// ------------------------------------------------------------- authority

NodeAuthority::NodeAuthority(PeerStore& peers, EnrolmentStore& enrolments,
                             RefusedHandler on_refused)
    : peers_(peers), enrolments_(enrolments), on_refused_(std::move(on_refused)) {}

bool NodeAuthority::authorised(const std::string& link, const std::string& fingerprint) {
    return peers_.contains(link, fingerprint);
}

bool NodeAuthority::enrolment_open(const std::string& link) {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    const std::uint64_t now = (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) |
                              ft.dwLowDateTime;
    return enrolments_.open_for(link, now);
}

EnrolResult NodeAuthority::enrol(const std::string& link, const std::string& fingerprint,
                                 const std::string& peer_name, const std::string& token) {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    const std::uint64_t now = (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) |
                              ft.dwLowDateTime;
    const EnrolResult r = enrolments_.consume(link, token, now);
    if (r != EnrolResult::ok) {
        return r;
    }
    AuthorisedPeer p;
    p.fingerprint = fingerprint;
    p.name = peer_name;
    p.link = link;
    p.added_utc = now;
    if (!peers_.add(p).ok()) {
        return EnrolResult::invalid;  // could not be recorded: not authorised
    }
    return EnrolResult::ok;
}

Error NodeAuthority::enrolled_with(const std::string& link, const std::string& fingerprint,
                                   const std::string& peer_name) {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    AuthorisedPeer p;
    p.fingerprint = fingerprint;
    p.name = peer_name;
    p.link = link;
    p.added_utc = (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    return peers_.add(p);  // reported, not ignored (review finding R-10)
}

void NodeAuthority::refused(const std::string& link, const std::string& fingerprint,
                            const std::string& reason) {
    if (on_refused_) {
        on_refused_(link, fingerprint, reason);
    }
}

}  // namespace security
}  // namespace spancom
