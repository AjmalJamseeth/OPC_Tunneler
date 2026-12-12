#include "connector/connector.h"

#include "connector/buffer.h"
#include "connector/com32_launch.h"

#include <windows.h>
#include <ocidl.h>
#include <olectl.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <map>
#include <new>
#include <thread>
#include <vector>

#include "codec/com_variant.h"
#include "codec/messages.h"
#include "codec/session.h"
#include "codec/tunnel_errors.h"
#include "codec/wire.h"
#include "core/text.h"
#include "discovery/discovery.h"
#include "opc/opc_da.h"
#include "opc/opc_error.h"

namespace spancom {
namespace connector {

using Microsoft::WRL::ComPtr;
namespace msg = codec::msg;

namespace {

// No exception crosses a COM boundary or ends a thread (review M-06): a COM
// method's body, and each job of a session's thread, run inside these.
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
template <typename F>
void job_guard(F& job) noexcept {
    try {
        job();
    } catch (...) {
    }
}

std::uint64_t ft64(const FILETIME& f) {
    return (static_cast<std::uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime;
}

codec::ServerStatus status_of(const opc::OPCSERVERSTATUS& s) {
    codec::ServerStatus o;
    o.start_time = ft64(s.ftStartTime);
    o.current_time = ft64(s.ftCurrentTime);
    o.last_update_time = ft64(s.ftLastUpdateTime);
    o.state = static_cast<std::uint32_t>(s.dwServerState);
    o.group_count = s.dwGroupCount;
    o.band_width = s.dwBandWidth;
    o.major = s.wMajorVersion;
    o.minor = s.wMinorVersion;
    o.build = s.wBuildNumber;
    o.vendor_info = s.szVendorInfo != nullptr ? s.szVendorInfo : L"";
    return o;
}

// A VARIANT from the real server as a protocol value; a type the tunnel
// cannot carry becomes an item error (DA-004).
void put_value(const VARIANT& v, codec::ItemValue* out) {
    if (FAILED(codec::to_value(v, &out->value))) {
        out->value = codec::Value();
        out->error = codec::TUNNEL_E_TYPE_NOT_SUPPORTED;
    }
}

codec::ItemValues values_of(DWORD transid, opc::OPCHANDLE group, HRESULT quality, HRESULT error,
                            DWORD n, const opc::OPCHANDLE* clients, const VARIANT* values,
                            const WORD* qualities, const FILETIME* stamps,
                            const HRESULT* errors) {
    codec::ItemValues m;
    m.client_group = group;
    m.transaction = transid;
    m.master_quality = static_cast<std::uint32_t>(quality);
    m.master_error = static_cast<std::uint32_t>(error);
    m.items.resize(n);
    for (DWORD i = 0; i < n; ++i) {
        codec::ItemValue& it = m.items[i];
        it.client = clients[i];
        it.error = static_cast<std::uint32_t>(errors[i]);
        it.quality = qualities[i];
        it.timestamp = ft64(stamps[i]);
        if (SUCCEEDED(errors[i])) {
            put_value(values[i], &it);
        }
    }
    return m;
}

// The last value and timestamp the real server reported per item (client
// group, client handle), so that a bad-quality report keeps them (ADR-0021).
struct ValueCache {
    std::mutex mutex;
    std::map<std::pair<std::uint32_t, std::uint32_t>, codec::ItemValue> last;
    void put(const codec::ItemValues& m) {
        std::lock_guard<std::mutex> lock(mutex);
        for (const codec::ItemValue& v : m.items) {
            if (SUCCEEDED(static_cast<HRESULT>(v.error))) last[std::make_pair(m.client_group, v.client)] = v;
        }
    }
    bool get(std::uint32_t group, std::uint32_t client, codec::ItemValue* out) {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = last.find(std::make_pair(group, client));
        if (it == last.end()) return false;
        *out = it->second;
        return true;
    }
};

// ------------------------------------------------------------ outbox

// Every message of one session to the facade goes through its outbox
// (review C-02). A message the channel layer cannot take now (its queue is
// full) waits here and is sent again, in order, when there is room: from
// the next send or from the supervisor's tick. Nothing is dropped in
// silence:
//   - a data change of the subscription (transaction 0) that has to wait is
//     merged with a waiting one of the same group, the newest value per item
//     winning, so the wait costs at most one entry per item (Part 2, 5.5,
//     merge rule);
//   - responses and completions wait in order, up to kOrderedLimit bytes;
//   - what can never be sent, or does not fit, is counted (dropped_).
// No lock is held while the channel layer is called; one sender at a time
// keeps the order.
// The protocol trace of one session (DGN-003, WP-4.6, ADR-0038): a line per
// message while the exposure's trace is on, asked for every message so that
// a change applies at once. Answers carry the result (the first field of
// every session answer) and the milliseconds since the request.
class SessionTrace {
public:
    SessionTrace(std::uint32_t channel, const ConnectorSettings& s)
        : channel_(channel), enabled_(s.trace_enabled), out_(s.trace) {}

    void set_exposure(const std::wstring& exposure) {
        std::lock_guard<std::mutex> lock(mutex_);
        exposure_ = to_utf8(exposure);
        wide_ = exposure;
    }
    void request_in(std::uint16_t type, std::uint32_t id, std::size_t size) {
        if (!enabled_ || !out_) return;
        std::lock_guard<std::mutex> lock(mutex_);
        if (started_.size() >= 4096) started_.clear();  // answers that never came: bounded
        Start& st = started_[id];
        st.type = type;
        st.size = size;
        st.at_ms = GetTickCount64();
    }
    void message_in(std::uint16_t type, std::size_t size) {
        std::string prefix;
        if (!active(&prefix)) return;
        out_(prefix + "in " + codec::message_name(type) + " bytes=" + std::to_string(size));
    }
    void out(std::uint16_t type, std::uint32_t id, bool is_response, const std::string& body) {
        if (!enabled_ || !out_) return;
        Start st;
        bool found = false;
        if (is_response) {
            std::lock_guard<std::mutex> lock(mutex_);
            auto it = started_.find(id);
            if (it != started_.end()) {
                st = it->second;
                found = true;
                started_.erase(it);
            }
        }
        std::string prefix;
        if (!active(&prefix)) return;
        std::string line = prefix;
        if (!is_response) {
            line += "out " + std::string(codec::message_name(type)) + " bytes=" + std::to_string(body.size());
        } else {
            if (found) {
                line += std::string(codec::message_name(st.type)) + " id=" + std::to_string(id) +
                        " bytes=" + std::to_string(st.size) + " -> ";
            } else {
                line += "out id=" + std::to_string(id) + " ";
            }
            line += std::string(codec::message_name(type)) + " bytes=" + std::to_string(body.size());
            codec::Reader r(body.data(), body.size(), codec::Limits());
            std::uint32_t result = 0;
            if (r.u32(&result)) {
                char hex[16];
                std::snprintf(hex, sizeof hex, "0x%08X", result);
                line += std::string(" result=") + hex;
            }
            if (found) line += " ms=" + std::to_string(GetTickCount64() - st.at_ms);
        }
        out_(line);
    }

private:
    struct Start {
        std::uint16_t type = 0;
        std::size_t size = 0;
        std::uint64_t at_ms = 0;
    };
    // The line's start when the exposure is traced now.
    bool active(std::string* prefix) {
        if (!enabled_ || !out_) return false;
        std::wstring wide;
        std::string name;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            wide = wide_;
            name = exposure_;
        }
        if (wide.empty() || !enabled_(wide)) return false;
        *prefix = "exposure=" + name + " ch=" + std::to_string(channel_) + " ";
        return true;
    }
    std::uint32_t channel_;
    std::function<bool(const std::wstring&)> enabled_;
    std::function<void(const std::string&)> out_;
    std::mutex mutex_;
    std::string exposure_;
    std::wstring wide_;
    std::map<std::uint32_t, Start> started_;
};

class Outbox {
public:
    static const std::size_t kOrderedLimit = 64u * 1024u * 1024u;

    Outbox(std::shared_ptr<SessionTransport> transport, std::uint32_t channel,
           std::shared_ptr<std::atomic<std::uint64_t>> dropped)
        : transport_(std::move(transport)), channel_(channel), dropped_(std::move(dropped)) {}

    void set_trace(std::shared_ptr<SessionTrace> t) { trace_ = std::move(t); }  // before the first message
    void send(std::uint16_t type, std::string body) { push_ordered(type, 0, false, std::move(body)); }
    void respond(std::uint16_t type, std::uint32_t id, std::string body) {
        push_ordered(type, id, true, std::move(body));
    }
    void data_change(const codec::ItemValues& m) {
        {
            // Store-and-forward (WP-3.3, ADR-0031): while parked, the data
            // changes of the subscription go into the buffer; while it is
            // being emptied, every data change joins its end, so that the
            // history goes first and nothing overtakes it.
            std::lock_guard<std::mutex> lock(mutex_);
            if (closed_) return;
            if (parked_ || draining_) {
                if (buffer_ && (draining_ || m.transaction == 0)) buffer_->append(m);
                return;  // while parked, a refresh's answer belongs to a call already failed
            }
        }
        if (m.transaction != 0) {  // the answer to a refresh: kept whole, in order
            push_ordered(msg::kDataChange, 0, false, codec::encode(m));
            return;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (closed_) return;
            // Merged only while the channel layer is full (it refused the
            // last message): otherwise every change is sent, in order, so a
            // client sees each one (TC-309).
            Entry* waiting = nullptr;
            if (blocked_) {
                for (Entry& e : queue_) {
                    if (e.merged && e.values.client_group == m.client_group) waiting = &e;
                }
            }
            if (waiting != nullptr) {
                merge(waiting, m);
            } else {
                Entry e;
                e.type = msg::kDataChange;
                e.merged = true;
                e.values = m;
                queue_.push_back(std::move(e));
            }
        }
        flush();
    }

    // Sends what is waiting, until the channel layer is full again. While
    // the buffer is being emptied, its entries are taken one at a time.
    void flush() {
        for (;;) {
            Entry e;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (sending_ || closed_ || parked_) return;
                if (draining_ && queue_.empty()) {
                    codec::ItemValues m;
                    if (buffer_ && buffer_->pop(&m)) {
                        Entry b;
                        b.type = msg::kDataChange;
                        b.body = codec::encode(m);
                        ordered_bytes_ += b.body.size();
                        delivered_ += m.items.size();
                        queue_.push_back(std::move(b));
                    } else {
                        end_buffer();
                    }
                }
                if (queue_.empty()) return;
                sending_ = true;
                e = std::move(queue_.front());
                queue_.pop_front();
            }
            const std::string body = e.merged ? codec::encode(e.values) : e.body;
            const SendResult r = e.is_response ? transport_->respond(channel_, e.type, e.id, body)
                                               : transport_->send(channel_, e.type, body);
            std::lock_guard<std::mutex> lock(mutex_);
            sending_ = false;
            if (r == SendResult::busy) {
                blocked_ = true;
                put_back(std::move(e));
                return;  // the next send or the supervisor's tick tries again
            }
            blocked_ = false;
            if (!e.merged) ordered_bytes_ -= e.body.size();
            if (r == SendResult::down) {  // the session ends; nothing more to send
                queue_.clear();
                ordered_bytes_ = 0;
                return;
            }
            if (r == SendResult::refused) ++*dropped_;
        }
    }

    // The session is ending: nothing more is sent (a late callback from the
    // real server included).
    void close() {
        std::deque<Entry> gone;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            closed_ = true;
            gone.swap(queue_);
            ordered_bytes_ = 0;
        }
    }

    bool idle() {
        std::lock_guard<std::mutex> lock(mutex_);
        return queue_.empty() && !sending_;
    }

    // ---- store-and-forward (WP-3.3, ADR-0031)
    // The link is down: what waits to be sent is dropped (it belongs to the
    // broken link), and the subscription's data changes go into the buffer.
    void park(std::unique_ptr<Buffer> buffer) {
        std::lock_guard<std::mutex> lock(mutex_);
        parked_ = true;
        draining_ = false;
        buffer_ = std::move(buffer);
        queue_.clear();
        ordered_bytes_ = 0;
        delivered_ = 0;
    }
    // Taken up again: the buffer is emptied first, then data flow as before.
    void resume() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            parked_ = false;
            draining_ = buffer_ != nullptr;
        }
        flush();
    }
    struct BufferStats {
        std::uint64_t buffered = 0;   // entries waiting
        std::uint64_t dropped = 0;    // item changes dropped, this outage
        std::uint64_t delivered = 0;  // item changes sent from the buffer, this outage
        bool active = false;          // parked or emptying
    };
    BufferStats buffer_stats() {
        std::lock_guard<std::mutex> lock(mutex_);
        BufferStats b;
        b.buffered = buffer_ ? buffer_->entries() : 0;
        b.dropped = buffer_ ? buffer_->dropped() : last_dropped_;
        b.delivered = delivered_;
        b.active = parked_ || draining_;
        return b;
    }

private:
    struct Entry {
        std::uint16_t type = 0;
        std::uint32_t id = 0;
        bool is_response = false;
        bool merged = false;        // a waiting subscription data change
        std::string body;           // when not merged
        codec::ItemValues values;   // when merged
    };

    void push_ordered(std::uint16_t type, std::uint32_t id, bool is_response, std::string body) {
        if (trace_) trace_->out(type, id, is_response, body);  // WP-4.6
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (closed_ || parked_) return;  // parked: the link is down
            if (ordered_bytes_ + body.size() > kOrderedLimit) {
                ++*dropped_;
                return;
            }
            Entry e;
            e.type = type;
            e.id = id;
            e.is_response = is_response;
            ordered_bytes_ += body.size();
            e.body = std::move(body);
            queue_.push_back(std::move(e));
        }
        flush();
    }

    // The buffer is empty: data flow as before. Under mutex_.
    void end_buffer() {
        draining_ = false;
        if (buffer_) last_dropped_ = buffer_->dropped();
        buffer_.reset();  // its file is deleted
    }

    // Newer values replace older ones of the same item; new items are added.
    static void merge(Entry* into, const codec::ItemValues& m) {
        into->values.master_quality = m.master_quality;
        into->values.master_error = m.master_error;
        for (const codec::ItemValue& v : m.items) {
            bool found = false;
            for (codec::ItemValue& old : into->values.items) {
                if (old.client == v.client) {
                    old = v;
                    found = true;
                    break;
                }
            }
            if (!found) into->values.items.push_back(v);
        }
    }

    // A message the channel layer refused goes back to the front. A data
    // change of the same group that was queued meanwhile is newer: merged
    // into it, so that its values win and the order stays.
    void put_back(Entry e) {
        if (e.merged) {
            for (auto it = queue_.begin(); it != queue_.end(); ++it) {
                if (it->merged && it->values.client_group == e.values.client_group) {
                    merge(&e, it->values);
                    queue_.erase(it);
                    break;
                }
            }
        }
        queue_.push_front(std::move(e));
    }

    std::shared_ptr<SessionTransport> transport_;
    std::uint32_t channel_;
    std::shared_ptr<SessionTrace> trace_;  // WP-4.6; null: no trace
    std::shared_ptr<std::atomic<std::uint64_t>> dropped_;
    std::mutex mutex_;
    std::deque<Entry> queue_;
    std::size_t ordered_bytes_ = 0;
    bool sending_ = false;
    bool blocked_ = false;  // the channel layer refused the last message
    bool closed_ = false;
    // Store-and-forward (WP-3.3).
    std::unique_ptr<Buffer> buffer_;
    bool parked_ = false;     // the link is down; data go into the buffer
    bool draining_ = false;   // taken up again; the buffer goes first
    std::uint64_t delivered_ = 0;
    std::uint64_t last_dropped_ = 0;
};

