#include "facade/facade.h"

#include <ocidl.h>
#include <olectl.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
#include <cwctype>
#include <deque>
#include <iterator>
#include <new>
#include <list>
#include <set>
#include <thread>

#include "codec/com_variant.h"
#include "codec/messages.h"
#include "codec/session.h"
#include "codec/tunnel_errors.h"
#include "core/text.h"
#include "opc/opc_da.h"
#include "opc/opc_error.h"

namespace spancom {
namespace facade {

using Microsoft::WRL::ComPtr;
namespace msg = codec::msg;

namespace {

// Every COM method body runs inside this (review M-06; coding rule: no
// exception across a COM boundary). An allocation that fails becomes
// E_OUTOFMEMORY, anything else E_FAIL; the client gets an answer and the
// service keeps running.
template <typename F>
HRESULT com_guard(F body) noexcept {
    try {
        return body();
    } catch (const std::bad_alloc&) {
        return E_OUTOFMEMORY;
    } catch (...) {
        return E_FAIL;
    }
}

// The same for a job on a worker or callback thread: an exception ends the
// job, not the thread (and with it the service).
template <typename F>
void job_guard(F& job) noexcept {
    try {
        job();
    } catch (...) {
    }
}

// The name a group has on the remote side: unique per session and fixed.
// The client's names (and SetName, GetGroupByName, duplicate checks) stay in
// the facade, so a rename cannot leave the real server with a stale name
// (review M-08).
std::wstring remote_group_name(opc::OPCHANDLE handle) { return L"SpanCOM " + std::to_wstring(handle); }

// The account of a token as DOMAIN\user; empty when it cannot be read.
std::wstring token_account(HANDLE token) {
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    if (size == 0) return std::wstring();
    std::vector<BYTE> buf(size);
    if (!GetTokenInformation(token, TokenUser, buf.data(), size, &size)) return std::wstring();
    const TOKEN_USER* user = reinterpret_cast<const TOKEN_USER*>(buf.data());
    wchar_t name[256] = {};
    wchar_t domain[256] = {};
    DWORD name_len = 256;
    DWORD domain_len = 256;
    SID_NAME_USE use;
    if (!LookupAccountSidW(nullptr, user->User.Sid, name, &name_len, domain, &domain_len, &use)) {
        return std::wstring();
    }
    return std::wstring(domain) + L"\\" + name;
}

// The calling client's Windows account, for the audit log (SEC-008,
// ADR-0030): from COM while the client's call runs; for a call from inside
// this process (no COM caller), this process's own account.
std::wstring caller_account() {
    HANDLE token = nullptr;
    if (SUCCEEDED(CoImpersonateClient())) {
        if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token)) token = nullptr;
        if (FAILED(CoRevertToSelf())) {
            // Still impersonating: give no account rather than go on.
            if (token != nullptr) CloseHandle(token);
            return std::wstring();
        }
    }
    if (token == nullptr && !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return std::wstring();
    const std::wstring account = token_account(token);
    CloseHandle(token);
    return account;
}

LPWSTR co_string(const std::wstring& s) {
    LPWSTR p = static_cast<LPWSTR>(CoTaskMemAlloc((s.size() + 1) * sizeof(wchar_t)));
    if (p != nullptr) std::memcpy(p, s.c_str(), (s.size() + 1) * sizeof(wchar_t));
    return p;
}

FILETIME ft_of(std::uint64_t v) {
    FILETIME f;
    f.dwLowDateTime = static_cast<DWORD>(v & 0xFFFFFFFFu);
    f.dwHighDateTime = static_cast<DWORD>(v >> 32);
    return f;
}

// One request through the channel layer, waited for: the result (0, or a
// tunnel code as HRESULT) and the response body.
HRESULT call(link::Mux& mux, std::uint32_t channel, std::uint16_t type, const std::string& body,
             std::uint32_t timeout_ms, std::string* response) {
    struct Wait {
        std::mutex m;
        std::condition_variable cv;
        bool done = false;
        std::uint32_t result = 0;
        std::string body;
    };
    std::shared_ptr<Wait> w = std::make_shared<Wait>();
    mux.request(channel, type, body,
                [w](std::uint32_t result, const std::string& b) {
                    {
                        std::lock_guard<std::mutex> lock(w->m);
                        w->done = true;
                        w->result = result;
                        w->body = b;
                    }
                    w->cv.notify_all();
                },
                timeout_ms);
    // The channel layer completes every request exactly once (time-out
    // included), so this wait ends.
    std::unique_lock<std::mutex> lock(w->m);
    w->cv.wait(lock, [&] { return w->done; });
    *response = w->body;
    return static_cast<HRESULT>(w->result);
}

}  // namespace

// ------------------------------------------------------------ group link

// What the session needs to deliver a group's callbacks: the client's sink,
// its group handle, whether data changes are enabled (4.5.6.5), and the
// client's handle for each of the facade's item handles. Shared between the
// group object and the session, so either may go first.
struct GroupLink {
    // An asynchronous call sent and not yet completed (Part 2, 5.4: a link
    // break completes it with a failure per item).
    struct Pending {
        std::uint16_t type = 0;  // kAsyncRead, kAsyncWrite or kRefresh
        DWORD transaction = 0;
        std::vector<opc::OPCHANDLE> items;  // the facade's item handles
        // The cancel ID given to the client; it lives as long as the call
        // is outstanding, and Cancel2 for a finished call fails (review
        // M-05).
        DWORD cancel = 0;
        bool cancelled = false;
        // Status items answered locally, added to the completion (WP-4.5).
        std::vector<codec::ItemValue> extra;
    };
    DWORD next_cancel = 1;
    std::mutex mutex;
    ComPtr<opc::IOPCDataCallback> sink;
    opc::OPCHANDLE client_group = 0;
    BOOL enabled = TRUE;
    std::map<opc::OPCHANDLE, opc::OPCHANDLE> client_of;
    // For the report on link loss (REL-002): the group's and items' active
    // state, and the last value the server sent per item.
    bool active = true;
    std::set<opc::OPCHANDLE> inactive;
    std::map<opc::OPCHANDLE, codec::ItemValue> last;
    // Items whose data change arrived while no callback was connected: their
    // last values form the initial callback when the client connects one
    // (DA 2.05a 4.5.6.3, page 106: the initial OnDataChange after Advise,
    // transaction 0; found by TC-407 in WP-2.10).
    std::set<opc::OPCHANDLE> undelivered;
    std::list<Pending> pending;
    // Status items (WP-4.5): answered by the facade, so a link loss does
    // not touch them.
    std::set<opc::OPCHANDLE> local;

    // Removes the first outstanding call of that type and transaction (0:
    // any type, for a cancel). False when there is none: the completion is
    // then not delivered, because the call has been completed already, for
    // example by the link loss (review M-10; ADR-0014: exactly once).
    bool complete(std::uint16_t type, DWORD transaction, std::vector<codec::ItemValue>* extra = nullptr) {
        for (auto it = pending.begin(); it != pending.end(); ++it) {
            if (it->transaction == transaction && (type == 0 || it->type == type)) {
                if (extra != nullptr) extra->swap(it->extra);
                pending.erase(it);
                return true;
            }
        }
        return false;
    }
};

// ------------------------------------------------------------ counters (WP-4.5)

// For the status items UpdateRate and BufferFill (ADR-0037): data changes
// received per second, and values received since the link last came up
// whose timestamps are older than that moment (they waited in the
// store-and-forward buffer on the server side).
struct DataCounters {
    std::mutex mutex;
    std::uint64_t window_start_ms = 0;
    std::uint32_t in_window = 0;
    std::uint32_t last_rate = 0;
    std::uint64_t up_at_utc = 0;  // FILETIME units; 0: not up yet
    std::uint32_t buffered_since_up = 0;

    void roll(std::uint64_t now) {
        if (now - window_start_ms >= 2000) {
            last_rate = 0;  // nothing at all in the last full second
            window_start_ms = now;
            in_window = 0;
        } else if (now - window_start_ms >= 1000) {
            last_rate = in_window;
            window_start_ms += 1000;
            in_window = 0;
        }
    }
    void on_values(const std::vector<codec::ItemValue>& items) {
        const std::uint64_t now = link::TimerService::now_ms();
        std::lock_guard<std::mutex> lock(mutex);
        roll(now);
        in_window += static_cast<std::uint32_t>(items.size());
        if (up_at_utc == 0) return;
        for (const codec::ItemValue& v : items) {
            if (v.timestamp != 0 && v.timestamp < up_at_utc) ++buffered_since_up;
        }
    }
    void on_link_up(std::uint64_t now_utc) {
        std::lock_guard<std::mutex> lock(mutex);
        up_at_utc = now_utc;
        buffered_since_up = 0;
    }
    std::uint32_t rate() {
        std::lock_guard<std::mutex> lock(mutex);
        roll(link::TimerService::now_ms());
        return last_rate;
    }
    std::uint32_t buffered() {
        std::lock_guard<std::mutex> lock(mutex);
        return buffered_since_up;
    }
};

// ------------------------------------------------------------ session core

struct ServerRecord;

// The session's state outside COM: its channel, the client's shutdown sink,
// and the client's callback thread (Part 2, 5.2: callbacks to a client come
// from a thread of its own, so a slow client delays nobody else).
class SessionCore {
public:
    SessionCore(std::uint32_t channel, std::size_t queue_limit, std::shared_ptr<DataCounters> counters)
        : channel_(channel), queue_limit_(queue_limit), counters_(std::move(counters)) {
        thread_ = std::thread([this] { run(); });
    }
    ~SessionCore() { stop(); }
    std::uint32_t channel() const { return channel_; }

    // What the session needs to be rebuilt after a reconnection (TUN-006),
    // set once OPEN has succeeded; and the link generation it is valid for.
    void set_record(std::weak_ptr<ServerRecord> r) {
        std::lock_guard<std::mutex> lock(mutex_);
        record_ = std::move(r);
    }
    std::shared_ptr<ServerRecord> record() {
        std::lock_guard<std::mutex> lock(mutex_);
        return record_.lock();
    }
    void set_ready(std::uint64_t generation) { ready_generation_ = generation; }
    std::uint64_t ready_generation() const { return ready_generation_; }
    // The client released its server object; a rebuild running meanwhile
    // closes what it opened (review M-04).
    void mark_closed() { closed_ = true; }
    bool closed() const { return closed_; }

    void set_shutdown_sink(ComPtr<opc::IOPCShutdown> sink) {
        std::lock_guard<std::mutex> lock(mutex_);
        shutdown_ = std::move(sink);
    }
    ComPtr<opc::IOPCShutdown> shutdown_sink() {
        std::lock_guard<std::mutex> lock(mutex_);
        return shutdown_;
    }

    void add_group(opc::OPCHANDLE handle, std::weak_ptr<GroupLink> link) {
        std::lock_guard<std::mutex> lock(mutex_);
        groups_[handle] = std::move(link);
    }
    // For the monitor (WP-4.10): the groups and their items (status items
    // included). Each GroupLink is locked alone, after the session's lock.
    void count(std::uint32_t* groups, std::uint32_t* items) {
        std::vector<std::shared_ptr<GroupLink>> all;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (const auto& kv : groups_) {
                if (auto g = kv.second.lock()) all.push_back(g);
            }
        }
        for (const auto& g : all) {
            std::lock_guard<std::mutex> lock(g->mutex);
            ++*groups;
            *items += static_cast<std::uint32_t>(g->client_of.size());
        }
    }
    void remove_group(opc::OPCHANDLE handle) {
        std::lock_guard<std::mutex> lock(mutex_);
        groups_.erase(handle);
    }

    // From the link's threads, in the order the server side sent them: queue
    // the callback and return. The client's callback thread delivers them in
    // that order (DA-005).
    void on_message(std::uint16_t type, const std::string& payload) {
        if (type == msg::kDataChange || type == msg::kReadComplete) {
            codec::ItemValues m;
            codec::CodecError e;
            if (!codec::decode(payload, &m, &e)) return;
            if (type == msg::kDataChange && counters_) counters_->on_values(m.items);  // WP-4.5
            std::shared_ptr<GroupLink> g = group(m.client_group);
            if (!g) return;
            const bool read = type == msg::kReadComplete;
            if (!read && m.transaction == 0) {
                post_data_change(g, std::move(m), payload.size());
                return;
            }
            post([g, m, read] { deliver_values(*g, m, read); });
            return;
        }
        if (type == msg::kWriteComplete) {
            codec::WriteComplete m;
            codec::CodecError e;
            if (!codec::decode(payload, &m, &e)) return;
            std::shared_ptr<GroupLink> g = group(m.client_group);
            if (!g) return;
            post([g, m] { deliver_write(*g, m); });
            return;
        }
        if (type == msg::kCancelComplete) {
            codec::CancelComplete m;
            codec::CodecError e;
            if (!codec::decode(payload, &m, &e)) return;
            std::shared_ptr<GroupLink> g = group(m.client_group);
            if (!g) return;
            post([g, m] {
                ComPtr<opc::IOPCDataCallback> sink;
                opc::OPCHANDLE client_group = 0;
                {
                    std::lock_guard<std::mutex> lock(g->mutex);
                    if (!g->complete(0, m.transaction)) return;  // completed already (review M-10)
                    sink = g->sink;
                    client_group = g->client_group;
                }
                if (sink) sink->OnCancelComplete(m.transaction, client_group);
            });
            return;
        }
        if (type == msg::kShutdownNotice) {
            codec::ShutdownNotice n;
            codec::CodecError e;
            if (!codec::decode(payload, &n, &e)) return;
            const std::wstring reason = n.reason;
            post([this, reason] {
                ComPtr<opc::IOPCShutdown> sink = shutdown_sink();
                if (sink) {
                    std::wstring copy = reason;
                    sink->ShutdownRequest(&copy[0]);
                }
            });
        }
    }

    // The client has connected its callback to the group: the values that
    // arrived before, and were never delivered, go to it once as the initial
    // OnDataChange (transaction 0), in order behind everything queued.
    void replay_undelivered(const std::shared_ptr<GroupLink>& g) {
        post([g] {
            codec::ItemValues m;
            {
                std::lock_guard<std::mutex> lock(g->mutex);
                if (!g->active) {
                    g->undelivered.clear();
                    return;
                }
                m.client_group = g->client_group;
                m.master_quality = static_cast<std::uint32_t>(S_OK);
                for (opc::OPCHANDLE h : g->undelivered) {
                    if (g->inactive.count(h) != 0) continue;
                    auto it = g->last.find(h);
                    if (it == g->last.end()) continue;
                    m.items.push_back(it->second);
                }
                g->undelivered.clear();
            }
            if (!m.items.empty()) deliver_values(*g, m, false);
        });
    }

    // The link has gone (REL-002; Part 2, 5.4): queued behind everything
    // already received, each group reports its active items once as bad,
    // communication failure, with the last value and the time of detection,
    // and its outstanding asynchronous calls complete with a failure.
    void link_lost() {
        FILETIME now;
        GetSystemTimeAsFileTime(&now);
        const std::uint64_t stamp =
            (static_cast<std::uint64_t>(now.dwHighDateTime) << 32) | now.dwLowDateTime;
        std::vector<std::shared_ptr<GroupLink>> all;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (const auto& kv : groups_) {
                if (auto g = kv.second.lock()) all.push_back(g);
            }
        }
        for (const auto& g : all) {
            post([g, stamp] { report_link_lost(*g, stamp); });
        }
    }

    void stop() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
            shutdown_.Reset();
        }
        cv_.notify_all();
        if (thread_.joinable()) thread_.join();
    }

private:
    std::shared_ptr<GroupLink> group(opc::OPCHANDLE handle) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = groups_.find(handle);
        return it == groups_.end() ? nullptr : it->second.lock();
    }

    static void report_link_lost(GroupLink& g, std::uint64_t stamp) {
        std::list<GroupLink::Pending> pending;
        codec::ItemValues bad;
        {
            std::lock_guard<std::mutex> lock(g.mutex);
            pending.swap(g.pending);
            bad.master_quality = static_cast<std::uint32_t>(S_FALSE);
            if (g.active) {
                for (const auto& kv : g.client_of) {
                    if (g.inactive.count(kv.first) != 0) continue;
                    if (g.local.count(kv.first) != 0) continue;  // status items (WP-4.5)
                    codec::ItemValue v;
                    auto it = g.last.find(kv.first);
                    if (it != g.last.end()) v = it->second;
                    v.client = kv.first;
                    v.quality = opc::OPC_QUALITY_COMM_FAILURE;
                    v.timestamp = stamp;
                    v.error = 0;
                    bad.items.push_back(v);
                }
            }
        }
        if (!bad.items.empty()) deliver_values(g, bad, false);
        const std::uint32_t failed = codec::TUNNEL_E_INTERRUPTED;
        for (const GroupLink::Pending& p : pending) {
            if (p.type == msg::kAsyncWrite) {
                codec::WriteComplete w;
                w.transaction = p.transaction;
                w.master_error = static_cast<std::uint32_t>(S_FALSE);
                w.clients.assign(p.items.begin(), p.items.end());
                w.errors.assign(p.items.size(), failed);
                deliver_write(g, w, true);
                continue;
            }
            codec::ItemValues c;
            c.transaction = p.transaction;
            c.master_quality = static_cast<std::uint32_t>(S_FALSE);
            c.master_error = static_cast<std::uint32_t>(S_FALSE);
            for (opc::OPCHANDLE h : p.items) {
                codec::ItemValue v;
                v.client = h;
                v.quality = opc::OPC_QUALITY_COMM_FAILURE;
                v.timestamp = stamp;
                v.error = failed;
                c.items.push_back(v);
            }
            deliver_values(g, c, p.type == msg::kAsyncRead, true);
        }
    }

public:
    // Status items (WP-4.5): a data change of the subscription, and a
    // completion answered locally (no outstanding call is recorded for it).
    void post_status_change(const std::shared_ptr<GroupLink>& g, codec::ItemValues m) {
        const std::size_t size = 64 + 48 * m.items.size();
        post_data_change(g, std::move(m), size);
    }
    void post_local_completion(const std::shared_ptr<GroupLink>& g, codec::ItemValues m, bool read) {
        post([g, m, read] { deliver_values(*g, m, read, true); });
    }

