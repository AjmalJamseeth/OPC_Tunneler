// DA facade (M-06, WP-2.2; Part 2, 5.2): on the client-side node, the local
// OPC server that OPC clients connect to. Each client connection is a
// session on its own channel of the client-side link; the facade meets the
// connector (M-07) only through that link (M-05).
//
// WP-2.2 (skeleton): server object with the required interface set of DA
// 2.05a 4.2.1 (tests/citations/da-2.05a.md); IOPCCommon, GetStatus,
// GetErrorString and shutdown notices work. Groups follow in WP-2.3, browse
// and properties in WP-2.5; until then those methods return E_NOTIMPL.
// Public groups return E_NOTIMPL by design (DA-010).
#pragma once

#include <windows.h>
#include <unknwn.h>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <string>
#include <vector>

#include "link/link.h"
#include "link/mux.h"

namespace spancom {
namespace facade {

class SessionCore;
struct DataCounters;
struct StatusGroup;

// What the status items show about the link (DGN-001, WP-4.5, ADR-0037),
// read when a status item is read or the subscription timer looks.
struct StatusSnapshot {
    std::string link_state = "down";
    bool link_up = false;
    std::int32_t round_trip_ms = -1;  // -1 while the link is down
    std::string last_error;
    std::uint32_t reconnects = 0;
    std::uint32_t up_time_s = 0;      // 0 while down
    std::string peer_name;
    std::string peer_version;
    std::uint64_t queue_bytes = 0;
    std::int64_t clock_offset_ms = 0;
    // The licence state of this link (WP-5.1, ADR-0044), from the host.
    std::string licence_state = "not checked";
};

// The snapshot of a link and its channel layer (the service host's source).
StatusSnapshot status_of(const link::LinkStatus& link, std::uint64_t queued_bytes, std::uint64_t now_ms);

// The names of the status items, without the branch ("LinkState", ...).
std::vector<std::wstring> status_item_names();

class Facade : public std::enable_shared_from_this<Facade> {
public:
    // call_timeout_ms: how long a client's call waits for the remote side
    // (Part 2, 5.6).
    static std::shared_ptr<Facade> create(std::uint32_t call_timeout_ms);
    ~Facade();

    // Handlers for the client-side link's channel layer; then attach().
    link::Mux::Handlers mux_handlers();
    void attach(std::shared_ptr<link::Mux> mux);
    void detach();

    // A class factory creating server objects for a remote server (the
    // exposure name sent in OPEN).
    HRESULT create_factory(const std::wstring& remote_server, IClassFactory** out);
    // The same, with the status items under status_branch (empty: none).
    HRESULT create_factory(const std::wstring& remote_server, const std::wstring& status_branch,
                           IClassFactory** out);
    // Where the status items read the link's state; without one they show
    // only what the facade knows itself (link up or down).
    void set_status_source(std::function<StatusSnapshot()> source);
    StatusSnapshot status_snapshot() const;
    // Facade counters for the status items: data changes received in the
    // last full second, and the values delivered in the last replay.
    std::uint32_t update_rate() const;
    std::uint32_t last_replay_values() const;
    // For the monitor (DGN-007, WP-4.10): the local clients' sessions, their
    // groups and items (status items included).
    struct Statistics {
        std::uint32_t sessions = 0;
        std::uint32_t groups = 0;
        std::uint32_t items = 0;
    };
    Statistics statistics() const;
    // A group with status items, for the subscription timer (one thread
    // for all groups, started with the first).
    void register_status_group(std::weak_ptr<StatusGroup> group);

    // The DA servers installed on the paired node (LIST_SERVERS, TUN-005).
    // Waits for the answer, at most the call time-out.
    HRESULT list_remote_servers(std::vector<std::wstring>* prog_ids,
                                std::vector<bool>* exposed) const;

    // Bytes of data changes that may wait for one client's callback thread
    // before they are merged per item (review M-07). Tests lower it.
    void set_callback_queue_limit(std::size_t bytes) { callback_queue_limit_ = bytes; }
    std::size_t callback_queue_limit() const { return callback_queue_limit_; }

    bool link_up() const;
    std::uint32_t call_timeout_ms() const { return call_timeout_ms_; }
    std::size_t session_count() const;
    std::vector<std::uint32_t> session_channels() const;

    // For the server objects.
    std::shared_ptr<link::Mux> mux() const;
    // Counts changes of the link state (up or down).
    std::uint64_t generation() const;
    // The link is up and the session has been opened or rebuilt on it.
    bool session_ready(const SessionCore& core) const;
    void add_session(std::uint32_t channel, std::weak_ptr<SessionCore> s);
    void remove_session(std::uint32_t channel);

private:
    explicit Facade(std::uint32_t call_timeout_ms);
    void on_message(std::uint32_t channel, std::uint16_t type, const std::string& payload);
    void on_link(bool up);
    void post_work(std::function<void()> job);
    // delay_ms: 0 for the rebuild after the link came back; otherwise the
    // delay before this retry (review M-02, M-03).
    void replay_all(std::uint64_t generation, std::uint32_t delay_ms);
    static const std::uint32_t kReplayRetryFirstMs = 2000;
    static const std::uint32_t kReplayRetryMaxMs = 30000;

    struct WorkerState {
        std::mutex mutex;
        std::condition_variable cv;
        std::deque<std::function<void()>> jobs;
        bool stop = false;
    };

    std::uint32_t call_timeout_ms_;
    std::function<StatusSnapshot()> status_source_;  // under mutex_ (WP-4.5)
    std::shared_ptr<DataCounters> counters_;         // WP-4.5
    struct PumpState {
        std::mutex mutex;
        std::condition_variable cv;
        bool stop = false;
        bool started = false;
        std::vector<std::weak_ptr<StatusGroup>> groups;
    };
    std::shared_ptr<PumpState> pump_state_ = std::make_shared<PumpState>();
    std::thread pump_;
    static void status_pump(std::shared_ptr<PumpState> state, std::weak_ptr<Facade> facade);

public:
    std::shared_ptr<DataCounters> counters() const { return counters_; }

private:
    std::atomic<std::size_t> callback_queue_limit_{64u * 1024u * 1024u};
    mutable std::mutex mutex_;
    std::shared_ptr<link::Mux> mux_;
    bool up_ = false;
    std::uint64_t generation_ = 0;
    std::shared_ptr<WorkerState> worker_state_;
    std::thread worker_;  // rebuilds sessions after a reconnection
    std::map<std::uint32_t, std::weak_ptr<SessionCore>> sessions_;
};

}  // namespace facade
}  // namespace spancom