// The session as its callback sink sees it (review N-07): jobs for the
// session's COM thread, until the session stops. The real server may call
// the sink after the session has gone (a failed Unadvise, a late
// ShutdownRequest); the job is then dropped.
struct JobTarget {
    std::mutex mutex;
    std::function<void(std::function<void()>)> post;  // empty once the session stopped
    void send(std::function<void()> job) {
        std::lock_guard<std::mutex> lock(mutex);
        if (post) post(std::move(job));
    }
    void clear() {
        std::lock_guard<std::mutex> lock(mutex);
        post = nullptr;
    }
};

// Items of an asynchronous write that the item rules refused (WP-3.1,
// ADR-0029): they were never sent to the real server, and are added to the
// write's completion when the real server reports it, so the client gets
// one completion with a result for every item.
struct DeniedWrites {
    struct Entry {
        std::vector<std::uint32_t> clients;
        std::vector<std::uint32_t> errors;
    };
    std::mutex mutex;
    std::map<std::pair<std::uint32_t, std::uint32_t>, Entry> by_call;  // (client group, transaction)
    void put(std::uint32_t group, std::uint32_t transaction, Entry e) {
        std::lock_guard<std::mutex> lock(mutex);
        by_call[std::make_pair(group, transaction)] = std::move(e);
    }
    bool take(std::uint32_t group, std::uint32_t transaction, Entry* out) {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = by_call.find(std::make_pair(group, transaction));
        if (it == by_call.end()) return false;
        *out = std::move(it->second);
        by_call.erase(it);
        return true;
    }
};

// The audit of writes (SEC-008, WP-3.2; Part 2, 5.9): one record per item
// with time, peer, account, server, item, value and result. Asynchronous
// writes are recorded when the real server reports their completion, before
// the completion goes to the facade; the details wait here until then.
std::string hex_result(std::uint32_t r) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "0x%08X", r);
    return buf;
}

std::string value_text(const codec::Value& v) {
    VARIANT var;
    VariantInit(&var);
    std::string out = "(type " + std::to_string(v.vt) + ")";
    if (SUCCEEDED(codec::to_variant(v, &var))) {
        VARIANT text;
        VariantInit(&text);
        if (SUCCEEDED(VariantChangeTypeEx(&text, &var, LOCALE_INVARIANT, 0, VT_BSTR)) && text.bstrVal != nullptr) {
            out = to_utf8(text.bstrVal);
        }
        VariantClear(&text);
    }
    VariantClear(&var);
    return out;
}

struct WriteAudit {
    std::shared_ptr<security::AuditLog> log;  // null: no audit
    std::string peer;
    std::string server;
    std::shared_ptr<std::atomic<std::uint64_t>> failures;
    struct Item {
        std::string id;
        std::string value;
    };
    struct Pending {
        std::string account;
        std::map<std::uint32_t, Item> by_client;  // the facade's item handle
    };
    std::mutex mutex;
    std::map<std::pair<std::uint32_t, std::uint32_t>, Pending> pending;  // (client group, transaction)

    // Appends the records; a failure is counted (the write has happened).
    void record(const std::string& account, const std::vector<Item>& items, const std::vector<std::uint32_t>& results) {
        if (!log) return;
        std::vector<std::string> lines;
        for (std::size_t i = 0; i < items.size(); ++i) {
            lines.push_back(security::AuditLog::line(
                "write", {{"peer", peer}, {"account", account}, {"server", server}, {"item", items[i].id},
                          {"value", items[i].value}, {"result", hex_result(i < results.size() ? results[i] : 0)}}));
        }
        if (!lines.empty() && !log->append(lines) && failures) ++*failures;
    }
    void put(std::uint32_t group, std::uint32_t transaction, Pending p) {
        std::lock_guard<std::mutex> lock(mutex);
        pending[std::make_pair(group, transaction)] = std::move(p);
    }
    // The completion of an asynchronous write: its records, if it was audited.
    void complete(std::uint32_t group, std::uint32_t transaction, std::uint32_t master,
                  const std::vector<std::uint32_t>& clients, const std::vector<std::uint32_t>& errors) {
        Pending p;
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto it = pending.find(std::make_pair(group, transaction));
            if (it == pending.end()) return;
            p = std::move(it->second);
            pending.erase(it);
        }
        std::vector<Item> items;
        std::vector<std::uint32_t> results;
        for (std::size_t i = 0; i < clients.size(); ++i) {
            auto it = p.by_client.find(clients[i]);
            if (it == p.by_client.end()) continue;
            items.push_back(it->second);
            results.push_back(i < errors.size() ? errors[i] : master);
            p.by_client.erase(it);
        }
        for (const auto& kv : p.by_client) {  // not reported per item: the call's result
            items.push_back(kv.second);
            results.push_back(master);
        }
        record(p.account, items, results);
    }
};

// ------------------------------------------------------------ callback sinks

// Receives the real server's callbacks for one session and sends them on.
// COM calls it on its own threads; it holds no lock while sending.
class Sink : public opc::IOPCDataCallback, public opc::IOPCShutdown {
public:
    // on_complete(client group, transaction): an asynchronous call has
    // completed (its cancel ID can go, review M-05).
    Sink(std::shared_ptr<Outbox> outbox, std::shared_ptr<ValueCache> cache,
         std::function<void()> on_shutdown, std::function<void(std::uint32_t, std::uint32_t)> on_complete,
         std::shared_ptr<DeniedWrites> denied, std::shared_ptr<WriteAudit> audit)
        : outbox_(std::move(outbox)),
          cache_(std::move(cache)),
          on_shutdown_(std::move(on_shutdown)),
          on_complete_(std::move(on_complete)),
          denied_(std::move(denied)),
          audit_(std::move(audit)) {}

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (riid == IID_IUnknown || riid == opc::IID_IOPCDataCallback) {
            *ppv = static_cast<opc::IOPCDataCallback*>(this);
        } else if (riid == opc::IID_IOPCShutdown) {
            *ppv = static_cast<opc::IOPCShutdown*>(this);
        } else {
            *ppv = nullptr;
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

    STDMETHODIMP OnDataChange(DWORD transid, opc::OPCHANDLE group, HRESULT quality, HRESULT error,
                              DWORD n, opc::OPCHANDLE* clients, VARIANT* values, WORD* qualities,
                              FILETIME* stamps, HRESULT* errors) override { return com_guard([&]() -> HRESULT {
        if (n > 0 && (clients == nullptr || values == nullptr || qualities == nullptr ||
                      stamps == nullptr || errors == nullptr)) {
            return E_INVALIDARG;
        }
        const codec::ItemValues m =
            values_of(transid, group, quality, error, n, clients, values, qualities, stamps, errors);
        cache_->put(m);
        outbox_->data_change(m);
        if (transid != 0 && on_complete_) on_complete_(group, transid);  // a refresh
        return S_OK;
    }); }
    STDMETHODIMP OnReadComplete(DWORD transid, opc::OPCHANDLE group, HRESULT quality,
                                HRESULT error, DWORD n, opc::OPCHANDLE* clients, VARIANT* values,
                                WORD* qualities, FILETIME* stamps, HRESULT* errors) override { return com_guard([&]() -> HRESULT {
        if (n > 0 && (clients == nullptr || values == nullptr || qualities == nullptr ||
                      stamps == nullptr || errors == nullptr)) {
            return E_INVALIDARG;
        }
        const codec::ItemValues m =
            values_of(transid, group, quality, error, n, clients, values, qualities, stamps, errors);
        cache_->put(m);
        outbox_->send(msg::kReadComplete, codec::encode(m));
        if (on_complete_) on_complete_(group, transid);
        return S_OK;
    }); }
    STDMETHODIMP OnWriteComplete(DWORD transid, opc::OPCHANDLE group, HRESULT error, DWORD n,
                                 opc::OPCHANDLE* clients, HRESULT* errors) override { return com_guard([&]() -> HRESULT {
        if (n > 0 && (clients == nullptr || errors == nullptr)) return E_INVALIDARG;
        codec::WriteComplete m;
        m.client_group = group;
        m.transaction = transid;
        m.master_error = static_cast<std::uint32_t>(error);
        for (DWORD i = 0; i < n; ++i) {
            m.clients.push_back(clients[i]);
            m.errors.push_back(static_cast<std::uint32_t>(errors[i]));
        }
        DeniedWrites::Entry refused;
        if (denied_ && denied_->take(group, transid, &refused) && !refused.clients.empty()) {
            m.clients.insert(m.clients.end(), refused.clients.begin(), refused.clients.end());
            m.errors.insert(m.errors.end(), refused.errors.begin(), refused.errors.end());
            if (SUCCEEDED(error)) m.master_error = static_cast<std::uint32_t>(S_FALSE);
        }
        // The records before the result goes on (Part 2, 5.9).
        if (audit_) audit_->complete(group, transid, m.master_error, m.clients, m.errors);
        outbox_->send(msg::kWriteComplete, codec::encode(m));
        if (on_complete_) on_complete_(group, transid);
        return S_OK;
    }); }
    STDMETHODIMP OnCancelComplete(DWORD transid, opc::OPCHANDLE group) override { return com_guard([&]() -> HRESULT {
        codec::CancelComplete m;
        m.client_group = group;
        m.transaction = transid;
        outbox_->send(msg::kCancelComplete, codec::encode(m));
        if (on_complete_) on_complete_(group, transid);
        return S_OK;
    }); }
    STDMETHODIMP ShutdownRequest(LPWSTR reason) override { return com_guard([&]() -> HRESULT {
        codec::ShutdownNotice m;
        m.reason = reason != nullptr ? reason : L"";
        outbox_->send(msg::kShutdownNotice, codec::encode(m));
        if (on_shutdown_) on_shutdown_();  // the server is going: reconnect (REL-005)
        return S_OK;
    }); }

private:
    std::atomic<ULONG> refs_{0};
    std::shared_ptr<Outbox> outbox_;
    std::shared_ptr<ValueCache> cache_;
    std::function<void()> on_shutdown_;
    std::function<void(std::uint32_t, std::uint32_t)> on_complete_;
    std::shared_ptr<DeniedWrites> denied_;
    std::shared_ptr<WriteAudit> audit_;
};

// A call that failed because the real server process has gone (RPC_E_ and
// RPC_S_ codes of a dead or unreachable server).
bool server_gone(HRESULT hr) {
    switch (static_cast<std::uint32_t>(hr)) {
    case 0x80010108u:  // RPC_E_DISCONNECTED
    case 0x80010007u:  // RPC_E_SERVER_DIED
    case 0x80010012u:  // RPC_E_SERVER_DIED_DNE
    case 0x800706BAu:  // RPC_S_SERVER_UNAVAILABLE
    case 0x800706BEu:  // RPC_S_CALL_FAILED
    case 0x800706BFu:  // RPC_S_CALL_FAILED_DNE
    case 0x800401FDu:  // CO_E_OBJNOTCONNECTED
        return true;
    default:
        return false;
    }
}

std::uint64_t now_ms() { return GetTickCount64(); }


// CoTaskMem arrays returned by a server, freed when the scope ends.
template <typename T>
struct CoArray {
    T* p = nullptr;
    ~CoArray() { CoTaskMemFree(p); }
    T** out() { return &p; }
};

}  // namespace

// ------------------------------------------------------------ session

class Connector::Session {
public:
    Session(std::shared_ptr<SessionTransport> transport, ExposureLookup lookup,
            std::uint32_t channel, std::function<void()> on_open_failed,
            const ConnectorSettings& settings, std::shared_ptr<std::atomic<std::uint64_t>> dropped)
        : outbox_(std::make_shared<Outbox>(std::move(transport), channel, std::move(dropped))),
          lookup_(std::move(lookup)),
          channel_(channel),
          on_open_failed_(std::move(on_open_failed)),
          settings_(settings) {
        if (settings_.trace_enabled && settings_.trace) {  // WP-4.6
            trace_ = std::make_shared<SessionTrace>(channel, settings_);
            outbox_->set_trace(trace_);
        }
        audit_->log = settings_.audit;
        audit_->peer = to_utf8(settings_.peer);
        audit_->failures = settings_.audit_failures;
        target_->post = [this](std::function<void()> job) { post(std::move(job)); };
        thread_ = std::thread([this] { run(); });
    }
    ~Session() { stop(); }

    // Queues a job for the session's COM thread.
    void post(std::function<void()> job) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_) return;
            jobs_.push_back(std::move(job));
        }
        cv_.notify_all();
    }

    // Ends the session: queued jobs are dropped, never carried out (a write
    // waiting in the queue when the link broke must not run afterwards,
    // REL-004, review C-01); the job in progress finishes, then the real
    // server's objects are released on the COM thread, which then ends.
    void stop() {
        target_->clear();  // the sink posts nothing more (review N-07)
        std::deque<std::function<void()>> dropped;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
            dropped.swap(jobs_);
        }
        dropped.clear();  // outside the lock
        outbox_->close();  // nothing more goes to the facade (late callbacks included)
        cv_.notify_all();
        if (thread_.joinable()) {
            if (thread_.get_id() == std::this_thread::get_id()) {
                thread_.detach();  // stopped from its own job: it ends after this job
            } else {
                thread_.join();
            }
        }
    }

    void request(std::uint16_t type, std::uint32_t id, const std::string& body);
    void message(std::uint16_t type, const std::string& body);
    void handle_request(std::uint16_t type, std::uint32_t id, const std::string& body);
    void handle_message(std::uint16_t type, const std::string& body);

