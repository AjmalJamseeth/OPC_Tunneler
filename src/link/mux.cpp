#include "link/mux.h"

#include <vector>

#include "codec/messages.h"
#include "codec/tunnel_errors.h"
#include "codec/wire.h"

namespace spancom {
namespace link {

// Locks, in order: send_mutex_ (keeps the order of everything the mux hands
// to the link) then mutex_ (state). Neither is held while a completion or a
// message is delivered to the layer above. Link::send only queues bytes and
// never waits, so holding send_mutex_ across it is safe.

namespace {

const std::size_t kMaxTimedOutRemembered = 10000;
const std::uint32_t kMaxCreditGrant = 16u * 1024u * 1024u;
const std::size_t kRequestIdBytes = 4;  // the u32 in front of every request

std::string with_request_id(std::uint32_t id, const std::string& body) {
    codec::Writer w;
    codec::write_request_id(w, id);
    w.raw(body.data(), body.size());
    return w.take();
}

bool split_request_id(const std::string& payload, std::uint32_t* id, std::string* body) {
    codec::Reader r(payload.data(), payload.size(), codec::Limits());
    if (!codec::read_request_id(r, id)) {
        return false;
    }
    body->assign(payload, 4, std::string::npos);
    return true;
}

}  // namespace

Mux::Mux(TimerService& timers, Settings settings, Handlers handlers)
    : timers_(timers), settings_(settings), handlers_(std::move(handlers)) {}

Mux::~Mux() { detach(); }

std::shared_ptr<Mux> Mux::create(TimerService& timers, Settings settings, Handlers handlers) {
    return std::shared_ptr<Mux>(new Mux(timers, settings, std::move(handlers)));
}

Link::Handlers Mux::link_handlers() {
    std::weak_ptr<Mux> weak = shared_from_this();
    Link::Handlers h;
    h.on_state = [weak](LinkState s, const std::string&) {
        if (auto self = weak.lock()) {
            self->on_link_state(s);
        }
    };
    h.on_message = [weak](const codec::Message& m) {
        if (auto self = weak.lock()) {
            self->on_link_message(m);
        }
    };
    return h;
}

void Mux::attach(std::shared_ptr<Link> link, bool dialing_side) {
    std::lock_guard<std::mutex> lock(mutex_);
    link_ = std::move(link);
    dialing_side_ = dialing_side;
    next_channel_ = dialing_side ? 1 : 2;
}

void Mux::detach() {
    fail_all(true);
    std::lock_guard<std::mutex> lock(mutex_);
    link_.reset();
}

std::uint32_t Mux::open_channel() {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::uint32_t id = next_channel_;
    next_channel_ += 2;
    if (next_channel_ < 3) {  // wrapped: start again above the control channel
        next_channel_ = dialing_side_ ? 1 : 2;
    }
    return id;
}

// The credit rule, the same on both sides: a message may go when the credit
// covers it, or when less than a quarter of the window is outstanding. The
// second part closes the gap of review finding R-01: the receiver grants
// credit back in quarters, so with less than a quarter outstanding no CREDIT
// would ever come, and a message larger than the remaining credit would wait
// for ever. The receiver holds at most a quarter window plus one message.
bool Mux::credit_allows(std::int64_t credit, std::int64_t size) const {
    const std::int64_t window = static_cast<std::int64_t>(settings_.initial_credit);
    return size <= credit || window - credit < window / 4;
}

// Whether the peer may use channel id; nullptr when it may. A channel of the
// peer's own parity is opened by its first use, up to max_channels; one of
// this side's parity must have been used by this side first (review finding
// R-11).
const char* Mux::peer_channel_check_locked(std::uint32_t id) const {
    if (channels_.count(id) != 0) {
        return nullptr;
    }
    const bool odd = (id % 2) == 1;
    const bool ours = odd == dialing_side_;
    if (ours) {
        return "state.unknown_channel";
    }
    if (channels_.size() >= settings_.max_channels) {
        return "limit.channels";
    }
    return nullptr;
}

void Mux::peer_violation(const char* check, const std::string& text) {
    std::shared_ptr<Link> link;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        link = link_;
    }
    if (link) {
        link->protocol_error(check, text);
    }
}

Mux::Channel& Mux::channel_locked(std::uint32_t id) {
    auto it = channels_.find(id);
    if (it == channels_.end()) {
        Channel c;
        c.send_credit = settings_.initial_credit;
        c.receive_allowance = settings_.initial_credit;
        it = channels_.insert(std::make_pair(id, std::move(c))).first;
    }
    return it->second;
}

Error Mux::send(std::uint32_t channel, std::uint16_t type, const std::string& payload,
                std::uint64_t merge_key) {
    if (payload.size() > settings_.max_message) {
        // The peer would close the link for it (review finding R-06).
        return Error(ErrorCode::too_large, "TUNNEL_E_TOO_LARGE: " +
                                               std::to_string(payload.size()) +
                                               " bytes, more than the maximum message");
    }
    std::lock_guard<std::mutex> send_lock(send_mutex_);
    std::shared_ptr<Link> link;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!up_ || !link_) {
            return Error(ErrorCode::io_error, "the link is down");
        }
        link = link_;
        Channel& c = channel_locked(channel);
        if (merge_key != 0) {
            // Merge rule: only the newest value per key waits.
            for (Queued& q : c.queue) {
                if (q.merge_key == merge_key && q.request_id == 0) {
                    c.queued = c.queued - q.payload.size() + payload.size();
                    queued_total_ = queued_total_ - q.payload.size() + payload.size();
                    q.payload = payload;
                    q.type = type;
                    return Error::success();
                }
            }
        }
        const std::int64_t size = static_cast<std::int64_t>(payload.size());
        const bool can_send_now = c.queue.empty() && credit_allows(c.send_credit, size);
        if (!can_send_now) {
            // Keyed messages count too: one key per item would otherwise make
            // the queue unbounded (review finding R-11).
            if (c.queued + payload.size() > settings_.channel_queue_limit ||
                queued_total_ + payload.size() > settings_.total_queue_limit) {
                return Error(ErrorCode::too_large,
                             "TUNNEL_E_BUSY: the channel's queue is full (" +
                                 std::to_string(c.queued) + " bytes waiting)");
            }
            Queued q;
            q.type = type;
            q.payload = payload;
            q.merge_key = merge_key;
            c.queue.push_back(std::move(q));
            c.queued += payload.size();
            queued_total_ += payload.size();
            return Error::success();
        }
        c.send_credit -= size;
    }
    const Error e = link->send(type, channel, payload);
    if (e.code() == ErrorCode::too_large) {
        // The connection's own queue is full: keep the message and try again.
        std::lock_guard<std::mutex> lock(mutex_);
        Channel& c = channel_locked(channel);
        c.send_credit += static_cast<std::int64_t>(payload.size());
        Queued q;
        q.type = type;
        q.payload = payload;
        q.merge_key = merge_key;
        c.queue.push_front(std::move(q));
        c.queued += payload.size();
        queued_total_ += payload.size();
        std::weak_ptr<Mux> weak = shared_from_this();
        timers_.schedule(10, [weak, channel]() {
            if (auto self = weak.lock()) {
                self->pump(channel);
            }
        });
        return Error::success();
    }
    return e;
}

