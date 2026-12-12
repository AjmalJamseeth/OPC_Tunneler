// Pairing (M-09; SEC-002, SEC-003; Part 2, 5.5 step 2 and 5.9 "Pairing").
//
// The exporting node writes a pairing file with its address, port,
// certificate fingerprint and a one-time enrolment token that expires
// (default 24 hours). The importing node pins that fingerprint, connects and
// proves the token inside TLS (ENROL). The exporter then adds the importer's
// fingerprint to its authorised-peer list and voids the token; the importer
// adds the exporter's. From then on each side accepts only the peers in its
// list.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "core/error.h"

namespace spancom {
namespace security {

// 100 ns units (Windows FILETIME), as everywhere in the product.
const std::uint64_t kHundredNsPerMs = 10000;
const std::uint64_t kDefaultEnrolmentValidity = 24ull * 3600ull * 1000ull * kHundredNsPerMs;

const std::size_t kMaxPairingFileBytes = 16u * 1024u;
const std::size_t kMaxAuthorisedPeers = 1000;
const std::size_t kMaxOpenEnrolments = 100;
const std::size_t kTokenBytes = 32;

// "2026-12-09 10:00:00 UTC"
std::string format_utc(std::uint64_t filetime);

struct PairingFile {
    int version = 1;
    std::string node_name;     // the exporter
    std::string link;          // suggested link name on the importer
    std::string address;       // where the exporter can be reached
    std::uint16_t port = 0;
    std::string fingerprint;   // the exporter's certificate, 64 hex digits
    std::string token;         // 64 hex digits (32 bytes)
    std::uint64_t expires_utc = 0;
};

// The file as JSON text.
std::string write_pairing_file(const PairingFile& file);

// Reads and checks a pairing file. Refuses a damaged or foreign file, and an
// expired one (the reason gives the expiry time). now_utc: the current time.
bool read_pairing_file(const std::string& text, std::uint64_t now_utc, PairingFile* out,
                       std::string* reason);

enum class EnrolResult { ok, invalid, used, expired };

// "ok", "enrol.invalid", "enrol.used", "enrol.expired".
const char* enrol_check(EnrolResult r);

// Open enrolments of the exporting node. Only the SHA-256 of each token is
// kept, in a protected secret file (SEC-010). An empty path keeps them in
// memory only (tests).
class EnrolmentStore {
public:
    EnrolmentStore(std::wstring path, std::string reader_sid);

    // Reads the file; a missing file is an empty store.
    Error load();

    // A new token for the link, valid until now + validity; returns the token
    // as 64 hexadecimal digits.
    Result<std::string> create(const std::string& link, std::uint64_t now_utc,
                               std::uint64_t validity);

    // True while an unused, unexpired token exists for the link.
    bool open_for(const std::string& link, std::uint64_t now_utc) const;

    // Checks a token for the link and voids it on success.
    EnrolResult consume(const std::string& link, const std::string& token,
                        std::uint64_t now_utc);

    std::size_t size() const;

private:
    struct Entry {
        std::string link;
        std::string hash;  // SHA-256 of the token bytes, 64 hex digits
        std::uint64_t expires_utc = 0;
        bool used = false;
    };
    Error save_locked();

    std::wstring path_;
    std::string reader_sid_;
    mutable std::mutex mutex_;
    std::vector<Entry> entries_;
};

struct AuthorisedPeer {
    std::string fingerprint;  // 64 lower-case hex digits
    std::string name;         // the peer's node name, for display
    std::string link;         // the link it belongs to
    std::uint64_t added_utc = 0;
};

// The authorised-peer list (SEC-002), in a protected secret file; the
// data-protection service also detects tampering. An empty path keeps it in
// memory only (tests).
class PeerStore {
public:
    PeerStore(std::wstring path, std::string reader_sid);

    // Reads the file; a missing file is an empty list. A damaged file is an
    // error, and the list stays empty (nobody is accepted).
    Error load();