private:
    // A group as the facade sees it: the connector's own handles for the
    // group and its items, mapped to the real server's, with the settings and
    // item definitions kept so that the session can be rebuilt after the real
    // server comes back (WP-2.9).
    struct Item {
        std::uint32_t real = 0;  // the real server's item handle
        // False when the real server refused the item when it was made again
        // after a restart: its handle is never sent (review M-11).
        bool known = true;
        // As the real server answered AddItems: given again when a session
        // taken up after a link break is rebuilt (WP-3.3).
        std::uint16_t canonical = 0;
        std::uint32_t rights = 0;
        codec::ItemDef def;      // as added; active and type kept current
    };
    struct Group {
        // The real server's objects (released when it goes away).
        ComPtr<opc::IOPCItemMgt> items;
        ComPtr<opc::IOPCSyncIO> sync;
        ComPtr<opc::IOPCAsyncIO2> async;
        ComPtr<opc::IOPCGroupStateMgt> state;
        ComPtr<IConnectionPoint> point;
        DWORD cookie = 0;
        std::map<std::uint32_t, DWORD> cancel_ids;  // transaction -> cancel ID
        // The record.
        std::uint32_t real = 0;  // the real server's group handle
        codec::AddGroup def;     // settings, kept current
        std::map<std::uint32_t, Item> rec;  // connector item handle -> item
        std::uint32_t next_item = 1;
    };

    void run() {
        // Without COM on this thread no call can be made: OPEN then reports
        // why, and the session does nothing else.
        com_init_ = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [this] { return stopping_ || !jobs_.empty(); });
                if (jobs_.empty()) break;  // stopping, and nothing left
                job = std::move(jobs_.front());
                jobs_.pop_front();
            }
            job_started_ = now_ms();
            job_guard(job);
            job_started_ = 0;
            update_snapshot();
            // The call that hung has returned: no longer suspect; current
            // values replace the bad quality reported meanwhile.
            if (suspect_.exchange(false) && !down_) refresh_all();
        }
        release_all();
        if (SUCCEEDED(com_init_)) CoUninitialize();
    }

    void respond(std::uint16_t type, std::uint32_t id, const std::string& body) {
        outbox_->respond(type, id, body);
    }

public:
    // From the connector's supervisor thread (REL-005): the hang guard, the
    // status poll and the reconnect timing.
    void supervise(std::uint64_t now) {
        outbox_->flush();  // what the channel layer could not take before (review C-02)
        const std::uint64_t started = job_started_.load();
        if (started != 0 && now - started > settings_.call_timeout_ms && !suspect_.exchange(true)) {
            ++suspect_epoch_;    // writes queued behind the hung call: refused
            send_bad_quality();  // hung in a call: suspect
        }
        if (!opened_) return;
        if (down_) {
            if (now >= next_reconnect_.load() && !reconnect_pending_.exchange(true)) {
                Session* self = this;
                post([self] { self->reconnect(); });
            }
            return;
        }
        if (started == 0 && settings_.status_poll_ms != 0 &&
            now - last_poll_.load() >= settings_.status_poll_ms && !poll_pending_.exchange(true)) {
            Session* self = this;
            post([self] { self->poll(); });
        }
    }
    bool unavailable() const { return suspect_ || down_; }

    // ---- store-and-forward (REL-006, WP-3.3, ADR-0031)
    // Whether the session can be kept through a link break: its exposure has
    // a buffer, and at least one active group has active items (the buffer
    // creates no subscription by itself, Part 2, 5.8).
    bool can_park() {
        if (!opened_ || buffer_bytes_.load() == 0) return false;
        std::lock_guard<std::mutex> lock(snap_mutex_);
        for (const auto& kv : snapshot_) {
            if (!kv.second.empty()) return true;
        }
        return false;
    }
    void park(const std::wstring& dir) {
        Buffer::Limits l;
        std::wstring folder = dir;
        if (folder.empty()) {
            wchar_t tmp[MAX_PATH] = {};
            if (GetTempPathW(MAX_PATH, tmp) > 0) folder = tmp;
        }
        if (!folder.empty() && folder.back() != L'\\' && folder.back() != L'/') folder += L'\\';
        l.file = folder + L"spancom-buffer-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                 std::to_wstring(channel_) + L"-" + std::to_wstring(now_ms()) + L".dat";
        l.total_bytes = buffer_bytes_.load();
        outbox_->park(std::unique_ptr<Buffer>(new Buffer(l)));
        parked_since_ = now_ms();
        drop_since_ = 0;
        parked_ = true;
    }
    bool parked() const { return parked_; }
    std::wstring named_exposure() const {
        std::lock_guard<std::mutex> lock(named_mutex_);
        return named_exposure_;
    }
    Outbox::BufferStats buffer_stats() { return outbox_->buffer_stats(); }
    // A parked session whose buffer has been dropping for 10 minutes: its
    // client is probably gone (ADR-0031).
    bool park_expired(std::uint64_t now) {
        if (!parked_) return false;
        if (outbox_->buffer_stats().dropped == 0) return false;
        if (drop_since_ == 0) drop_since_ = now;
        return now - drop_since_ > 10u * 60u * 1000u;
    }
    // A write queued at queued_ms, when the suspect count was epoch, may no
    // longer be carried out (review C-01).
    bool write_expired(std::uint64_t queued_ms, std::uint32_t epoch) const {
        return now_ms() - queued_ms > settings_.write_wait_ms || suspect_epoch_.load() != epoch;
    }
    // A response of the request's shape with the result alone (requests
    // while the server is suspect or down).
    void refuse_now(std::uint16_t type, std::uint32_t id, std::uint32_t code);
    // The completion of an asynchronous call that cannot be carried out.
    void complete_now(std::uint16_t type, const std::string& body, std::uint32_t code);