void Mux::request(std::uint32_t channel, std::uint16_t type, const std::string& body,
                  Completion done, std::uint32_t timeout_ms) {
    std::uint32_t id = 0;
    std::uint32_t refused = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (body.size() + kRequestIdBytes > settings_.max_message) {
            refused = codec::TUNNEL_E_TOO_LARGE;  // the peer would close the link (R-06)
        } else if (!up_ || !link_) {
            refused = codec::TUNNEL_E_LINK_DOWN;
        } else if (pending_.size() >= settings_.max_outstanding) {
            refused = codec::TUNNEL_E_BUSY;
        } else {
            id = ++next_request_;
            if (id == 0) {
                id = ++next_request_;
            }
            Pending p;
            p.channel = channel;
            p.done = std::move(done);
            pending_[id] = std::move(p);
        }
    }
    if (refused != 0) {
        done(refused, std::string());
        return;
    }
    std::weak_ptr<Mux> weak = shared_from_this();
    const TimerService::TimerId timer = timers_.schedule(
        timeout_ms != 0 ? timeout_ms : settings_.call_timeout_ms, [weak, id]() {
            if (auto self = weak.lock()) {
                self->complete(id, codec::TUNNEL_E_TIMEOUT, std::string());
            }
        });
    const std::string payload = with_request_id(id, body);
    std::shared_ptr<Link> link;
    bool send_now = false;
    {
        std::lock_guard<std::mutex> send_lock(send_mutex_);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto it = pending_.find(id);
            if (it == pending_.end()) {
                return;  // already completed (time-out or link loss)
            }
            it->second.timer = timer;
            if (!up_ || !link_) {
                // Completed below by fail_all, or now if it already ran.
            } else {
                Channel& c = channel_locked(channel);
                const std::int64_t size = static_cast<std::int64_t>(payload.size());
                if (c.queue.empty() && credit_allows(c.send_credit, size)) {
                    c.send_credit -= size;
                    it->second.sent = true;  // from here the outcome may be unknown
                    send_now = true;
                    link = link_;
                } else if (c.queued + payload.size() > settings_.channel_queue_limit ||
                           queued_total_ + payload.size() > settings_.total_queue_limit) {
                    // handled after the locks: refused as busy
                } else {
                    Queued q;
                    q.type = type;
                    q.payload = payload;
                    q.request_id = id;
                    c.queue.push_back(std::move(q));
                    c.queued += payload.size();
                    queued_total_ += payload.size();
                    return;
                }
            }
        }
        if (send_now) {
            const Error e = link->send(type, channel, payload);
            if (e.code() == ErrorCode::too_large) {
                // The connection's own queue is full: keep the request, not
                // yet sent, and try again (review finding R-06). Other
                // failures show as link loss.
                std::lock_guard<std::mutex> lock(mutex_);
                auto it = pending_.find(id);
                if (it != pending_.end()) {
                    it->second.sent = false;
                    Channel& c = channel_locked(channel);
                    c.send_credit += static_cast<std::int64_t>(payload.size());
                    Queued q;
                    q.type = type;
                    q.payload = payload;
                    q.request_id = id;
                    c.queue.push_front(std::move(q));
                    c.queued += payload.size();
                    queued_total_ += payload.size();
                    std::weak_ptr<Mux> again = shared_from_this();
                    timers_.schedule(10, [again, channel]() {
                        if (auto self = again.lock()) {
                            self->pump(channel);
                        }
                    });
                }
            }
            return;
        }
    }
    // Not sent and not queued: the link went down meanwhile, or the queue is
    // full.
    bool up = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        up = up_ && link_;
    }
    complete(id, up ? codec::TUNNEL_E_BUSY : codec::TUNNEL_E_LINK_DOWN, std::string());
}

