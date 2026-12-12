// DA connector (M-07, WP-2.1; Part 2, 5.3): on the server-side node, the COM
// client of the real OPC servers. It carries out the session messages of
// AJTP section 6c against them and sends their results and callbacks back.
//
// Threads (ADR-0016): the handlers only queue work. Every session has its
// own COM thread (multi-threaded apartment), on which all its calls to the
// real server are made, in order, never under a lock. A server that hangs
// therefore blocks its own session only. Callbacks from the real server
// arrive on COM's threads and are sent on at once.
//
// M-07 never calls M-06: it meets the facade only through the link (M-05).
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "link/mux.h"
#include "security/audit.h"
#include "security/rules.h"

namespace spancom {
namespace connector {

// What became of a message handed to the transport.
enum class SendResult {
    sent,     // sent, or queued in the channel layer
    busy,     // the channel's queue is full: try again later
    down,     // the link is down: the session ends
    refused,  // can never be sent (larger than the peer accepts)
};

// Where the connector's responses and messages go: the channel layer, or a
// test double.
class SessionTransport {
public:
    virtual ~SessionTransport() {}
    virtual SendResult respond(std::uint32_t channel, std::uint16_t type, std::uint32_t request_id,
                               const std::string& body) = 0;
    virtual SendResult send(std::uint32_t channel, std::uint16_t type, const std::string& body) = 0;
};

// The SessionTransport of a real link.
class MuxTransport : public SessionTransport {
public:
    explicit MuxTransport(std::shared_ptr<link::Mux> mux) : mux_(std::move(mux)) {}
    SendResult respond(std::uint32_t channel, std::uint16_t type, std::uint32_t request_id,
                       const std::string& body) override {
        return result(mux_->respond(channel, type, request_id, body), body.size() + 4);
    }
    SendResult send(std::uint32_t channel, std::uint16_t type, const std::string& body) override {
        return result(mux_->send(channel, type, body), body.size());
    }

private:
    SendResult result(const Error& e, std::size_t size) const {
        if (e.ok()) return SendResult::sent;
        if (e.code() == ErrorCode::io_error) return SendResult::down;
        if (size > mux_->max_message()) return SendResult::refused;
        return SendResult::busy;  // too_large: the queue is full
    }
    std::shared_ptr<link::Mux> mux_;
};

// What an OPEN may name (SEC-005 to SEC-007, WP-3.1): the real server, the
// read-only flag, and the item rules (null: the exposure has none).
struct Exposure {
    std::wstring prog_id;
    bool read_only = true;
    std::shared_ptr<const security::ItemRules> rules;
    // Store-and-forward (REL-006, WP-3.3): the buffer limit in bytes; 0: off.
    std::uint64_t buffer_bytes = 0;
};
typedef std::function<bool(const std::wstring& name, Exposure* out)> ExposureLookup;

// Supervision of the real servers (REL-005; Part 2, 5.6).
struct ConnectorSettings {
    std::uint32_t call_timeout_ms = 30000;   // a call running longer: suspect
    // A write (WRITE, ASYNC_WRITE) that waited longer than this in the
    // session's queue, or behind a call that became suspect, is refused and
    // never executed (REL-004, review C-01, ADR-0025). Kept below the
    // facade's call time-out (a third of it), so that a write the client was
    // told had timed out is not carried out afterwards.
    std::uint32_t write_wait_ms = 10000;
    std::uint32_t status_poll_ms = 5000;     // 0: no poll
    std::uint32_t reconnect_first_ms = 2000;
    std::uint32_t reconnect_max_ms = 30000;
    // The 32-bit helper for in-process servers (WP-2.10); empty: the one next
    // to the running program, if any.
    std::wstring com32_helper;
    // The audit log (SEC-008, WP-3.2); null: no audit (tests that do not
    // look at it). With it, a write is refused when the log cannot be
    // written, and every write gets one record per item.
    std::shared_ptr<security::AuditLog> audit;
    std::wstring peer;  // how the records name the peer (the link)
    // Where buffer files go (WP-3.3); empty: the user's temporary folder.
    std::wstring buffer_dir;
    // The protocol trace (DGN-003, WP-4.6, ADR-0038): whether the sessions
    // of an exposure are traced (asked for every message, so a change
    // applies at once), and where the lines go. Either null: no trace.
    std::function<bool(const std::wstring& exposure)> trace_enabled;
    std::function<void(const std::string& line)> trace;
    // The licence (LIC-003, WP-5.1, ADR-0044 point 5): whether a feature
    // group ("DA") is licensed now; asked for every OPEN, last of the checks
    // (Part 2: link, exposure, read-only, item rule, licence flag). Null:
    // everything is licensed.
    std::function<bool(const char* feature)> licensed;
    // Set by the connector: records that could not be written after the
    // write was carried out.
    std::shared_ptr<std::atomic<std::uint64_t>> audit_failures;
};

class Connector : public std::enable_shared_from_this<Connector> {
public:
    static std::shared_ptr<Connector> create(std::shared_ptr<SessionTransport> transport,
                                             ExposureLookup lookup,
                                             const ConnectorSettings& settings = ConnectorSettings());
    ~Connector();  // closes every session
    Connector(const Connector&) = delete;
    Connector& operator=(const Connector&) = delete;