private:
    // OnDataChange or OnReadComplete with the client's handles. Items the
    // client has removed meanwhile are left out. taken: the call was already
    // taken from the outstanding list (the link-loss report); otherwise a
    // completion is delivered only for a call still outstanding (review M-10).
    static void deliver_values(GroupLink& g, const codec::ItemValues& given, bool read, bool taken = false) {
        ComPtr<opc::IOPCDataCallback> sink;
        opc::OPCHANDLE client_group = 0;
        BOOL enabled = TRUE;
        std::vector<opc::OPCHANDLE> clients;
        std::vector<std::size_t> index;
        codec::ItemValues merged;  // with the status items of the call (WP-4.5)
        const codec::ItemValues* use = &given;
        {
            std::lock_guard<std::mutex> lock(g.mutex);
            if (!taken) {
                std::vector<codec::ItemValue> extra;
                if (read) {
                    if (!g.complete(msg::kAsyncRead, given.transaction, &extra)) return;
                } else if (given.transaction != 0) {
                    if (!g.complete(msg::kRefresh, given.transaction, &extra)) return;
                }
                if (!extra.empty()) {
                    merged = given;
                    merged.items.insert(merged.items.end(), extra.begin(), extra.end());
                    use = &merged;
                }
            }
            const codec::ItemValues& m = *use;
            for (const codec::ItemValue& v : m.items) {
                if (SUCCEEDED(static_cast<HRESULT>(v.error)) && v.quality != opc::OPC_QUALITY_COMM_FAILURE &&
                    g.client_of.count(v.client) != 0) {
                    g.last[v.client] = v;
                }
            }
            sink = g.sink;
            client_group = g.client_group;
            enabled = g.enabled;
            if (!sink && !read && m.transaction == 0) {
                for (const codec::ItemValue& v : m.items) {
                    if (g.client_of.count(v.client) != 0) g.undelivered.insert(v.client);
                }
            }
            for (std::size_t i = 0; i < m.items.size(); ++i) {
                auto it = g.client_of.find(m.items[i].client);
                if (it == g.client_of.end()) continue;
                clients.push_back(it->second);
                index.push_back(i);
            }
        }
        if (!sink) return;
        const codec::ItemValues& m = *use;
        // A plain data change while callbacks are disabled is not delivered;
        // a refresh (transaction not 0) and completions are (4.5.6.5).
        if (!read && m.transaction == 0 && (!enabled || clients.empty())) return;
        const DWORD n = static_cast<DWORD>(clients.size());
        std::vector<VARIANT> values(n == 0 ? 1 : n);
        std::vector<WORD> qualities(n == 0 ? 1 : n);
        std::vector<FILETIME> stamps(n == 0 ? 1 : n);
        std::vector<HRESULT> errors(n == 0 ? 1 : n);
        for (DWORD k = 0; k < n; ++k) {
            const codec::ItemValue& v = m.items[index[k]];
            VariantInit(&values[k]);
            qualities[k] = v.quality;
            stamps[k] = ft_of(v.timestamp);
            errors[k] = static_cast<HRESULT>(v.error);
            if (SUCCEEDED(errors[k]) && FAILED(codec::to_variant(v.value, &values[k]))) {
                errors[k] = static_cast<HRESULT>(codec::TUNNEL_E_TYPE_NOT_SUPPORTED);
            }
        }
        if (read) {
            sink->OnReadComplete(m.transaction, client_group, static_cast<HRESULT>(m.master_quality),
                                 static_cast<HRESULT>(m.master_error), n, clients.data(),
                                 values.data(), qualities.data(), stamps.data(), errors.data());
        } else {
            sink->OnDataChange(m.transaction, client_group, static_cast<HRESULT>(m.master_quality),
                               static_cast<HRESULT>(m.master_error), n, clients.data(),
                               values.data(), qualities.data(), stamps.data(), errors.data());
        }
        for (DWORD k = 0; k < n; ++k) VariantClear(&values[k]);
    }

    static void deliver_write(GroupLink& g, const codec::WriteComplete& m, bool taken = false) {
        ComPtr<opc::IOPCDataCallback> sink;
        opc::OPCHANDLE client_group = 0;
        std::vector<opc::OPCHANDLE> clients;
        std::vector<HRESULT> errors;
        {
            std::lock_guard<std::mutex> lock(g.mutex);
            if (!taken && !g.complete(msg::kAsyncWrite, m.transaction)) return;  // review M-10
            sink = g.sink;
            client_group = g.client_group;
            for (std::size_t i = 0; i < m.clients.size(); ++i) {
                auto it = g.client_of.find(m.clients[i]);
                if (it == g.client_of.end()) continue;
                clients.push_back(it->second);
                errors.push_back(static_cast<HRESULT>(i < m.errors.size() ? m.errors[i] : 0));
            }
        }
        if (!sink) return;
        const DWORD n = static_cast<DWORD>(clients.size());
        if (n == 0) {
            clients.push_back(0);
            errors.push_back(S_OK);
        }
        sink->OnWriteComplete(m.transaction, client_group, static_cast<HRESULT>(m.master_error), n,
                              clients.data(), errors.data());
    }

    void post(std::function<void()> job) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_) return;
            jobs_.push_back(std::move(job));
        }
        cv_.notify_all();
    }

    // A data change of the subscription for the client's callback thread
    // (review M-07). Up to the queue limit (64 MiB) wait one by one, in order, so a
    // client that keeps up sees every change (TC-309). A client that does
    // not keep up (it blocks in OnDataChange) costs no more than that: past
    // the limit, the changes of each group are merged into one waiting
    // entry, the newest value per item winning.
    void post_data_change(const std::shared_ptr<GroupLink>& g, codec::ItemValues m, std::size_t size) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_) return;
            // Once a group has a merged entry waiting, its later changes go
            // into it too, so that no older value is delivered after a newer.
            if (queued_bytes_ + size <= queue_limit_ && overflow_.count(m.client_group) == 0) {
                queued_bytes_ += size;
                jobs_.push_back([this, g, m, size] {
                    deliver_values(*g, m, false);
                    std::lock_guard<std::mutex> l(mutex_);
                    queued_bytes_ -= size;
                });
            } else {
                std::shared_ptr<codec::ItemValues>& o = overflow_[m.client_group];
                if (o) {
                    merge_values(o.get(), m);
                } else {
                    o = std::make_shared<codec::ItemValues>(std::move(m));
                    const opc::OPCHANDLE cg = o->client_group;
                    jobs_.push_back([this, g, cg] {
                        std::shared_ptr<codec::ItemValues> merged;
                        {
                            std::lock_guard<std::mutex> l(mutex_);
                            auto it = overflow_.find(cg);
                            if (it == overflow_.end()) return;
                            merged = it->second;
                            overflow_.erase(it);
                        }
                        deliver_values(*g, *merged, false);
                    });
                }
            }
        }
        cv_.notify_all();
    }

    static void merge_values(codec::ItemValues* into, const codec::ItemValues& m) {
        into->master_quality = m.master_quality;
        into->master_error = m.master_error;
        for (const codec::ItemValue& v : m.items) {
            bool found = false;
            for (codec::ItemValue& old : into->items) {
                if (old.client == v.client) {
                    old = v;
                    found = true;
                    break;
                }
            }
            if (!found) into->items.push_back(v);
        }
    }
    void run() {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [this] { return stopping_ || !jobs_.empty(); });
                if (stopping_) break;
                job = std::move(jobs_.front());
                jobs_.pop_front();
            }
            if (SUCCEEDED(com)) job_guard(job);  // review M-06
        }
        if (SUCCEEDED(com)) CoUninitialize();
    }

    std::uint32_t channel_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> jobs_;
    bool stopping_ = false;
    // Review M-07: bytes of data changes waiting, and the merged entries per
    // client group past the limit.
    std::size_t queue_limit_;
    std::shared_ptr<DataCounters> counters_;  // WP-4.5
    std::size_t queued_bytes_ = 0;
    std::map<opc::OPCHANDLE, std::shared_ptr<codec::ItemValues>> overflow_;
    ComPtr<opc::IOPCShutdown> shutdown_;
    std::map<opc::OPCHANDLE, std::weak_ptr<GroupLink>> groups_;
    std::weak_ptr<ServerRecord> record_;
    std::atomic<std::uint64_t> ready_generation_{0};
    std::atomic<bool> closed_{false};
    std::thread thread_;
};

namespace {

// ------------------------------------------------------------ enumerators

// An item's attributes for IEnumOPCItemAttributes: the real server's, with the
// client's handle and the facade's server handle (Part 2, 5.4).
struct ItemAttributes {
    codec::ItemAttribute attribute;
    opc::OPCHANDLE client = 0;
    opc::OPCHANDLE server = 0;
};

// IEnumOPCItemAttributes (DA 2.05a 4.5.8): a snapshot.
class AttributeEnum : public opc::IEnumOPCItemAttributes {
public:
    explicit AttributeEnum(std::vector<ItemAttributes> items) : items_(std::move(items)) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (riid == IID_IUnknown || riid == opc::IID_IEnumOPCItemAttributes) {
            *ppv = static_cast<opc::IEnumOPCItemAttributes*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG r = --refs_;
        if (r == 0) delete this;
        return r;
    }
    STDMETHODIMP Next(ULONG celt, opc::OPCITEMATTRIBUTES** out, ULONG* fetched) override { return com_guard([&]() -> HRESULT {
        if (out == nullptr || fetched == nullptr) return E_INVALIDARG;
        *out = nullptr;
        *fetched = 0;
        const std::size_t left = items_.size() - pos_;
        const ULONG n = static_cast<ULONG>(celt < left ? celt : left);
        if (n > 0) {
            *out = static_cast<opc::OPCITEMATTRIBUTES*>(CoTaskMemAlloc(sizeof(opc::OPCITEMATTRIBUTES) * n));
            if (*out == nullptr) return E_OUTOFMEMORY;
            std::memset(*out, 0, sizeof(opc::OPCITEMATTRIBUTES) * n);
            for (ULONG i = 0; i < n; ++i) {
                const ItemAttributes& x = items_[pos_ + i];
                const codec::ItemAttribute& a = x.attribute;
#pragma warning(suppress : 6385)  // i < n, and n elements were allocated above
                opc::OPCITEMATTRIBUTES& o = (*out)[i];
                o.szAccessPath = co_string(a.access_path);
                o.szItemID = co_string(a.item_id);
                o.bActive = a.active ? TRUE : FALSE;
                o.hClient = x.client;
                o.hServer = x.server;
                o.dwAccessRights = a.access_rights;
                if (!a.blob.empty()) {
                    o.pBlob = static_cast<BYTE*>(CoTaskMemAlloc(a.blob.size()));
                    if (o.pBlob != nullptr) {
                        std::memcpy(o.pBlob, a.blob.data(), a.blob.size());
                        o.dwBlobSize = static_cast<DWORD>(a.blob.size());
                    }
                }
                o.vtRequestedDataType = a.requested_type;
                o.vtCanonicalDataType = a.canonical_type;
                o.dwEUType = static_cast<opc::OPCEUTYPE>(a.eu_type);
                VariantInit(&o.vEUInfo);
                if (FAILED(codec::to_variant(a.eu_info, &o.vEUInfo))) VariantInit(&o.vEUInfo);
            }
            pos_ += n;
        }
        *fetched = n;
        return n == celt ? S_OK : S_FALSE;
    }); }
    STDMETHODIMP Skip(ULONG celt) override { return com_guard([&]() -> HRESULT {
        // Compared before adding: a large count cannot wrap the position
        // on the 32-bit build (review N-04).
        if (celt > items_.size() - pos_) {
            pos_ = items_.size();
            return S_FALSE;
        }
        pos_ += celt;
        return S_OK;
    }); }
    STDMETHODIMP Reset() override { return com_guard([&]() -> HRESULT {
        pos_ = 0;
        return S_OK;
    }); }
    STDMETHODIMP Clone(opc::IEnumOPCItemAttributes** out) override { return com_guard([&]() -> HRESULT {
        if (out == nullptr) return E_INVALIDARG;
        ComPtr<AttributeEnum> c(new AttributeEnum(items_));
        c->pos_ = pos_;
        *out = c.Detach();
        return S_OK;
    }); }

private:
    std::atomic<ULONG> refs_{0};
    std::vector<ItemAttributes> items_;
    std::size_t pos_ = 0;
};

// A COM enumerator over a fixed list: IEnumUnknown (group objects),
// IEnumConnectionPoints and IEnumConnections share this shape.
template <typename I, typename T, const IID* Iid, typename Derived>
class ListEnum : public I {
public:
    explicit ListEnum(std::vector<T> items) : items_(std::move(items)) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (riid == IID_IUnknown || riid == *Iid) {
            *ppv = static_cast<I*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG r = --refs_;
        if (r == 0) delete static_cast<Derived*>(this);  // the full object
        return r;
    }
    STDMETHODIMP Skip(ULONG celt) override { return com_guard([&]() -> HRESULT {
        // Compared before adding: a large count cannot wrap the position
        // on the 32-bit build (review N-04).
        if (celt > items_.size() - pos_) {
            pos_ = items_.size();
            return S_FALSE;
        }
        pos_ += celt;
        return S_OK;
    }); }
    STDMETHODIMP Reset() override { return com_guard([&]() -> HRESULT {
        pos_ = 0;
        return S_OK;
    }); }
    STDMETHODIMP Clone(I** out) override { return com_guard([&]() -> HRESULT {
        if (out == nullptr) return E_POINTER;
        ComPtr<Derived> c(new Derived(items_));
        static_cast<ListEnum*>(c.Get())->pos_ = pos_;
        *out = c.Detach();
        return S_OK;
    }); }

protected:
    std::atomic<ULONG> refs_{0};
    std::vector<T> items_;
    std::size_t pos_ = 0;
};

class UnknownEnum : public ListEnum<IEnumUnknown, ComPtr<IUnknown>, &IID_IEnumUnknown, UnknownEnum> {
public:
    using ListEnum::ListEnum;
    STDMETHODIMP Next(ULONG celt, IUnknown** out, ULONG* fetched) override { return com_guard([&]() -> HRESULT {
        if (out == nullptr || (celt > 1 && fetched == nullptr)) return E_POINTER;
        ULONG n = 0;
        while (n < celt && pos_ < items_.size()) {
            out[n] = items_[pos_++].Get();
            out[n]->AddRef();
            ++n;
        }
        if (fetched != nullptr) *fetched = n;
        return n == celt ? S_OK : S_FALSE;
    }); }
};

class PointEnum
    : public ListEnum<IEnumConnectionPoints, ComPtr<IConnectionPoint>, &IID_IEnumConnectionPoints, PointEnum> {
public:
    using ListEnum::ListEnum;
    STDMETHODIMP Next(ULONG celt, IConnectionPoint** out, ULONG* fetched) override { return com_guard([&]() -> HRESULT {
        if (out == nullptr || (celt > 1 && fetched == nullptr)) return E_POINTER;
        ULONG n = 0;
        while (n < celt && pos_ < items_.size()) {
            out[n] = items_[pos_++].Get();
            out[n]->AddRef();
            ++n;
        }
        if (fetched != nullptr) *fetched = n;
        return n == celt ? S_OK : S_FALSE;
    }); }
};

// One connection: the sink (held) and its cookie.
struct Connection {
    ComPtr<IUnknown> sink;
    DWORD cookie = 0;
};

class ConnectionEnum : public ListEnum<IEnumConnections, Connection, &IID_IEnumConnections, ConnectionEnum> {
public:
    using ListEnum::ListEnum;
    STDMETHODIMP Next(ULONG celt, CONNECTDATA* out, ULONG* fetched) override { return com_guard([&]() -> HRESULT {
        if (out == nullptr || (celt > 1 && fetched == nullptr)) return E_POINTER;
        ULONG n = 0;
        while (n < celt && pos_ < items_.size()) {
            const Connection& c = items_[pos_++];
            out[n].pUnk = c.sink.Get();
            out[n].pUnk->AddRef();
            out[n].dwCookie = c.cookie;
            ++n;
        }
        if (fetched != nullptr) *fetched = n;
        return n == celt ? S_OK : S_FALSE;
    }); }
};

// The connections of a point with at most one sink.
HRESULT enum_connections(IUnknown* sink, IEnumConnections** out) {
    if (out == nullptr) return E_POINTER;
    std::vector<Connection> list;
    if (sink != nullptr) {
        Connection c;
        c.sink = sink;
        c.cookie = 1;
        list.push_back(c);
    }
    ComPtr<ConnectionEnum> e(new ConnectionEnum(std::move(list)));
    *out = e.Detach();
    return S_OK;
}

// The one connection point of a container.
HRESULT enum_points(IConnectionPoint* point, IEnumConnectionPoints** out) {
    if (out == nullptr) return E_POINTER;
    std::vector<ComPtr<IConnectionPoint>> list(1, ComPtr<IConnectionPoint>(point));
    ComPtr<PointEnum> e(new PointEnum(std::move(list)));
    *out = e.Detach();
    return S_OK;
}

// ------------------------------------------------------------ connection point

// The server object's connection point for IOPCShutdown (DA 2.05a 4.4.5):
// one sink, kept in the session core.
class ShutdownPoint : public IConnectionPoint {
public:
    ShutdownPoint(IUnknown* owner, IConnectionPointContainer* container)
        : owner_(owner), container_(container) {}
    void set_core(std::shared_ptr<SessionCore> core) { core_ = std::move(core); }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IConnectionPoint) {
            *ppv = static_cast<IConnectionPoint*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return owner_->AddRef(); }
    STDMETHODIMP_(ULONG) Release() override { return owner_->Release(); }
    STDMETHODIMP GetConnectionInterface(IID* iid) override { return com_guard([&]() -> HRESULT {
        if (iid == nullptr) return E_POINTER;
        *iid = opc::IID_IOPCShutdown;
        return S_OK;
    }); }
    STDMETHODIMP GetConnectionPointContainer(IConnectionPointContainer** c) override { return com_guard([&]() -> HRESULT {
        if (c == nullptr) return E_POINTER;
        *c = container_;
        container_->AddRef();
        return S_OK;
    }); }
    STDMETHODIMP Advise(IUnknown* unk, DWORD* cookie) override { return com_guard([&]() -> HRESULT {
        if (unk == nullptr || cookie == nullptr) return E_POINTER;
        if (!core_) return E_UNEXPECTED;
        ComPtr<opc::IOPCShutdown> sink;
        if (FAILED(unk->QueryInterface(opc::IID_IOPCShutdown,
                                       reinterpret_cast<void**>(sink.GetAddressOf())))) {
            return CONNECT_E_CANNOTCONNECT;
        }
        if (core_->shutdown_sink()) return CONNECT_E_ADVISELIMIT;
        core_->set_shutdown_sink(sink);
        *cookie = 1;
        return S_OK;
    }); }
    STDMETHODIMP Unadvise(DWORD cookie) override { return com_guard([&]() -> HRESULT {
        if (!core_ || cookie != 1 || !core_->shutdown_sink()) return CONNECT_E_NOCONNECTION;
        core_->set_shutdown_sink(ComPtr<opc::IOPCShutdown>());
        return S_OK;
    }); }
    STDMETHODIMP EnumConnections(IEnumConnections** out) override { return com_guard([&]() -> HRESULT {
        if (!core_) return enum_connections(nullptr, out);
        ComPtr<opc::IOPCShutdown> sink = core_->shutdown_sink();
        return enum_connections(sink.Get(), out);
    }); }

private:
    IUnknown* owner_;                       // not owned: the point is part of it
    IConnectionPointContainer* container_;  // not owned: the same object
    std::shared_ptr<SessionCore> core_;
};

// ------------------------------------------------------------ group object

// Names and handles of a server object's groups, shared with the groups so
// that a group the client still holds after the server went away stays safe.
struct GroupRegistry {
    std::mutex mutex;
    std::map<opc::OPCHANDLE, std::wstring> names;  // facade group handle -> name
    opc::OPCHANDLE next_group = 1;
    bool name_taken(const std::wstring& n, opc::OPCHANDLE except) {
        for (const auto& kv : names) {
            if (kv.first != except && kv.second == n) return true;
        }
        return false;
    }
};

template <typename T>
T* co_alloc(std::size_t n) {
    T* p = static_cast<T*>(CoTaskMemAlloc(sizeof(T) * (n == 0 ? 1 : n)));
    if (p != nullptr) std::memset(p, 0, sizeof(T) * (n == 0 ? 1 : n));
    return p;
}

// The group's connection point for IOPCDataCallback (4.5.7): one sink, kept
// in the group link so that the session can reach it.
class DataPoint : public IConnectionPoint {
public:
    DataPoint(IUnknown* owner, IConnectionPointContainer* container, std::shared_ptr<GroupLink> link)
        : owner_(owner), container_(container), link_(std::move(link)) {}
    // Called after a sink was connected (the initial callback).
    void set_on_advised(std::function<void()> f) { on_advised_ = std::move(f); }
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IConnectionPoint) {
            *ppv = static_cast<IConnectionPoint*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return owner_->AddRef(); }
    STDMETHODIMP_(ULONG) Release() override { return owner_->Release(); }
    STDMETHODIMP GetConnectionInterface(IID* iid) override { return com_guard([&]() -> HRESULT {
        if (iid == nullptr) return E_POINTER;
        *iid = opc::IID_IOPCDataCallback;
        return S_OK;
    }); }
    STDMETHODIMP GetConnectionPointContainer(IConnectionPointContainer** c) override { return com_guard([&]() -> HRESULT {
        if (c == nullptr) return E_POINTER;
        *c = container_;
        container_->AddRef();
        return S_OK;
    }); }
    STDMETHODIMP Advise(IUnknown* unk, DWORD* cookie) override { return com_guard([&]() -> HRESULT {
        if (unk == nullptr || cookie == nullptr) return E_POINTER;
        ComPtr<opc::IOPCDataCallback> sink;
        if (FAILED(unk->QueryInterface(opc::IID_IOPCDataCallback,
                                       reinterpret_cast<void**>(sink.GetAddressOf())))) {
            return CONNECT_E_CANNOTCONNECT;
        }
        {
            std::lock_guard<std::mutex> lock(link_->mutex);
            if (link_->sink) return CONNECT_E_ADVISELIMIT;
            link_->sink = sink;
        }
        *cookie = 1;
        if (on_advised_) on_advised_();
        return S_OK;
    }); }
    STDMETHODIMP Unadvise(DWORD cookie) override { return com_guard([&]() -> HRESULT {
        ComPtr<opc::IOPCDataCallback> old;
        {
            std::lock_guard<std::mutex> lock(link_->mutex);
            if (cookie != 1 || !link_->sink) return CONNECT_E_NOCONNECTION;
            old.Swap(link_->sink);
        }
        return S_OK;  // released outside the lock
    }); }
    STDMETHODIMP EnumConnections(IEnumConnections** out) override { return com_guard([&]() -> HRESULT {
        ComPtr<opc::IOPCDataCallback> sink;
        {
            std::lock_guard<std::mutex> lock(link_->mutex);
            sink = link_->sink;
        }
        return enum_connections(sink.Get(), out);
    }); }

private:
    IUnknown* owner_;                       // not owned: the point is part of it
    IConnectionPointContainer* container_;  // not owned: the same object
    std::shared_ptr<GroupLink> link_;
    std::function<void()> on_advised_;
};

// The client's group (DA 2.05a 4.5): the required interfaces of a version
// 2.0 group (4.2.1). Handles: the client sees the facade's own (Part 2, 5.4);
// the remote server sees the facade's item handles as its client handles.
}  // namespace

// ------------------------------------------------------------ status items (WP-4.5)

// One evaluation of everything the status items show (ADR-0037).
struct StatusFrame {
    StatusSnapshot link;
    std::uint32_t update_rate = 0;
    std::uint32_t buffered = 0;
};

std::uint64_t filetime_now() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

// The canonical type of a status item; VT_EMPTY for a name that is none.
VARTYPE status_type(const std::wstring& name) {
    if (name == L"LinkUp") return VT_BOOL;
    if (name == L"LinkState" || name == L"LastError" || name == L"PeerName" || name == L"PeerVersion" ||
        name == L"LicenceState") {
        return VT_BSTR;
    }
    for (const std::wstring& n : status_item_names()) {
        if (n == name) return VT_I4;
    }
    return VT_EMPTY;
}

LONG clamp_i4(std::int64_t v) {
    if (v > 0x7FFFFFFFLL) return 0x7FFFFFFF;
    if (v < -0x7FFFFFFFLL - 1) return static_cast<LONG>(-0x7FFFFFFFLL - 1);
    return static_cast<LONG>(v);
}