Error Mux::respond(std::uint32_t channel, std::uint16_t type, std::uint32_t request_id,
                   const std::string& body) {
    return send(channel, type, with_request_id(request_id, body));
}

void Mux::pump(std::uint32_t channel) {
    std::lock_guard<std::mutex> send_lock(send_mutex_);
    for (;;) {
        Queued q;
        std::shared_ptr<Link> link;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!up_ || !link_) {
                return;
            }
            Channel& c = channel_locked(channel);
            if (c.queue.empty()) {
                return;
            }
            const std::int64_t size = static_cast<std::int64_t>(c.queue.front().payload.size());
            if (!credit_allows(c.send_credit, size)) {
                return;  // wait for credit
            }
            q = std::move(c.queue.front());
            c.queue.pop_front();
            c.queued -= q.payload.size();
            queued_total_ -= q.payload.size();
            if (q.request_id != 0) {
                auto it = pending_.find(q.request_id);
                if (it == pending_.end()) {
                    continue;  // completed while waiting (time-out): never sent
                }
                it->second.sent = true;
            }
            c.send_credit -= size;
            link = link_;
        }
        const Error e = link->send(q.type, channel, q.payload);
        if (e.code() == ErrorCode::too_large) {
            std::lock_guard<std::mutex> lock(mutex_);
            Channel& c = channel_locked(channel);
            c.send_credit += static_cast<std::int64_t>(q.payload.size());
            c.queued += q.payload.size();
            queued_total_ += q.payload.size();
            c.queue.push_front(std::move(q));
            std::weak_ptr<Mux> weak = shared_from_this();
            timers_.schedule(10, [weak, channel]() {
                if (auto self = weak.lock()) {
                    self->pump(channel);
                }
            });
            return;
        }
    }
}