private:
    void update_snapshot() {
        std::lock_guard<std::mutex> lock(snap_mutex_);
        snapshot_.clear();
        client_group_of_.clear();
        for (const auto& kv : groups_) {
            client_group_of_[kv.first] = kv.second.def.client_group;
            if (!kv.second.def.active) continue;
            std::vector<std::uint32_t>& v = snapshot_[kv.second.def.client_group];
            for (const auto& it : kv.second.rec) {
                if (it.second.def.active) v.push_back(it.second.def.client);
            }
        }
    }

    // Every active item of the session as bad, communication failure, with
    // the last value seen (ADR-0021).
    void send_bad_quality() {
        std::map<std::uint32_t, std::vector<std::uint32_t>> snap;
        {
            std::lock_guard<std::mutex> lock(snap_mutex_);
            snap = snapshot_;
        }
        FILETIME ft;
        GetSystemTimeAsFileTime(&ft);
        for (const auto& kv : snap) {
            if (kv.second.empty()) continue;
            codec::ItemValues m;
            m.client_group = kv.first;
            m.master_quality = static_cast<std::uint32_t>(S_FALSE);
            for (std::uint32_t client : kv.second) {
                codec::ItemValue v;
                if (!cache_->get(kv.first, client, &v)) v = codec::ItemValue();
                v.client = client;
                v.error = 0;
                v.quality = opc::OPC_QUALITY_COMM_FAILURE;
                v.timestamp = ft64(ft);
                m.items.push_back(v);
            }
            outbox_->data_change(m);
        }
    }

    void poll() {
        last_poll_ = now_ms();
        poll_pending_ = false;
        if (!server_ || down_) return;
        CoArray<opc::OPCSERVERSTATUS> st;
        const HRESULT hr = server_->GetStatus(st.out());
        if (st.p != nullptr) CoTaskMemFree(st.p->szVendorInfo);
        if (FAILED(hr)) mark_down();  // a failed status call (REL-005)
    }

    void check(HRESULT hr) {
        if (server_gone(hr)) mark_down();
    }

    // The real server has stopped: release its objects (the record stays),
    // report bad quality, and reconnect later.
    void mark_down() {
        if (down_.exchange(true)) return;
        for (auto& kv : groups_) release_group(kv.second);
        if (shutdown_point_ && shutdown_cookie_ != 0) shutdown_point_->Unadvise(shutdown_cookie_);
        shutdown_point_.Reset();
        shutdown_cookie_ = 0;
        browse_.Reset();
        properties_.Reset();
        server_.Reset();
        helper_.reset();  // a hosted server went with its helper (WP-2.10)
        send_bad_quality();
        reconnect_delay_ = settings_.reconnect_first_ms;
        next_reconnect_ = now_ms() + reconnect_delay_;
    }

    // The real server object for the ProgID, in server_. A 32-bit in-process
    // server that this 64-bit process cannot load is hosted by the helper
    // spancom-com32.exe, when it is installed (WP-2.10, TUN-007); every other
    // server is created as before. known: whether the ProgID is registered.
    HRESULT create_server(const std::wstring& prog_id, bool* known) {
        CLSID clsid;
        HRESULT hr = CLSIDFromProgID(prog_id.c_str(), &clsid);
        *known = SUCCEEDED(hr);
        if (SUCCEEDED(hr)) {
            hr = CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER | CLSCTX_INPROC_SERVER, opc::IID_IOPCServer,
                                  reinterpret_cast<void**>(server_.GetAddressOf()));
        }
        CLSID clsid32;
        if (FAILED(hr) && needs_com32_helper(hr, prog_id, &clsid32)) {
            *known = true;
            const std::wstring path = settings_.com32_helper.empty() ? default_com32_helper() : settings_.com32_helper;
            if (path.empty()) return hr;  // no helper installed: the original reason
            helper_.reset();
            std::unique_ptr<Com32Helper> h;
            HRESULT hh = Com32Helper::start(path, clsid32, 10000, &h);
            if (SUCCEEDED(hh)) {
                hh = CoCreateInstance(h->token(), nullptr, CLSCTX_LOCAL_SERVER, opc::IID_IOPCServer,
                                      reinterpret_cast<void**>(server_.GetAddressOf()));
            }
            if (SUCCEEDED(hh) && server_) {
                helper_ = std::move(h);
                hr = S_OK;
            } else {
                server_.Reset();
                hr = FAILED(hh) ? hh : E_FAIL;
            }
        }
        return hr;
    }

    // Creates the server object again and rebuilds the groups and items from
    // the record, then refreshes (REL-005, TUN-006 on the server side).
    void reconnect() {
        reconnect_pending_ = false;
        if (!down_) return;
        bool known = false;
        const HRESULT hr = create_server(prog_id_, &known);
        if (FAILED(hr) || !server_) {
            server_.Reset();
            reconnect_delay_ = reconnect_delay_ * 2 > settings_.reconnect_max_ms
                                   ? settings_.reconnect_max_ms
                                   : reconnect_delay_ * 2;
            next_reconnect_ = now_ms() + reconnect_delay_;
            return;
        }
        attach_server();
        for (auto& kv : groups_) {
            Group& g = kv.second;
            LONG bias = g.def.time_bias;
            FLOAT deadband = g.def.deadband;
            opc::OPCHANDLE real = 0;
            DWORD revised = 0;
            const HRESULT ag = server_->AddGroup(
                g.def.name.c_str(), g.def.active ? TRUE : FALSE, g.def.update_rate,
                g.def.client_group, g.def.has_time_bias ? &bias : nullptr,
                g.def.has_deadband ? &deadband : nullptr, g.def.lcid, &real, &revised,
                opc::IID_IOPCItemMgt, reinterpret_cast<LPUNKNOWN*>(g.items.GetAddressOf()));
            if (FAILED(ag) || !g.items) continue;  // the group's items stay bad
            g.real = real;
            connect_group(g);
            std::vector<std::uint32_t> mine;
            std::vector<std::wstring> paths;
            std::vector<std::wstring> ids;
            for (const auto& it : g.rec) {
                mine.push_back(it.first);
                paths.push_back(it.second.def.access_path);
                ids.push_back(it.second.def.item_id);
            }
            if (mine.empty()) continue;
            std::vector<opc::OPCITEMDEF> defs(mine.size());
            for (std::size_t i = 0; i < mine.size(); ++i) {
                const codec::ItemDef& d = g.rec[mine[i]].def;
                defs[i] = opc::OPCITEMDEF();
                defs[i].szAccessPath = &paths[i][0];
                defs[i].szItemID = &ids[i][0];
                defs[i].bActive = d.active ? TRUE : FALSE;
                defs[i].hClient = d.client;
                defs[i].vtRequestedDataType = d.requested_type;
            }
            CoArray<opc::OPCITEMRESULT> results;
            CoArray<HRESULT> errors;
            const DWORD n = static_cast<DWORD>(defs.size());
            for (std::uint32_t x : mine) g.rec[x].known = false;  // until the server answers
            if (SUCCEEDED(g.items->AddItems(n, defs.data(), results.out(), errors.out())) &&
                results.p != nullptr && errors.p != nullptr) {
                for (DWORD i = 0; i < n; ++i) {
                    g.rec[mine[i]].real = SUCCEEDED(errors.p[i]) ? results.p[i].hServer : 0;
                    g.rec[mine[i]].known = SUCCEEDED(errors.p[i]);
#pragma warning(suppress : 6001)
                    BYTE* const blob = results.p[i].pBlob;
                    CoTaskMemFree(blob);
                }
            }
        }
        down_ = false;
        refresh_all();
    }

    // A refresh of every active group, with transaction 0: the values arrive
    // as ordinary data changes and replace the bad quality.
    void refresh_all() {
        for (auto& kv : groups_) {
            Group& g = kv.second;
            if (!g.async || !g.def.active) continue;
            bool any = false;
            for (const auto& it : g.rec) any = any || it.second.def.active;
            if (!any) continue;
            DWORD cancel = 0;
            g.async->Refresh2(opc::OPC_DS_DEVICE, 0, &cancel);
        }
    }

    // The interfaces and connections of a (new) server object.
    void attach_server() {
        ComPtr<opc::IOPCCommon> common;
        if (SUCCEEDED(server_.As(&common))) {
            common->SetClientName(client_name_.c_str());
            if (lcid_ != 0) common->SetLocaleID(lcid_);
        }
        Session* self = this;
        std::shared_ptr<JobTarget> target = target_;
        sink_ = ComPtr<Sink>(new Sink(
            outbox_, cache_, [target, self] { target->send([self] { self->mark_down(); }); },
            [target, self](std::uint32_t client_group, std::uint32_t transaction) {
                target->send([self, client_group, transaction] { self->forget_cancel(client_group, transaction); });
            },
            denied_, audit_));
        ComPtr<IConnectionPointContainer> cpc;
        shutdown_point_.Reset();
        shutdown_cookie_ = 0;
        if (SUCCEEDED(server_.As(&cpc)) &&
            SUCCEEDED(cpc->FindConnectionPoint(opc::IID_IOPCShutdown, &shutdown_point_))) {
            if (FAILED(shutdown_point_->Advise(static_cast<opc::IOPCShutdown*>(sink_.Get()),
                                               &shutdown_cookie_))) {
                shutdown_point_.Reset();
                shutdown_cookie_ = 0;
            }
        }
        browse_.Reset();
        properties_.Reset();
        server_.As(&browse_);
        server_.As(&properties_);
    }

    // The group's other interfaces and its callback connection.
    void connect_group(Group& g) {
        g.items.As(&g.sync);
        g.items.As(&g.async);
        g.items.As(&g.state);
        ComPtr<IConnectionPointContainer> cpc;
        if (SUCCEEDED(g.items.As(&cpc)) &&
            SUCCEEDED(cpc->FindConnectionPoint(opc::IID_IOPCDataCallback, &g.point))) {
            if (FAILED(g.point->Advise(static_cast<opc::IOPCDataCallback*>(sink_.Get()), &g.cookie))) {
                g.point.Reset();
                g.cookie = 0;
            }
        }
    }

    Group* group(std::uint32_t handle) {
        auto it = groups_.find(handle);
        return it == groups_.end() ? nullptr : &it->second;
    }

    // The item IDs and values of a write, for its records.
    std::vector<WriteAudit::Item> audit_items(const Group* g, const std::vector<std::uint32_t>& handles,
                                              const std::vector<codec::Value>& values) const {
        std::vector<WriteAudit::Item> out;
        for (std::size_t i = 0; i < handles.size(); ++i) {
            WriteAudit::Item it;
            auto r = g != nullptr ? g->rec.find(handles[i]) : std::map<std::uint32_t, Item>::const_iterator();
            it.id = g != nullptr && r != g->rec.end() ? to_utf8(r->second.def.item_id)
                                                     : "(unknown handle " + std::to_string(handles[i]) + ")";
            it.value = i < values.size() ? value_text(values[i]) : std::string();
            out.push_back(it);
        }
        return out;
    }
    // Whether a write may go ahead: the audit log can be written (Part 2,
    // 5.9: a write that cannot be audited is refused).
    bool audit_ready() const { return !settings_.audit || settings_.audit->ready(); }

    // A completed asynchronous call: its cancel ID is no longer needed
    // (review M-05).
    void forget_cancel(std::uint32_t client_group, std::uint32_t transaction) {
        for (auto& kv : groups_) {
            if (kv.second.def.client_group == client_group) {
                kv.second.cancel_ids.erase(transaction);
                return;
            }
        }
    }

    // Releases the real server's objects of a group; the record stays.
    void release_group(Group& g) {
        if (g.point && g.cookie != 0) {
            g.point->Unadvise(g.cookie);
        }
        g.point.Reset();
        g.cookie = 0;
        g.state.Reset();
        g.async.Reset();
        g.sync.Reset();
        g.items.Reset();
        g.cancel_ids.clear();
    }

    // The facade's item handles that the real server knows, as its own
    // handles, with their positions in v. The others are answered here with
    // OPC_E_INVALIDHANDLE and never sent: no value is reserved as "invalid"
    // in DA 2.05a, so a made-up handle could name a real item (review M-11).
    // With a write rule (WP-3.1, SEC-007), items it does not allow are left
    // out too and answered with TUNNEL_E_RULE_DENIED: never sent.
    struct Known {
        std::vector<opc::OPCHANDLE> real;
        std::vector<std::size_t> at;
        std::vector<std::uint32_t> local;  // per item of v: the error when left out
    };
    Known known_items(const Group& g, const std::vector<std::uint32_t>& v, bool write = false) const {
        Known k;
        k.local.assign(v.size(), static_cast<std::uint32_t>(opc::OPC_E_INVALIDHANDLE));
        for (std::size_t i = 0; i < v.size(); ++i) {
            auto it = g.rec.find(v[i]);
            if (it == g.rec.end() || !it->second.known) continue;
            if (write && rules_ && !rules_->allows(security::RuleOp::write, it->second.def.item_id)) {
                k.local[i] = codec::TUNNEL_E_RULE_DENIED;
                continue;
            }
            k.real.push_back(it->second.real);
            k.at.push_back(i);
        }
        return k;
    }
    // Per-item errors for all of v from those of the known ones.
    static std::vector<std::uint32_t> all_errors(std::size_t n, const Known& k, const HRESULT* known_errors) {
        std::vector<std::uint32_t> out = k.local;
        out.resize(n, static_cast<std::uint32_t>(opc::OPC_E_INVALIDHANDLE));
        for (std::size_t j = 0; j < k.at.size(); ++j) {
            out[k.at[j]] = known_errors != nullptr ? static_cast<std::uint32_t>(known_errors[j]) : 0;
        }
        return out;
    }

    void release_all() {
        for (auto& kv : groups_) {
            release_group(kv.second);
            if (server_) server_->RemoveGroup(kv.second.real, TRUE);
        }
        groups_.clear();
        if (shutdown_point_ && shutdown_cookie_ != 0) {
            shutdown_point_->Unadvise(shutdown_cookie_);
        }
        shutdown_point_.Reset();
        // Every interface of the real server is released here, on the COM
        // thread, before COM ends on it (a released-too-late browse interface
        // crashed the test program in WP-2.5).
        browse_.Reset();
        properties_.Reset();
        server_.Reset();
        sink_.Reset();
        helper_.reset();  // after the server's objects (WP-2.10)
    }

    void do_open(std::uint32_t id, const codec::Open& m);
    void do_status(std::uint32_t id);
    void do_add_group(std::uint32_t id, const codec::AddGroup& m);
    void do_set_state(std::uint32_t id, const codec::SetGroupState& m);
    void do_remove_group(std::uint32_t id, const codec::RemoveGroup& m);
    void do_add_items(std::uint32_t id, const codec::AddItems& m, bool validate,
                      bool blob_update);
    void do_item_handles(std::uint16_t type, std::uint32_t id, const codec::ItemHandles& m);
    void do_set_datatypes(std::uint32_t id, const codec::SetDatatypes& m);
    void do_read(std::uint32_t id, const codec::Read& m);
    void do_write(std::uint32_t id, const codec::Write& m);
    void do_browse(std::uint32_t id, const codec::Browse& m);
    void do_properties(std::uint32_t id, const codec::GetProperties& m);
    void do_item_attributes(std::uint32_t id, const codec::ItemAttributesRequest& m);
    void do_async_read(const codec::AsyncRead& m);
    void do_async_write(const codec::AsyncWrite& m);
    void do_refresh(const codec::Refresh& m);
    void do_cancel(const codec::Cancel& m);

    std::shared_ptr<Outbox> outbox_;
    std::shared_ptr<JobTarget> target_ = std::make_shared<JobTarget>();
    ExposureLookup lookup_;
    std::uint32_t channel_;
    std::function<void()> on_open_failed_;
    ConnectorSettings settings_;
    std::shared_ptr<ValueCache> cache_ = std::make_shared<ValueCache>();
    // Supervision (REL-005): set on the COM thread, read by the supervisor.
    std::atomic<bool> opened_{false};
    // Store-and-forward (WP-3.3).
    std::atomic<std::uint64_t> buffer_bytes_{0};
    std::atomic<bool> parked_{false};
    std::uint64_t parked_since_ = 0;  // supervisor thread
    std::uint64_t drop_since_ = 0;    // supervisor thread
    std::wstring exposure_name_;      // COM thread
    // The exposure named by the session's OPEN, published before the lookup
    // so that a configuration change ends a session opened while it is
    // applied (WP-4.4, ADR-0036).
    mutable std::mutex named_mutex_;
    std::wstring named_exposure_;
    std::shared_ptr<SessionTrace> trace_;  // WP-4.6; null: no trace
    std::atomic<std::uint64_t> job_started_{0};  // 0: idle
    std::atomic<bool> suspect_{false};
    std::atomic<std::uint32_t> suspect_epoch_{0};  // +1 each time a call becomes suspect
    std::atomic<bool> down_{false};
    std::atomic<bool> poll_pending_{false};
    std::atomic<bool> reconnect_pending_{false};
    std::atomic<std::uint64_t> last_poll_{0};
    std::atomic<std::uint64_t> next_reconnect_{0};
    std::uint32_t reconnect_delay_ = 0;  // COM thread
    std::wstring prog_id_;               // COM thread
    std::wstring client_name_;
    DWORD lcid_ = 0;
    std::mutex snap_mutex_;
    std::map<std::uint32_t, std::vector<std::uint32_t>> snapshot_;  // client group -> active clients
    std::map<std::uint32_t, std::uint32_t> client_group_of_;       // connector group -> client group
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> jobs_;
    bool stopping_ = false;
    std::thread thread_;
    // COM thread only:
    HRESULT com_init_ = E_FAIL;
    ComPtr<opc::IOPCServer> server_;
    std::unique_ptr<Com32Helper> helper_;  // hosts server_ when it is 32-bit in-process (WP-2.10)
    ComPtr<opc::IOPCBrowseServerAddressSpace> browse_;
    ComPtr<opc::IOPCItemProperties> properties_;
    ComPtr<Sink> sink_;
    ComPtr<IConnectionPoint> shutdown_point_;
    DWORD shutdown_cookie_ = 0;
    bool read_only_ = true;
    bool resumed_ = false;  // taken up again after a link break (WP-3.3); COM thread
    std::shared_ptr<const security::ItemRules> rules_;  // null: no item rules (WP-3.1)
    std::shared_ptr<DeniedWrites> denied_ = std::make_shared<DeniedWrites>();
    std::shared_ptr<WriteAudit> audit_ = std::make_shared<WriteAudit>();
    std::map<std::uint32_t, Group> groups_;  // by the connector's group handle
    std::uint32_t next_group_ = 1;
};

// Decodes a request body and queues its handler; a body that does not
// decode is answered with the result TUNNEL_E_PROTOCOL in the response's
// shape (the facade's request always gets its one response).
// From the link's thread: only queued. Decoding a large request (50 000
// items) is real work and must not hold up the link's threads (ADR-0016;
// found by TC-307 in the AddressSanitizer build, where it delayed keep-alives
// until the link was declared lost).
void Connector::Session::request(std::uint16_t type, std::uint32_t id, const std::string& body) {
    if (trace_) trace_->request_in(type, id, body.size());  // WP-4.6
    // While the real server is hung or down, answered at once instead of
    // queueing behind the hung call (REL-005; Part 2, risk R-04).
    if (unavailable() && type != msg::kOpen) {
        refuse_now(type, id, codec::TUNNEL_E_SERVER_UNAVAILABLE);
        return;
    }
    Session* self = this;
    if (type == msg::kWrite) {
        // Never carried out late (REL-004, review C-01, ADR-0025).
        const std::uint64_t queued = now_ms();
        const std::uint32_t epoch = suspect_epoch_.load();
        post([self, type, id, body, queued, epoch] {
            if (self->write_expired(queued, epoch)) {
                self->refuse_now(type, id, codec::TUNNEL_E_TIMEOUT);
            } else {
                self->handle_request(type, id, body);
            }
        });
        return;
    }
    post([self, type, id, body] { self->handle_request(type, id, body); });
}

void Connector::Session::message(std::uint16_t type, const std::string& body) {
    if (trace_) trace_->message_in(type, body.size());  // WP-4.6
    if (unavailable()) {
        complete_now(type, body, codec::TUNNEL_E_SERVER_UNAVAILABLE);
        return;
    }
    Session* self = this;
    if (type == msg::kAsyncWrite) {
        // Never carried out late (REL-004, review C-01, ADR-0025).
        const std::uint64_t queued = now_ms();
        const std::uint32_t epoch = suspect_epoch_.load();
        post([self, type, body, queued, epoch] {
            if (self->write_expired(queued, epoch)) {
                self->complete_now(type, body, codec::TUNNEL_E_TIMEOUT);
            } else {
                self->handle_message(type, body);
            }
        });
        return;
    }
    post([self, type, body] { self->handle_message(type, body); });
}

void Connector::Session::refuse_now(std::uint16_t type, std::uint32_t id, std::uint32_t code) {
    std::string body;
    switch (type) {
    case msg::kOpen: { codec::OpenAck r; r.result = code; body = codec::encode(r); break; }
    case msg::kGetStatus: { codec::StatusResult r; r.result = code; body = codec::encode(r); break; }
    case msg::kAddGroup: { codec::AddGroupResult r; r.result = code; body = codec::encode(r); break; }
    case msg::kSetGroupState: { codec::SetGroupStateResult r; r.result = code; body = codec::encode(r); break; }
    case msg::kAddItems:
    case msg::kValidateItems: { codec::AddItemsResult r; r.result = code; body = codec::encode(r); break; }
    case msg::kRemoveItems:
    case msg::kSetActive:
    case msg::kSetDatatype:
    case msg::kWrite: { codec::ItemErrors r; r.result = code; body = codec::encode(r); break; }
    case msg::kRead: { codec::ReadResult r; r.result = code; body = codec::encode(r); break; }
    case msg::kBrowse: { codec::BrowseResult r; r.result = code; body = codec::encode(r); break; }
    case msg::kGetProperties: { codec::Properties r; r.result = code; body = codec::encode(r); break; }
    case msg::kItemAttributes: { codec::ItemAttributesResult r; r.result = code; body = codec::encode(r); break; }
    default: { codec::ResultOnly r; r.result = code; body = codec::encode(r); break; }
    }
    respond(static_cast<std::uint16_t>(type + 1), id, body);  // every response is request + 1
}