// The value in its canonical type.
void status_value(const std::wstring& name, const StatusFrame& f, VARIANT* out) {
    VariantInit(out);
    const StatusSnapshot& s = f.link;
    auto text = [out](const std::string& t) {
        out->vt = VT_BSTR;
        out->bstrVal = SysAllocString(from_utf8(t).c_str());
    };
    auto i4 = [out](std::int64_t v) {
        out->vt = VT_I4;
        out->lVal = clamp_i4(v);
    };
    if (name == L"LinkState") {
        text(s.link_state);
    } else if (name == L"LinkUp") {
        out->vt = VT_BOOL;
        out->boolVal = s.link_up ? VARIANT_TRUE : VARIANT_FALSE;
    } else if (name == L"RoundTripMs") {
        i4(s.round_trip_ms);
    } else if (name == L"LastError") {
        text(s.last_error);
    } else if (name == L"ReconnectCount") {
        i4(s.reconnects);
    } else if (name == L"UpTimeS") {
        i4(s.up_time_s);
    } else if (name == L"PeerName") {
        text(s.peer_name);
    } else if (name == L"PeerVersion") {
        text(s.peer_version);
    } else if (name == L"QueueDepth") {
        i4(static_cast<std::int64_t>(s.queue_bytes > 0x7FFFFFFFull ? 0x7FFFFFFFull : s.queue_bytes));
    } else if (name == L"UpdateRate") {
        i4(f.update_rate);
    } else if (name == L"ClockOffsetMs") {
        i4(s.clock_offset_ms);
    } else if (name == L"BufferFill") {
        i4(f.buffered);
    } else if (name == L"LicenceState") {
        text(s.licence_state);
    }
}

// The status items of one group. Lock order: the group's mutex, then this
// one, then the GroupLink's.
struct StatusGroup {
    struct Item {
        std::wstring name;              // without the branch
        opc::OPCHANDLE client = 0;
        BOOL active = TRUE;
        VARTYPE requested = VT_EMPTY;
        std::wstring text;              // the value as last evaluated
        std::uint64_t changed_at = 0;   // FILETIME units; 0: never evaluated
        bool sent = false;              // the current value went out as a data change
    };
    std::wstring branch;
    std::weak_ptr<GroupLink> link;
    std::weak_ptr<SessionCore> core;
    opc::OPCHANDLE group = 0;  // the facade's group handle (the messages' client group)
    std::mutex mutex;
    std::map<opc::OPCHANDLE, Item> items;
    bool active = true;
    DWORD rate = 0;
    std::uint64_t last_pump_ms = 0;

    // An item ID under the branch: true, with the name after "<branch>.".
    bool claims(const std::wstring& id, std::wstring* name) const {
        const std::wstring prefix = branch + L".";
        if (branch.empty() || id.size() <= prefix.size() || id.compare(0, prefix.size(), prefix) != 0) {
            return false;
        }
        *name = id.substr(prefix.size());
        return true;
    }

    // Under mutex: the value for the client, in the requested type.
    HRESULT evaluate_locked(Item& it, const StatusFrame& f, std::uint64_t now, VARIANT* out) {
        VariantInit(out);
        VARIANT v;
        status_value(it.name, f, &v);
        VARIANT t;
        VariantInit(&t);
        std::wstring text;
        if (SUCCEEDED(VariantChangeType(&t, &v, 0, VT_BSTR)) && t.bstrVal != nullptr) text = t.bstrVal;
        VariantClear(&t);
        if (it.changed_at == 0 || text != it.text) {
            it.text = text;
            it.changed_at = now;
            it.sent = false;
        }
        if (it.requested == VT_EMPTY || it.requested == v.vt) {
            *out = v;
            return S_OK;
        }
        const HRESULT hr = VariantChangeType(out, &v, 0, it.requested);
        VariantClear(&v);
        if (FAILED(hr)) {
            VariantClear(out);
            return opc::OPC_E_BADTYPE;
        }
        return S_OK;
    }

    codec::ItemValue item_value_locked(opc::OPCHANDLE h, Item& it, const StatusFrame& f, std::uint64_t now) {
        codec::ItemValue x;
        x.client = h;
        VARIANT v;
        HRESULT e = evaluate_locked(it, f, now, &v);
        if (SUCCEEDED(e)) e = codec::to_value(v, &x.value);
        VariantClear(&v);
        x.error = static_cast<std::uint32_t>(e);
        x.quality = SUCCEEDED(e) ? opc::OPC_QUALITY_GOOD : static_cast<std::uint16_t>(0);
        x.timestamp = it.changed_at;
        return x;
    }

    // Values for the given handles (those that are status items).
    std::vector<codec::ItemValue> values(const std::vector<opc::OPCHANDLE>& hs, const StatusFrame& f) {
        const std::uint64_t now = filetime_now();
        std::vector<codec::ItemValue> out;
        std::lock_guard<std::mutex> lock(mutex);
        for (opc::OPCHANDLE h : hs) {
            auto it = items.find(h);
            if (it != items.end()) out.push_back(item_value_locked(h, it->second, f, now));
        }
        return out;
    }

    std::vector<opc::OPCHANDLE> active_handles() {
        std::vector<opc::OPCHANDLE> out;
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto& kv : items) {
            if (kv.second.active) out.push_back(kv.first);
        }
        return out;
    }

    // The subscription (DA 2.05a 4.5.6): changed active items, at the
    // group's update rate, while the group is active.
    void pump(const StatusFrame& f, std::uint64_t now_ms) {
        codec::ItemValues m;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (!active || items.empty()) return;
            if (last_pump_ms != 0 && now_ms - last_pump_ms < rate) return;
            last_pump_ms = now_ms;
            const std::uint64_t now = filetime_now();
            for (auto& kv : items) {
                if (!kv.second.active) continue;
                codec::ItemValue x = item_value_locked(kv.first, kv.second, f, now);
                if (kv.second.sent) continue;
                kv.second.sent = true;
                m.items.push_back(x);
            }
        }
        if (m.items.empty()) return;
        std::shared_ptr<SessionCore> c = core.lock();
        std::shared_ptr<GroupLink> g = link.lock();
        if (!c || !g) return;
        m.client_group = group;
        c->post_status_change(g, std::move(m));
    }
};

namespace {

class FacadeGroup : public opc::IOPCItemMgt,
                    public opc::IOPCGroupStateMgt,
                    public opc::IOPCSyncIO,
                    public opc::IOPCAsyncIO2,
                    public IConnectionPointContainer {
public:
    struct State {
        std::wstring name;
        opc::OPCHANDLE handle = 0;         // the facade's, given to the client
        opc::OPCHANDLE client_group = 0;   // the client's
        std::uint32_t remote_group = 0;    // the remote server's
        // The session generation remote_group (and the items' remote
        // handles) belong to; a call uses them only in that generation
        // (review C-03). remote_error: why the group could not be made again
        // at the last rebuild.
        std::uint64_t remote_gen = 0;
        HRESULT remote_error = S_OK;
        DWORD rate = 0;                    // revised by the server
        BOOL active = TRUE;
        LONG time_bias = 0;
        FLOAT deadband = 0.0f;
        DWORD lcid = 0;
        bool has_time_bias = false;  // given by the client (else the server's own)
        bool has_deadband = false;
        std::wstring status_branch;  // WP-4.5: empty, no status items
    };
    FacadeGroup(std::shared_ptr<Facade> facade, std::shared_ptr<SessionCore> core,
                std::shared_ptr<GroupRegistry> registry, const State& st)
        : facade_(std::move(facade)),
          core_(std::move(core)),
          registry_(std::move(registry)),
          st_(st),
          link_(std::make_shared<GroupLink>()),
          point_(static_cast<opc::IOPCItemMgt*>(this), static_cast<IConnectionPointContainer*>(this),
                 link_) {
        link_->client_group = st.client_group;
        link_->active = st.active != FALSE;
        core_->add_group(st.handle, link_);
        std::shared_ptr<SessionCore> session = core_;
        std::weak_ptr<GroupLink> weak_link = link_;
        point_.set_on_advised([session, weak_link] {
            if (auto l = weak_link.lock()) session->replay_undelivered(l);
        });
        if (!st.status_branch.empty()) {  // WP-4.5
            status_ = std::make_shared<StatusGroup>();
            status_->branch = st.status_branch;
            status_->link = link_;
            status_->core = core_;
            status_->group = st.handle;
            status_->active = st.active != FALSE;
            status_->rate = st.rate;
            facade_->register_status_group(status_);
        }
    }
    ~FacadeGroup() { core_->remove_group(st_.handle); }

    void mark_removed() {
        std::lock_guard<std::mutex> lock(mutex_);
        removed_ = true;
        core_->remove_group(st_.handle);
    }
    // The remote group, when its handle belongs to the session's current
    // generation (review C-03); false when the group does not exist there.
    bool remote_group_now(std::uint32_t* out) {
        std::lock_guard<std::mutex> lock(mutex_);
        *out = st_.remote_group;
        return st_.remote_gen == core_->ready_generation();
    }
    opc::OPCHANDLE handle() const { return st_.handle; }  // fixed at creation
    void set_record(std::weak_ptr<ServerRecord> r) { rec_ = std::move(r); }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        *ppv = nullptr;
        if (riid == IID_IUnknown || riid == opc::IID_IOPCItemMgt) {
            *ppv = static_cast<opc::IOPCItemMgt*>(this);
        } else if (riid == opc::IID_IOPCGroupStateMgt) {
            *ppv = static_cast<opc::IOPCGroupStateMgt*>(this);
        } else if (riid == opc::IID_IOPCSyncIO) {
            *ppv = static_cast<opc::IOPCSyncIO*>(this);
        } else if (riid == opc::IID_IOPCAsyncIO2) {
            *ppv = static_cast<opc::IOPCAsyncIO2*>(this);
        } else if (riid == IID_IConnectionPointContainer) {
            *ppv = static_cast<IConnectionPointContainer*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG r = --refs_;
        if (r == 0) delete this;
        return r;
    }

    // After a reconnection (TUN-006): the group and its items again on the
    // remote side, on the session's channel, with the facade's own handles
    // as before; then a refresh brings current values. The result of a
    // tunnel failure, or S_OK (items the server refuses now stay bad).
    HRESULT replay(link::Mux& mux, std::uint32_t channel, std::uint32_t timeout_ms,
                   std::uint64_t generation) {
        codec::AddGroup g;
        codec::AddItems add;
        std::vector<opc::OPCHANDLE> handles;
        bool refresh = false;
        bool have_group = false;  // made on this generation by an earlier attempt
        std::uint32_t remote = 0;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (removed_) return S_OK;
            have_group = st_.remote_gen == generation;
            remote = st_.remote_group;
            g.name = remote_group_name(st_.handle);
            g.active = st_.active != FALSE;
            g.update_rate = st_.rate;
            g.client_group = st_.handle;
            g.has_time_bias = st_.has_time_bias;
            g.time_bias = st_.time_bias;
            g.has_deadband = st_.has_deadband;
            g.deadband = st_.deadband;
            g.lcid = st_.lcid;
            for (const auto& kv : items_) {
                codec::ItemDef d;
                d.access_path = kv.second.path;
                d.item_id = kv.second.id;
                d.active = kv.second.active != FALSE;
                d.client = kv.first;
                d.requested_type = kv.second.requested;
                d.blob = kv.second.blob;
                add.items.push_back(d);
                handles.push_back(kv.first);
                if (kv.second.active) refresh = st_.active != FALSE;
            }
        }
        std::string body;
        codec::AddGroupResult gr;
        codec::CodecError e;
        HRESULT hr = S_OK;
        if (have_group) {
            // Only the items are missing (review M-02): the group is not made
            // twice.
            gr.server_group = remote;
        } else {
            hr = call(mux, channel, msg::kAddGroup, codec::encode(g), timeout_ms, &body);
            if (FAILED(hr)) return hr;
            if (!codec::decode(body, &gr, &e)) return static_cast<HRESULT>(codec::TUNNEL_E_PROTOCOL);
        }
        if (!have_group && FAILED(static_cast<HRESULT>(gr.result))) {
            // The group stays bad; its old handles are never used on the new
            // session (review C-03): remote_gen stays the old generation.
            std::lock_guard<std::mutex> lock(mutex_);
            st_.remote_error = static_cast<HRESULT>(gr.result);
            return S_OK;
        }
        if (!have_group) {
            std::lock_guard<std::mutex> lock(mutex_);
            st_.remote_group = gr.server_group;
            st_.remote_gen = generation;
            st_.remote_error = S_OK;
            // Until the items are made again, none of them has a handle on
            // the new session.
            for (auto& kv : items_) {
                kv.second.remote = 0;
                kv.second.remote_error = static_cast<HRESULT>(codec::TUNNEL_E_SERVER_UNAVAILABLE);
            }
            items_pending_ = !items_.empty();
        }
        if (handles.empty()) {
            std::lock_guard<std::mutex> lock(mutex_);
            items_pending_ = false;
            return S_OK;
        }
        add.server_group = gr.server_group;
        hr = call(mux, channel, msg::kAddItems, codec::encode(add), timeout_ms, &body);
        if (FAILED(hr)) return hr;
        codec::AddItemsResult ar;
        if (!codec::decode(body, &ar, &e)) return static_cast<HRESULT>(codec::TUNNEL_E_PROTOCOL);
        if (FAILED(static_cast<HRESULT>(ar.result)) || ar.items.size() != handles.size()) {
            // The items stay without a handle (set above): they fail locally.
            return S_OK;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (std::size_t i = 0; i < handles.size(); ++i) {
                auto it = items_.find(handles[i]);
                if (it == items_.end()) continue;
                const HRESULT ie = static_cast<HRESULT>(ar.items[i].error);
                it->second.remote = SUCCEEDED(ie) ? ar.items[i].server : 0;
                it->second.remote_error = SUCCEEDED(ie) ? S_OK : ie;
            }
            items_pending_ = false;
        }
        if (refresh) {
            // Transaction 0: the values arrive as ordinary data changes.
            codec::Refresh r;
            r.server_group = gr.server_group;
            r.transaction = 0;
            r.source = static_cast<std::uint8_t>(opc::OPC_DS_CACHE);
            mux.send(channel, msg::kRefresh, codec::encode(r));
        }
        return S_OK;
    }

    // Whether the last rebuild left this group, or its items, to be made
    // again on the session of this generation (review M-02).
    bool needs_replay(std::uint64_t generation) {
        std::lock_guard<std::mutex> lock(mutex_);
        return !removed_ && (st_.remote_gen != generation || items_pending_);
    }

    // ---- Status items (WP-4.5, ADR-0037). Each call splits the handles:
    // status items are answered here, the rest go the usual way, and the
    // results are merged in the client's order.
    bool split_status(DWORD n, const opc::OPCHANDLE* h, std::vector<DWORD>* real, std::vector<DWORD>* local) {
        if (!status_ || h == nullptr || n == 0) return false;
        std::lock_guard<std::mutex> lock(status_->mutex);
        for (DWORD i = 0; i < n; ++i) (status_->items.count(h[i]) != 0 ? local : real)->push_back(i);
        return !local->empty();
    }
    template <typename T>
    static std::vector<T> gather(const T* a, const std::vector<DWORD>& idx) {
        std::vector<T> out;
        for (DWORD i : idx) out.push_back(a[i]);
        return out;
    }
    StatusFrame frame() const {
        StatusFrame f;
        f.link = facade_->status_snapshot();
        f.update_rate = facade_->update_rate();
        f.buffered = facade_->last_replay_values();
        return f;
    }
    DWORD local_cancel() {
        std::lock_guard<std::mutex> lock(link_->mutex);
        const DWORD id = link_->next_cancel++;
        if (link_->next_cancel == 0) link_->next_cancel = 1;
        return id;
    }
    void post_local(const std::vector<codec::ItemValue>& values, DWORD transid, bool read) {
        codec::ItemValues m;
        m.client_group = st_.handle;
        m.transaction = transid;
        m.items = values;
        core_->post_local_completion(link_, m, read);
    }
    // Errors of the real part (by call_real, on the gathered handles) and of
    // the status part (by do_local, per index), merged.
    template <typename Real, typename Local>
    static HRESULT merge_errors(DWORD n, const std::vector<DWORD>& real, const std::vector<DWORD>& local,
                                HRESULT** errors, Real call_real, Local do_local) {
        HRESULT* sub = nullptr;
        HRESULT hr = S_OK;
        if (!real.empty()) {
            hr = call_real(&sub);
            if (FAILED(hr)) return hr;
        }
        *errors = co_alloc<HRESULT>(n);
        if (*errors == nullptr) {
            CoTaskMemFree(sub);
            return E_OUTOFMEMORY;
        }
        bool ok = hr == S_OK;
        for (std::size_t k = 0; k < real.size(); ++k) {
            (*errors)[real[k]] = sub != nullptr ? sub[k] : E_FAIL;
            if (FAILED((*errors)[real[k]])) ok = false;
        }
        CoTaskMemFree(sub);
        for (DWORD i : local) {
            (*errors)[i] = do_local(i);
            if (FAILED((*errors)[i])) ok = false;
        }
        return ok ? S_OK : S_FALSE;
    }
    HRESULT remove_status(opc::OPCHANDLE h) {
        {
            std::lock_guard<std::mutex> lock(status_->mutex);
            if (status_->items.erase(h) == 0) return opc::OPC_E_INVALIDHANDLE;
        }
        std::lock_guard<std::mutex> lock(link_->mutex);
        link_->client_of.erase(h);
        link_->inactive.erase(h);
        link_->last.erase(h);
        link_->undelivered.erase(h);
        link_->local.erase(h);
        return S_OK;
    }
    HRESULT set_status_active(opc::OPCHANDLE h, BOOL active) {
        {
            std::lock_guard<std::mutex> lock(status_->mutex);
            auto it = status_->items.find(h);
            if (it == status_->items.end()) return opc::OPC_E_INVALIDHANDLE;
            if (active && !it->second.active) it->second.sent = false;  // a newly active item reports
            it->second.active = active;
        }
        std::lock_guard<std::mutex> lock(link_->mutex);
        if (active) {
            link_->inactive.erase(h);
        } else {
            link_->inactive.insert(h);
        }
        return S_OK;
    }
    HRESULT set_status_client(opc::OPCHANDLE h, opc::OPCHANDLE client) {
        {
            std::lock_guard<std::mutex> lock(status_->mutex);
            auto it = status_->items.find(h);
            if (it == status_->items.end()) return opc::OPC_E_INVALIDHANDLE;
            it->second.client = client;
        }
        std::lock_guard<std::mutex> lock(link_->mutex);
        link_->client_of[h] = client;
        return S_OK;
    }
    // A requested type the value converts to, or OPC_E_BADTYPE.
    static HRESULT check_type(const std::wstring& name, VARTYPE want, const StatusFrame& f) {
        if (want == VT_EMPTY) return S_OK;
        VARIANT v;
        status_value(name, f, &v);
        VARIANT t;
        VariantInit(&t);
        const HRESULT hr = VariantChangeType(&t, &v, 0, want);
        VariantClear(&t);
        VariantClear(&v);
        return SUCCEEDED(hr) ? S_OK : opc::OPC_E_BADTYPE;
    }
    HRESULT set_status_type(opc::OPCHANDLE h, VARTYPE want, const StatusFrame& f) {
        std::lock_guard<std::mutex> lock(status_->mutex);
        auto it = status_->items.find(h);
        if (it == status_->items.end()) return opc::OPC_E_INVALIDHANDLE;
        const HRESULT hr = check_type(it->second.name, want, f);
        if (SUCCEEDED(hr)) {
            it->second.requested = want;
            it->second.sent = false;
        }
        return hr;
    }