void Mux::on_link_state(LinkState s) {
    if (s == LinkState::up) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            up_ = true;
            channels_.clear();  // fresh credit on a new connection
        }
        if (handlers_.on_link) {
            handlers_.on_link(true);
        }
    } else if (s == LinkState::down || s == LinkState::closed) {
        bool was_up = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            was_up = up_;
        }
        fail_all(true);
        if (was_up && handlers_.on_link) {
            handlers_.on_link(false);
        }
    }
}

void Mux::on_link_message(const codec::Message& m) {
    if (m.channel == 0) {
        return;  // link control is handled by the link
    }
    if (m.type == codec::msg::kCredit) {
        codec::Credit cr;
        codec::CodecError ce;
        if (!codec::decode(m.payload, &cr, &ce) || cr.bytes > kMaxCreditGrant) {
            std::shared_ptr<Link> link;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                link = link_;
            }
            if (link) {
                link->protocol_error("credit.invalid", "a CREDIT message that is not valid");
            }
            return;
        }
        const char* refused = nullptr;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            refused = peer_channel_check_locked(m.channel);
            if (refused == nullptr) {
                channel_locked(m.channel).send_credit += cr.bytes;
            }
        }
        if (refused != nullptr) {
            peer_violation(refused, "CREDIT on channel " + std::to_string(m.channel));
            return;
        }
        pump(m.channel);
        return;
    }
    bool hold = false;
    bool violation = false;
    const char* refused = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        refused = peer_channel_check_locked(m.channel);
    }
    if (refused != nullptr) {
        peer_violation(refused, "a message on channel " + std::to_string(m.channel));
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        Channel& c = channel_locked(m.channel);
        const std::int64_t size = static_cast<std::int64_t>(m.payload.size());
        // The peer follows the same rule (credit_allows); the receiver's
        // allowance is never below the sender's credit, so a conforming peer
        // always passes.
        if (!credit_allows(c.receive_allowance, size)) {
            violation = true;
        } else {
            c.receive_allowance -= size;
            if (!c.consuming || !c.held.empty()) {
                c.held.push_back(m);
                hold = true;
            }
        }
    }
    if (violation) {
        std::shared_ptr<Link> link;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            link = link_;
        }
        if (link) {
            link->protocol_error("credit.exceeded",
                                 "the peer sent more on channel " + std::to_string(m.channel) +
                                     " than it had credit for");
        }
        return;
    }
    if (hold) {
        return;
    }
    deliver(m);
    consumed(m.channel, m.payload.size());
}

void Mux::deliver(const codec::Message& m) {
    std::uint32_t id = 0;
    std::string body;
    if (codec::is_response(m.type)) {
        if (!split_request_id(m.payload, &id, &body)) {
            std::shared_ptr<Link> link;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                link = link_;
            }
            if (link) {
                link->protocol_error("format.truncated", "a response without a request id");
            }
            return;
        }
        bool wrong_channel = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto it = pending_.find(id);
            wrong_channel = it != pending_.end() && it->second.channel != m.channel;
        }
        if (wrong_channel) {
            // A response belongs on its request's channel (review R-11).
            peer_violation("state.wrong_channel",
                           "the response for request " + std::to_string(id) +
                               " arrived on channel " + std::to_string(m.channel));
            return;
        }
        if (complete(id, 0, body)) {
            return;
        }
        bool late = false;
        std::shared_ptr<Link> link;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            late = timed_out_.count(id) != 0;
            if (late) {
                timed_out_.erase(id);
                ++stats_.late_responses;
            }
            link = link_;
        }
        if (!late && link) {
            // Part 2, 5.5: a response for an unknown identifier is a
            // protocol error.
            link->protocol_error("state.unknown_request",
                                 "a response for request " + std::to_string(id) +
                                     ", which was never sent");
        }
        return;
    }
    if (codec::is_request(m.type)) {
        if (!split_request_id(m.payload, &id, &body)) {
            std::shared_ptr<Link> link;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                link = link_;
            }
            if (link) {
                link->protocol_error("format.truncated", "a request without a request id");
            }
            return;
        }
        if (handlers_.on_request) {
            handlers_.on_request(m.channel, m.type, id, body);
        }
        return;
    }
    if (handlers_.on_message) {
        handlers_.on_message(m.channel, m.type, m.payload);
    }
}