void Connector::Session::complete_now(std::uint16_t type, const std::string& body,
                                      std::uint32_t code) {
    codec::CodecError e;
    auto client_group = [this](std::uint32_t group) {
        std::lock_guard<std::mutex> lock(snap_mutex_);
        auto it = client_group_of_.find(group);
        return it == client_group_of_.end() ? 0u : it->second;
    };
    if (type == msg::kAsyncRead) {
        codec::AsyncRead m;
        if (!codec::decode(body, &m, &e)) return;
        codec::ItemValues c;
        c.client_group = client_group(m.server_group);
        c.transaction = m.transaction;
        c.master_error = code;
        outbox_->send(msg::kReadComplete, codec::encode(c));
    } else if (type == msg::kAsyncWrite) {
        codec::AsyncWrite m;
        if (!codec::decode(body, &m, &e)) return;
        codec::WriteComplete c;
        c.client_group = client_group(m.server_group);
        c.transaction = m.transaction;
        c.master_error = code;
        outbox_->send(msg::kWriteComplete, codec::encode(c));
    } else if (type == msg::kRefresh) {
        codec::Refresh m;
        if (!codec::decode(body, &m, &e)) return;
        codec::ItemValues c;
        c.client_group = client_group(m.server_group);
        c.transaction = m.transaction;
        c.master_error = code;
        outbox_->data_change(c);
    }
}

// On the session's thread: decode, then carry out (the do_ functions run
// at once, in order, on this same thread).
void Connector::Session::handle_request(std::uint16_t type, std::uint32_t id,
                                        const std::string& body) {
    if (down_ && type != msg::kOpen) {
        refuse_now(type, id, codec::TUNNEL_E_SERVER_UNAVAILABLE);
        return;
    }
    Session* self = this;
    codec::CodecError e;
    auto refuse = [&](std::uint16_t response, const std::string& refusal) {
        respond(response, id, refusal);
    };
    switch (type) {
    case msg::kOpen: {
        codec::Open m;
        if (!codec::decode(body, &m, &e)) {
            codec::OpenAck a;
            a.result = codec::TUNNEL_E_PROTOCOL;
            return refuse(msg::kOpenAck, codec::encode(a));
        }
        self->do_open(id, m); return;
    }
    case msg::kGetStatus:
        self->do_status(id);
        return;
    case msg::kAddGroup: {
        codec::AddGroup m;
        if (!codec::decode(body, &m, &e)) {
            codec::AddGroupResult r;
            r.result = codec::TUNNEL_E_PROTOCOL;
            return refuse(msg::kAddGroupResult, codec::encode(r));
        }
        self->do_add_group(id, m); return;
    }
    case msg::kSetGroupState: {
        codec::SetGroupState m;
        if (!codec::decode(body, &m, &e)) {
            codec::SetGroupStateResult r;
            r.result = codec::TUNNEL_E_PROTOCOL;
            return refuse(msg::kSetGroupStateResult, codec::encode(r));
        }
        self->do_set_state(id, m); return;
    }
    case msg::kRemoveGroup: {
        codec::RemoveGroup m;
        if (!codec::decode(body, &m, &e)) {
            codec::ResultOnly r;
            r.result = codec::TUNNEL_E_PROTOCOL;
            return refuse(msg::kRemoveGroupResult, codec::encode(r));
        }
        self->do_remove_group(id, m); return;
    }
    case msg::kAddItems: {
        codec::AddItems m;
        if (!codec::decode(body, &m, &e)) {
            codec::AddItemsResult r;
            r.result = codec::TUNNEL_E_PROTOCOL;
            return refuse(msg::kAddItemsResult, codec::encode(r));
        }
        self->do_add_items(id, m, false, false); return;
    }
    case msg::kValidateItems: {
        codec::ValidateItems m;
        if (!codec::decode(body, &m, &e)) {
            codec::AddItemsResult r;
            r.result = codec::TUNNEL_E_PROTOCOL;
            return refuse(msg::kValidateItemsResult, codec::encode(r));
        }
        self->do_add_items(id, m.items, true, m.blob_update); return;
    }
    case msg::kRemoveItems:
    case msg::kSetActive: {
        codec::ItemHandles m;
        const std::uint16_t response =
            type == msg::kRemoveItems ? msg::kRemoveItemsResult : msg::kSetActiveResult;
        if (!codec::decode(body, &m, &e)) {
            codec::ItemErrors r;
            r.result = codec::TUNNEL_E_PROTOCOL;
            return refuse(response, codec::encode(r));
        }
        self->do_item_handles(type, id, m); return;
    }
    case msg::kSetDatatype: {
        codec::SetDatatypes m;
        if (!codec::decode(body, &m, &e)) {
            codec::ItemErrors r;
            r.result = codec::TUNNEL_E_PROTOCOL;
            return refuse(msg::kSetDatatypeResult, codec::encode(r));
        }
        self->do_set_datatypes(id, m); return;
    }
    case msg::kRead: {
        codec::Read m;
        if (!codec::decode(body, &m, &e)) {
            codec::ReadResult r;
            r.result = codec::TUNNEL_E_PROTOCOL;
            return refuse(msg::kReadResult, codec::encode(r));
        }
        self->do_read(id, m); return;
    }
    case msg::kWrite: {
        codec::Write m;
        if (!codec::decode(body, &m, &e)) {
            codec::ItemErrors r;
            r.result = codec::TUNNEL_E_PROTOCOL;
            return refuse(msg::kWriteResult, codec::encode(r));
        }
        self->do_write(id, m); return;
    }
    case msg::kBrowse: {
        codec::Browse m;
        if (!codec::decode(body, &m, &e)) {
            codec::BrowseResult r;
            r.result = codec::TUNNEL_E_PROTOCOL;
            return refuse(msg::kBrowseResult, codec::encode(r));
        }
        self->do_browse(id, m);
        return;
    }
    case msg::kGetProperties: {
        codec::GetProperties m;
        if (!codec::decode(body, &m, &e)) {
            codec::Properties r;
            r.result = codec::TUNNEL_E_PROTOCOL;
            return refuse(msg::kProperties, codec::encode(r));
        }
        self->do_properties(id, m);
        return;
    }
    case msg::kItemAttributes: {
        codec::ItemAttributesRequest m;
        if (!codec::decode(body, &m, &e)) {
            codec::ItemAttributesResult r;
            r.result = codec::TUNNEL_E_PROTOCOL;
            return refuse(msg::kItemAttributesResult, codec::encode(r));
        }
        self->do_item_attributes(id, m);
        return;
    }
    default: {
        // A request this connector does not serve (DA 3.0: WP-2.6, parked):
        // answered with E_NOTIMPL in a result-only body.
        codec::ResultOnly r;
        r.result = static_cast<std::uint32_t>(E_NOTIMPL);
        respond(static_cast<std::uint16_t>(type + 1), id, codec::encode(r));
        return;
    }
    }
}

void Connector::Session::handle_message(std::uint16_t type, const std::string& body) {
    if (down_) {
        complete_now(type, body, codec::TUNNEL_E_SERVER_UNAVAILABLE);
        return;
    }
    Session* self = this;
    codec::CodecError e;
    switch (type) {
    case msg::kAsyncRead: {
        codec::AsyncRead m;
        if (codec::decode(body, &m, &e)) self->do_async_read(m);
        return;
    }
    case msg::kAsyncWrite: {
        codec::AsyncWrite m;
        if (codec::decode(body, &m, &e)) self->do_async_write(m);
        return;
    }
    case msg::kRefresh: {
        codec::Refresh m;
        if (codec::decode(body, &m, &e)) self->do_refresh(m);
        return;
    }
    case msg::kCancel: {
        codec::Cancel m;
        if (codec::decode(body, &m, &e)) self->do_cancel(m);
        return;
    }
    default:
        return;  // CLOSE_SESSION is handled by the connector
    }
}

void Connector::Session::do_open(std::uint32_t id, const codec::Open& m) {
    codec::OpenAck ack;
    Exposure exposure;
    bool resuming = false;
    {
        std::lock_guard<std::mutex> lock(named_mutex_);
        named_exposure_ = m.exposure;
    }
    if (trace_) trace_->set_exposure(m.exposure);
    if (FAILED(com_init_)) {
        ack.result = static_cast<std::uint32_t>(com_init_);
    } else if (server_ && parked_ && m.exposure == exposure_name_) {
        // Kept through the link break and taken up again by the facade's
        // rebuild (WP-3.3, ADR-0031): the buffered changes go first.
        resuming = true;
        resumed_ = true;
        parked_ = false;
        ack.result = static_cast<std::uint32_t>(S_OK);
        CoArray<opc::OPCSERVERSTATUS> st;
        if (SUCCEEDED(server_->GetStatus(st.out())) && st.p != nullptr) {
            ack.status = status_of(*st.p);
            CoTaskMemFree(st.p->szVendorInfo);
        }
        if (browse_) ack.interfaces |= codec::kInterfaceBrowse;
        const Outbox::BufferStats b = outbox_->buffer_stats();
        if (settings_.audit) {
            // One record per outage: what was kept and what was dropped
            // (Part 2, 5.8; TC-410).
            if (!settings_.audit->append({security::AuditLog::line(
                    "buffer", {{"peer", to_utf8(settings_.peer)}, {"server", to_utf8(prog_id_)},
                               {"buffered", std::to_string(b.buffered)}, {"dropped", std::to_string(b.dropped)}})}) &&
                settings_.audit_failures) {
                ++*settings_.audit_failures;
            }
        }
    } else if (server_) {
        ack.result = static_cast<std::uint32_t>(E_UNEXPECTED);  // already open
    } else if (!lookup_ || !lookup_(m.exposure, &exposure)) {
        ack.result = codec::TUNNEL_E_NOT_EXPOSED;
    } else if (settings_.licensed && !settings_.licensed("DA")) {
        // The licence flag, last of the checks (LIC-003, WP-5.1): the real
        // server is never started.
        ack.result = codec::TUNNEL_E_NOT_LICENSED;
    } else {
        bool known = false;
        const HRESULT hr = create_server(exposure.prog_id, &known);
        ack.result = known ? static_cast<std::uint32_t>(hr) : codec::TUNNEL_E_SERVER_UNAVAILABLE;
        if (server_) {
            read_only_ = exposure.read_only;
            rules_ = exposure.rules;
            buffer_bytes_ = exposure.buffer_bytes;
            exposure_name_ = m.exposure;
            audit_->server = to_utf8(exposure.prog_id);
            prog_id_ = exposure.prog_id;
            client_name_ = m.client_name;
            lcid_ = m.lcid;
            attach_server();
            CoArray<opc::OPCSERVERSTATUS> st;
            if (SUCCEEDED(server_->GetStatus(st.out())) && st.p != nullptr) {
                ack.status = status_of(*st.p);
                CoTaskMemFree(st.p->szVendorInfo);
            }
            // Optional interfaces (DA 4.2.1): the facade offers browsing only
            // when the real server does.
            if (browse_) ack.interfaces |= codec::kInterfaceBrowse;
            opened_ = true;
            last_poll_ = now_ms();
        }
    }
    respond(msg::kOpenAck, id, codec::encode(ack));
    if (resuming) outbox_->resume();  // after the answer: the buffer, then live data
    if (FAILED(static_cast<HRESULT>(ack.result)) && !server_ && on_open_failed_) {
        // A session whose OPEN failed ends at once (found by the WP-2.2
        // loop-back test: it used to stay, with its thread, until the link
        // went down).
        on_open_failed_();
    }
}

void Connector::Session::do_status(std::uint32_t id) {
    codec::StatusResult r;
    if (!server_) {
        r.result = static_cast<std::uint32_t>(E_UNEXPECTED);
    } else {
        CoArray<opc::OPCSERVERSTATUS> st;
        const HRESULT hr = server_->GetStatus(st.out());
        r.result = static_cast<std::uint32_t>(hr);
        if (SUCCEEDED(hr) && st.p != nullptr) {
            r.status = status_of(*st.p);
            CoTaskMemFree(st.p->szVendorInfo);
        }
    }
    respond(msg::kStatus, id, codec::encode(r));
}

void Connector::Session::do_add_group(std::uint32_t id, const codec::AddGroup& m) {
    codec::AddGroupResult r;
    if (!server_) {
        r.result = static_cast<std::uint32_t>(E_UNEXPECTED);
        respond(msg::kAddGroupResult, id, codec::encode(r));
        return;
    }
    // A session taken up again after a link break keeps its groups: the
    // facade's rebuild of one it already has (the same client group handle,
    // unique per session) gets the existing group (WP-3.3, ADR-0031).
    for (const auto& kv : groups_) {
        if (resumed_ && kv.second.def.client_group == m.client_group && kv.second.items) {
            r.result = static_cast<std::uint32_t>(S_OK);
            r.server_group = kv.first;
            r.revised_rate = kv.second.def.update_rate;
            respond(msg::kAddGroupResult, id, codec::encode(r));
            return;
        }
    }
    LONG bias = m.time_bias;
    FLOAT deadband = m.deadband;
    opc::OPCHANDLE handle = 0;
    DWORD revised = 0;
    Group g;
    const HRESULT hr = server_->AddGroup(m.name.c_str(), m.active ? TRUE : FALSE, m.update_rate,
                                         m.client_group, m.has_time_bias ? &bias : nullptr,
                                         m.has_deadband ? &deadband : nullptr, m.lcid, &handle,
                                         &revised, opc::IID_IOPCItemMgt,
                                         reinterpret_cast<LPUNKNOWN*>(g.items.GetAddressOf()));
    r.result = static_cast<std::uint32_t>(hr);
    if (SUCCEEDED(hr) && g.items) {
        connect_group(g);
        g.real = handle;
        g.def = m;
        g.def.update_rate = revised;
        const std::uint32_t mine = next_group_++;
        groups_[mine] = std::move(g);
        r.server_group = mine;
        r.revised_rate = revised;
    }
    respond(msg::kAddGroupResult, id, codec::encode(r));
}