    HRESULT add_or_validate(DWORD n, opc::OPCITEMDEF* defs, BOOL blob_update,
                            opc::OPCITEMRESULT** results, HRESULT** errors, bool validate) {
        if (!status_ || n == 0 || defs == nullptr || results == nullptr || errors == nullptr) {
            return add_or_validate_real(n, defs, blob_update, results, errors, validate);
        }
        std::vector<DWORD> real;
        std::vector<DWORD> local;
        std::vector<std::wstring> names(n);
        for (DWORD i = 0; i < n; ++i) {
            const std::wstring id = defs[i].szItemID != nullptr ? defs[i].szItemID : L"";
            (status_->claims(id, &names[i]) ? local : real).push_back(i);
        }
        if (local.empty()) return add_or_validate_real(n, defs, blob_update, results, errors, validate);
        *results = nullptr;
        *errors = nullptr;
        opc::OPCITEMRESULT* sr = nullptr;
        HRESULT* se = nullptr;
        HRESULT hr = S_OK;
        if (!real.empty()) {
            std::vector<opc::OPCITEMDEF> sub = gather(defs, real);
            hr = add_or_validate_real(static_cast<DWORD>(sub.size()), sub.data(), blob_update, &sr, &se, validate);
            if (FAILED(hr)) return hr;
            if (sr == nullptr || se == nullptr) {  // never on success; checked all the same
                CoTaskMemFree(sr);
                CoTaskMemFree(se);
                return E_FAIL;
            }
        }
        *results = co_alloc<opc::OPCITEMRESULT>(n);
        *errors = co_alloc<HRESULT>(n);
        if (*results == nullptr || *errors == nullptr) {
            for (std::size_t k = 0; sr != nullptr && k < real.size(); ++k) CoTaskMemFree(sr[k].pBlob);
            CoTaskMemFree(sr);
            CoTaskMemFree(se);
            CoTaskMemFree(*results);
            CoTaskMemFree(*errors);
            *results = nullptr;
            *errors = nullptr;
            return E_OUTOFMEMORY;
        }
        bool ok = hr == S_OK;
        for (std::size_t k = 0; sr != nullptr && se != nullptr && k < real.size(); ++k) {
            (*results)[real[k]] = sr[k];  // the blob goes with it
            (*errors)[real[k]] = se[k];
            if (FAILED(se[k])) ok = false;
        }
        CoTaskMemFree(sr);
        CoTaskMemFree(se);
        const StatusFrame f = frame();
        for (DWORD i : local) {
            const VARTYPE type = status_type(names[i]);
            HRESULT e = type == VT_EMPTY ? opc::OPC_E_UNKNOWNITEMID
                                         : check_type(names[i], defs[i].vtRequestedDataType, f);
            (*errors)[i] = e;
            if (FAILED(e)) {
                ok = false;
                continue;
            }
            opc::OPCITEMRESULT& out = (*results)[i];
            out.vtCanonicalDataType = type;
            out.dwAccessRights = opc::OPC_READABLE;
            if (validate) continue;
            opc::OPCHANDLE handle = 0;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (removed_) {
                    (*errors)[i] = E_FAIL;
                    ok = false;
                    continue;
                }
                handle = next_item_++;
                std::lock_guard<std::mutex> sl(status_->mutex);
                StatusGroup::Item it;
                it.name = names[i];
                it.client = defs[i].hClient;
                it.active = defs[i].bActive;
                it.requested = defs[i].vtRequestedDataType;
                status_->items[handle] = it;
            }
            {
                std::lock_guard<std::mutex> ll(link_->mutex);
                link_->client_of[handle] = defs[i].hClient;
                link_->local.insert(handle);
                if (defs[i].bActive == FALSE) link_->inactive.insert(handle);
            }
            out.hServer = handle;
        }
        return ok ? S_OK : S_FALSE;
    }

    // The status items for CloneGroup: their definitions as added.
    struct StatusDef {
        std::wstring id;
        BOOL active = TRUE;
        opc::OPCHANDLE client = 0;
        VARTYPE requested = VT_EMPTY;
    };
    std::vector<StatusDef> status_defs() {
        std::vector<StatusDef> out;
        if (!status_) return out;
        std::lock_guard<std::mutex> lock(status_->mutex);
        for (const auto& kv : status_->items) {
            StatusDef d;
            d.id = status_->branch + L"." + kv.second.name;
            d.active = kv.second.active;
            d.client = kv.second.client;
            d.requested = kv.second.requested;
            out.push_back(d);
        }
        return out;
    }
    // For the item enumerator.
    std::vector<ItemAttributes> status_attributes() {
        std::vector<ItemAttributes> out;
        if (!status_) return out;
        std::lock_guard<std::mutex> lock(status_->mutex);
        for (const auto& kv : status_->items) {
            ItemAttributes x;
            x.attribute.item_id = status_->branch + L"." + kv.second.name;
            x.attribute.active = kv.second.active != FALSE;
            x.attribute.client = kv.first;
            x.attribute.access_rights = opc::OPC_READABLE;
            x.attribute.requested_type = kv.second.requested;
            x.attribute.canonical_type = status_type(kv.second.name);
            x.client = kv.second.client;
            x.server = kv.first;
            out.push_back(x);
        }
        return out;
    }
    bool has_real_items() {
        std::lock_guard<std::mutex> lock(mutex_);
        return !items_.empty();
    }

    STDMETHODIMP RemoveItems(DWORD n, opc::OPCHANDLE* h, HRESULT** errors) override { return com_guard([&]() -> HRESULT {
        std::vector<DWORD> real;
        std::vector<DWORD> local;
        if (errors == nullptr || !split_status(n, h, &real, &local)) return real_remove_items(n, h, errors);
        *errors = nullptr;
        std::vector<opc::OPCHANDLE> rh = gather(h, real);
        return merge_errors(n, real, local, errors,
                            [&](HRESULT** sub) { return real_remove_items(static_cast<DWORD>(rh.size()), rh.data(), sub); },
                            [&](DWORD i) { return remove_status(h[i]); });
    }); }
    STDMETHODIMP SetActiveState(DWORD n, opc::OPCHANDLE* h, BOOL active, HRESULT** errors) override { return com_guard([&]() -> HRESULT {
        std::vector<DWORD> real;
        std::vector<DWORD> local;
        if (errors == nullptr || !split_status(n, h, &real, &local)) return real_set_active(n, h, active, errors);
        *errors = nullptr;
        std::vector<opc::OPCHANDLE> rh = gather(h, real);
        return merge_errors(n, real, local, errors,
                            [&](HRESULT** sub) { return real_set_active(static_cast<DWORD>(rh.size()), rh.data(), active, sub); },
                            [&](DWORD i) { return set_status_active(h[i], active); });
    }); }
    STDMETHODIMP SetClientHandles(DWORD n, opc::OPCHANDLE* h, opc::OPCHANDLE* clients,
                                  HRESULT** errors) override { return com_guard([&]() -> HRESULT {
        std::vector<DWORD> real;
        std::vector<DWORD> local;
        if (errors == nullptr || clients == nullptr || !split_status(n, h, &real, &local)) {
            return real_set_client_handles(n, h, clients, errors);
        }
        *errors = nullptr;
        std::vector<opc::OPCHANDLE> rh = gather(h, real);
        std::vector<opc::OPCHANDLE> rc = gather(static_cast<const opc::OPCHANDLE*>(clients), real);
        return merge_errors(n, real, local, errors,
                            [&](HRESULT** sub) {
                                return real_set_client_handles(static_cast<DWORD>(rh.size()), rh.data(), rc.data(), sub);
                            },
                            [&](DWORD i) { return set_status_client(h[i], clients[i]); });
    }); }
    STDMETHODIMP SetDatatypes(DWORD n, opc::OPCHANDLE* h, VARTYPE* types, HRESULT** errors) override { return com_guard([&]() -> HRESULT {
        std::vector<DWORD> real;
        std::vector<DWORD> local;
        if (errors == nullptr || types == nullptr || !split_status(n, h, &real, &local)) {
            return real_set_datatypes(n, h, types, errors);
        }
        *errors = nullptr;
        std::vector<opc::OPCHANDLE> rh = gather(h, real);
        std::vector<VARTYPE> rt = gather(static_cast<const VARTYPE*>(types), real);
        const StatusFrame f = frame();
        return merge_errors(n, real, local, errors,
                            [&](HRESULT** sub) { return real_set_datatypes(static_cast<DWORD>(rh.size()), rh.data(), rt.data(), sub); },
                            [&](DWORD i) { return set_status_type(h[i], types[i], f); });
    }); }
    STDMETHODIMP Read(opc::OPCDATASOURCE source, DWORD n, opc::OPCHANDLE* h,
                      opc::OPCITEMSTATE** values, HRESULT** errors) override { return com_guard([&]() -> HRESULT {
        std::vector<DWORD> real;
        std::vector<DWORD> local;
        if (values == nullptr || errors == nullptr || (source != opc::OPC_DS_CACHE && source != opc::OPC_DS_DEVICE) ||
            !split_status(n, h, &real, &local)) {
            return real_sync_read(source, n, h, values, errors);
        }
        *values = nullptr;
        *errors = nullptr;
        opc::OPCITEMSTATE* sv = nullptr;
        HRESULT* se = nullptr;
        HRESULT hr = S_OK;
        if (!real.empty()) {
            // A failure of the real part as a whole fails those items only:
            // the status items answer while the link is down.
            std::vector<opc::OPCHANDLE> rh = gather(h, real);
            hr = real_sync_read(source, static_cast<DWORD>(rh.size()), rh.data(), &sv, &se);
        }
        *values = co_alloc<opc::OPCITEMSTATE>(n);
        *errors = co_alloc<HRESULT>(n);
        if (*values == nullptr || *errors == nullptr) {
            for (std::size_t k = 0; sv != nullptr && k < real.size(); ++k) VariantClear(&sv[k].vDataValue);
            CoTaskMemFree(sv);
            CoTaskMemFree(se);
            CoTaskMemFree(*values);
            CoTaskMemFree(*errors);
            *values = nullptr;
            *errors = nullptr;
            return E_OUTOFMEMORY;
        }
        bool ok = hr == S_OK;
        for (std::size_t k = 0; k < real.size(); ++k) {
            const DWORD i = real[k];
            if (FAILED(hr) || sv == nullptr || se == nullptr) {
                VariantInit(&(*values)[i].vDataValue);
                (*errors)[i] = FAILED(hr) ? hr : E_FAIL;
                ok = false;
            } else {
                (*values)[i] = sv[k];  // the value goes with it
                (*errors)[i] = se[k];
                if (FAILED(se[k])) ok = false;
            }
        }
        CoTaskMemFree(sv);
        CoTaskMemFree(se);
        const StatusFrame f = frame();
        const std::uint64_t now = filetime_now();
        std::lock_guard<std::mutex> lock(status_->mutex);
        for (DWORD i : local) {
            opc::OPCITEMSTATE& out = (*values)[i];
            auto it = status_->items.find(h[i]);
            if (it == status_->items.end()) {  // removed meanwhile
                VariantInit(&out.vDataValue);
                (*errors)[i] = opc::OPC_E_INVALIDHANDLE;
                ok = false;
                continue;
            }
            const HRESULT e = status_->evaluate_locked(it->second, f, now, &out.vDataValue);
            out.hClient = it->second.client;
            out.wQuality = SUCCEEDED(e) ? opc::OPC_QUALITY_GOOD : static_cast<WORD>(0);
            out.ftTimeStamp = ft_of(it->second.changed_at);
            (*errors)[i] = e;
            if (FAILED(e)) ok = false;
        }
        return ok ? S_OK : S_FALSE;
    }); }
    STDMETHODIMP Write(DWORD n, opc::OPCHANDLE* h, VARIANT* v, HRESULT** errors) override { return com_guard([&]() -> HRESULT {
        std::vector<DWORD> real;
        std::vector<DWORD> local;
        if (errors == nullptr || v == nullptr || !split_status(n, h, &real, &local)) {
            return real_sync_write(n, h, v, errors);
        }
        *errors = nullptr;
        std::vector<opc::OPCHANDLE> rh = gather(h, real);
        std::vector<VARIANT> rv = gather(static_cast<const VARIANT*>(v), real);  // shallow: not cleared here
        return merge_errors(n, real, local, errors,
                            [&](HRESULT** sub) { return real_sync_write(static_cast<DWORD>(rh.size()), rh.data(), rv.data(), sub); },
                            [&](DWORD) { return opc::OPC_E_BADRIGHTS; });
    }); }
    STDMETHODIMP Read(DWORD n, opc::OPCHANDLE* h, DWORD transid, DWORD* cancel,
                      HRESULT** errors) override { return com_guard([&]() -> HRESULT {
        std::vector<DWORD> real;
        std::vector<DWORD> local;
        if (cancel == nullptr || errors == nullptr || !split_status(n, h, &real, &local)) {
            return real_async_read(n, h, transid, cancel, errors, nullptr);
        }
        *errors = nullptr;
        if (!has_sink()) return CONNECT_E_NOCONNECTION;  // 4.5.6.1
        const std::vector<codec::ItemValue> extra = status_->values(gather(h, local), frame());
        if (real.empty()) {
            *errors = co_alloc<HRESULT>(n);
            if (*errors == nullptr) return E_OUTOFMEMORY;
            *cancel = local_cancel();
            post_local(extra, transid, true);
            return S_OK;
        }
        std::vector<opc::OPCHANDLE> rh = gather(h, real);
        return merge_errors(n, real, local, errors,
                            [&](HRESULT** sub) {
                                return real_async_read(static_cast<DWORD>(rh.size()), rh.data(), transid, cancel, sub,
                                                       &extra);
                            },
                            [&](DWORD) { return S_OK; });
    }); }
    STDMETHODIMP Write(DWORD n, opc::OPCHANDLE* h, VARIANT* v, DWORD transid, DWORD* cancel,
                       HRESULT** errors) override { return com_guard([&]() -> HRESULT {
        std::vector<DWORD> real;
        std::vector<DWORD> local;
        if (v == nullptr || cancel == nullptr || errors == nullptr || !split_status(n, h, &real, &local)) {
            return real_async_write(n, h, v, transid, cancel, errors);
        }
        *errors = nullptr;
        if (!has_sink()) return CONNECT_E_NOCONNECTION;
        std::vector<opc::OPCHANDLE> rh = gather(h, real);
        std::vector<VARIANT> rv = gather(static_cast<const VARIANT*>(v), real);  // shallow
        return merge_errors(n, real, local, errors,
                            [&](HRESULT** sub) {
                                return real_async_write(static_cast<DWORD>(rh.size()), rh.data(), rv.data(), transid,
                                                        cancel, sub);
                            },
                            [&](DWORD) { return opc::OPC_E_BADRIGHTS; });
    }); }
    STDMETHODIMP Refresh2(opc::OPCDATASOURCE source, DWORD transid, DWORD* cancel) override { return com_guard([&]() -> HRESULT {
        if (!status_ || cancel == nullptr || (source != opc::OPC_DS_CACHE && source != opc::OPC_DS_DEVICE)) {
            return real_refresh(source, transid, cancel, nullptr);
        }
        const std::vector<opc::OPCHANDLE> active = status_->active_handles();
        if (active.empty()) return real_refresh(source, transid, cancel, nullptr);
        if (!has_sink()) return CONNECT_E_NOCONNECTION;  // 4.5.6.3
        bool real_active = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (removed_ || !st_.active) return E_FAIL;  // 4.5.6.3: an inactive group
            for (const auto& kv : items_) {
                if (kv.second.active) real_active = true;
            }
        }
        const std::vector<codec::ItemValue> extra = status_->values(active, frame());
        if (real_active) return real_refresh(source, transid, cancel, &extra);
        *cancel = local_cancel();
        post_local(extra, transid, false);
        return S_OK;
    }); }

    // ---- IOPCItemMgt (4.5.2)
    STDMETHODIMP AddItems(DWORD n, opc::OPCITEMDEF* defs, opc::OPCITEMRESULT** results,
                          HRESULT** errors) override { return com_guard([&]() -> HRESULT {
        return add_or_validate(n, defs, FALSE, results, errors, false);
    }); }
    STDMETHODIMP ValidateItems(DWORD n, opc::OPCITEMDEF* defs, BOOL blob_update,
                               opc::OPCITEMRESULT** results, HRESULT** errors) override { return com_guard([&]() -> HRESULT {
        return add_or_validate(n, defs, blob_update, results, errors, true);
    }); }
    HRESULT real_remove_items(DWORD n, opc::OPCHANDLE* h, HRESULT** errors) { return com_guard([&]() -> HRESULT {
        return per_item(n, h, errors, msg::kRemoveItems, false, [this](opc::OPCHANDLE x) {
            items_.erase(x);
            std::lock_guard<std::mutex> lock(link_->mutex);
            link_->client_of.erase(x);
            link_->inactive.erase(x);
            link_->last.erase(x);
        });
    }); }
    HRESULT real_set_active(DWORD n, opc::OPCHANDLE* h, BOOL active, HRESULT** errors) { return com_guard([&]() -> HRESULT {
        return per_item(n, h, errors, msg::kSetActive, active != FALSE, [this, active](opc::OPCHANDLE x) {
            items_[x].active = active;
            std::lock_guard<std::mutex> lock(link_->mutex);
            if (active) {
                link_->inactive.erase(x);
            } else {
                link_->inactive.insert(x);
            }
        });
    }); }
    // Client handles stay in the facade: the remote server knows only the
    // facade's own (Part 2, 5.4).
    HRESULT real_set_client_handles(DWORD n, opc::OPCHANDLE* h, opc::OPCHANDLE* clients,
                                    HRESULT** errors) { return com_guard([&]() -> HRESULT {
        if (n == 0 || h == nullptr || clients == nullptr || errors == nullptr) return E_INVALIDARG;
        *errors = co_alloc<HRESULT>(n);
        if (*errors == nullptr) return E_OUTOFMEMORY;
        std::lock_guard<std::mutex> lock(mutex_);
        if (removed_) {
            CoTaskMemFree(*errors);
            *errors = nullptr;
            return E_FAIL;
        }
        bool all_ok = true;
        for (DWORD i = 0; i < n; ++i) {
            auto it = items_.find(h[i]);
            if (it == items_.end()) {
                (*errors)[i] = opc::OPC_E_INVALIDHANDLE;
                all_ok = false;
            } else {
                it->second.client = clients[i];
                std::lock_guard<std::mutex> ll(link_->mutex);
                link_->client_of[h[i]] = clients[i];
            }
        }
        return all_ok ? S_OK : S_FALSE;
    }); }
    HRESULT real_set_datatypes(DWORD n, opc::OPCHANDLE* h, VARTYPE* types, HRESULT** errors) { return com_guard([&]() -> HRESULT {
        if (n == 0 || h == nullptr || types == nullptr || errors == nullptr) return E_INVALIDARG;
        std::vector<DWORD> known;
        codec::SetDatatypes m;
        std::vector<HRESULT> local(n, S_OK);
        Bound b;
        const HRESULT bh = map_handles(n, h, &m.handles, &known, &local, &b);
        if (FAILED(bh)) return bh;
        for (DWORD i : known) m.types.push_back(types[i]);
        m.server_group = b.group;
        return relay_errors(msg::kSetDatatype, codec::encode(m), b.gen, n, known, local, errors,
                            [this, h, types](DWORD i) {
                                std::lock_guard<std::mutex> lock(mutex_);
                                auto it = items_.find(h[i]);
                                if (it != items_.end()) it->second.requested = types[i];
                            });
    }); }
    STDMETHODIMP CreateEnumerator(REFIID riid, LPUNKNOWN* unk) override;

    // ---- IOPCGroupStateMgt (4.5.3)
    STDMETHODIMP GetState(DWORD* rate, BOOL* active, LPWSTR* name, LONG* bias, FLOAT* deadband,
                          DWORD* lcid, opc::OPCHANDLE* client, opc::OPCHANDLE* server) override { return com_guard([&]() -> HRESULT {
        std::lock_guard<std::mutex> lock(mutex_);
        if (rate) *rate = st_.rate;
        if (active) *active = st_.active;
        if (name) {
            *name = co_string(st_.name);
            if (*name == nullptr) return E_OUTOFMEMORY;  // not S_OK with no name (review N-03)
        }
        if (bias) *bias = st_.time_bias;
        if (deadband) *deadband = st_.deadband;
        if (lcid) *lcid = st_.lcid;
        if (client) *client = st_.client_group;
        if (server) *server = st_.handle;
        return S_OK;
    }); }
    // Rate, active, time bias, deadband and locale go to the server; its
    // revised rate comes back (DA-006). The client group handle stays here.
    STDMETHODIMP SetState(DWORD* rate, DWORD* revised, BOOL* active, LONG* bias, FLOAT* deadband,
                          DWORD* lcid, opc::OPCHANDLE* client) override { return com_guard([&]() -> HRESULT {
        codec::SetGroupState m;
        Bound b;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const HRESULT bh = bind_locked(&b);
            if (FAILED(bh)) return bh;
            m.server_group = b.group;
        }
        if (rate) { m.has_update_rate = true; m.update_rate = *rate; }
        if (active) { m.has_active = true; m.active = *active != FALSE; }
        if (bias) { m.has_time_bias = true; m.time_bias = *bias; }
        if (deadband) { m.has_deadband = true; m.deadband = *deadband; }
        if (lcid) { m.has_lcid = true; m.lcid = *lcid; }
        codec::SetGroupStateResult r;
        HRESULT hr = request(msg::kSetGroupState, codec::encode(m), b.gen, &r);
        if (FAILED(hr)) return hr;
        hr = static_cast<HRESULT>(r.result);
        std::lock_guard<std::mutex> lock(mutex_);
        if (SUCCEEDED(hr)) {
            st_.rate = r.revised_rate;
            if (active) {
                st_.active = *active;
                std::lock_guard<std::mutex> ll(link_->mutex);
                link_->active = *active != FALSE;
            }
            if (bias) {
                st_.time_bias = *bias;
                st_.has_time_bias = true;
            }
            if (deadband) {
                st_.deadband = *deadband;
                st_.has_deadband = true;
            }
            if (lcid) st_.lcid = *lcid;
            if (client) {
                st_.client_group = *client;
                std::lock_guard<std::mutex> ll(link_->mutex);
                link_->client_group = *client;
            }
            if (status_) {  // WP-4.5
                std::lock_guard<std::mutex> sl(status_->mutex);
                status_->rate = st_.rate;
                if (active) {
                    if (*active && !status_->active) {
                        for (auto& kv : status_->items) kv.second.sent = false;  // report on activation
                    }
                    status_->active = *active != FALSE;
                }
            }
        }
        if (revised) *revised = st_.rate;
        return hr;
    }); }
    STDMETHODIMP SetName(LPCWSTR name) override { return com_guard([&]() -> HRESULT {
        if (name == nullptr || *name == 0) return E_INVALIDARG;
        std::lock_guard<std::mutex> rl(registry_->mutex);
        if (registry_->name_taken(name, st_.handle)) return opc::OPC_E_DUPLICATENAME;
        std::lock_guard<std::mutex> lock(mutex_);
        st_.name = name;
        registry_->names[st_.handle] = name;
        return S_OK;
    }); }
    STDMETHODIMP CloneGroup(LPCWSTR name, REFIID riid, LPUNKNOWN* unk) override;

    // ---- IOPCSyncIO (4.5.5). Reads and writes are relayed (Part 2, 5.4).
    HRESULT real_sync_read(opc::OPCDATASOURCE source, DWORD n, opc::OPCHANDLE* h,
                           opc::OPCITEMSTATE** values, HRESULT** errors) { return com_guard([&]() -> HRESULT {
        if (values != nullptr) *values = nullptr;  // null on every failure (review N-03)
        if (errors != nullptr) *errors = nullptr;
        if (n == 0 || h == nullptr || values == nullptr || errors == nullptr) return E_INVALIDARG;
        if (source != opc::OPC_DS_CACHE && source != opc::OPC_DS_DEVICE) return E_INVALIDARG;
        codec::Read m;
        std::vector<DWORD> known;
        std::vector<HRESULT> local(n, S_OK);
        Bound b;
        const HRESULT bh = map_handles(n, h, &m.handles, &known, &local, &b);
        if (FAILED(bh)) return bh;
        m.server_group = b.group;
        m.source = static_cast<std::uint8_t>(source);
        codec::ReadResult r;
        if (!known.empty()) {
            const HRESULT hr = request(msg::kRead, codec::encode(m), b.gen, &r);
            if (FAILED(hr)) return hr;
            if (FAILED(static_cast<HRESULT>(r.result))) return static_cast<HRESULT>(r.result);
            if (r.items.size() != known.size()) return static_cast<HRESULT>(codec::TUNNEL_E_PROTOCOL);
        }
        *values = co_alloc<opc::OPCITEMSTATE>(n);
        *errors = co_alloc<HRESULT>(n);
        if (*values == nullptr || *errors == nullptr) {
            CoTaskMemFree(*values);
            CoTaskMemFree(*errors);
            *values = nullptr;
            *errors = nullptr;
            return E_OUTOFMEMORY;
        }
        bool all_ok = known.size() == n && SUCCEEDED(static_cast<HRESULT>(r.result)) &&
                      r.result == 0;
        for (DWORD i = 0; i < n; ++i) {
            VariantInit(&(*values)[i].vDataValue);
            (*errors)[i] = local[i];
        }
        std::lock_guard<std::mutex> lock(mutex_);
        for (std::size_t k = 0; k < known.size(); ++k) {
            const DWORD i = known[k];
            const codec::ItemValue& v = r.items[k];
            opc::OPCITEMSTATE& out = (*values)[i];
            auto it = items_.find(h[i]);
            out.hClient = it != items_.end() ? it->second.client : 0;
            out.wQuality = v.quality;
            out.ftTimeStamp = ft_of(v.timestamp);
            HRESULT e = static_cast<HRESULT>(v.error);
            if (SUCCEEDED(e) && FAILED(codec::to_variant(v.value, &out.vDataValue))) {
                e = static_cast<HRESULT>(codec::TUNNEL_E_TYPE_NOT_SUPPORTED);
            }
            (*errors)[i] = e;
            if (FAILED(e)) all_ok = false;
        }
        return all_ok ? S_OK : S_FALSE;
    }); }
    HRESULT real_sync_write(DWORD n, opc::OPCHANDLE* h, VARIANT* v, HRESULT** errors) { return com_guard([&]() -> HRESULT {
        if (errors != nullptr) *errors = nullptr;  // review N-03
        if (n == 0 || h == nullptr || v == nullptr || errors == nullptr) return E_INVALIDARG;
        codec::Write m;
        std::vector<DWORD> known;
        std::vector<HRESULT> local(n, S_OK);
        Bound b;
        const HRESULT bh = map_handles(n, h, &m.handles, &known, &local, &b);
        if (FAILED(bh)) return bh;
        // A value the tunnel cannot carry fails that item here (DA-004).
        std::vector<DWORD> sendable;
        std::vector<std::uint32_t> handles;
        for (std::size_t k = 0; k < known.size(); ++k) {
            codec::Value x;
            if (FAILED(codec::to_value(v[known[k]], &x))) {
                local[known[k]] = static_cast<HRESULT>(codec::TUNNEL_E_TYPE_NOT_SUPPORTED);
                continue;
            }
            sendable.push_back(known[k]);
            handles.push_back(m.handles[k]);
            m.values.push_back(x);
        }
        m.handles = handles;
        m.server_group = b.group;
        m.account = caller_account();  // for the audit log (SEC-008)
        return relay_errors(msg::kWrite, codec::encode(m), b.gen, n, sendable, local, errors,
                            [](DWORD) {});
    }); }

    // ---- IOPCAsyncIO2 (4.5.6). The client's transaction ID goes to the
    // server unchanged (DA-005); the cancel ID is the facade's own.
    HRESULT real_async_read(DWORD n, opc::OPCHANDLE* h, DWORD transid, DWORD* cancel, HRESULT** errors,
                            const std::vector<codec::ItemValue>* extra) { return com_guard([&]() -> HRESULT {
        if (n == 0 || h == nullptr || cancel == nullptr || errors == nullptr) return E_INVALIDARG;
        *errors = nullptr;
        if (!has_sink()) return CONNECT_E_NOCONNECTION;  // 4.5.6.1
        codec::AsyncRead m;
        std::vector<DWORD> known;
        std::vector<HRESULT> local(n, S_OK);
        Bound b;
        const HRESULT bh = map_handles(n, h, &m.handles, &known, &local, &b);
        if (FAILED(bh)) return bh;
        m.server_group = b.group;
        m.transaction = transid;
        return start_async(msg::kAsyncRead, codec::encode(m), b.gen, transid, n, h, known, local, cancel,
                           errors, extra);
    }); }
    HRESULT real_async_write(DWORD n, opc::OPCHANDLE* h, VARIANT* v, DWORD transid, DWORD* cancel,
                             HRESULT** errors) { return com_guard([&]() -> HRESULT {
        if (n == 0 || h == nullptr || v == nullptr || cancel == nullptr || errors == nullptr) {
            return E_INVALIDARG;
        }
        *errors = nullptr;
        if (!has_sink()) return CONNECT_E_NOCONNECTION;
        codec::AsyncWrite m;
        std::vector<DWORD> known;
        std::vector<HRESULT> local(n, S_OK);
        std::vector<std::uint32_t> remote;
        Bound b;
        const HRESULT bh = map_handles(n, h, &remote, &known, &local, &b);
        if (FAILED(bh)) return bh;
        std::vector<DWORD> sendable;
        for (std::size_t k = 0; k < known.size(); ++k) {
            codec::Value x;
            if (FAILED(codec::to_value(v[known[k]], &x))) {
                local[known[k]] = static_cast<HRESULT>(codec::TUNNEL_E_TYPE_NOT_SUPPORTED);
                continue;
            }
            sendable.push_back(known[k]);
            m.handles.push_back(remote[k]);
            m.values.push_back(x);
        }
        m.server_group = b.group;
        m.transaction = transid;
        m.account = caller_account();  // for the audit log (SEC-008)
        return start_async(msg::kAsyncWrite, codec::encode(m), b.gen, transid, n, h, sendable, local, cancel,
                           errors);
    }); }
    HRESULT real_refresh(opc::OPCDATASOURCE source, DWORD transid, DWORD* cancel,
                         const std::vector<codec::ItemValue>* extra) {
        if (cancel == nullptr) return E_INVALIDARG;
        if (source != opc::OPC_DS_CACHE && source != opc::OPC_DS_DEVICE) return E_INVALIDARG;
        if (!has_sink()) return CONNECT_E_NOCONNECTION;  // 4.5.6.3
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (removed_) return E_FAIL;
            bool any_active = false;
            for (const auto& kv : items_) {
                if (kv.second.active) any_active = true;
            }
            // 4.5.6.3: an inactive group, or one without active items.
            if (!st_.active || !any_active) return E_FAIL;
        }
        codec::Refresh m;
        GroupLink::Pending p;
        p.type = msg::kRefresh;
        p.transaction = transid;
        if (extra != nullptr) p.extra = *extra;  // WP-4.5
        Bound b;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const HRESULT bh = bind_locked(&b);
            if (FAILED(bh)) return bh;
            m.server_group = b.group;
            for (const auto& kv : items_) {
                if (kv.second.active) p.items.push_back(kv.first);
            }
        }
        m.transaction = transid;
        m.source = static_cast<std::uint8_t>(source);
        const DWORD id = add_pending(&p);
        const HRESULT hr = send_message(msg::kRefresh, codec::encode(m), b.gen);
        // A refused send fails the call, unless the link loss has completed
        // it meanwhile: the client then has its completion (review N-10).
        if (FAILED(hr) && remove_pending(id)) return hr;
        *cancel = id;
        return S_OK;
    }
    // The cancel is relayed; the server answers with OnCancelComplete, or,
    // when it is too late, with the call's own completion (one completion per
    // call either way).
    STDMETHODIMP Cancel2(DWORD cancel) override {
        DWORD transid = 0;
        {
            // Only a call still outstanding can be cancelled, once (review M-05).
            std::lock_guard<std::mutex> lock(link_->mutex);
            bool found = false;
            for (GroupLink::Pending& p : link_->pending) {
                if (p.cancel == cancel && !p.cancelled) {
                    p.cancelled = true;
                    transid = p.transaction;
                    found = true;
                    break;
                }
            }
            if (!found) return E_FAIL;
        }
        codec::Cancel m;
        Bound b;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const HRESULT bh = bind_locked(&b);
            if (FAILED(bh)) return bh;
        }
        m.server_group = b.group;
        m.transaction = transid;
        return send_message(msg::kCancel, codec::encode(m), b.gen);
    }
    STDMETHODIMP SetEnable(BOOL enable) override { return com_guard([&]() -> HRESULT {
        if (!has_sink()) return CONNECT_E_NOCONNECTION;  // 4.5.6.5
        std::lock_guard<std::mutex> lock(link_->mutex);
        link_->enabled = enable;
        return S_OK;
    }); }
    STDMETHODIMP GetEnable(BOOL* enable) override { return com_guard([&]() -> HRESULT {
        if (enable == nullptr) return E_INVALIDARG;
        if (!has_sink()) return CONNECT_E_NOCONNECTION;  // 4.5.6.6
        std::lock_guard<std::mutex> lock(link_->mutex);
        *enable = link_->enabled;
        return S_OK;
    }); }

    // ---- IConnectionPointContainer (4.5.7): IOPCDataCallback.
    STDMETHODIMP EnumConnectionPoints(IEnumConnectionPoints** out) override { return com_guard([&]() -> HRESULT { return enum_points(&point_, out); }); }
    STDMETHODIMP FindConnectionPoint(REFIID riid, IConnectionPoint** cp) override { return com_guard([&]() -> HRESULT {
        if (cp == nullptr) return E_POINTER;
        *cp = nullptr;
        if (riid != opc::IID_IOPCDataCallback) return CONNECT_E_NOCONNECTION;
        *cp = &point_;
        point_.AddRef();
        return S_OK;
    }); }