void Mux::consumed(std::uint32_t channel, std::size_t bytes) {
    std::uint32_t grant = 0;
    std::shared_ptr<Link> link;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        Channel& c = channel_locked(channel);
        c.received_unacked += bytes;
        // Credit is granted back in quarters of the window, not per message.
        if (c.received_unacked >= settings_.initial_credit / 4) {
            grant = static_cast<std::uint32_t>(
                c.received_unacked < kMaxCreditGrant ? c.received_unacked : kMaxCreditGrant);
            c.received_unacked -= grant;
            c.receive_allowance += grant;
            ++stats_.credit_sent;
            link = link_;
        }
    }
    if (grant != 0 && link) {
        codec::Credit cr;
        cr.bytes = grant;
        Error e;
        {
            std::lock_guard<std::mutex> send_lock(send_mutex_);
            e = link->send(codec::msg::kCredit, channel, codec::encode(cr));
        }
        if (e.code() == ErrorCode::too_large) {
            // The connection's queue is full: take the grant back and try
            // again shortly; a lost CREDIT would stall the peer (R-06).
            {
                std::lock_guard<std::mutex> lock(mutex_);
                Channel& c = channel_locked(channel);
                c.received_unacked += grant;
                c.receive_allowance -= grant;
                --stats_.credit_sent;
            }
            std::weak_ptr<Mux> weak = shared_from_this();
            timers_.schedule(10, [weak, channel]() {
                if (auto self = weak.lock()) {
                    self->consumed(channel, 0);
                }
            });
        }
    }
}

void Mux::set_consuming(std::uint32_t channel, bool consuming) {
    if (!consuming) {
        std::lock_guard<std::mutex> lock(mutex_);
        channel_locked(channel).consuming = false;
        return;
    }
    // Deliver what was held, in order; new arrivals queue behind it until it
    // is empty.
    for (;;) {
        codec::Message m;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            Channel& c = channel_locked(channel);
            if (c.held.empty()) {
                c.consuming = true;
                return;
            }
            m = std::move(c.held.front());
            c.held.pop_front();
        }
        deliver(m);
        consumed(channel, m.payload.size());
    }
}

bool Mux::complete(std::uint32_t request_id, std::uint32_t result, const std::string& body) {
    Completion done;
    TimerService::TimerId timer = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = pending_.find(request_id);
        if (it == pending_.end()) {
            return false;
        }
        done = std::move(it->second.done);
        timer = it->second.timer;
        pending_.erase(it);
        if (result == codec::TUNNEL_E_TIMEOUT) {
            timed_out_.insert(request_id);
            while (timed_out_.size() > kMaxTimedOutRemembered) {
                timed_out_.erase(timed_out_.begin());
            }
        }
    }
    if (timer != 0 && result != codec::TUNNEL_E_TIMEOUT) {
        timers_.cancel(timer);
    }
    if (done) {
        done(result, body);
    }
    return true;
}

void Mux::fail_all(bool) {
    std::vector<std::pair<Completion, std::uint32_t>> failed;
    std::vector<TimerService::TimerId> timers;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        up_ = false;
        for (auto& kv : pending_) {
            // Sent: the outcome is unknown (ADR-0014). Not sent: certainly
            // not executed.
            failed.push_back(std::make_pair(
                std::move(kv.second.done),
                kv.second.sent ? codec::TUNNEL_E_INTERRUPTED : codec::TUNNEL_E_LINK_DOWN));
            timers.push_back(kv.second.timer);
        }
        pending_.clear();
        channels_.clear();
        queued_total_ = 0;
    }
    for (TimerService::TimerId t : timers) {
        if (t != 0) {
            timers_.cancel(t);
        }
    }
    for (auto& f : failed) {
        if (f.first) {
            f.first(f.second, std::string());
        }
    }
}

std::size_t Mux::queued_bytes(std::uint32_t channel) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = channels_.find(channel);
    return it == channels_.end() ? 0 : it->second.queued;
}

std::size_t Mux::queued_total() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return queued_total_;
}

std::size_t Mux::outstanding() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pending_.size();
}

Mux::Stats Mux::stats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return stats_;
}

}  // namespace link
}  // namespace spancom