    // From the channel layer. They return at once.
    void on_request(std::uint32_t channel, std::uint16_t type, std::uint32_t request_id,
                    const std::string& body);
    void on_message(std::uint32_t channel, std::uint16_t type, const std::string& payload);
    // Link down: every session ends (the facade rebuilds them, TUN-006).
    void on_link(bool up);

    // Handlers for a Mux; they hold the connector weakly.
    link::Mux::Handlers mux_handlers();

    std::size_t session_count() const;
    // Store-and-forward (REL-006, WP-3.3): sessions kept through a link break,
    // and the buffers' totals (for the status items).
    std::size_t parked_count() const;
    struct BufferTotals {
        std::uint64_t buffered = 0;   // entries waiting
        std::uint64_t dropped = 0;    // item changes dropped (current outages)
        std::uint64_t delivered = 0;  // item changes delivered from buffers
    };
    BufferTotals buffer_totals() const;
    // Messages the connector had to give up (larger than the peer accepts,
    // or the session's outbox over its limit); counted, never silent
    // (review C-02). The log entry follows with the log work package.
    std::uint64_t dropped_messages() const;
    // Audit records that could not be written after their write had been
    // carried out (the write cannot be undone; WP-3.2).
    std::uint64_t audit_failures() const { return settings_.audit_failures->load(); }
    // Ends every session and waits for their threads.
    void close_all();
    // The configuration of an exposure changed or it was removed (CFG-007,
    // WP-4.4, ADR-0036): each session opened on it, parked ones included,
    // is sent the shutdown notice with the reason and ended. Sessions on
    // other exposures are not touched. Returns the number ended.
    std::size_t end_sessions_of(const std::wstring& exposure, const std::wstring& reason);

private:
    class Session;
    Connector(std::shared_ptr<SessionTransport> transport, ExposureLookup lookup,
              const ConnectorSettings& settings);
    std::shared_ptr<Session> session_for(std::uint32_t channel, bool create);
    void end_session(std::uint32_t channel);
    void stop_in_background(std::shared_ptr<Session> s);
    void supervise();

    std::shared_ptr<SessionTransport> transport_;
    ExposureLookup lookup_;
    ConnectorSettings settings_;
    std::shared_ptr<std::atomic<std::uint64_t>> dropped_ = std::make_shared<std::atomic<std::uint64_t>>(0);
    mutable std::mutex mutex_;
    std::map<std::uint32_t, std::shared_ptr<Session>> sessions_;
    std::map<std::uint32_t, std::shared_ptr<Session>> parked_;  // by channel (WP-3.3)
    std::atomic<std::uint64_t> link_up_since_{0};               // 0: the link is down
    // Sessions stopping on threads of their own (shared: such a thread may
    // outlive the connector when close_all's wait runs out).
    struct StopCount {
        std::mutex mutex;
        std::condition_variable cv;
        std::size_t running = 0;
    };
    std::shared_ptr<StopCount> stops_ = std::make_shared<StopCount>();
    std::mutex supervisor_mutex_;
    std::condition_variable supervisor_cv_;
    bool supervisor_stop_ = false;
    std::thread supervisor_;
};

}  // namespace connector
}  // namespace spancom