private:
    struct Item {
        std::uint32_t remote = 0;
        // Failed: the item has no handle on the current session (the real
        // server refused it at the rebuild); a call fails it locally with
        // this code and never sends a handle (review C-03, M-11).
        HRESULT remote_error = S_OK;
        opc::OPCHANDLE client = 0;
        BOOL active = TRUE;
        VARTYPE requested = VT_EMPTY;
        // As added, for the rebuild after a reconnection (TUN-006).
        std::wstring path;
        std::wstring id;
        std::string blob;
    };

    bool has_sink() {
        std::lock_guard<std::mutex> lock(link_->mutex);
        return link_->sink != nullptr;
    }

    // Records an outstanding call with a new cancel ID, which it returns.
    DWORD add_pending(GroupLink::Pending* p) {
        std::lock_guard<std::mutex> lock(link_->mutex);
        p->cancel = link_->next_cancel++;
        if (link_->next_cancel == 0) link_->next_cancel = 1;
        link_->pending.push_back(*p);
        return p->cancel;
    }
    // False when the call is no longer outstanding (completed meanwhile).
    bool remove_pending(DWORD cancel) {
        std::lock_guard<std::mutex> lock(link_->mutex);
        for (auto it = link_->pending.begin(); it != link_->pending.end(); ++it) {
            if (it->cancel == cancel) {
                link_->pending.erase(it);
                return true;
            }
        }
        return false;
    }

    // gen: the session generation the body's handles belong to; the message
    // is sent only in that generation (review C-03).
    HRESULT send_message(std::uint16_t type, const std::string& body, std::uint64_t gen) {
        std::shared_ptr<link::Mux> mux = facade_->mux();
        if (!mux || !facade_->session_ready(*core_) || core_->ready_generation() != gen) {
            return static_cast<HRESULT>(codec::TUNNEL_E_LINK_DOWN);
        }
        const Error e = mux->send(core_->channel(), type, body);
        if (!e.ok()) {
            return static_cast<HRESULT>(e.code() == ErrorCode::too_large ? codec::TUNNEL_E_BUSY
                                                                        : codec::TUNNEL_E_LINK_DOWN);
        }
        return S_OK;
    }

    // Sends an asynchronous call for the known items; the local per-item
    // errors (unknown handles) are returned now, the rest by the completion.
    HRESULT start_async(std::uint16_t type, const std::string& body, std::uint64_t gen, DWORD transid, DWORD n,
                        const opc::OPCHANDLE* h, const std::vector<DWORD>& known,
                        const std::vector<HRESULT>& local, DWORD* cancel, HRESULT** errors,
                        const std::vector<codec::ItemValue>* extra = nullptr) {
        *errors = co_alloc<HRESULT>(n);
        if (*errors == nullptr) return E_OUTOFMEMORY;
        bool all_ok = true;
        for (DWORD i = 0; i < n; ++i) {
            (*errors)[i] = local[i];
            if (FAILED(local[i])) all_ok = false;
        }
        if (known.empty()) {
            if (extra == nullptr || extra->empty()) return S_FALSE;  // nothing to send; no completion follows
            // Only status items remain (WP-4.5): they complete locally.
            *cancel = local_cancel();
            post_local(*extra, transid, true);
            return S_FALSE;
        }
        // Recorded before sending, so that the completion always finds it.
        GroupLink::Pending p;
        p.type = type;
        p.transaction = transid;
        if (extra != nullptr) p.extra = *extra;  // WP-4.5
        for (DWORD i : known) p.items.push_back(h[i]);
        const DWORD id = add_pending(&p);
        const HRESULT hr = send_message(type, body, gen);
        // A refused send fails the call, unless the link loss has completed
        // it meanwhile: the client then has its completion (review N-10).
        if (FAILED(hr) && remove_pending(id)) {
            CoTaskMemFree(*errors);
            *errors = nullptr;
            return hr;
        }
        *cancel = id;
        return all_ok ? S_OK : S_FALSE;
    }

    // gen: as for send_message.
    template <typename Resp>
    HRESULT request(std::uint16_t type, const std::string& body, std::uint64_t gen, Resp* out) {
        std::shared_ptr<link::Mux> mux = facade_->mux();
        if (!mux || !facade_->session_ready(*core_) || core_->ready_generation() != gen) {
            return static_cast<HRESULT>(codec::TUNNEL_E_LINK_DOWN);
        }
        std::string resp;
        const HRESULT hr = call(*mux, core_->channel(), type, body, facade_->call_timeout_ms(), &resp);
        if (FAILED(hr)) return hr;
        codec::CodecError e;
        return codec::decode(resp, out, &e) ? S_OK : static_cast<HRESULT>(codec::TUNNEL_E_PROTOCOL);
    }

    // The remote group of a call and the session generation its handles
    // belong to (review C-03).
    struct Bound {
        std::uint32_t group = 0;
        std::uint64_t gen = 0;
    };
    // Under mutex_. Fails when the group was removed, or when its remote
    // handle is not one of the session's current generation (the group could
    // not be made again at the last rebuild): the old handle may name another
    // group now and is never sent.
    HRESULT bind_locked(Bound* b) {
        if (removed_) return E_FAIL;
        const std::uint64_t current = core_->ready_generation();
        if (st_.remote_gen != current) {
            return FAILED(st_.remote_error) ? st_.remote_error
                                            : static_cast<HRESULT>(codec::TUNNEL_E_SERVER_UNAVAILABLE);
        }
        b->group = st_.remote_group;
        b->gen = current;
        return S_OK;
    }

    // Known handles to remote ones, with the group bound as above. Unknown
    // ones fail locally with OPC_E_INVALIDHANDLE, as the server would answer;
    // ones without a handle on the current session fail locally with the
    // reason (review C-03, M-11). E_FAIL when removed.
    HRESULT map_handles(DWORD n, const opc::OPCHANDLE* h, std::vector<std::uint32_t>* remote,
                        std::vector<DWORD>* known, std::vector<HRESULT>* local, Bound* b) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (removed_) return E_FAIL;
        for (DWORD i = 0; i < n; ++i) {
            auto it = items_.find(h[i]);
            if (it == items_.end()) {
                (*local)[i] = opc::OPC_E_INVALIDHANDLE;
            } else if (FAILED(it->second.remote_error)) {
                (*local)[i] = it->second.remote_error;
            } else {
                remote->push_back(it->second.remote);
                known->push_back(i);
            }
        }
        if (known->empty()) return S_OK;  // nothing is sent
        return bind_locked(b);
    }

    // Relays a per-item request for the known items and merges its errors
    // with the local ones. A failed call as a whole passes unchanged (DA-007).
    template <typename OnOk>
    HRESULT relay_errors(std::uint16_t type, const std::string& body, std::uint64_t gen, DWORD n,
                         const std::vector<DWORD>& known, const std::vector<HRESULT>& local,
                         HRESULT** errors, OnOk on_ok) {
        codec::ItemErrors r;
        if (!known.empty()) {
            const HRESULT hr = request(type, body, gen, &r);
            if (FAILED(hr)) return hr;
            if (FAILED(static_cast<HRESULT>(r.result))) return static_cast<HRESULT>(r.result);
            if (r.errors.size() != known.size()) return static_cast<HRESULT>(codec::TUNNEL_E_PROTOCOL);
        }
        *errors = co_alloc<HRESULT>(n);
        if (*errors == nullptr) return E_OUTOFMEMORY;
        bool all_ok = true;
        for (DWORD i = 0; i < n; ++i) {
            (*errors)[i] = local[i];
            if (FAILED(local[i])) all_ok = false;
        }
        for (std::size_t k = 0; k < known.size(); ++k) {
            const HRESULT e = static_cast<HRESULT>(r.errors[k]);
            (*errors)[known[k]] = e;
            if (FAILED(e)) all_ok = false;
            else on_ok(known[k]);
        }
        if (!known.empty() && r.result != 0) all_ok = false;  // S_FALSE from the server
        return all_ok ? S_OK : S_FALSE;
    }

    template <typename Apply>
    HRESULT per_item(DWORD n, opc::OPCHANDLE* h, HRESULT** errors, std::uint16_t type, bool flag,
                     Apply apply) {
        if (n == 0 || h == nullptr || errors == nullptr) return E_INVALIDARG;
        *errors = nullptr;
        codec::ItemHandles m;
        std::vector<DWORD> known;
        std::vector<HRESULT> local(n, S_OK);
        Bound b;
        const HRESULT bh = map_handles(n, h, &m.handles, &known, &local, &b);
        if (FAILED(bh)) return bh;
        m.server_group = b.group;
        m.active = flag;
        return relay_errors(type, codec::encode(m), b.gen, n, known, local, errors, [this, h, apply](DWORD i) {
            std::lock_guard<std::mutex> lock(mutex_);
            apply(h[i]);
        });
    }

    HRESULT add_or_validate_real(DWORD n, opc::OPCITEMDEF* defs, BOOL blob_update,
                                 opc::OPCITEMRESULT** results, HRESULT** errors, bool validate) {
        if (n == 0 || defs == nullptr || results == nullptr || errors == nullptr) return E_INVALIDARG;
        *results = nullptr;
        *errors = nullptr;
        codec::AddItems m;
        std::vector<opc::OPCHANDLE> handles(n);
        Bound b;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const HRESULT bh = bind_locked(&b);
            if (FAILED(bh)) return bh;
            m.server_group = b.group;
            for (DWORD i = 0; i < n; ++i) handles[i] = validate ? 0 : next_item_++;
        }
        for (DWORD i = 0; i < n; ++i) {
            codec::ItemDef d;
            d.access_path = defs[i].szAccessPath != nullptr ? defs[i].szAccessPath : L"";
            d.item_id = defs[i].szItemID != nullptr ? defs[i].szItemID : L"";
            d.active = defs[i].bActive != FALSE;
            d.client = handles[i];  // the remote server reports with the facade's handle
            d.requested_type = defs[i].vtRequestedDataType;
            if (defs[i].pBlob != nullptr && defs[i].dwBlobSize > 0) {
                d.blob.assign(reinterpret_cast<const char*>(defs[i].pBlob), defs[i].dwBlobSize);
            }
            m.items.push_back(d);
        }
        codec::AddItemsResult r;
        HRESULT hr;
        if (validate) {
            codec::ValidateItems vm;
            vm.items = m;
            vm.blob_update = blob_update != FALSE;
            hr = request(msg::kValidateItems, codec::encode(vm), b.gen, &r);
        } else {
            hr = request(msg::kAddItems, codec::encode(m), b.gen, &r);
        }
        if (FAILED(hr)) return hr;
        if (FAILED(static_cast<HRESULT>(r.result))) return static_cast<HRESULT>(r.result);
        if (r.items.size() != n) return static_cast<HRESULT>(codec::TUNNEL_E_PROTOCOL);
        *results = co_alloc<opc::OPCITEMRESULT>(n);
        *errors = co_alloc<HRESULT>(n);
        if (*results == nullptr || *errors == nullptr) {
            CoTaskMemFree(*results);
            CoTaskMemFree(*errors);
            *results = nullptr;
            *errors = nullptr;
            return E_OUTOFMEMORY;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        if (!validate && st_.remote_gen != b.gen) {
            // The session was rebuilt while the call ran: the handles in the
            // answer are the old session's (review C-03). The client is told
            // the call was interrupted.
            CoTaskMemFree(*results);
            CoTaskMemFree(*errors);
            *results = nullptr;
            *errors = nullptr;
            return static_cast<HRESULT>(codec::TUNNEL_E_INTERRUPTED);
        }
        for (DWORD i = 0; i < n; ++i) {
            const codec::ItemResult& x = r.items[i];
            (*errors)[i] = static_cast<HRESULT>(x.error);
            opc::OPCITEMRESULT& out = (*results)[i];
            out.vtCanonicalDataType = x.canonical_type;
            out.dwAccessRights = x.access_rights;
            if (!x.blob.empty()) {
                out.pBlob = static_cast<BYTE*>(CoTaskMemAlloc(x.blob.size()));
                if (out.pBlob != nullptr) {
                    std::memcpy(out.pBlob, x.blob.data(), x.blob.size());
                    out.dwBlobSize = static_cast<DWORD>(x.blob.size());
                }
            }
            if (!validate && SUCCEEDED(static_cast<HRESULT>(x.error))) {
                Item it;
                it.remote = x.server;
                it.client = defs[i].hClient;
                it.active = defs[i].bActive;
                it.requested = defs[i].vtRequestedDataType;
                it.path = m.items[i].access_path;
                it.id = m.items[i].item_id;
                it.blob = m.items[i].blob;
                items_[handles[i]] = it;
                {
                    std::lock_guard<std::mutex> ll(link_->mutex);
                    link_->client_of[handles[i]] = defs[i].hClient;
                    if (defs[i].bActive == FALSE) link_->inactive.insert(handles[i]);
                }
                out.hServer = handles[i];
            }
        }
        return static_cast<HRESULT>(r.result);
    }

    std::atomic<ULONG> refs_{0};
    std::shared_ptr<Facade> facade_;
    std::shared_ptr<SessionCore> core_;
    std::shared_ptr<GroupRegistry> registry_;
    std::mutex mutex_;
    State st_;
    bool removed_ = false;
    bool items_pending_ = false;  // the items still to be made again (review M-02)
    std::map<opc::OPCHANDLE, Item> items_;
    opc::OPCHANDLE next_item_ = 1;
    std::shared_ptr<GroupLink> link_;
    DataPoint point_;
    std::weak_ptr<ServerRecord> rec_;  // for CloneGroup
    std::shared_ptr<StatusGroup> status_;  // WP-4.5; null without a branch
};

