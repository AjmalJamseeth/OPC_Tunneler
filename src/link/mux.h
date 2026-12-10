// Channel layer on a link (M-05; TUN-003, NET-005, NFR-002, NFR-003; Part 2,
// 5.5 "Channels", "Request and response", "Flow control").
//
//   - Channels: any number per link; the dialing side opens odd numbers, the
//     listening side even ones. Messages on different channels never wait
//     for each other.
//   - Requests: a request id is added; the completion runs exactly once: with
//     the response, TUNNEL_E_TIMEOUT, TUNNEL_E_LINK_DOWN (never sent) or
//     TUNNEL_E_INTERRUPTED (sent, no answer before the link broke; ADR-0014).
//     Nothing is retransmitted.
//   - Credit: each side grants the other a window of bytes per channel and
//     grants more with CREDIT as its application consumes. Without credit,
//     messages wait in a bounded queue; a message with a merge key replaces a
//     waiting one with the same key.
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>

#include "core/error.h"
#include "link/link.h"
#include "link/timer.h"

namespace spancom {
namespace link {

class Mux : public std::enable_shared_from_this<Mux> {
public:
    struct Settings {
        std::uint32_t initial_credit = 256u * 1024u;       // bytes per channel
        std::size_t channel_queue_limit = 1024u * 1024u;   // bytes waiting per channel
        std::size_t total_queue_limit = 16u * 1024u * 1024u;
        std::uint32_t call_timeout_ms = 30000;
        std::size_t max_outstanding = 10000;               // requests per link
        std::size_t max_message = codec::Limits().max_message;  // as the peer accepts
        std::size_t max_channels = 4096;  // channel table entries per link (R-11)
    };

    // result 0: the response arrived (body is the response after the request
    // id); otherwise a tunnel error code (codec/tunnel_errors.h).
    typedef std::function<void(std::uint32_t result, const std::string& body)> Completion;

    // Handlers and request completions run on the shared I/O and timer
    // threads. They must not block (no COM call, disk write or wait): hand
    // such work to another thread (ADR-0016).
    struct Handlers {
        // A request from the peer: answer it with respond().
        std::function<void(std::uint32_t channel, std::uint16_t type, std::uint32_t request_id,
                           const std::string& body)>
            on_request;
        // Any other message from the peer (notifications, data changes).
        std::function<void(std::uint32_t channel, std::uint16_t type,
                           const std::string& payload)>
            on_message;
        // The link came up or went down (all outstanding requests have been
        // completed before "down" is reported).
        std::function<void(bool up)> on_link;
    };

    struct Stats {
        std::uint64_t late_responses = 0;  // arrived after their time-out
        std::uint64_t credit_sent = 0;     // CREDIT messages sent
    };

    static std::shared_ptr<Mux> create(TimerService& timers, Settings settings,
                                       Handlers handlers);
    ~Mux();

    // The handlers to give the link at creation; then attach the link.
    Link::Handlers link_handlers();
    void attach(std::shared_ptr<Link> link, bool dialing_side);
    void detach();

    // A new channel id for this side.
    std::uint32_t open_channel();

    // Sends a message (not a request). merge_key 0: none. Refused with
    // io_error while the link is down, and too_large (TUNNEL_E_BUSY for the
    // caller) when the queue has no room for a message without a merge key.
    Error send(std::uint32_t channel, std::uint16_t type, const std::string& payload,
               std::uint64_t merge_key = 0);

    // Sends a request; done runs exactly once. timeout_ms 0: the default.
    void request(std::uint32_t channel, std::uint16_t type, const std::string& body,
                 Completion done, std::uint32_t timeout_ms = 0);

    // Answers a request from the peer.
    Error respond(std::uint32_t channel, std::uint16_t type, std::uint32_t request_id,
                  const std::string& body);

    // Receiving side: while false, messages on the channel are held and no
    // credit is granted, as if the application had stopped reading. When set
    // back to true the held messages are delivered and credit is granted.
    void set_consuming(std::uint32_t channel, bool consuming);

    // The largest message the peer accepts; a larger one is never sent.
    std::size_t max_message() const { return settings_.max_message; }

    std::size_t queued_bytes(std::uint32_t channel) const;
    std::size_t queued_total() const;
    std::size_t outstanding() const;
    Stats stats() const;

private:
    struct Queued {
        std::uint16_t type = 0;
        std::string payload;
        std::uint64_t merge_key = 0;
        std::uint32_t request_id = 0;  // nonzero: an unsent request
    };
    struct Channel {
        std::int64_t send_credit = 0;
        std::deque<Queued> queue;
        std::size_t queued = 0;
        std::uint64_t received_unacked = 0;  // consumed bytes not yet granted back
        std::int64_t receive_allowance = 0;  // bytes the peer may still send
        bool consuming = true;
        std::deque<codec::Message> held;     // received while not consuming
    };
    struct Pending {
        std::uint32_t channel = 0;
        Completion done;
        bool sent = false;
        TimerService::TimerId timer = 0;
    };

    Mux(TimerService& timers, Settings settings, Handlers handlers);
    Channel& channel_locked(std::uint32_t id);
    bool credit_allows(std::int64_t credit, std::int64_t size) const;
    const char* peer_channel_check_locked(std::uint32_t id) const;
    void peer_violation(const char* check, const std::string& text);
    void pump(std::uint32_t channel);
    void on_link_state(LinkState s);
    void on_link_message(const codec::Message& m);
    void deliver(const codec::Message& m);
    void consumed(std::uint32_t channel, std::size_t bytes);
    bool complete(std::uint32_t request_id, std::uint32_t result, const std::string& body);
    void fail_all(bool link_lost);

    TimerService& timers_;
    Settings settings_;
    Handlers handlers_;
    std::mutex send_mutex_;  // keeps the order of sends to the link
    mutable std::mutex mutex_;
    std::shared_ptr<Link> link_;
    bool dialing_side_ = true;
    bool up_ = false;
    std::uint32_t next_channel_ = 0;
    std::uint32_t next_request_ = 0;
    std::map<std::uint32_t, Channel> channels_;
    std::map<std::uint32_t, Pending> pending_;
    std::set<std::uint32_t> timed_out_;  // recent ids whose late answer is ignored
    std::size_t queued_total_ = 0;
    Stats stats_;
};

}  // namespace link
}  // namespace spancom