    bool contains(const std::string& link, const std::string& fingerprint) const;
    // Adds or replaces the entry for (link, fingerprint).
    Error add(const AuthorisedPeer& peer);
    // Removes the fingerprint from every link. Returns not_found if absent.
    Error remove(const std::string& fingerprint);
    std::vector<AuthorisedPeer> list() const;

private:
    Error save_locked();

    std::wstring path_;
    std::string reader_sid_;
    mutable std::mutex mutex_;
    std::vector<AuthorisedPeer> peers_;
};

// A one-time token from an imported pairing file, waiting for the first
// connection of its link (importing node; WP-4.1, ADR-0033 point 6).
struct PendingEnrolment {
    std::string link;          // the dial link on this node
    std::string fingerprint;   // the exporter's certificate
    std::string token;         // 64 hex digits
    std::uint64_t expires_utc = 0;
};

const std::size_t kMaxPendingEnrolments = 100;

// The importing node's waiting tokens, in a protected secret file
// (identity\pending.dat; SEC-010). One entry per link. An empty path keeps
// them in memory only (tests).
class PendingStore {
public:
    PendingStore(std::wstring path, std::string reader_sid);

    // Reads the file; a missing file is an empty store. A damaged file is an
    // error and the store stays empty (no token is sent).
    Error load();
    // Adds the entry, replacing one for the same link.
    Error put(const PendingEnrolment& entry);
    // Removes the link's entry; ok when there is none.
    Error remove(const std::string& link);
    // The link's entry when it exists and has not expired.
    bool find(const std::string& link, std::uint64_t now_utc, PendingEnrolment* out) const;
    std::vector<PendingEnrolment> list() const;

private:
    Error save_locked();

    std::wstring path_;
    std::string reader_sid_;
    mutable std::mutex mutex_;
    std::vector<PendingEnrolment> entries_;
};

// What the link asks about peers during and after the TLS handshake. The
// node implements it with its stores; calls must be quick and must not wait
// for the network.
class PeerAuthority {
public:
    virtual ~PeerAuthority() = default;
    // The fingerprint is in the list for this link.
    virtual bool authorised(const std::string& link, const std::string& fingerprint) = 0;
    // An unknown certificate may connect to enrol (listening side).
    virtual bool enrolment_open(const std::string& link) = 0;
    // Exporter: checks the token, adds the peer and voids the token.
    virtual EnrolResult enrol(const std::string& link, const std::string& fingerprint,
                              const std::string& peer_name, const std::string& token) = 0;
    // Importer: the exporter accepted our token; add it to our list. An
    // error means the list could not be saved.
    virtual Error enrolled_with(const std::string& link, const std::string& fingerprint,
                                const std::string& peer_name) = 0;
    // A certificate was refused (TC-206; recorded by the audit log, WP-3.2).
    virtual void refused(const std::string& link, const std::string& fingerprint,
                         const std::string& reason) = 0;
};

// The node's authority: its peer list and enrolment store, plus an event
// callback for refused peers (the audit log, WP-3.2).
class NodeAuthority : public PeerAuthority {
public:
    typedef std::function<void(const std::string& link, const std::string& fingerprint,
                               const std::string& reason)>
        RefusedHandler;

    NodeAuthority(PeerStore& peers, EnrolmentStore& enrolments, RefusedHandler on_refused);

    bool authorised(const std::string& link, const std::string& fingerprint) override;
    bool enrolment_open(const std::string& link) override;
    EnrolResult enrol(const std::string& link, const std::string& fingerprint,
                      const std::string& peer_name, const std::string& token) override;
    Error enrolled_with(const std::string& link, const std::string& fingerprint,
                        const std::string& peer_name) override;
    void refused(const std::string& link, const std::string& fingerprint,
                 const std::string& reason) override;

private:
    PeerStore& peers_;
    EnrolmentStore& enrolments_;
    RefusedHandler on_refused_;
};

}  // namespace security
}  // namespace spancom