// ------------------------------------------------------------ string enumerator

// The strings of a browse result, handed to the client (IEnumString).
class StringEnum : public IEnumString {
public:
    explicit StringEnum(std::vector<std::wstring> items) : items_(std::move(items)) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IEnumString) {
            *ppv = static_cast<IEnumString*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG r = --refs_;
        if (r == 0) delete this;
        return r;
    }
    STDMETHODIMP Next(ULONG celt, LPOLESTR* out, ULONG* fetched) override { return com_guard([&]() -> HRESULT {
        if (out == nullptr) return E_POINTER;
        ULONG n = 0;
        while (n < celt && pos_ < items_.size()) out[n++] = co_string(items_[pos_++]);
        if (fetched != nullptr) *fetched = n;
        return n == celt ? S_OK : S_FALSE;
    }); }
    STDMETHODIMP Skip(ULONG celt) override { return com_guard([&]() -> HRESULT {
        // Compared before adding: a large count cannot wrap the position
        // on the 32-bit build (review N-04).
        if (celt > items_.size() - pos_) {
            pos_ = items_.size();
            return S_FALSE;
        }
        pos_ += celt;
        return S_OK;
    }); }
    STDMETHODIMP Reset() override { return com_guard([&]() -> HRESULT {
        pos_ = 0;
        return S_OK;
    }); }
    STDMETHODIMP Clone(IEnumString** out) override { return com_guard([&]() -> HRESULT {
        if (out == nullptr) return E_POINTER;
        ComPtr<StringEnum> c(new StringEnum(items_));
        c->pos_ = pos_;
        *out = c.Detach();
        return S_OK;
    }); }

private:
    std::atomic<ULONG> refs_{0};
    std::vector<std::wstring> items_;
    std::size_t pos_ = 0;
};


// ------------------------------------------------------------ server object

}  // namespace

// ------------------------------------------------------------ server record

// A server object's state for the rebuild after a reconnection (TUN-006):
// shared with its session core, so that the facade's worker can rebuild it
// while the client holds it, and never after.
struct ServerRecord {
    std::mutex mutex;
    std::wstring remote;
    std::wstring client_name;
    LCID lcid = LOCALE_SYSTEM_DEFAULT;
    std::map<opc::OPCHANDLE, ComPtr<FacadeGroup>> groups;
    std::wstring status_branch;  // WP-4.5: empty, no status items
};

namespace {

bool tunnel_code(HRESULT hr) {
    return (static_cast<std::uint32_t>(hr) & 0xFFFF0000u) == (codec::TUNNEL_E_LINK_DOWN & 0xFFFF0000u);
}

// The result of rebuilding one session.
enum class Replay {
    done,          // opened, and every group and item made again
    retry,         // something failed while the link stayed: try again later
    link_changed,  // the link went down or came back meanwhile
};

// OPEN on the session's old channel, then every group that still needs it
// (review M-02, M-03). A session not yet opened on this generation is opened
// first; on a retry, a CLOSE_SESSION goes first, because an OPEN that timed
// out may have opened the remote session after all.
Replay replay_session(Facade& facade, link::Mux& mux, SessionCore& core, ServerRecord& rec,
                      std::uint32_t timeout_ms, std::uint64_t generation, bool retry) {
    auto failed = [&](HRESULT hr) {
        return facade.generation() != generation || hr == static_cast<HRESULT>(codec::TUNNEL_E_LINK_DOWN) ||
                       hr == static_cast<HRESULT>(codec::TUNNEL_E_INTERRUPTED)
                   ? Replay::link_changed
                   : Replay::retry;
    };
    std::vector<ComPtr<FacadeGroup>> groups;
    codec::Open o;
    {
        std::lock_guard<std::mutex> lock(rec.mutex);
        o.exposure = rec.remote;
        o.client_name = rec.client_name;
        o.lcid = rec.lcid;
        for (const auto& kv : rec.groups) groups.push_back(kv.second);
    }
    const bool opened = core.ready_generation() == generation;
    if (!opened) {
        if (retry) {
            codec::CloseSession cs;
            mux.send(core.channel(), msg::kCloseSession, codec::encode(cs));
        }
        std::string body;
        const HRESULT hr = call(mux, core.channel(), msg::kOpen, codec::encode(o), timeout_ms, &body);
        if (FAILED(hr)) return failed(hr);
        codec::OpenAck ack;
        codec::CodecError e;
        if (!codec::decode(body, &ack, &e)) return Replay::retry;
        // A real server that cannot be opened now: the session stays not
        // ready, its calls fail with "link down", and the rebuild is tried
        // again later (review M-02); the remote side has ended its session.
        if (FAILED(static_cast<HRESULT>(ack.result))) return Replay::retry;
    }
    Replay result = Replay::done;
    for (const auto& g : groups) {
        if (!g->needs_replay(generation)) continue;
        const HRESULT hr = g->replay(mux, core.channel(), timeout_ms, generation);
        if (FAILED(hr) && tunnel_code(hr)) {
            const Replay r = failed(hr);
            if (r == Replay::link_changed) return r;
        }
        if (g->needs_replay(generation)) result = Replay::retry;  // refused, or a time-out
    }
    if (!opened) core.set_ready(generation);
    return result;
}

// AddGroup on the remote side, and the facade's group object for it (DA
// 2.05a 4.4.4.1); the caller enters it in the record. An empty name gets a
// generated one; a name in use gives OPC_E_DUPLICATENAME.
HRESULT create_group(const std::shared_ptr<Facade>& facade, const std::shared_ptr<SessionCore>& core,
                     const std::shared_ptr<GroupRegistry>& registry, const std::shared_ptr<ServerRecord>& rec,
                     LPCWSTR name, BOOL active, DWORD rate, opc::OPCHANDLE client, const LONG* bias,
                     const FLOAT* deadband, DWORD lcid, ComPtr<FacadeGroup>* out, DWORD* revised) {
    std::shared_ptr<link::Mux> mux = facade->mux();
    const std::uint64_t gen = core->ready_generation();
    if (!mux || !facade->session_ready(*core)) return static_cast<HRESULT>(codec::TUNNEL_E_LINK_DOWN);
    FacadeGroup::State st;
    {
        std::lock_guard<std::mutex> lock(rec->mutex);
        st.status_branch = rec->status_branch;  // WP-4.5
    }
    {
        std::lock_guard<std::mutex> lock(registry->mutex);
        st.handle = registry->next_group++;
        st.name = name != nullptr ? name : L"";
        if (st.name.empty()) st.name = L"SpanCOM group " + std::to_wstring(st.handle);
        if (registry->name_taken(st.name, 0)) return opc::OPC_E_DUPLICATENAME;
        registry->names[st.handle] = st.name;  // reserved while the call runs
    }
    codec::AddGroup m;
    m.name = remote_group_name(st.handle);
    m.active = active != FALSE;
    m.update_rate = rate;
    m.client_group = st.handle;  // the remote server reports with the facade's handle
    m.has_time_bias = bias != nullptr;
    m.time_bias = bias != nullptr ? *bias : 0;
    m.has_deadband = deadband != nullptr;
    m.deadband = deadband != nullptr ? *deadband : 0.0f;
    m.lcid = lcid;
    std::string body;
    HRESULT hr = call(*mux, core->channel(), msg::kAddGroup, codec::encode(m), facade->call_timeout_ms(), &body);
    codec::AddGroupResult r;
    codec::CodecError e;
    if (SUCCEEDED(hr) && !codec::decode(body, &r, &e)) hr = static_cast<HRESULT>(codec::TUNNEL_E_PROTOCOL);
    if (SUCCEEDED(hr)) hr = static_cast<HRESULT>(r.result);
    // A group made on a session that has been rebuilt meanwhile does not
    // exist on the new one; its handle would name another group there
    // (review C-03).
    if (SUCCEEDED(hr) && core->ready_generation() != gen) hr = static_cast<HRESULT>(codec::TUNNEL_E_INTERRUPTED);
    if (FAILED(hr)) {
        std::lock_guard<std::mutex> lock(registry->mutex);
        registry->names.erase(st.handle);
        return hr;
    }
    st.client_group = client;
    st.remote_group = r.server_group;
    st.remote_gen = gen;
    st.rate = r.revised_rate;
    st.active = active;
    st.time_bias = m.time_bias;
    st.deadband = m.deadband;
    st.has_time_bias = m.has_time_bias;
    st.has_deadband = m.has_deadband;
    st.lcid = lcid;
    *out = ComPtr<FacadeGroup>(new FacadeGroup(facade, core, registry, st));
    (*out)->set_record(rec);
    *revised = r.revised_rate;
    return hr;  // S_OK, or OPC_S_UNSUPPORTEDRATE as the server said
}

// Undoes create_group for a group the client never received.
void discard_group(Facade& facade, SessionCore& core, GroupRegistry& registry, FacadeGroup& g) {
    std::shared_ptr<link::Mux> mux = facade.mux();
    std::uint32_t remote = 0;
    if (mux && facade.session_ready(core) && g.remote_group_now(&remote)) {
        codec::RemoveGroup m;
        m.server_group = remote;
        m.force = true;
        std::string body;
        call(*mux, core.channel(), msg::kRemoveGroup, codec::encode(m), facade.call_timeout_ms(), &body);
    }
    g.mark_removed();
    std::lock_guard<std::mutex> lock(registry.mutex);
    registry.names.erase(g.handle());
}

// 4.5.3.4: "as if the same set of AddItems calls had been made for the new
// group": a new private group with the same settings, inactive, with the same
// items, client handles, active flags and requested types; no sink.
STDMETHODIMP FacadeGroup::CloneGroup(LPCWSTR name, REFIID riid, LPUNKNOWN* unk) { return com_guard([&]() -> HRESULT {
    if (unk == nullptr) return E_INVALIDARG;
    *unk = nullptr;
    std::shared_ptr<ServerRecord> rec = rec_.lock();
    if (!rec) return E_FAIL;
    State st;
    std::vector<Item> items;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (removed_) return E_FAIL;
        st = st_;
        for (const auto& kv : items_) items.push_back(kv.second);
    }
    std::vector<StatusDef> sdefs = status_defs();  // WP-4.5
    ComPtr<FacadeGroup> g;
    DWORD revised = 0;
    HRESULT hr = create_group(facade_, core_, registry_, rec, name, FALSE, st.rate, st.client_group,
                              st.has_time_bias ? &st.time_bias : nullptr,
                              st.has_deadband ? &st.deadband : nullptr, st.lcid, &g, &revised);
    if (FAILED(hr)) return hr;
    if (!items.empty() || !sdefs.empty()) {
        std::vector<opc::OPCITEMDEF> defs(items.size() + sdefs.size());
        for (std::size_t i = 0; i < items.size(); ++i) {
            defs[i] = opc::OPCITEMDEF();
            defs[i].szAccessPath = &items[i].path[0];
            defs[i].szItemID = &items[i].id[0];
            defs[i].bActive = items[i].active;
            defs[i].hClient = items[i].client;
            defs[i].vtRequestedDataType = items[i].requested;
            if (!items[i].blob.empty()) {
                defs[i].dwBlobSize = static_cast<DWORD>(items[i].blob.size());
                defs[i].pBlob = reinterpret_cast<BYTE*>(&items[i].blob[0]);
            }
        }
        for (std::size_t k = 0; k < sdefs.size(); ++k) {
            opc::OPCITEMDEF& d = defs[items.size() + k];
            d = opc::OPCITEMDEF();
            d.szItemID = &sdefs[k].id[0];
            d.bActive = sdefs[k].active;
            d.hClient = sdefs[k].client;
            d.vtRequestedDataType = sdefs[k].requested;
        }
        opc::OPCITEMRESULT* results = nullptr;
        HRESULT* errors = nullptr;
        hr = g->add_or_validate(static_cast<DWORD>(defs.size()), defs.data(), FALSE, &results, &errors, false);
// The facade filled every entry; the analyser cannot see that.
#pragma warning(push)
#pragma warning(disable : 6001)
        for (std::size_t i = 0; results != nullptr && i < defs.size(); ++i) CoTaskMemFree(results[i].pBlob);
#pragma warning(pop)
        CoTaskMemFree(results);
        CoTaskMemFree(errors);
        if (FAILED(hr)) {
            discard_group(*facade_, *core_, *registry_, *g.Get());
            return hr;
        }
    }
    hr = g->QueryInterface(riid, reinterpret_cast<void**>(unk));
    if (FAILED(hr)) {
        discard_group(*facade_, *core_, *registry_, *g.Get());
        return E_NOINTERFACE;
    }
    std::lock_guard<std::mutex> lock(rec->mutex);
    rec->groups[g->handle()] = g;
    return S_OK;
}); }

// 4.5.2.7: relayed (ADR-0024), with the client's handles and the facade's
// own server handles in place of the remote ones.
STDMETHODIMP FacadeGroup::CreateEnumerator(REFIID riid, LPUNKNOWN* unk) { return com_guard([&]() -> HRESULT {
    if (unk == nullptr) return E_INVALIDARG;
    *unk = nullptr;
    if (riid != opc::IID_IEnumOPCItemAttributes) return E_INVALIDARG;
    std::vector<ItemAttributes> list;
    codec::ItemAttributesResult r;
    const bool ask = !status_ || has_real_items();  // WP-4.5: status items need no request
    if (ask) {
        codec::ItemAttributesRequest m;
        Bound b;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const HRESULT bh = bind_locked(&b);
            if (FAILED(bh)) return bh;
            m.server_group = b.group;
        }
        const HRESULT hr = request(msg::kItemAttributes, codec::encode(m), b.gen, &r);
        if (FAILED(hr)) return hr;
        if (FAILED(static_cast<HRESULT>(r.result))) return static_cast<HRESULT>(r.result);
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (codec::ItemAttribute& a : r.items) {
            auto it = items_.find(a.client);
            if (it == items_.end()) continue;  // removed meanwhile
            ItemAttributes x;
            x.attribute = a;
            x.client = it->second.client;
            x.server = it->first;
            list.push_back(x);
        }
    }
    {
        std::vector<ItemAttributes> st = status_attributes();  // WP-4.5
        list.insert(list.end(), st.begin(), st.end());
    }
    if (list.empty()) return S_FALSE;  // 4.5.2.7: nothing to enumerate, no enumerator
    ComPtr<AttributeEnum> e(new AttributeEnum(std::move(list)));
    *unk = static_cast<opc::IEnumOPCItemAttributes*>(e.Detach());
    return S_OK;
}); }