void Connector::Session::do_set_state(std::uint32_t id, const codec::SetGroupState& m) {
    codec::SetGroupStateResult r;
    Group* g = group(m.server_group);
    if (g == nullptr || !g->state) {
        r.result = static_cast<std::uint32_t>(E_INVALIDARG);
    } else {
        DWORD rate = m.update_rate;
        BOOL active = m.active ? TRUE : FALSE;
        LONG bias = m.time_bias;
        FLOAT deadband = m.deadband;
        DWORD lcid = m.lcid;
        opc::OPCHANDLE client = m.client_group;
        DWORD revised = 0;
        r.result = static_cast<std::uint32_t>(g->state->SetState(
            m.has_update_rate ? &rate : nullptr, &revised, m.has_active ? &active : nullptr,
            m.has_time_bias ? &bias : nullptr, m.has_deadband ? &deadband : nullptr,
            m.has_lcid ? &lcid : nullptr, m.has_client_group ? &client : nullptr));
        r.revised_rate = revised;
        if (SUCCEEDED(static_cast<HRESULT>(r.result))) {
            if (m.has_update_rate) g->def.update_rate = revised;
            if (m.has_active) g->def.active = m.active;
            if (m.has_time_bias) {
                g->def.has_time_bias = true;
                g->def.time_bias = m.time_bias;
            }
            if (m.has_deadband) {
                g->def.has_deadband = true;
                g->def.deadband = m.deadband;
            }
            if (m.has_lcid) g->def.lcid = m.lcid;
            if (m.has_client_group) g->def.client_group = m.client_group;
        }
    }
    respond(msg::kSetGroupStateResult, id, codec::encode(r));
}

void Connector::Session::do_remove_group(std::uint32_t id, const codec::RemoveGroup& m) {
    codec::ResultOnly r;
    Group* g = group(m.server_group);
    if (g == nullptr || !server_) {
        r.result = static_cast<std::uint32_t>(E_INVALIDARG);
    } else {
        const std::uint32_t real = g->real;
        release_group(*g);
        groups_.erase(m.server_group);
        r.result = static_cast<std::uint32_t>(server_->RemoveGroup(real, m.force));
    }
    respond(msg::kRemoveGroupResult, id, codec::encode(r));
}

// ADD_ITEMS, and VALIDATE_ITEMS (validate: nothing is added, DA 4.5.2.2).
void Connector::Session::do_add_items(std::uint32_t id, const codec::AddItems& m, bool validate,
                                      bool blob_update) {
    codec::AddItemsResult r;
    const std::uint16_t response = validate ? msg::kValidateItemsResult : msg::kAddItemsResult;
    Group* g = group(m.server_group);
    if (g == nullptr || m.items.empty()) {
        r.result = static_cast<std::uint32_t>(E_INVALIDARG);
        respond(response, id, codec::encode(r));
        return;
    }
    if (!g->items) {
        // The real server refused the group when it was made again after a
        // restart (review M-01): there is nothing to call.
        r.result = codec::TUNNEL_E_SERVER_UNAVAILABLE;
        respond(response, id, codec::encode(r));
        return;
    }
    // The read rule (SEC-007, WP-3.1): an item that may not be read is refused
    // here, per item, and never reaches the real server; never added, it can
    // be neither read nor subscribed.
    std::vector<std::size_t> allowed;
    r.items.resize(m.items.size());
    for (codec::ItemResult& it : r.items) it.error = codec::TUNNEL_E_RULE_DENIED;
    std::size_t reclaimed = 0;
    for (std::size_t i = 0; i < m.items.size(); ++i) {
        if (rules_ && !rules_->allows(security::RuleOp::read, m.items[i].item_id)) continue;
        if (!validate && resumed_) {
            // An item the session already has (the same client handle in a
            // group kept through a link break): its existing handle and
            // results (WP-3.3, ADR-0031).
            bool found = false;
            for (const auto& kv : g->rec) {
                if (kv.second.def.client == m.items[i].client && kv.second.known) {
                    r.items[i].error = 0;
                    r.items[i].server = kv.first;
                    r.items[i].canonical_type = kv.second.canonical;
                    r.items[i].access_rights = kv.second.rights;
                    found = true;
                    break;
                }
            }
            if (found) {
                ++reclaimed;
                continue;
            }
        }
        allowed.push_back(i);
    }
    if (allowed.empty()) {
        r.result = static_cast<std::uint32_t>(reclaimed == m.items.size() ? S_OK : S_FALSE);
        respond(response, id, codec::encode(r));
        return;
    }
    std::vector<std::wstring> paths;
    std::vector<std::wstring> ids;
    std::vector<std::string> blobs;
    for (std::size_t i : allowed) {
        paths.push_back(m.items[i].access_path);
        ids.push_back(m.items[i].item_id);
        blobs.push_back(m.items[i].blob);
    }
    std::vector<opc::OPCITEMDEF> defs(allowed.size());
    for (std::size_t j = 0; j < allowed.size(); ++j) {
        const codec::ItemDef& d = m.items[allowed[j]];
        defs[j] = opc::OPCITEMDEF();
        defs[j].szAccessPath = &paths[j][0];
        defs[j].szItemID = &ids[j][0];
        defs[j].bActive = d.active ? TRUE : FALSE;
        defs[j].hClient = d.client;
        defs[j].dwBlobSize = static_cast<DWORD>(blobs[j].size());
        defs[j].pBlob = blobs[j].empty() ? nullptr : reinterpret_cast<BYTE*>(&blobs[j][0]);
        defs[j].vtRequestedDataType = d.requested_type;
    }
    CoArray<opc::OPCITEMRESULT> results;
    CoArray<HRESULT> errors;
    const DWORD n = static_cast<DWORD>(defs.size());
    HRESULT hr =
        validate ? g->items->ValidateItems(n, defs.data(), blob_update ? TRUE : FALSE,
                                           results.out(), errors.out())
                 : g->items->AddItems(n, defs.data(), results.out(), errors.out());
    if (SUCCEEDED(hr) && allowed.size() + reclaimed != m.items.size()) hr = S_FALSE;
    r.result = static_cast<std::uint32_t>(hr);
    if (FAILED(hr) || results.p == nullptr || errors.p == nullptr) {
        r.items.clear();
    } else {
        for (DWORD j = 0; j < n; ++j) {
            const std::size_t i = allowed[j];
            codec::ItemResult& it = r.items[i];
            it.error = static_cast<std::uint32_t>(errors.p[j]);
            if (!validate && SUCCEEDED(errors.p[j])) {
                Item rec;
                rec.real = results.p[j].hServer;
                rec.def = m.items[i];
                rec.canonical = results.p[j].vtCanonicalDataType;
                rec.rights = results.p[j].dwAccessRights;
                const std::uint32_t mine = g->next_item++;
                g->rec[mine] = rec;
                it.server = mine;
            }
            it.canonical_type = results.p[j].vtCanonicalDataType;
            it.access_rights = results.p[j].dwAccessRights;
            // The server fills dwCount results (DA 2.05a, 4.5.2.1); the
            // analyser cannot see that through the COM call.
#pragma warning(suppress : 6001)
            BYTE* const blob = results.p[j].pBlob;
            if (blob != nullptr) {
                it.blob.assign(reinterpret_cast<const char*>(blob), results.p[j].dwBlobSize);
                CoTaskMemFree(blob);
            }
        }
    }
    respond(response, id, codec::encode(r));
}

void Connector::Session::do_item_handles(std::uint16_t type, std::uint32_t id,
                                         const codec::ItemHandles& m) {
    codec::ItemErrors r;
    const std::uint16_t response =
        type == msg::kRemoveItems ? msg::kRemoveItemsResult : msg::kSetActiveResult;
    Group* g = group(m.server_group);
    if (g == nullptr || m.handles.empty()) {
        r.result = static_cast<std::uint32_t>(E_INVALIDARG);
        respond(response, id, codec::encode(r));
        return;
    }
    if (!g->items) {  // refused when made again (review M-01)
        r.result = codec::TUNNEL_E_SERVER_UNAVAILABLE;
        respond(response, id, codec::encode(r));
        return;
    }
    const Known k = known_items(*g, m.handles);
    CoArray<HRESULT> errors;
    const DWORD n = static_cast<DWORD>(k.real.size());
    HRESULT hr = S_FALSE;  // nothing known: every item fails here
    if (n != 0) {
        std::vector<opc::OPCHANDLE> h = k.real;
        hr = type == msg::kRemoveItems ? g->items->RemoveItems(n, h.data(), errors.out())
                                       : g->items->SetActiveState(n, h.data(), m.active ? TRUE : FALSE, errors.out());
    }
    if (SUCCEEDED(hr) && n != m.handles.size()) hr = S_FALSE;
    r.result = static_cast<std::uint32_t>(hr);
    if (SUCCEEDED(hr) && (n == 0 || errors.p != nullptr)) {
        r.errors = all_errors(m.handles.size(), k, errors.p);
        for (std::size_t i = 0; i < m.handles.size(); ++i) {
            if (FAILED(static_cast<HRESULT>(r.errors[i]))) continue;
            if (type == msg::kRemoveItems) {
                g->rec.erase(m.handles[i]);
            } else {
                auto it = g->rec.find(m.handles[i]);
                if (it != g->rec.end()) it->second.def.active = m.active;
            }
        }
    }
    respond(response, id, codec::encode(r));
}

void Connector::Session::do_set_datatypes(std::uint32_t id, const codec::SetDatatypes& m) {
    codec::ItemErrors r;
    Group* g = group(m.server_group);
    if (g == nullptr || m.handles.empty()) {
        r.result = static_cast<std::uint32_t>(E_INVALIDARG);
    } else if (!g->items) {  // refused when made again (review M-01)
        r.result = codec::TUNNEL_E_SERVER_UNAVAILABLE;
    } else {
        const Known k = known_items(*g, m.handles);
        std::vector<opc::OPCHANDLE> h = k.real;
        std::vector<VARTYPE> types;
        for (std::size_t j : k.at) types.push_back(j < m.types.size() ? m.types[j] : VT_EMPTY);
        CoArray<HRESULT> errors;
        const DWORD n = static_cast<DWORD>(h.size());
        HRESULT hr = n == 0 ? S_FALSE : g->items->SetDatatypes(n, h.data(), types.data(), errors.out());
        if (SUCCEEDED(hr) && n != m.handles.size()) hr = S_FALSE;
        r.result = static_cast<std::uint32_t>(hr);
        if (SUCCEEDED(hr) && (n == 0 || errors.p != nullptr)) {
            r.errors = all_errors(m.handles.size(), k, errors.p);
            for (std::size_t i = 0; i < m.handles.size(); ++i) {
                auto it = g->rec.find(m.handles[i]);
                if (SUCCEEDED(static_cast<HRESULT>(r.errors[i])) && it != g->rec.end()) {
                    it->second.def.requested_type = m.types[i];
                }
            }
        }
    }
    respond(msg::kSetDatatypeResult, id, codec::encode(r));
}

void Connector::Session::do_read(std::uint32_t id, const codec::Read& m) {
    codec::ReadResult r;
    Group* g = group(m.server_group);
    if (g == nullptr || !g->sync || m.handles.empty()) {
        r.result = static_cast<std::uint32_t>(E_INVALIDARG);
        respond(msg::kReadResult, id, codec::encode(r));
        return;
    }
    const Known k = known_items(*g, m.handles);
    std::vector<opc::OPCHANDLE> h = k.real;
    CoArray<opc::OPCITEMSTATE> states;
    CoArray<HRESULT> errors;
    const DWORD n = static_cast<DWORD>(h.size());
    HRESULT hr = S_FALSE;  // nothing known: every item fails here (review M-11)
    if (n != 0) {
        hr = g->sync->Read(static_cast<opc::OPCDATASOURCE>(m.source), n, h.data(), states.out(), errors.out());
        check(hr);
    }
    if (SUCCEEDED(hr) && n != m.handles.size()) hr = S_FALSE;
    r.result = static_cast<std::uint32_t>(hr);
    if (SUCCEEDED(hr) && (n == 0 || (states.p != nullptr && errors.p != nullptr))) {
        r.items.resize(m.handles.size());
        for (codec::ItemValue& it : r.items) it.error = static_cast<std::uint32_t>(opc::OPC_E_INVALIDHANDLE);
        for (DWORD j = 0; j < n; ++j) {
            const DWORD i = j;  // index into the server's arrays
            codec::ItemValue& it = r.items[k.at[j]];
            it.client = states.p[i].hClient;
            it.error = static_cast<std::uint32_t>(errors.p[i]);
            it.quality = states.p[i].wQuality;
            it.timestamp = ft64(states.p[i].ftTimeStamp);
            if (SUCCEEDED(errors.p[i])) put_value(states.p[i].vDataValue, &it);
            VariantClear(&states.p[i].vDataValue);
        }
    }
    respond(msg::kReadResult, id, codec::encode(r));
}

void Connector::Session::do_write(std::uint32_t id, const codec::Write& m) {
    codec::ItemErrors r;
    Group* g = group(m.server_group);
    if (g == nullptr || !g->sync || m.handles.empty()) {
        r.result = static_cast<std::uint32_t>(E_INVALIDARG);
    } else if (read_only_) {
        // A read-only exposure never writes (SEC-006; the rules: WP-3.1).
        r.result = codec::TUNNEL_E_READ_ONLY;
        r.errors.assign(m.handles.size(), codec::TUNNEL_E_READ_ONLY);
    } else if (!audit_ready()) {
        // A write that cannot be audited is refused, and not carried out
        // (Part 2, 5.9; TC-212).
        r.result = codec::TUNNEL_E_AUDIT_FAILED;
        r.errors.assign(m.handles.size(), codec::TUNNEL_E_AUDIT_FAILED);
    } else {
        const Known k = known_items(*g, m.handles, true);  // the write rule (SEC-007)
        std::vector<opc::OPCHANDLE> h = k.real;
        const DWORD n = static_cast<DWORD>(h.size());
        std::vector<VARIANT> values(n);
        bool converted = true;
        for (DWORD j = 0; j < n; ++j) {
            VariantInit(&values[j]);
            if (k.at[j] >= m.values.size() || FAILED(codec::to_variant(m.values[k.at[j]], &values[j]))) {
                converted = false;
            }
        }
        if (!converted) {
            r.result = codec::TUNNEL_E_TYPE_NOT_SUPPORTED;
        } else {
            CoArray<HRESULT> errors;
            HRESULT hr = S_FALSE;  // nothing known: every item fails here (review M-11)
            if (n != 0) {
                hr = g->sync->Write(n, h.data(), values.data(), errors.out());
                check(hr);
            }
            if (SUCCEEDED(hr) && n != m.handles.size()) hr = S_FALSE;
            r.result = static_cast<std::uint32_t>(hr);
            if (SUCCEEDED(hr) && (n == 0 || errors.p != nullptr)) r.errors = all_errors(m.handles.size(), k, errors.p);
        }
        for (VARIANT& v : values) VariantClear(&v);
    }
    // One record per item, before the result goes back (SEC-008; refusals
    // included). A write refused because the log failed cannot be recorded.
    if (g != nullptr && r.result != codec::TUNNEL_E_AUDIT_FAILED) {
        std::vector<std::uint32_t> results;
        for (std::size_t i = 0; i < m.handles.size(); ++i) {
            results.push_back(r.errors.size() == m.handles.size() ? r.errors[i] : r.result);
        }
        audit_->record(to_utf8(m.account), audit_items(g, m.handles, m.values), results);
    }
    respond(msg::kWriteResult, id, codec::encode(r));
}