class FacadeServer : public opc::IOPCServer,
                     public opc::IOPCCommon,
                     public opc::IOPCItemProperties,
                     public opc::IOPCBrowseServerAddressSpace,
                     public IConnectionPointContainer {
public:
    FacadeServer(std::shared_ptr<Facade> facade, const std::wstring& remote, const std::wstring& status_branch)
        : facade_(std::move(facade)),
          remote_(remote),
          branch_(status_branch),
          point_(static_cast<opc::IOPCServer*>(this), static_cast<IConnectionPointContainer*>(this)) {
        rec_->status_branch = status_branch;
    }

    ~FacadeServer() {
        if (core_) {
            core_->mark_closed();  // before CLOSE_SESSION (review M-04)
            std::shared_ptr<link::Mux> mux = facade_->mux();
            if (mux && facade_->link_up()) {
                codec::CloseSession cs;
                mux->send(core_->channel(), msg::kCloseSession, codec::encode(cs));
            }
            facade_->remove_session(core_->channel());
            core_->stop();
        }
    }

    // Opens the session on the remote side (OPEN). Called once, before the
    // object is handed to the client.
    HRESULT open() {
        std::shared_ptr<link::Mux> mux = facade_->mux();
        if (!mux || !facade_->link_up()) {
            return static_cast<HRESULT>(codec::TUNNEL_E_LINK_DOWN);
        }
        const std::uint64_t generation = facade_->generation();
        const std::uint32_t channel = mux->open_channel();
        core_ = std::make_shared<SessionCore>(channel, facade_->callback_queue_limit(), facade_->counters());
        point_.set_core(core_);
        facade_->add_session(channel, core_);
        codec::Open o;
        o.exposure = remote_;
        o.client_name = client_name_;
        std::string body;
        HRESULT hr = call(*mux, channel, msg::kOpen, codec::encode(o), facade_->call_timeout_ms(),
                          &body);
        codec::OpenAck ack;
        codec::CodecError e;
        if (SUCCEEDED(hr)) {
            hr = codec::decode(body, &ack, &e) ? static_cast<HRESULT>(ack.result)
                                               : static_cast<HRESULT>(codec::TUNNEL_E_PROTOCOL);
            interfaces_ = ack.interfaces;
            std::lock_guard<std::mutex> lock(status_mutex_);
            last_status_ = ack.status;
        }
        // The link broke and came back during OPEN: the remote session is gone.
        if (SUCCEEDED(hr) && facade_->generation() != generation) {
            hr = static_cast<HRESULT>(codec::TUNNEL_E_LINK_DOWN);
        }
        if (SUCCEEDED(hr)) {
            {
                std::lock_guard<std::mutex> lock(rec_->mutex);
                rec_->remote = remote_;
                rec_->client_name = client_name_;
            }
            core_->set_record(rec_);
            core_->set_ready(generation);
        }
        if (FAILED(hr)) {
            // The remote side ends a failed session itself; CLOSE_SESSION
            // says so explicitly (AJTP 6c).
            if (facade_->link_up()) {
                codec::CloseSession cs;
                mux->send(channel, msg::kCloseSession, codec::encode(cs));
            }
            facade_->remove_session(channel);
            core_->stop();
            core_.reset();
            point_.set_core(nullptr);
        }
        return hr;
    }

    // IUnknown. The required interface set of DA 2.05a 4.2.1 for a version
    // 2.0 server object; IOPCBrowseServerAddressSpace and public groups are
    // optional and follow (WP-2.5) or stay absent (DA-010).
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        *ppv = nullptr;
        if (riid == IID_IUnknown || riid == opc::IID_IOPCServer) {
            *ppv = static_cast<opc::IOPCServer*>(this);
        } else if (riid == opc::IID_IOPCCommon) {
            *ppv = static_cast<opc::IOPCCommon*>(this);
        } else if (riid == opc::IID_IOPCItemProperties) {
            *ppv = static_cast<opc::IOPCItemProperties*>(this);
        } else if (riid == opc::IID_IOPCBrowseServerAddressSpace &&
                   (interfaces_ & codec::kInterfaceBrowse) != 0) {
            // Optional (4.2.1): offered when the real server has it.
            *ppv = static_cast<opc::IOPCBrowseServerAddressSpace*>(this);
        } else if (riid == IID_IConnectionPointContainer) {
            *ppv = static_cast<IConnectionPointContainer*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG r = --refs_;
        if (r == 0) delete this;
        return r;
    }

    // IOPCServer
    // 4.4.4.1: the group is created on the remote server; the client gets
    // the facade's handle and the server's revised rate (DA-006, DA-007).
    STDMETHODIMP AddGroup(LPCWSTR name, BOOL active, DWORD rate, opc::OPCHANDLE client,
                          LONG* bias, FLOAT* deadband, DWORD lcid, opc::OPCHANDLE* server,
                          DWORD* revised, REFIID riid, LPUNKNOWN* unk) override { return com_guard([&]() -> HRESULT {
        if (server == nullptr || revised == nullptr || unk == nullptr) return E_INVALIDARG;
        *unk = nullptr;
        if (!core_) return static_cast<HRESULT>(codec::TUNNEL_E_LINK_DOWN);
        ComPtr<FacadeGroup> g;
        const HRESULT hr = create_group(facade_, core_, registry_, rec_, name, active, rate, client, bias,
                                        deadband, lcid, &g, revised);
        if (FAILED(hr)) return hr;
        const HRESULT q = g->QueryInterface(riid, reinterpret_cast<void**>(unk));
        if (FAILED(q)) {
            discard_group(*facade_, *core_, *registry_, *g.Get());
            return q;
        }
        {
            std::lock_guard<std::mutex> lock(rec_->mutex);
            rec_->groups[g->handle()] = g;
        }
        *server = g->handle();
        return hr;  // S_OK, or OPC_S_UNSUPPORTEDRATE as the server said
    }); }
    STDMETHODIMP GetErrorString(HRESULT error, LCID, LPWSTR* text) override { return com_guard([&]() -> HRESULT {
        return GetErrorString(error, text);
    }); }
    STDMETHODIMP GetGroupByName(LPCWSTR name, REFIID riid, LPUNKNOWN* unk) override { return com_guard([&]() -> HRESULT {
        if (name == nullptr || unk == nullptr) return E_INVALIDARG;
        *unk = nullptr;
        opc::OPCHANDLE h = 0;
        {
            std::lock_guard<std::mutex> lock(registry_->mutex);
            for (const auto& kv : registry_->names) {
                if (kv.second == name) h = kv.first;
            }
        }
        std::lock_guard<std::mutex> lock(rec_->mutex);
        auto it = rec_->groups.find(h);
        if (it == rec_->groups.end()) return E_INVALIDARG;
        return it->second->QueryInterface(riid, reinterpret_cast<void**>(unk));
    }); }
    STDMETHODIMP GetStatus(opc::OPCSERVERSTATUS** out) override { return com_guard([&]() -> HRESULT {
        if (out == nullptr) return E_INVALIDARG;
        *out = nullptr;
        std::shared_ptr<link::Mux> mux = facade_->mux();
        if (!core_ || !mux) return E_FAIL;
        codec::StatusResult st;
        if (!facade_->session_ready(*core_)) {
            // During a link break (Part 2, 5.4; ADR-0022): suspended, with
            // the last status received, the local time and the client's
            // own group count.
            {
                std::lock_guard<std::mutex> lock(status_mutex_);
                st.status = last_status_;
            }
            FILETIME now;
            GetSystemTimeAsFileTime(&now);
            st.status.current_time =
                (static_cast<std::uint64_t>(now.dwHighDateTime) << 32) | now.dwLowDateTime;
            st.status.state = opc::OPC_STATUS_SUSPENDED;
            std::lock_guard<std::mutex> lock(rec_->mutex);
            st.status.group_count = static_cast<std::uint32_t>(rec_->groups.size());
        } else {
            std::string body;
            HRESULT hr = call(*mux, core_->channel(), msg::kGetStatus, std::string(),
                              facade_->call_timeout_ms(), &body);
            if (FAILED(hr)) return hr;
            codec::CodecError e;
            if (!codec::decode(body, &st, &e)) return static_cast<HRESULT>(codec::TUNNEL_E_PROTOCOL);
            if (FAILED(static_cast<HRESULT>(st.result))) return static_cast<HRESULT>(st.result);
            std::lock_guard<std::mutex> lock(status_mutex_);
            last_status_ = st.status;
        }
        opc::OPCSERVERSTATUS* s =
            static_cast<opc::OPCSERVERSTATUS*>(CoTaskMemAlloc(sizeof(opc::OPCSERVERSTATUS)));
        if (s == nullptr) return E_OUTOFMEMORY;
        std::memset(s, 0, sizeof *s);
        s->ftStartTime = ft_of(st.status.start_time);
        s->ftCurrentTime = ft_of(st.status.current_time);
        s->ftLastUpdateTime = ft_of(st.status.last_update_time);
        s->dwServerState = static_cast<opc::OPCSERVERSTATE>(st.status.state);
        s->dwGroupCount = st.status.group_count;
        s->dwBandWidth = st.status.band_width;
        s->wMajorVersion = st.status.major;
        s->wMinorVersion = st.status.minor;
        s->wBuildNumber = st.status.build;
        s->szVendorInfo = co_string(st.status.vendor_info);
        *out = s;
        return static_cast<HRESULT>(st.result);
    }); }
    STDMETHODIMP RemoveGroup(opc::OPCHANDLE h, BOOL force) override { return com_guard([&]() -> HRESULT {
        ComPtr<FacadeGroup> g;
        {
            std::lock_guard<std::mutex> lock(rec_->mutex);
            auto it = rec_->groups.find(h);
            if (it == rec_->groups.end()) return E_INVALIDARG;
            g = it->second;
            rec_->groups.erase(it);
        }
        {
            std::lock_guard<std::mutex> lock(registry_->mutex);
            registry_->names.erase(h);
        }
        std::uint32_t remote = 0;
        const bool exists = g->remote_group_now(&remote);
        g->mark_removed();
        // A group that could not be made again at the last rebuild does not
        // exist on the remote side; its old handle may name another group
        // there and is never sent (review C-03).
        if (!exists && facade_->session_ready(*core_)) return S_OK;
        return remove_remote(remote, force);
    }); }
    // 4.4.4.6: the client's groups from the facade's own record; there are
    // no public groups (DA-010, ADR-0023): for them an empty enumerator with
    // S_FALSE.
    STDMETHODIMP CreateGroupEnumerator(opc::OPCENUMSCOPE scope, REFIID riid, LPUNKNOWN* unk) override { return com_guard([&]() -> HRESULT {
        if (unk == nullptr) return E_INVALIDARG;
        *unk = nullptr;
        if (scope < opc::OPC_ENUM_PRIVATE_CONNECTIONS || scope > opc::OPC_ENUM_ALL) return E_INVALIDARG;
        if (riid != IID_IEnumUnknown && riid != IID_IEnumString) return E_NOINTERFACE;
        const bool privates = scope != opc::OPC_ENUM_PUBLIC_CONNECTIONS && scope != opc::OPC_ENUM_PUBLIC;
        std::vector<ComPtr<FacadeGroup>> groups;
        if (privates) {
            std::lock_guard<std::mutex> lock(rec_->mutex);
            for (const auto& kv : rec_->groups) groups.push_back(kv.second);
        }
        std::vector<std::wstring> names;
        std::vector<ComPtr<IUnknown>> objects;
        {
            std::lock_guard<std::mutex> lock(registry_->mutex);
            for (const auto& g : groups) names.push_back(registry_->names[g->handle()]);
        }
        for (const auto& g : groups) {
            objects.push_back(ComPtr<IUnknown>(static_cast<opc::IOPCItemMgt*>(g.Get())));
        }
        const HRESULT result = groups.empty() ? S_FALSE : S_OK;
        if (riid == IID_IEnumString) {
            ComPtr<StringEnum> e(new StringEnum(std::move(names)));
            *unk = static_cast<IEnumString*>(e.Detach());
        } else {
            ComPtr<UnknownEnum> e(new UnknownEnum(std::move(objects)));
            *unk = static_cast<IEnumUnknown*>(e.Detach());
        }
        return result;
    }); }

    // IOPCCommon
    STDMETHODIMP SetLocaleID(LCID lcid) override { return com_guard([&]() -> HRESULT {
        lcid_ = lcid;
        std::lock_guard<std::mutex> lock(rec_->mutex);
        rec_->lcid = lcid;
        return S_OK;
    }); }
    STDMETHODIMP GetLocaleID(LCID* lcid) override { return com_guard([&]() -> HRESULT {
        if (lcid == nullptr) return E_INVALIDARG;
        *lcid = lcid_;
        return S_OK;
    }); }
    STDMETHODIMP QueryAvailableLocaleIDs(DWORD* count, LCID** lcids) override { return com_guard([&]() -> HRESULT {
        if (count == nullptr || lcids == nullptr) return E_INVALIDARG;
        *lcids = static_cast<LCID*>(CoTaskMemAlloc(sizeof(LCID)));
        if (*lcids == nullptr) return E_OUTOFMEMORY;
        **lcids = LOCALE_SYSTEM_DEFAULT;
        *count = 1;
        return S_OK;
    }); }
    STDMETHODIMP GetErrorString(HRESULT error, LPWSTR* text) override { return com_guard([&]() -> HRESULT {
        if (text == nullptr) return E_INVALIDARG;
        const char* tunnel = codec::tunnel_error_text(static_cast<std::uint32_t>(error));
        if (tunnel != nullptr) {
            *text = co_string(from_utf8(tunnel));
            return *text != nullptr ? S_OK : E_OUTOFMEMORY;
        }
        wchar_t buf[512] = {};
        if (FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
                           static_cast<DWORD>(error), 0, buf, 512, nullptr) == 0) {
            swprintf_s(buf, L"error 0x%08lX", static_cast<unsigned long>(error));
        }
        *text = co_string(buf);
        return *text != nullptr ? S_OK : E_OUTOFMEMORY;
    }); }
    STDMETHODIMP SetClientName(LPCWSTR name) override { return com_guard([&]() -> HRESULT {
        client_name_ = name != nullptr ? name : L"";
        std::lock_guard<std::mutex> lock(rec_->mutex);
        rec_->client_name = client_name_;
        return S_OK;
    }); }

    // IOPCItemProperties (4.4.6): relayed; results and values unchanged.
    STDMETHODIMP QueryAvailableProperties(LPWSTR id, DWORD* count, DWORD** ids, LPWSTR** desc,
                                          VARTYPE** vts) override { return com_guard([&]() -> HRESULT {
        if (id == nullptr || count == nullptr || ids == nullptr || desc == nullptr || vts == nullptr) {
            return E_INVALIDARG;
        }
        std::wstring name;
        if (status_name(id, &name)) return status_query(name, count, ids, desc, vts);  // WP-4.5
        codec::GetProperties m;
        m.op = codec::kPropertiesQuery;
        m.item_id = id;
        codec::Properties r;
        const HRESULT hr = relay(msg::kGetProperties, codec::encode(m), &r);
        if (FAILED(hr)) return hr;
        const DWORD n = static_cast<DWORD>(r.items.size());
        *ids = co_alloc<DWORD>(n);
        *desc = co_alloc<LPWSTR>(n);
        *vts = co_alloc<VARTYPE>(n);
        if (*ids == nullptr || *desc == nullptr || *vts == nullptr) {
            // Nothing half-filled is left to the client (review N-03).
            CoTaskMemFree(*ids);
            CoTaskMemFree(*desc);
            CoTaskMemFree(*vts);
            *ids = nullptr;
            *desc = nullptr;
            *vts = nullptr;
            return E_OUTOFMEMORY;
        }
        for (DWORD i = 0; i < n; ++i) {
            (*ids)[i] = r.items[i].id;
            (*desc)[i] = co_string(r.items[i].description);
            (*vts)[i] = r.items[i].data_type;
        }
        *count = n;
        return hr;
    }); }
    STDMETHODIMP GetItemProperties(LPWSTR id, DWORD n, DWORD* pids, VARIANT** values,
                                   HRESULT** errors) override { return com_guard([&]() -> HRESULT {
        if (id == nullptr || n == 0 || pids == nullptr || values == nullptr || errors == nullptr) {
            return E_INVALIDARG;
        }
        std::wstring name;
        if (status_name(id, &name)) return status_get(name, n, pids, values, errors);  // WP-4.5
        codec::GetProperties m;
        m.op = codec::kPropertiesGet;
        m.item_id = id;
        m.ids.assign(pids, pids + n);
        codec::Properties r;
        const HRESULT hr = relay(msg::kGetProperties, codec::encode(m), &r);
        if (FAILED(hr)) return hr;
        if (r.items.size() != n) return static_cast<HRESULT>(codec::TUNNEL_E_PROTOCOL);
        *values = co_alloc<VARIANT>(n);
        *errors = co_alloc<HRESULT>(n);
        if (*values == nullptr || *errors == nullptr) {  // review N-03
            CoTaskMemFree(*values);
            CoTaskMemFree(*errors);
            *values = nullptr;
            *errors = nullptr;
            return E_OUTOFMEMORY;
        }
        for (DWORD i = 0; i < n; ++i) {
            VariantInit(&(*values)[i]);
            HRESULT e = static_cast<HRESULT>(r.items[i].error);
            if (SUCCEEDED(e) && FAILED(codec::to_variant(r.items[i].value, &(*values)[i]))) {
                e = static_cast<HRESULT>(codec::TUNNEL_E_TYPE_NOT_SUPPORTED);
            }
            (*errors)[i] = e;
        }
        return hr;
    }); }
    STDMETHODIMP LookupItemIDs(LPWSTR id, DWORD n, DWORD* pids, LPWSTR** out,
                               HRESULT** errors) override { return com_guard([&]() -> HRESULT {
        if (id == nullptr || n == 0 || pids == nullptr || out == nullptr || errors == nullptr) {
            return E_INVALIDARG;
        }
        std::wstring name;
        if (status_name(id, &name)) {  // WP-4.5: the properties have no item IDs of their own
            if (status_type(name) == VT_EMPTY) return opc::OPC_E_UNKNOWNITEMID;
            *out = co_alloc<LPWSTR>(n);
            *errors = co_alloc<HRESULT>(n);
            if (*out == nullptr || *errors == nullptr) {
                CoTaskMemFree(*out);
                CoTaskMemFree(*errors);
                *out = nullptr;
                *errors = nullptr;
                return E_OUTOFMEMORY;
            }
            for (DWORD i = 0; i < n; ++i) (*errors)[i] = opc::OPC_E_INVALID_PID;
            return S_FALSE;
        }
        codec::GetProperties m;
        m.op = codec::kPropertiesLookup;
        m.item_id = id;
        m.ids.assign(pids, pids + n);
        codec::Properties r;
        const HRESULT hr = relay(msg::kGetProperties, codec::encode(m), &r);
        if (FAILED(hr)) return hr;
        if (r.items.size() != n) return static_cast<HRESULT>(codec::TUNNEL_E_PROTOCOL);
        *out = co_alloc<LPWSTR>(n);
        *errors = co_alloc<HRESULT>(n);
        if (*out == nullptr || *errors == nullptr) {  // review N-03
            CoTaskMemFree(*out);
            CoTaskMemFree(*errors);
            *out = nullptr;
            *errors = nullptr;
            return E_OUTOFMEMORY;
        }
        for (DWORD i = 0; i < n; ++i) {
            (*errors)[i] = static_cast<HRESULT>(r.items[i].error);
            (*out)[i] = r.items[i].item_id.empty() ? nullptr : co_string(r.items[i].item_id);
        }
        return hr;
    }); }

    // IOPCBrowseServerAddressSpace (4.4.8): relayed to the same session, so
    // the real server keeps the client's browse position.
    STDMETHODIMP QueryOrganization(opc::OPCNAMESPACETYPE* type) override { return com_guard([&]() -> HRESULT {
        if (type == nullptr) return E_INVALIDARG;
        codec::Browse m;
        m.op = codec::kBrowseOrganization;
        codec::BrowseResult r;
        const HRESULT hr = relay(msg::kBrowse, codec::encode(m), &r);
        if (SUCCEEDED(hr)) *type = static_cast<opc::OPCNAMESPACETYPE>(r.value);
        return hr;
    }); }
    STDMETHODIMP ChangeBrowsePosition(opc::OPCBROWSEDIRECTION dir, LPCWSTR name) override { return com_guard([&]() -> HRESULT {
        const std::wstring text = name != nullptr ? name : L"";
        if (!branch_.empty()) {  // WP-4.5: the status branch is browsed here
            bool to_branch = false;
            {
                std::lock_guard<std::mutex> lock(browse_mutex_);
                if (in_branch_) {
                    if (dir == opc::OPC_BROWSE_UP) {
                        in_branch_ = false;
                        return S_OK;
                    }
                    if (dir == opc::OPC_BROWSE_DOWN) return E_INVALIDARG;  // no branches below
                } else if (dir == opc::OPC_BROWSE_DOWN && text == branch_ && depth_ == 0) {
                    in_branch_ = true;
                    return S_OK;
                }
                to_branch = dir == opc::OPC_BROWSE_TO && text == branch_;
                if (!to_branch) in_branch_ = false;
            }
            if (to_branch) {  // the real server to its root first; no lock across the call
                const HRESULT hr = relay_position(opc::OPC_BROWSE_TO, L"");
                if (FAILED(hr)) return hr;
                std::lock_guard<std::mutex> lock(browse_mutex_);
                in_branch_ = true;
                return S_OK;
            }
        }
        return relay_position(dir, text);
    }); }
    STDMETHODIMP BrowseOPCItemIDs(opc::OPCBROWSETYPE type, LPCWSTR filter, VARTYPE vt,
                                  DWORD rights, LPENUMSTRING* out) override { return com_guard([&]() -> HRESULT {
        if (out == nullptr) return E_INVALIDARG;
        *out = nullptr;
        codec::Browse m;
        m.op = codec::kBrowseItemIds;
        m.kind = static_cast<std::uint32_t>(type);
        m.text = filter != nullptr ? filter : L"";
        m.data_type = vt;
        m.access_rights = rights;
        if (branch_.empty()) return browse_strings(m, out);
        // WP-4.5: the status branch, at the root and in a flat list.
        bool in_branch = false;
        bool at_root = false;
        {
            std::lock_guard<std::mutex> lock(browse_mutex_);
            in_branch = in_branch_;
            at_root = depth_ == 0;
        }
        std::vector<std::wstring> list;
        HRESULT hr = S_OK;
        if (!in_branch) {
            codec::BrowseResult r;
            hr = relay(msg::kBrowse, codec::encode(m), &r);
            if (FAILED(hr)) return hr;
            list = std::move(r.strings);
        }
        const bool writable_only = (rights & opc::OPC_WRITEABLE) != 0;
        if (in_branch && type != opc::OPC_BRANCH && !writable_only) {
            for (const std::wstring& n : status_item_names()) {
                if ((vt == VT_EMPTY || vt == status_type(n)) && matches(m.text, n)) list.push_back(n);
            }
        } else if (!in_branch && type == opc::OPC_BRANCH && at_root && matches(m.text, branch_)) {
            list.push_back(branch_);
        } else if (!in_branch && type == opc::OPC_FLAT && !writable_only) {
            for (const std::wstring& n : status_item_names()) {
                const std::wstring full = branch_ + L"." + n;
                if ((vt == VT_EMPTY || vt == status_type(n)) && matches(m.text, full)) list.push_back(full);
            }
        }
        const bool any = !list.empty();
        ComPtr<StringEnum> e(new StringEnum(std::move(list)));
        *out = e.Detach();
        return any ? S_OK : S_FALSE;
    }); }
    STDMETHODIMP GetItemID(LPWSTR leaf, LPWSTR* id) override { return com_guard([&]() -> HRESULT {
        if (leaf == nullptr || id == nullptr) return E_INVALIDARG;
        if (!branch_.empty()) {  // WP-4.5
            bool in_branch = false;
            {
                std::lock_guard<std::mutex> lock(browse_mutex_);
                in_branch = in_branch_;
            }
            if (in_branch) {
                if (*leaf == 0) {
                    *id = co_string(branch_);
                    return S_OK;
                }
                if (status_type(leaf) == VT_EMPTY) return E_INVALIDARG;
                *id = co_string(branch_ + L"." + leaf);
                return S_OK;
            }
        }
        codec::Browse m;
        m.op = codec::kBrowseGetItemId;
        m.text = leaf;
        codec::BrowseResult r;
        const HRESULT hr = relay(msg::kBrowse, codec::encode(m), &r);
        if (SUCCEEDED(hr)) *id = co_string(r.item_id);
        return hr;
    }); }
    STDMETHODIMP BrowseAccessPaths(LPCWSTR item, LPENUMSTRING* out) override { return com_guard([&]() -> HRESULT {
        if (out == nullptr) return E_INVALIDARG;
        *out = nullptr;
        codec::Browse m;
        m.op = codec::kBrowseAccessPaths;
        m.text = item != nullptr ? item : L"";
        return browse_strings(m, out);
    }); }

    // IConnectionPointContainer: IOPCShutdown (4.4.5).
    STDMETHODIMP EnumConnectionPoints(IEnumConnectionPoints** out) override { return com_guard([&]() -> HRESULT { return enum_points(&point_, out); }); }
    STDMETHODIMP FindConnectionPoint(REFIID riid, IConnectionPoint** cp) override { return com_guard([&]() -> HRESULT {
        if (cp == nullptr) return E_POINTER;
        *cp = nullptr;
        if (riid != opc::IID_IOPCShutdown) return CONNECT_E_NOCONNECTION;
        *cp = &point_;
        point_.AddRef();
        return S_OK;
    }); }