namespace {

// All strings of an enumerator, at most the list limit of the protocol.
HRESULT read_all(IEnumString* e, std::vector<std::wstring>* out) {
    const std::size_t kMax = codec::Limits().max_list_count;
    for (;;) {
        LPOLESTR batch[64] = {};
        ULONG got = 0;
        const HRESULT hr = e->Next(64, batch, &got);
        for (ULONG i = 0; i < got; ++i) {
            if (out->size() < kMax) out->push_back(batch[i] != nullptr ? batch[i] : L"");
            CoTaskMemFree(batch[i]);
        }
        if (out->size() >= kMax && got > 0) return static_cast<HRESULT>(codec::TUNNEL_E_TOO_LARGE);
        if (hr != S_OK || got == 0) return FAILED(hr) ? hr : S_OK;
    }
}

}  // namespace

// BROWSE: one IOPCBrowseServerAddressSpace call (DA 4.4.8). The browse
// position stays in the real server, per session.
// The real group's item enumerator (DA 2.05a 4.5.2.7, 4.5.8; ADR-0024). The
// client handles it reports are the facade's item handles.
void Connector::Session::do_item_attributes(std::uint32_t id, const codec::ItemAttributesRequest& m) {
    codec::ItemAttributesResult r;
    Group* g = group(m.server_group);
    if (g == nullptr || !g->items) {
        r.result = static_cast<std::uint32_t>(E_INVALIDARG);
        respond(msg::kItemAttributesResult, id, codec::encode(r));
        return;
    }
    ComPtr<IUnknown> unk;
    HRESULT hr = g->items->CreateEnumerator(opc::IID_IEnumOPCItemAttributes, unk.GetAddressOf());
    check(hr);
    ComPtr<opc::IEnumOPCItemAttributes> e;
    if (hr == S_OK && unk) unk.As(&e);
    if (hr == S_OK && !e) hr = E_FAIL;
    r.result = static_cast<std::uint32_t>(hr);
    while (e) {
        const ULONG kBatch = 1000;
        opc::OPCITEMATTRIBUTES* a = nullptr;
        ULONG got = 0;
        const HRESULT nx = e->Next(kBatch, &a, &got);
        if (FAILED(nx)) {
            r.result = static_cast<std::uint32_t>(nx);
            r.items.clear();
            got = 0;
        }
// The server fills the first "got" entries; the analyser cannot see that.
#pragma warning(push)
#pragma warning(disable : 6001)
        for (ULONG i = 0; i < got && a != nullptr; ++i) {
            opc::OPCITEMATTRIBUTES& x = a[i];
            codec::ItemAttribute t;
            t.access_path = x.szAccessPath != nullptr ? x.szAccessPath : L"";
            t.item_id = x.szItemID != nullptr ? x.szItemID : L"";
            t.active = x.bActive != FALSE;
            t.client = x.hClient;
            t.access_rights = x.dwAccessRights;
            if (x.pBlob != nullptr && x.dwBlobSize > 0) {
                t.blob.assign(reinterpret_cast<const char*>(x.pBlob), x.dwBlobSize);
            }
            t.requested_type = x.vtRequestedDataType;
            t.canonical_type = x.vtCanonicalDataType;
            t.eu_type = static_cast<std::uint32_t>(x.dwEUType);
            if (FAILED(codec::to_value(x.vEUInfo, &t.eu_info))) t.eu_info = codec::Value();
            r.items.push_back(t);
            CoTaskMemFree(x.szAccessPath);
            CoTaskMemFree(x.szItemID);
            CoTaskMemFree(x.pBlob);
            VariantClear(&x.vEUInfo);
        }
#pragma warning(pop)
        CoTaskMemFree(a);
        if (nx != S_OK || got < kBatch) break;
    }
    respond(msg::kItemAttributesResult, id, codec::encode(r));
}

void Connector::Session::do_browse(std::uint32_t id, const codec::Browse& m) {
    codec::BrowseResult r;
    if (!browse_) {
        r.result = static_cast<std::uint32_t>(E_NOINTERFACE);
        respond(msg::kBrowseResult, id, codec::encode(r));
        return;
    }
    HRESULT hr = E_INVALIDARG;
    std::wstring text = m.text;
    // The browse rule (SEC-007, WP-3.1) on an item ID named in the request.
    if (rules_ && m.op == codec::kBrowseAccessPaths && !rules_->allows(security::RuleOp::browse, text)) {
        r.result = codec::TUNNEL_E_RULE_DENIED;
        respond(msg::kBrowseResult, id, codec::encode(r));
        return;
    }
    switch (m.op) {
    case codec::kBrowseOrganization: {
        opc::OPCNAMESPACETYPE t = opc::OPC_NS_FLAT;
        hr = browse_->QueryOrganization(&t);
        r.value = static_cast<std::uint32_t>(t);
        break;
    }
    case codec::kBrowseChangePosition:
        hr = browse_->ChangeBrowsePosition(static_cast<opc::OPCBROWSEDIRECTION>(m.kind), text.c_str());
        break;
    case codec::kBrowseItemIds:
    case codec::kBrowseAccessPaths: {
        ComPtr<IEnumString> e;
        hr = m.op == codec::kBrowseItemIds
                 ? browse_->BrowseOPCItemIDs(static_cast<opc::OPCBROWSETYPE>(m.kind), text.c_str(),
                                             m.data_type, m.access_rights, e.GetAddressOf())
                 : browse_->BrowseAccessPaths(text.c_str(), e.GetAddressOf());
        if (SUCCEEDED(hr) && e) {
            const HRESULT all = read_all(e.Get(), &r.strings);
            if (FAILED(all)) hr = all;
        }
        if (SUCCEEDED(hr) && rules_ && m.op == codec::kBrowseItemIds && m.kind != opc::OPC_BRANCH) {
            // Items the browse rule does not allow are left out (SEC-007).
            // A flat browse names items by their IDs; a leaf browse by short
            // names, whose IDs come from GetItemID. Branches are always shown.
            std::vector<std::wstring> kept;
            for (std::wstring& name : r.strings) {
                std::wstring item_id = name;
                if (m.kind != opc::OPC_FLAT) {
                    LPWSTR full = nullptr;
                    if (SUCCEEDED(browse_->GetItemID(&name[0], &full)) && full != nullptr) item_id = full;
                    CoTaskMemFree(full);
                }
                if (rules_->allows(security::RuleOp::browse, item_id)) kept.push_back(std::move(name));
            }
            r.strings.swap(kept);
            if (r.strings.empty()) hr = S_FALSE;  // nothing to enumerate (DA 4.4.8.3)
        }
        break;
    }
    case codec::kBrowseGetItemId: {
        LPWSTR out = nullptr;
        hr = browse_->GetItemID(&text[0], &out);
        if (SUCCEEDED(hr) && out != nullptr) r.item_id = out;
        CoTaskMemFree(out);
        if (SUCCEEDED(hr) && rules_ && !rules_->allows(security::RuleOp::browse, r.item_id)) {
            r.item_id.clear();  // the ID of an item the browse rule does not allow (SEC-007)
            hr = static_cast<HRESULT>(codec::TUNNEL_E_RULE_DENIED);
        }
        break;
    }
    default:
        break;
    }
    r.result = static_cast<std::uint32_t>(hr);
    respond(msg::kBrowseResult, id, codec::encode(r));
}

// GET_PROPERTIES: one IOPCItemProperties call (DA 4.4.6).
void Connector::Session::do_properties(std::uint32_t id, const codec::GetProperties& m) {
    codec::Properties r;
    if (!properties_) {
        r.result = static_cast<std::uint32_t>(E_NOINTERFACE);
        respond(msg::kProperties, id, codec::encode(r));
        return;
    }
    if (rules_ && !rules_->allows(security::RuleOp::read, m.item_id)) {
        // The properties of an item that may not be read (SEC-007, WP-3.1).
        r.result = codec::TUNNEL_E_RULE_DENIED;
        respond(msg::kProperties, id, codec::encode(r));
        return;
    }
    std::wstring item = m.item_id;
    HRESULT hr = E_INVALIDARG;
    if (m.op == codec::kPropertiesQuery) {
        DWORD n = 0;
        CoArray<DWORD> ids;
        CoArray<LPWSTR> desc;
        CoArray<VARTYPE> vts;
        hr = properties_->QueryAvailableProperties(&item[0], &n, ids.out(), desc.out(), vts.out());
        if (SUCCEEDED(hr) && ids.p != nullptr && desc.p != nullptr && vts.p != nullptr) {
            for (DWORD i = 0; i < n; ++i) {
                codec::PropertyEntry x;
                x.id = ids.p[i];
                // The server fills n entries (DA 2.05a 4.4.6.1); the analyser
                // cannot see that through the COM call.
#pragma warning(suppress : 6001)
                LPWSTR const text = desc.p[i];
                x.description = text != nullptr ? text : L"";
                x.data_type = vts.p[i];
                CoTaskMemFree(text);
                r.items.push_back(x);
            }
        }
    } else if (!m.ids.empty()) {
        std::vector<DWORD> pids(m.ids.begin(), m.ids.end());
        const DWORD n = static_cast<DWORD>(pids.size());
        CoArray<HRESULT> errors;
        if (m.op == codec::kPropertiesGet) {
            CoArray<VARIANT> values;
            hr = properties_->GetItemProperties(&item[0], n, pids.data(), values.out(), errors.out());
            if (SUCCEEDED(hr) && values.p != nullptr && errors.p != nullptr) {
                for (DWORD i = 0; i < n; ++i) {
                    codec::PropertyEntry x;
                    x.id = pids[i];
                    x.error = static_cast<std::uint32_t>(errors.p[i]);
                    if (SUCCEEDED(errors.p[i]) && FAILED(codec::to_value(values.p[i], &x.value))) {
                        x.error = codec::TUNNEL_E_TYPE_NOT_SUPPORTED;
                    }
                    VariantClear(&values.p[i]);
                    r.items.push_back(x);
                }
            }
        } else if (m.op == codec::kPropertiesLookup) {
            CoArray<LPWSTR> ids;
            hr = properties_->LookupItemIDs(&item[0], n, pids.data(), ids.out(), errors.out());
            if (SUCCEEDED(hr) && ids.p != nullptr && errors.p != nullptr) {
                for (DWORD i = 0; i < n; ++i) {
                    codec::PropertyEntry x;
                    x.id = pids[i];
                    x.error = static_cast<std::uint32_t>(errors.p[i]);
                    // Filled by the server (4.4.6.3), as above.
#pragma warning(suppress : 6001)
                    LPWSTR const found = ids.p[i];
                    if (found != nullptr) x.item_id = found;
                    CoTaskMemFree(found);
                    r.items.push_back(x);
                }
            }
        }
    }
    r.result = static_cast<std::uint32_t>(hr);
    respond(msg::kProperties, id, codec::encode(r));
}

// Asynchronous calls: their results arrive through the sink. When the call
// itself fails, a completion with the error and no items is sent, so that
// the facade's transaction always ends (AJTP 6c).
void Connector::Session::do_async_read(const codec::AsyncRead& m) {
    Group* g = group(m.server_group);
    HRESULT hr = E_INVALIDARG;
    if (g != nullptr && g->async && !m.handles.empty()) {
        const Known k = known_items(*g, m.handles);
        std::vector<opc::OPCHANDLE> h = k.real;
        DWORD cancel = 0;
        CoArray<HRESULT> errors;
        if (h.empty()) {
            hr = opc::OPC_E_INVALIDHANDLE;  // nothing known (review M-11)
        } else {
            hr = g->async->Read(static_cast<DWORD>(h.size()), h.data(), m.transaction, &cancel, errors.out());
            if (SUCCEEDED(hr)) g->cancel_ids[m.transaction] = cancel;
        }
    }
    check(hr);
    if (FAILED(hr)) {
        // With the client group, so that the facade can deliver it (one
        // completion per call; found in WP-2.9).
        codec::ItemValues c;
        c.client_group = g != nullptr ? g->def.client_group : 0;
        c.transaction = m.transaction;
        c.master_error = static_cast<std::uint32_t>(hr);
        outbox_->send(msg::kReadComplete, codec::encode(c));
    }
}