private:
    // One request on the session; the remote call's result, or a tunnel
    // failure. Sets *out from the response when the call succeeded.
    template <typename Resp>
    HRESULT relay(std::uint16_t type, const std::string& body, Resp* out) {
        std::shared_ptr<link::Mux> mux = facade_->mux();
        if (!core_ || !mux || !facade_->session_ready(*core_)) return static_cast<HRESULT>(codec::TUNNEL_E_LINK_DOWN);
        std::string resp;
        const HRESULT hr = call(*mux, core_->channel(), type, body, facade_->call_timeout_ms(), &resp);
        if (FAILED(hr)) return hr;
        codec::CodecError e;
        if (!codec::decode(resp, out, &e)) return static_cast<HRESULT>(codec::TUNNEL_E_PROTOCOL);
        return static_cast<HRESULT>(out->result);
    }

    // BrowseOPCItemIDs and BrowseAccessPaths: an enumerator whenever the call
    // succeeded, empty with S_FALSE (4.4.8.3).
    // ---- Status items (WP-4.5, ADR-0037)
    bool status_name(LPCWSTR id, std::wstring* name) const {
        if (branch_.empty() || id == nullptr) return false;
        const std::wstring prefix = branch_ + L".";
        const std::wstring s = id;
        if (s.size() <= prefix.size() || s.compare(0, prefix.size(), prefix) != 0) return false;
        *name = s.substr(prefix.size());
        return true;
    }
    StatusFrame frame() const {
        StatusFrame f;
        f.link = facade_->status_snapshot();
        f.update_rate = facade_->update_rate();
        f.buffered = facade_->last_replay_values();
        return f;
    }
    // A simple pattern: '*' any run, '?' one character; empty matches all.
    static bool matches(const std::wstring& pattern, const std::wstring& s) {
        if (pattern.empty()) return true;
        std::size_t p = 0, i = 0, star = std::wstring::npos, mark = 0;
        while (i < s.size()) {
            if (p < pattern.size() && (pattern[p] == L'?' || towupper(pattern[p]) == towupper(s[i]))) {
                ++p;
                ++i;
            } else if (p < pattern.size() && pattern[p] == L'*') {
                star = p++;
                mark = i;
            } else if (star != std::wstring::npos) {
                p = star + 1;
                i = ++mark;
            } else {
                return false;
            }
        }
        while (p < pattern.size() && pattern[p] == L'*') ++p;
        return p == pattern.size();
    }
    // Properties 1 to 5 (DA 2.05a 4.4.6): canonical type, value, quality,
    // timestamp, access rights.
    HRESULT status_query(const std::wstring& name, DWORD* count, DWORD** ids, LPWSTR** desc, VARTYPE** vts) {
        if (status_type(name) == VT_EMPTY) return opc::OPC_E_UNKNOWNITEMID;
        static const wchar_t* const kDesc[5] = {L"Canonical data type", L"Value", L"Quality", L"Timestamp",
                                                L"Access rights"};
        const VARTYPE types[5] = {VT_I2, status_type(name), VT_I2, VT_DATE, VT_I4};
        *ids = co_alloc<DWORD>(5);
        *desc = co_alloc<LPWSTR>(5);
        *vts = co_alloc<VARTYPE>(5);
        if (*ids == nullptr || *desc == nullptr || *vts == nullptr) {
            CoTaskMemFree(*ids);
            CoTaskMemFree(*desc);
            CoTaskMemFree(*vts);
            *ids = nullptr;
            *desc = nullptr;
            *vts = nullptr;
            return E_OUTOFMEMORY;
        }
        for (DWORD i = 0; i < 5; ++i) {
            (*ids)[i] = i + 1;
            (*desc)[i] = co_string(kDesc[i]);
            (*vts)[i] = types[i];
        }
        *count = 5;
        return S_OK;
    }
    HRESULT status_get(const std::wstring& name, DWORD n, const DWORD* pids, VARIANT** values, HRESULT** errors) {
        const VARTYPE type = status_type(name);
        if (type == VT_EMPTY) return opc::OPC_E_UNKNOWNITEMID;
        *values = co_alloc<VARIANT>(n);
        *errors = co_alloc<HRESULT>(n);
        if (*values == nullptr || *errors == nullptr) {
            CoTaskMemFree(*values);
            CoTaskMemFree(*errors);
            *values = nullptr;
            *errors = nullptr;
            return E_OUTOFMEMORY;
        }
        const StatusFrame f = frame();
        bool ok = true;
        for (DWORD i = 0; i < n; ++i) {
            VARIANT& v = (*values)[i];
            VariantInit(&v);
            (*errors)[i] = S_OK;
            switch (pids[i]) {
                case 1:
                    v.vt = VT_I2;
                    v.iVal = static_cast<SHORT>(type);
                    break;
                case 2:
                    status_value(name, f, &v);
                    break;
                case 3:
                    v.vt = VT_I2;
                    v.iVal = static_cast<SHORT>(opc::OPC_QUALITY_GOOD);
                    break;
                case 4: {
                    FILETIME ft;
                    GetSystemTimeAsFileTime(&ft);
                    SYSTEMTIME st;
                    double d = 0;
                    if (FileTimeToSystemTime(&ft, &st) && SystemTimeToVariantTime(&st, &d)) {
                        v.vt = VT_DATE;
                        v.date = d;
                    } else {
                        (*errors)[i] = E_FAIL;
                        ok = false;
                    }
                    break;
                }
                case 5:
                    v.vt = VT_I4;
                    v.lVal = static_cast<LONG>(opc::OPC_READABLE);
                    break;
                default:
                    (*errors)[i] = opc::OPC_E_INVALID_PID;
                    ok = false;
                    break;
            }
        }
        return ok ? S_OK : S_FALSE;
    }
    // Relays a browse position change and keeps the depth (0: the root).
    HRESULT relay_position(opc::OPCBROWSEDIRECTION dir, const std::wstring& text) {
        codec::Browse m;
        m.op = codec::kBrowseChangePosition;
        m.kind = static_cast<std::uint32_t>(dir);
        m.text = text;
        codec::BrowseResult r;
        const HRESULT hr = relay(msg::kBrowse, codec::encode(m), &r);
        if (SUCCEEDED(hr) && !branch_.empty()) {
            std::lock_guard<std::mutex> lock(browse_mutex_);
            if (dir == opc::OPC_BROWSE_DOWN) {
                if (depth_ >= 0) ++depth_;
            } else if (dir == opc::OPC_BROWSE_UP) {
                if (depth_ > 0) --depth_;
            } else {
                depth_ = text.empty() ? 0 : -1;  // -1: somewhere below the root
            }
        }
        return hr;
    }

    HRESULT browse_strings(const codec::Browse& m, LPENUMSTRING* out) {
        codec::BrowseResult r;
        const HRESULT hr = relay(msg::kBrowse, codec::encode(m), &r);
        if (FAILED(hr)) return hr;
        ComPtr<StringEnum> e(new StringEnum(std::move(r.strings)));
        *out = e.Detach();
        return hr;
    }

    HRESULT remove_remote(std::uint32_t remote_group, BOOL force = TRUE) {
        std::shared_ptr<link::Mux> mux = facade_->mux();
        if (!core_ || !mux || !facade_->session_ready(*core_)) return static_cast<HRESULT>(codec::TUNNEL_E_LINK_DOWN);
        codec::RemoveGroup m;
        m.server_group = remote_group;
        m.force = force != FALSE;
        std::string body;
        const HRESULT hr = call(*mux, core_->channel(), msg::kRemoveGroup, codec::encode(m),
                                facade_->call_timeout_ms(), &body);
        if (FAILED(hr)) return hr;
        codec::ResultOnly r;
        codec::CodecError e;
        if (!codec::decode(body, &r, &e)) return static_cast<HRESULT>(codec::TUNNEL_E_PROTOCOL);
        return static_cast<HRESULT>(r.result);
    }

    std::atomic<ULONG> refs_{0};
    std::shared_ptr<GroupRegistry> registry_ = std::make_shared<GroupRegistry>();
    std::shared_ptr<ServerRecord> rec_ = std::make_shared<ServerRecord>();
    std::wstring branch_;     // WP-4.5: the status branch; empty: none
    std::mutex browse_mutex_;
    bool in_branch_ = false;  // the browse position is the status branch
    int depth_ = 0;           // the real server's browse depth; -1: unknown, not the root
    std::shared_ptr<Facade> facade_;
    std::wstring remote_;
    std::wstring client_name_;
    LCID lcid_ = LOCALE_SYSTEM_DEFAULT;
    std::shared_ptr<SessionCore> core_;
    std::uint32_t interfaces_ = 0;  // the real server's optional interfaces (OPEN_ACK)
    std::mutex status_mutex_;
    codec::ServerStatus last_status_;  // the last one received, for a link break
    ShutdownPoint point_;
};

class Factory : public IClassFactory {
public:
    Factory(std::shared_ptr<Facade> facade, const std::wstring& remote, const std::wstring& status_branch)
        : facade_(std::move(facade)), remote_(remote), branch_(status_branch) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IClassFactory) {
            *ppv = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG r = --refs_;
        if (r == 0) delete this;
        return r;
    }
    // A server object per client connection (Part 2, 5.2). The session is
    // opened before the client gets the object, so a refusal by the remote
    // side reaches the client as the creation's result.
    STDMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override { return com_guard([&]() -> HRESULT {
        if (ppv == nullptr) return E_POINTER;
        *ppv = nullptr;
        if (outer != nullptr) return CLASS_E_NOAGGREGATION;
        ComPtr<FacadeServer> s(new FacadeServer(facade_, remote_, branch_));
        const HRESULT hr = s->open();
        if (FAILED(hr)) return hr;
        return s->QueryInterface(riid, ppv);
    }); }
    STDMETHODIMP LockServer(BOOL lock) override { return com_guard([&]() -> HRESULT {
        if (lock) {
            CoAddRefServerProcess();
        } else {
            CoReleaseServerProcess();
        }
        return S_OK;
    }); }

private:
    std::atomic<ULONG> refs_{0};
    std::shared_ptr<Facade> facade_;
    std::wstring remote_;
    std::wstring branch_;  // WP-4.5
};

}  // namespace

// ------------------------------------------------------------ facade

// ------------------------------------------------------------ status items (WP-4.5)

StatusSnapshot status_of(const link::LinkStatus& link, std::uint64_t queued_bytes, std::uint64_t now_ms) {
    StatusSnapshot s;
    s.link_state = link::link_state_name(link.state);
    s.link_up = link.state == link::LinkState::up;
    s.round_trip_ms = s.link_up ? static_cast<std::int32_t>(link.rtt_last_ms) : -1;
    s.last_error = link.last_error;
    s.reconnects = link.reconnects;
    s.up_time_s = s.link_up && link.up_since_ms != 0 && now_ms >= link.up_since_ms
                      ? static_cast<std::uint32_t>((now_ms - link.up_since_ms) / 1000u)
                      : 0;
    s.peer_name = link.peer_node_id;
    s.peer_version = link.peer_build;
    s.queue_bytes = queued_bytes;
    s.clock_offset_ms = link.clock_offset_ms;
    return s;
}

std::vector<std::wstring> status_item_names() {
    return {L"LinkState",   L"LinkUp",     L"RoundTripMs",  L"LastError",     L"ReconnectCount",
            L"UpTimeS",     L"PeerName",   L"PeerVersion",  L"QueueDepth",    L"UpdateRate",
            L"ClockOffsetMs", L"BufferFill", L"LicenceState"};
}

HRESULT Facade::create_factory(const std::wstring& remote_server, const std::wstring& status_branch,
                               IClassFactory** out) {
    if (out == nullptr) return E_POINTER;
    ComPtr<Factory> f(new Factory(shared_from_this(), remote_server, status_branch));
    *out = f.Detach();
    return S_OK;
}

void Facade::register_status_group(std::weak_ptr<StatusGroup> group) {
    std::shared_ptr<PumpState> st = pump_state_;
    bool start = false;
    {
        std::lock_guard<std::mutex> lock(st->mutex);
        if (st->stop) return;
        st->groups.push_back(std::move(group));
        start = !st->started;
        st->started = true;
    }
    if (!start) return;
    std::weak_ptr<Facade> weak = shared_from_this();
    pump_ = std::thread([st, weak] { status_pump(st, weak); });
}

// The subscription timer of the status items: every 50 ms, one snapshot for
// all groups; each group sends what changed at its own update rate.
void Facade::status_pump(std::shared_ptr<PumpState> st, std::weak_ptr<Facade> facade) {
    for (;;) {
        std::vector<std::shared_ptr<StatusGroup>> live;
        {
            std::unique_lock<std::mutex> lock(st->mutex);
            if (st->cv.wait_for(lock, std::chrono::milliseconds(50), [&] { return st->stop; })) return;
            for (auto it = st->groups.begin(); it != st->groups.end();) {
                if (std::shared_ptr<StatusGroup> g = it->lock()) {
                    live.push_back(g);
                    ++it;
                } else {
                    it = st->groups.erase(it);
                }
            }
        }
        if (live.empty()) continue;
        StatusFrame f;
        {
            std::shared_ptr<Facade> self = facade.lock();
            if (!self) return;
            f.link = self->status_snapshot();
            f.update_rate = self->update_rate();
            f.buffered = self->last_replay_values();
        }
        const std::uint64_t now = link::TimerService::now_ms();
        for (const auto& g : live) g->pump(f, now);
    }
}

void Facade::set_status_source(std::function<StatusSnapshot()> source) {
    std::lock_guard<std::mutex> lock(mutex_);
    status_source_ = std::move(source);
}

StatusSnapshot Facade::status_snapshot() const {
    std::function<StatusSnapshot()> source;
    bool up = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        source = status_source_;
        up = up_;
    }
    if (source) return source();  // outside the lock: it reads the link
    StatusSnapshot s;
    s.link_up = up;
    s.link_state = up ? "up" : "down";
    if (up) s.round_trip_ms = 0;
    return s;
}

std::uint32_t Facade::update_rate() const { return counters_->rate(); }

Facade::Statistics Facade::statistics() const {
    std::vector<std::shared_ptr<SessionCore>> cores;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& kv : sessions_) {
            if (auto c = kv.second.lock()) cores.push_back(c);
        }
    }
    Statistics s;
    s.sessions = static_cast<std::uint32_t>(cores.size());
    for (const auto& c : cores) c->count(&s.groups, &s.items);  // outside the facade's lock
    return s;
}
std::uint32_t Facade::last_replay_values() const { return counters_->buffered(); }

std::shared_ptr<Facade> Facade::create(std::uint32_t call_timeout_ms) {
    return std::shared_ptr<Facade>(new Facade(call_timeout_ms));
}

Facade::Facade(std::uint32_t call_timeout_ms)
    : call_timeout_ms_(call_timeout_ms), worker_state_(std::make_shared<WorkerState>()) {
    counters_ = std::make_shared<DataCounters>();  // WP-4.5
    std::shared_ptr<WorkerState> w = worker_state_;
    // The worker touches only its own state, so that it may outlive the
    // facade when the last reference goes on it.
    worker_ = std::thread([w] {
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock<std::mutex> lock(w->mutex);
                w->cv.wait(lock, [&] { return w->stop || !w->jobs.empty(); });
                if (w->stop) return;
                job = std::move(w->jobs.front());
                w->jobs.pop_front();
            }
            job_guard(job);  // review M-06
        }
    });
}

Facade::~Facade() {
    {
        std::lock_guard<std::mutex> lock(pump_state_->mutex);
        pump_state_->stop = true;
    }
    pump_state_->cv.notify_all();
    if (pump_.joinable()) {
        if (pump_.get_id() == std::this_thread::get_id()) {
            pump_.detach();  // the last reference went on the timer itself
        } else {
            pump_.join();
        }
    }
    detach();
    {
        std::lock_guard<std::mutex> lock(worker_state_->mutex);
        worker_state_->stop = true;
        worker_state_->jobs.clear();
    }
    worker_state_->cv.notify_all();
    if (worker_.joinable()) {
        if (worker_.get_id() == std::this_thread::get_id()) {
            worker_.detach();  // the last reference went on the worker itself
        } else {
            worker_.join();
        }
    }
}

void Facade::post_work(std::function<void()> job) {
    {
        std::lock_guard<std::mutex> lock(worker_state_->mutex);
        if (worker_state_->stop) return;
        worker_state_->jobs.push_back(std::move(job));
    }
    worker_state_->cv.notify_all();
}

std::uint64_t Facade::generation() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return generation_;
}

bool Facade::session_ready(const SessionCore& core) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return up_ && mux_ != nullptr && core.ready_generation() == generation_;
}

// On the worker, after the link came back (TUN-006, REL-003): every session
// rebuilt in turn. A session or group that fails while the link stays up is
// tried again later, with a growing delay, and does not hold up the others
// (review M-02, M-03); everything stops when the link changes again.
void Facade::replay_all(std::uint64_t generation, std::uint32_t delay_ms) {
    std::vector<std::shared_ptr<SessionCore>> cores;
    std::shared_ptr<link::Mux> m;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (generation != generation_ || !up_ || !mux_) return;
        m = mux_;
        for (const auto& kv : sessions_) {
            if (auto c = kv.second.lock()) cores.push_back(c);
        }
    }
    bool again = false;
    for (const auto& c : cores) {
        if (this->generation() != generation) return;
        if (c->closed()) continue;
        std::shared_ptr<ServerRecord> rec = c->record();
        if (!rec) continue;
        const Replay r = replay_session(*this, *m, *c, *rec, call_timeout_ms_, generation, delay_ms != 0);
        if (r == Replay::link_changed) return;
        if (r == Replay::retry) again = true;
        if (c->closed()) {
            // Released by the client while it was rebuilt: what the rebuild
            // opened is closed again (review M-04).
            codec::CloseSession cs;
            m->send(c->channel(), msg::kCloseSession, codec::encode(cs));
        }
    }
    if (!again) return;
    const std::uint32_t next = delay_ms == 0 ? kReplayRetryFirstMs
                                             : (delay_ms * 2 > kReplayRetryMaxMs ? kReplayRetryMaxMs : delay_ms * 2);
    std::weak_ptr<Facade> weak = shared_from_this();
    std::shared_ptr<WorkerState> w = worker_state_;
    post_work([weak, w, generation, next] {
        {
            // Waits without holding the facade; a new job (the link came
            // back again) or the end of the facade wakes it early.
            std::unique_lock<std::mutex> lock(w->mutex);
            w->cv.wait_for(lock, std::chrono::milliseconds(next), [&] { return w->stop || !w->jobs.empty(); });
        }
        if (auto self = weak.lock()) self->replay_all(generation, next);
    });
}

link::Mux::Handlers Facade::mux_handlers() {
    std::weak_ptr<Facade> weak = shared_from_this();
    link::Mux::Handlers h;
    h.on_message = [weak](std::uint32_t ch, std::uint16_t type, const std::string& p) {
        if (auto self = weak.lock()) self->on_message(ch, type, p);
    };
    h.on_link = [weak](bool up) {
        if (auto self = weak.lock()) self->on_link(up);
    };
    // The connector never sends requests to the facade.
    h.on_request = [](std::uint32_t, std::uint16_t, std::uint32_t, const std::string&) {};
    return h;
}

void Facade::attach(std::shared_ptr<link::Mux> mux) {
    std::lock_guard<std::mutex> lock(mutex_);
    mux_ = std::move(mux);
}

void Facade::detach() {
    std::lock_guard<std::mutex> lock(mutex_);
    mux_.reset();
}

HRESULT Facade::create_factory(const std::wstring& remote_server, IClassFactory** out) {
    if (out == nullptr) return E_POINTER;
    ComPtr<Factory> f(new Factory(shared_from_this(), remote_server, std::wstring()));
    *out = f.Detach();
    return S_OK;
}

HRESULT Facade::list_remote_servers(std::vector<std::wstring>* prog_ids,
                                    std::vector<bool>* exposed) const {
    std::shared_ptr<link::Mux> m = mux();
    if (!m || !link_up()) return static_cast<HRESULT>(codec::TUNNEL_E_LINK_DOWN);
    std::string body;
    const HRESULT hr = call(*m, m->open_channel(), msg::kListServers, std::string(),
                            call_timeout_ms_, &body);
    if (FAILED(hr)) return hr;
    codec::ServerList list;
    codec::CodecError e;
    if (!codec::decode(body, &list, &e)) return static_cast<HRESULT>(codec::TUNNEL_E_PROTOCOL);
    for (const codec::ServerEntry& s : list.servers) {
        prog_ids->push_back(s.prog_id);
        exposed->push_back(s.exposed);
    }
    return static_cast<HRESULT>(list.result);
}

bool Facade::link_up() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return up_ && mux_ != nullptr;
}

std::shared_ptr<link::Mux> Facade::mux() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return mux_;
}

std::size_t Facade::session_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return sessions_.size();
}

std::vector<std::uint32_t> Facade::session_channels() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::uint32_t> out;
    for (const auto& kv : sessions_) out.push_back(kv.first);
    return out;
}

void Facade::add_session(std::uint32_t channel, std::weak_ptr<SessionCore> s) {
    std::lock_guard<std::mutex> lock(mutex_);
    sessions_[channel] = std::move(s);
}

void Facade::remove_session(std::uint32_t channel) {
    std::lock_guard<std::mutex> lock(mutex_);
    sessions_.erase(channel);
}

void Facade::on_message(std::uint32_t channel, std::uint16_t type, const std::string& payload) {
    std::shared_ptr<SessionCore> s;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = sessions_.find(channel);
        if (it != sessions_.end()) s = it->second.lock();
    }
    if (s) s->on_message(type, payload);
}

void Facade::on_link(bool up) {
    std::vector<std::shared_ptr<SessionCore>> cores;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const bool was = up_;
        up_ = up;
        if (up == was) return;
        ++generation_;
        if (up) {
            FILETIME ft;
            GetSystemTimeAsFileTime(&ft);
            counters_->on_link_up((static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime);
            // Rebuilt on the worker: the link's thread must not block.
            std::weak_ptr<Facade> weak = shared_from_this();
            const std::uint64_t g = generation_;
            post_work([weak, g] {
                if (auto self = weak.lock()) self->replay_all(g, 0);
            });
            return;
        }
        for (const auto& kv : sessions_) {
            if (auto c = kv.second.lock()) cores.push_back(c);
        }
    }
    // Each session's callback thread reports it (REL-002); nothing here
    // blocks the link's thread.
    for (const auto& c : cores) c->link_lost();
}

}  // namespace facade
}  // namespace spancom