void Connector::Session::do_async_write(const codec::AsyncWrite& m) {
    Group* g = group(m.server_group);
    HRESULT hr = E_INVALIDARG;
    const std::string account = to_utf8(m.account);
    if (read_only_) {
        hr = static_cast<HRESULT>(codec::TUNNEL_E_READ_ONLY);
    } else if (!audit_ready()) {
        hr = static_cast<HRESULT>(codec::TUNNEL_E_AUDIT_FAILED);  // not carried out (Part 2, 5.9)
    } else if (g != nullptr && g->async && !m.handles.empty()) {
        const Known k = known_items(*g, m.handles, true);  // the write rule (SEC-007)
        // Items the rule refused: reported in the completion (ADR-0029).
        DeniedWrites::Entry refused;
        for (std::size_t i = 0; i < m.handles.size(); ++i) {
            if (k.local[i] != codec::TUNNEL_E_RULE_DENIED) continue;
            auto it = g->rec.find(m.handles[i]);
            if (it == g->rec.end()) continue;
            refused.clients.push_back(it->second.def.client);
            refused.errors.push_back(codec::TUNNEL_E_RULE_DENIED);
        }
        std::vector<opc::OPCHANDLE> h = k.real;
        const DWORD n = static_cast<DWORD>(h.size());
        std::vector<VARIANT> values(n);
        bool converted = true;
        for (DWORD j = 0; j < n; ++j) {
            VariantInit(&values[j]);
            if (k.at[j] >= m.values.size() || FAILED(codec::to_variant(m.values[k.at[j]], &values[j]))) {
                converted = false;
            }
        }
        if (n == 0 && !refused.clients.empty()) {
            // Every known item refused by the rule: the completion comes from
            // here; the real server is not called.
            codec::WriteComplete c;
            c.client_group = g->def.client_group;
            c.transaction = m.transaction;
            c.master_error = static_cast<std::uint32_t>(S_FALSE);
            c.clients = refused.clients;
            c.errors = refused.errors;
            audit_->record(account, audit_items(g, m.handles, m.values),
                           std::vector<std::uint32_t>(m.handles.size(), codec::TUNNEL_E_RULE_DENIED));
            outbox_->send(msg::kWriteComplete, codec::encode(c));
            hr = S_OK;
        } else if (n == 0) {
            hr = opc::OPC_E_INVALIDHANDLE;  // nothing known (review M-11)
        } else if (!converted) {
            hr = static_cast<HRESULT>(codec::TUNNEL_E_TYPE_NOT_SUPPORTED);
        } else {
            const bool any_refused = !refused.clients.empty();
            if (any_refused) denied_->put(g->def.client_group, m.transaction, refused);
            if (settings_.audit) {
                // Recorded at the completion, with the real server's results.
                WriteAudit::Pending pending;
                pending.account = account;
                const std::vector<WriteAudit::Item> items = audit_items(g, m.handles, m.values);
                for (std::size_t i = 0; i < m.handles.size(); ++i) {
                    auto r = g->rec.find(m.handles[i]);
                    if (r != g->rec.end()) pending.by_client[r->second.def.client] = items[i];
                }
                audit_->put(g->def.client_group, m.transaction, std::move(pending));
            }
            DWORD cancel = 0;
            CoArray<HRESULT> errors;
            hr = g->async->Write(n, h.data(), values.data(), m.transaction, &cancel, errors.out());
            if (SUCCEEDED(hr)) {
                g->cancel_ids[m.transaction] = cancel;
            } else {
                if (any_refused) {
                    DeniedWrites::Entry dropped;
                    denied_->take(g->def.client_group, m.transaction, &dropped);
                }
                // The call failed as a whole: recorded with its result now.
                audit_->complete(g->def.client_group, m.transaction, static_cast<std::uint32_t>(hr), {}, {});
            }
        }
        for (VARIANT& v : values) VariantClear(&v);
    }
    if (hr == static_cast<HRESULT>(codec::TUNNEL_E_READ_ONLY) && g != nullptr) {
        audit_->record(account, audit_items(g, m.handles, m.values),
                       std::vector<std::uint32_t>(m.handles.size(), codec::TUNNEL_E_READ_ONLY));
    }
    check(hr);
    if (FAILED(hr)) {
        codec::WriteComplete c;
        c.client_group = g != nullptr ? g->def.client_group : 0;
        c.transaction = m.transaction;
        c.master_error = static_cast<std::uint32_t>(hr);
        outbox_->send(msg::kWriteComplete, codec::encode(c));
    }
}

void Connector::Session::do_refresh(const codec::Refresh& m) {
    Group* g = group(m.server_group);
    HRESULT hr = E_INVALIDARG;
    if (g != nullptr && g->async) {
        DWORD cancel = 0;
        hr = g->async->Refresh2(static_cast<opc::OPCDATASOURCE>(m.source), m.transaction,
                                &cancel);
        if (SUCCEEDED(hr)) g->cancel_ids[m.transaction] = cancel;
    }
    check(hr);
    if (FAILED(hr)) {
        codec::ItemValues c;
        c.client_group = g != nullptr ? g->def.client_group : 0;
        c.transaction = m.transaction;
        c.master_error = static_cast<std::uint32_t>(hr);
        outbox_->data_change(c);
    }
}

void Connector::Session::do_cancel(const codec::Cancel& m) {
    Group* g = group(m.server_group);
    if (g == nullptr || !g->async) return;
    auto it = g->cancel_ids.find(m.transaction);
    if (it != g->cancel_ids.end()) {
        g->async->Cancel2(it->second);
        g->cancel_ids.erase(it);
    }
}

// ------------------------------------------------------------ connector

std::shared_ptr<Connector> Connector::create(std::shared_ptr<SessionTransport> transport,
                                             ExposureLookup lookup,
                                             const ConnectorSettings& settings) {
    return std::shared_ptr<Connector>(
        new Connector(std::move(transport), std::move(lookup), settings));
}

Connector::Connector(std::shared_ptr<SessionTransport> transport, ExposureLookup lookup,
                     const ConnectorSettings& settings)
    : transport_(std::move(transport)), lookup_(std::move(lookup)), settings_(settings) {
    if (!settings_.audit_failures) settings_.audit_failures = std::make_shared<std::atomic<std::uint64_t>>(0);
    supervisor_ = std::thread([this] { supervise(); });
}

Connector::~Connector() {
    {
        std::lock_guard<std::mutex> lock(supervisor_mutex_);
        supervisor_stop_ = true;
    }
    supervisor_cv_.notify_all();
    if (supervisor_.joinable()) supervisor_.join();
    close_all();
}

// Every 100 ms: each session's hang guard, status poll and reconnect timing
// (REL-005). It only queues work; no COM call is made here.
void Connector::supervise() {
    for (;;) {
        {
            std::unique_lock<std::mutex> lock(supervisor_mutex_);
            if (supervisor_cv_.wait_for(lock, std::chrono::milliseconds(100),
                                        [this] { return supervisor_stop_; })) {
                return;
            }
        }
        std::vector<std::shared_ptr<Session>> all;
        std::vector<std::shared_ptr<Session>> expired;
        const std::uint64_t now = now_ms();
        const std::uint64_t up_since = link_up_since_.load();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (const auto& kv : sessions_) all.push_back(kv.second);
            // Parked sessions are supervised too (their real server); one not
            // taken up soon after the link came back, or one whose buffer has
            // been dropping for 10 minutes, ends (ADR-0031).
            for (auto it = parked_.begin(); it != parked_.end();) {
                const bool late = up_since != 0 && now - up_since > settings_.call_timeout_ms + 30000u;
                if (late || it->second->park_expired(now)) {
                    expired.push_back(it->second);
                    it = parked_.erase(it);
                } else {
                    all.push_back(it->second);
                    ++it;
                }
            }
        }
        for (const auto& s : all) s->supervise(now);
        for (const auto& s : expired) stop_in_background(s);
    }
}

std::shared_ptr<Connector::Session> Connector::session_for(std::uint32_t channel, bool create) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = sessions_.find(channel);
    if (it != sessions_.end()) return it->second;
    if (!create) return nullptr;
    // An OPEN on the channel of a session kept through the link break: the
    // facade's rebuild takes it up again (WP-3.3, ADR-0031).
    auto parked = parked_.find(channel);
    if (parked != parked_.end()) {
        std::shared_ptr<Session> s = parked->second;
        parked_.erase(parked);
        sessions_[channel] = s;
        return s;
    }
    std::weak_ptr<Connector> weak = shared_from_this();
    // Runs on the session's own thread: the session is ended from another
    // thread, which holds it until its thread has finished.
    auto on_open_failed = [weak, channel] {
        std::thread([weak, channel] {
            if (auto self = weak.lock()) self->end_session(channel);
        }).detach();
    };
    std::shared_ptr<Session> s =
        std::make_shared<Session>(transport_, lookup_, channel, on_open_failed, settings_, dropped_);
    sessions_[channel] = s;
    return s;
}

void Connector::on_request(std::uint32_t channel, std::uint16_t type, std::uint32_t request_id,
                           const std::string& body) {
    if (type == msg::kListServers) {
        // Discovery (TUN-005), on a thread of its own: it uses COM, which the
        // link's threads never do (ADR-0016). Listing starts no server.
        std::shared_ptr<SessionTransport> transport = transport_;
        ExposureLookup lookup = lookup_;
        std::thread([transport, lookup, channel, request_id] {
            codec::ServerList list;
            const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (FAILED(com)) {
                list.result = static_cast<std::uint32_t>(com);
            } else {
                Result<std::vector<discovery::ServerInfo>> found = discovery::list_da_servers();
                if (!found.ok()) {
                    list.result = static_cast<std::uint32_t>(E_FAIL);
                } else {
                    for (const discovery::ServerInfo& s : found.value()) {
                        codec::ServerEntry e;
                        e.prog_id = s.prog_id;
                        e.description = s.description;
                        e.clsid = s.clsid;
                        e.versions = s.versions;
                        Exposure x;
                        e.exposed = !s.prog_id.empty() && lookup && lookup(s.prog_id, &x);
                        list.servers.push_back(e);
                    }
                }
                CoUninitialize();
            }
            transport->respond(channel, msg::kServerList, request_id, codec::encode(list));
        }).detach();
        return;
    }
    std::shared_ptr<Session> s = session_for(channel, type == msg::kOpen);
    if (!s) {
        // A request on a channel without a session: answered, never ignored.
        codec::ResultOnly r;
        r.result = static_cast<std::uint32_t>(E_UNEXPECTED);
        transport_->respond(channel, static_cast<std::uint16_t>(type + 1), request_id,
                            codec::encode(r));
        return;
    }
    s->request(type, request_id, body);
}

std::size_t Connector::end_sessions_of(const std::wstring& exposure, const std::wstring& reason) {
    std::vector<std::pair<std::uint32_t, std::shared_ptr<Session>>> live;
    std::vector<std::shared_ptr<Session>> parked;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto it = sessions_.begin(); it != sessions_.end();) {
            if (it->second->named_exposure() == exposure) {
                live.push_back(*it);
                it = sessions_.erase(it);  // gone from the table at once
            } else {
                ++it;
            }
        }
        for (auto it = parked_.begin(); it != parked_.end();) {
            if (it->second->named_exposure() == exposure) {
                parked.push_back(it->second);
                it = parked_.erase(it);
            } else {
                ++it;
            }
        }
    }
    // Outside the lock: the notice goes on the link (DA 2.05a, IOPCShutdown
    // on the client side), then the session stops off this thread, as its
    // COM thread may be inside a slow call to the real server.
    codec::ShutdownNotice n;
    n.reason = reason;
    const std::string body = codec::encode(n);
    for (const auto& kv : live) {
        transport_->send(kv.first, msg::kShutdownNotice, body);
        stop_in_background(kv.second);
    }
    for (const auto& s : parked) stop_in_background(s);  // the link is down: no notice
    return live.size() + parked.size();
}

void Connector::end_session(std::uint32_t channel) {
    std::shared_ptr<Session> s;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = sessions_.find(channel);
        if (it == sessions_.end()) return;
        s = it->second;
        sessions_.erase(it);
    }
    s->stop();
}

void Connector::on_message(std::uint32_t channel, std::uint16_t type, const std::string& payload) {
    if (type == msg::kCloseSession) {
        std::shared_ptr<Session> s;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto it = sessions_.find(channel);
            if (it == sessions_.end()) return;
            s = it->second;
            sessions_.erase(it);  // gone from the table at once
        }
        // Stopped off the link's thread: the session's COM thread may be
        // inside a slow call to the real server.
        stop_in_background(s);
        return;
    }
    std::shared_ptr<Session> s = session_for(channel, false);
    if (s) s->message(type, payload);
}

void Connector::on_link(bool up) {
    if (up) {
        link_up_since_ = now_ms();
        return;
    }
    link_up_since_ = 0;
    std::map<std::uint32_t, std::shared_ptr<Session>> old;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        old.swap(sessions_);
    }
    for (auto& kv : old) {
        std::shared_ptr<Session> s = kv.second;
        if (s->can_park()) {
            // Store-and-forward (REL-006): kept, its data into the buffer.
            s->park(settings_.buffer_dir);
            std::lock_guard<std::mutex> lock(mutex_);
            parked_[kv.first] = s;
        } else {
            stop_in_background(s);
        }
    }
}

link::Mux::Handlers Connector::mux_handlers() {
    std::weak_ptr<Connector> weak = shared_from_this();
    link::Mux::Handlers h;
    h.on_request = [weak](std::uint32_t ch, std::uint16_t type, std::uint32_t id,
                          const std::string& body) {
        if (auto self = weak.lock()) self->on_request(ch, type, id, body);
    };
    h.on_message = [weak](std::uint32_t ch, std::uint16_t type, const std::string& payload) {
        if (auto self = weak.lock()) self->on_message(ch, type, payload);
    };
    h.on_link = [weak](bool up) {
        if (auto self = weak.lock()) self->on_link(up);
    };
    return h;
}

std::uint64_t Connector::dropped_messages() const { return dropped_->load(); }

std::size_t Connector::parked_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return parked_.size();
}

Connector::BufferTotals Connector::buffer_totals() const {
    std::vector<std::shared_ptr<Session>> all;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& kv : sessions_) all.push_back(kv.second);
        for (const auto& kv : parked_) all.push_back(kv.second);
    }
    BufferTotals t;
    for (const auto& s : all) {
        const Outbox::BufferStats b = s->buffer_stats();
        t.buffered += b.buffered;
        t.dropped += b.dropped;
        t.delivered += b.delivered;
    }
    return t;
}

std::size_t Connector::session_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return sessions_.size();
}

void Connector::close_all() {
    std::map<std::uint32_t, std::shared_ptr<Session>> old;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        old.swap(sessions_);
        for (auto& kv : parked_) old[kv.first] = kv.second;
        parked_.clear();
    }
    for (auto& kv : old) kv.second->stop();
    // Sessions already stopping in the background (after a link loss or a
    // CLOSE_SESSION) release the real server's objects too before this
    // returns, for at most a call time-out and 5 s: otherwise a service that
    // stops right after a link loss leaves those objects held in the real
    // server until COM's own clean-up, minutes later (found in WP-2.10).
    std::unique_lock<std::mutex> lock(stops_->mutex);
    stops_->cv.wait_for(lock, std::chrono::milliseconds(settings_.call_timeout_ms + 5000u),
                        [this] { return stops_->running == 0; });
}

// Stops a session on a thread of its own (its COM thread may be inside a
// slow call to the real server), counted so that close_all can wait for it.
void Connector::stop_in_background(std::shared_ptr<Session> s) {
    std::shared_ptr<StopCount> stops = stops_;
    {
        std::lock_guard<std::mutex> lock(stops->mutex);
        ++stops->running;
    }
    std::thread([s, stops]() mutable {
        s->stop();
        s.reset();  // the session's last reference here: its objects are gone
        std::lock_guard<std::mutex> lock(stops->mutex);
        --stops->running;
        stops->cv.notify_all();
    }).detach();
}

}  // namespace connector
}  // namespace spancom
