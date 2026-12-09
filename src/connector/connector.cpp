#include "connector/connector.h"

#include <windows.h>
#include <ocidl.h>
#include <olectl.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <thread>
#include <vector>

#include "codec/com_variant.h"
#include "codec/messages.h"
#include "codec/session.h"
#include "codec/tunnel_errors.h"
#include "discovery/discovery.h"
#include "opc/opc_da.h"

namespace spancom {
namespace connector {

using Microsoft::WRL::ComPtr;
namespace msg = codec::msg;

namespace {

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

// ------------------------------------------------------------ callback sinks

// Receives the real server's callbacks for one session and sends them on.
// COM calls it on its own threads; it holds no lock while sending.
class Sink : public opc::IOPCDataCallback, public opc::IOPCShutdown {
public:
    Sink(std::shared_ptr<SessionTransport> transport, std::uint32_t channel)
        : transport_(std::move(transport)), channel_(channel) {}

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
                              FILETIME* stamps, HRESULT* errors) override {
        if (n > 0 && (clients == nullptr || values == nullptr || qualities == nullptr ||
                      stamps == nullptr || errors == nullptr)) {
            return E_INVALIDARG;
        }
        transport_->send(channel_, msg::kDataChange,
                         codec::encode(values_of(transid, group, quality, error, n, clients,
                                                 values, qualities, stamps, errors)));
        return S_OK;
    }
    STDMETHODIMP OnReadComplete(DWORD transid, opc::OPCHANDLE group, HRESULT quality,
                                HRESULT error, DWORD n, opc::OPCHANDLE* clients, VARIANT* values,
                                WORD* qualities, FILETIME* stamps, HRESULT* errors) override {
        if (n > 0 && (clients == nullptr || values == nullptr || qualities == nullptr ||
                      stamps == nullptr || errors == nullptr)) {
            return E_INVALIDARG;
        }
        transport_->send(channel_, msg::kReadComplete,
                         codec::encode(values_of(transid, group, quality, error, n, clients,
                                                 values, qualities, stamps, errors)));
        return S_OK;
    }
    STDMETHODIMP OnWriteComplete(DWORD transid, opc::OPCHANDLE group, HRESULT error, DWORD n,
                                 opc::OPCHANDLE* clients, HRESULT* errors) override {
        if (n > 0 && (clients == nullptr || errors == nullptr)) return E_INVALIDARG;
        codec::WriteComplete m;
        m.client_group = group;
        m.transaction = transid;
        m.master_error = static_cast<std::uint32_t>(error);
        for (DWORD i = 0; i < n; ++i) {
            m.clients.push_back(clients[i]);
            m.errors.push_back(static_cast<std::uint32_t>(errors[i]));
        }
        transport_->send(channel_, msg::kWriteComplete, codec::encode(m));
        return S_OK;
    }
    STDMETHODIMP OnCancelComplete(DWORD transid, opc::OPCHANDLE group) override {
        codec::CancelComplete m;
        m.client_group = group;
        m.transaction = transid;
        transport_->send(channel_, msg::kCancelComplete, codec::encode(m));
        return S_OK;
    }
    STDMETHODIMP ShutdownRequest(LPWSTR reason) override {
        codec::ShutdownNotice m;
        m.reason = reason != nullptr ? reason : L"";
        transport_->send(channel_, msg::kShutdownNotice, codec::encode(m));
        return S_OK;
    }

private:
    std::atomic<ULONG> refs_{0};
    std::shared_ptr<SessionTransport> transport_;
    std::uint32_t channel_;
};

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
            std::uint32_t channel, std::function<void()> on_open_failed)
        : transport_(std::move(transport)),
          lookup_(std::move(lookup)),
          channel_(channel),
          on_open_failed_(std::move(on_open_failed)) {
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

    // Ends the session: queued jobs run, then the real server's objects are
    // released on the COM thread, which then ends.
    void stop() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
        }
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
            job();
        }
        release_all();
        if (SUCCEEDED(com_init_)) CoUninitialize();
    }

    void respond(std::uint16_t type, std::uint32_t id, const std::string& body) {
        transport_->respond(channel_, type, id, body);
    }

    Group* group(std::uint32_t handle) {
        auto it = groups_.find(handle);
        return it == groups_.end() ? nullptr : &it->second;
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

    // The facade's item handles as the real server's. An unknown one becomes
    // 0, which the server answers per item as an invalid handle.
    static std::vector<opc::OPCHANDLE> real_items(const Group& g,
                                                  const std::vector<std::uint32_t>& v) {
        std::vector<opc::OPCHANDLE> out;
        out.reserve(v.size());
        for (std::uint32_t x : v) {
            auto it = g.rec.find(x);
            out.push_back(it == g.rec.end() ? 0 : it->second.real);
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
    void do_async_read(const codec::AsyncRead& m);
    void do_async_write(const codec::AsyncWrite& m);
    void do_refresh(const codec::Refresh& m);
    void do_cancel(const codec::Cancel& m);

    std::shared_ptr<SessionTransport> transport_;
    ExposureLookup lookup_;
    std::uint32_t channel_;
    std::function<void()> on_open_failed_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> jobs_;
    bool stopping_ = false;
    std::thread thread_;
    // COM thread only:
    HRESULT com_init_ = E_FAIL;
    ComPtr<opc::IOPCServer> server_;
    ComPtr<opc::IOPCBrowseServerAddressSpace> browse_;
    ComPtr<opc::IOPCItemProperties> properties_;
    ComPtr<Sink> sink_;
    ComPtr<IConnectionPoint> shutdown_point_;
    DWORD shutdown_cookie_ = 0;
    bool read_only_ = true;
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
    Session* self = this;
    post([self, type, id, body] { self->handle_request(type, id, body); });
}

void Connector::Session::message(std::uint16_t type, const std::string& body) {
    Session* self = this;
    post([self, type, body] { self->handle_message(type, body); });
}

// On the session's thread: decode, then carry out (the do_ functions run
// at once, in order, on this same thread).
void Connector::Session::handle_request(std::uint16_t type, std::uint32_t id,
                                        const std::string& body) {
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
    if (FAILED(com_init_)) {
        ack.result = static_cast<std::uint32_t>(com_init_);
    } else if (server_) {
        ack.result = static_cast<std::uint32_t>(E_UNEXPECTED);  // already open
    } else if (!lookup_ || !lookup_(m.exposure, &exposure)) {
        ack.result = codec::TUNNEL_E_NOT_EXPOSED;
    } else {
        CLSID clsid;
        HRESULT hr = CLSIDFromProgID(exposure.prog_id.c_str(), &clsid);
        if (FAILED(hr)) {
            ack.result = codec::TUNNEL_E_SERVER_UNAVAILABLE;
        } else {
            hr = CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER | CLSCTX_INPROC_SERVER,
                                  opc::IID_IOPCServer,
                                  reinterpret_cast<void**>(server_.GetAddressOf()));
            ack.result = static_cast<std::uint32_t>(hr);
        }
        if (server_) {
            read_only_ = exposure.read_only;
            ComPtr<opc::IOPCCommon> common;
            if (SUCCEEDED(server_.As(&common))) {
                common->SetClientName(m.client_name.c_str());
                if (m.lcid != 0) common->SetLocaleID(m.lcid);
            }
            sink_ = ComPtr<Sink>(new Sink(transport_, channel_));
            ComPtr<IConnectionPointContainer> cpc;
            if (SUCCEEDED(server_.As(&cpc)) &&
                SUCCEEDED(cpc->FindConnectionPoint(opc::IID_IOPCShutdown, &shutdown_point_))) {
                if (FAILED(shutdown_point_->Advise(
                        static_cast<opc::IOPCShutdown*>(sink_.Get()), &shutdown_cookie_))) {
                    shutdown_point_.Reset();
                    shutdown_cookie_ = 0;
                }
            }
            CoArray<opc::OPCSERVERSTATUS> st;
            if (SUCCEEDED(server_->GetStatus(st.out())) && st.p != nullptr) {
                ack.status = status_of(*st.p);
                CoTaskMemFree(st.p->szVendorInfo);
            }
            // Optional interfaces (DA 4.2.1): the facade offers browsing only
            // when the real server does.
            if (SUCCEEDED(server_.As(&browse_))) ack.interfaces |= codec::kInterfaceBrowse;
            server_.As(&properties_);
        }
    }
    respond(msg::kOpenAck, id, codec::encode(ack));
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
        g.items.As(&g.sync);
        g.items.As(&g.async);
        g.items.As(&g.state);
        ComPtr<IConnectionPointContainer> cpc;
        if (SUCCEEDED(g.items.As(&cpc)) &&
            SUCCEEDED(cpc->FindConnectionPoint(opc::IID_IOPCDataCallback, &g.point))) {
            if (FAILED(g.point->Advise(static_cast<opc::IOPCDataCallback*>(sink_.Get()),
                                       &g.cookie))) {
                g.point.Reset();
                g.cookie = 0;
            }
        }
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
    std::vector<std::wstring> paths;
    std::vector<std::wstring> ids;
    std::vector<std::string> blobs;
    for (const codec::ItemDef& d : m.items) {
        paths.push_back(d.access_path);
        ids.push_back(d.item_id);
        blobs.push_back(d.blob);
    }
    std::vector<opc::OPCITEMDEF> defs(m.items.size());
    for (std::size_t i = 0; i < m.items.size(); ++i) {
        defs[i] = opc::OPCITEMDEF();
        defs[i].szAccessPath = &paths[i][0];
        defs[i].szItemID = &ids[i][0];
        defs[i].bActive = m.items[i].active ? TRUE : FALSE;
        defs[i].hClient = m.items[i].client;
        defs[i].dwBlobSize = static_cast<DWORD>(blobs[i].size());
        defs[i].pBlob = blobs[i].empty() ? nullptr : reinterpret_cast<BYTE*>(&blobs[i][0]);
        defs[i].vtRequestedDataType = m.items[i].requested_type;
    }
    CoArray<opc::OPCITEMRESULT> results;
    CoArray<HRESULT> errors;
    const DWORD n = static_cast<DWORD>(defs.size());
    const HRESULT hr =
        validate ? g->items->ValidateItems(n, defs.data(), blob_update ? TRUE : FALSE,
                                           results.out(), errors.out())
                 : g->items->AddItems(n, defs.data(), results.out(), errors.out());
    r.result = static_cast<std::uint32_t>(hr);
    if (SUCCEEDED(hr) && results.p != nullptr && errors.p != nullptr) {
        r.items.resize(n);
        for (DWORD i = 0; i < n; ++i) {
            codec::ItemResult& it = r.items[i];
            it.error = static_cast<std::uint32_t>(errors.p[i]);
            if (!validate && SUCCEEDED(errors.p[i])) {
                Item rec;
                rec.real = results.p[i].hServer;
                rec.def = m.items[i];
                const std::uint32_t mine = g->next_item++;
                g->rec[mine] = rec;
                it.server = mine;
            }
            it.canonical_type = results.p[i].vtCanonicalDataType;
            it.access_rights = results.p[i].dwAccessRights;
            // The server fills dwCount results (DA 2.05a, 4.5.2.1); the
            // analyser cannot see that through the COM call.
#pragma warning(suppress : 6001)
            BYTE* const blob = results.p[i].pBlob;
            if (blob != nullptr) {
                it.blob.assign(reinterpret_cast<const char*>(blob), results.p[i].dwBlobSize);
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
    std::vector<opc::OPCHANDLE> h = real_items(*g, m.handles);
    CoArray<HRESULT> errors;
    const DWORD n = static_cast<DWORD>(h.size());
    const HRESULT hr = type == msg::kRemoveItems
                           ? g->items->RemoveItems(n, h.data(), errors.out())
                           : g->items->SetActiveState(n, h.data(), m.active ? TRUE : FALSE,
                                                      errors.out());
    r.result = static_cast<std::uint32_t>(hr);
    if (SUCCEEDED(hr) && errors.p != nullptr) {
        r.errors.assign(errors.p, errors.p + n);
        for (DWORD i = 0; i < n; ++i) {
            if (FAILED(errors.p[i])) continue;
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
    } else {
        std::vector<opc::OPCHANDLE> h = real_items(*g, m.handles);
        std::vector<VARTYPE> types(m.types.begin(), m.types.end());
        CoArray<HRESULT> errors;
        const DWORD n = static_cast<DWORD>(h.size());
        const HRESULT hr = g->items->SetDatatypes(n, h.data(), types.data(), errors.out());
        r.result = static_cast<std::uint32_t>(hr);
        if (SUCCEEDED(hr) && errors.p != nullptr) {
            r.errors.assign(errors.p, errors.p + n);
            for (DWORD i = 0; i < n; ++i) {
                auto it = g->rec.find(m.handles[i]);
                if (SUCCEEDED(errors.p[i]) && it != g->rec.end()) {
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
    std::vector<opc::OPCHANDLE> h = real_items(*g, m.handles);
    CoArray<opc::OPCITEMSTATE> states;
    CoArray<HRESULT> errors;
    const DWORD n = static_cast<DWORD>(h.size());
    const HRESULT hr =
        g->sync->Read(static_cast<opc::OPCDATASOURCE>(m.source), n, h.data(), states.out(),
                      errors.out());
    r.result = static_cast<std::uint32_t>(hr);
    if (SUCCEEDED(hr) && states.p != nullptr && errors.p != nullptr) {
        r.items.resize(n);
        for (DWORD i = 0; i < n; ++i) {
            codec::ItemValue& it = r.items[i];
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
    } else {
        const DWORD n = static_cast<DWORD>(m.handles.size());
        std::vector<opc::OPCHANDLE> h = real_items(*g, m.handles);
        std::vector<VARIANT> values(n);
        bool converted = true;
        for (DWORD i = 0; i < n; ++i) {
            VariantInit(&values[i]);
            if (FAILED(codec::to_variant(m.values[i], &values[i]))) converted = false;
        }
        if (!converted) {
            r.result = codec::TUNNEL_E_TYPE_NOT_SUPPORTED;
        } else {
            CoArray<HRESULT> errors;
            const HRESULT hr = g->sync->Write(n, h.data(), values.data(), errors.out());
            r.result = static_cast<std::uint32_t>(hr);
            if (SUCCEEDED(hr) && errors.p != nullptr) r.errors.assign(errors.p, errors.p + n);
        }
        for (VARIANT& v : values) VariantClear(&v);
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
void Connector::Session::do_browse(std::uint32_t id, const codec::Browse& m) {
    codec::BrowseResult r;
    if (!browse_) {
        r.result = static_cast<std::uint32_t>(E_NOINTERFACE);
        respond(msg::kBrowseResult, id, codec::encode(r));
        return;
    }
    HRESULT hr = E_INVALIDARG;
    std::wstring text = m.text;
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
        break;
    }
    case codec::kBrowseGetItemId: {
        LPWSTR out = nullptr;
        hr = browse_->GetItemID(&text[0], &out);
        if (SUCCEEDED(hr) && out != nullptr) r.item_id = out;
        CoTaskMemFree(out);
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
        std::vector<opc::OPCHANDLE> h = real_items(*g, m.handles);
        DWORD cancel = 0;
        CoArray<HRESULT> errors;
        hr = g->async->Read(static_cast<DWORD>(h.size()), h.data(), m.transaction, &cancel,
                            errors.out());
        if (SUCCEEDED(hr)) g->cancel_ids[m.transaction] = cancel;
    }
    if (FAILED(hr)) {
        codec::ItemValues c;
        c.transaction = m.transaction;
        c.master_error = static_cast<std::uint32_t>(hr);
        transport_->send(channel_, msg::kReadComplete, codec::encode(c));
    }
}

void Connector::Session::do_async_write(const codec::AsyncWrite& m) {
    Group* g = group(m.server_group);
    HRESULT hr = E_INVALIDARG;
    if (read_only_) {
        hr = static_cast<HRESULT>(codec::TUNNEL_E_READ_ONLY);
    } else if (g != nullptr && g->async && !m.handles.empty()) {
        const DWORD n = static_cast<DWORD>(m.handles.size());
        std::vector<opc::OPCHANDLE> h = real_items(*g, m.handles);
        std::vector<VARIANT> values(n);
        bool converted = true;
        for (DWORD i = 0; i < n; ++i) {
            VariantInit(&values[i]);
            if (FAILED(codec::to_variant(m.values[i], &values[i]))) converted = false;
        }
        if (!converted) {
            hr = static_cast<HRESULT>(codec::TUNNEL_E_TYPE_NOT_SUPPORTED);
        } else {
            DWORD cancel = 0;
            CoArray<HRESULT> errors;
            hr = g->async->Write(n, h.data(), values.data(), m.transaction, &cancel, errors.out());
            if (SUCCEEDED(hr)) g->cancel_ids[m.transaction] = cancel;
        }
        for (VARIANT& v : values) VariantClear(&v);
    }
    if (FAILED(hr)) {
        codec::WriteComplete c;
        c.transaction = m.transaction;
        c.master_error = static_cast<std::uint32_t>(hr);
        transport_->send(channel_, msg::kWriteComplete, codec::encode(c));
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
    if (FAILED(hr)) {
        codec::ItemValues c;
        c.transaction = m.transaction;
        c.master_error = static_cast<std::uint32_t>(hr);
        transport_->send(channel_, msg::kDataChange, codec::encode(c));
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
                                             ExposureLookup lookup) {
    return std::shared_ptr<Connector>(new Connector(std::move(transport), std::move(lookup)));
}

Connector::Connector(std::shared_ptr<SessionTransport> transport, ExposureLookup lookup)
    : transport_(std::move(transport)), lookup_(std::move(lookup)) {}

Connector::~Connector() { close_all(); }

std::shared_ptr<Connector::Session> Connector::session_for(std::uint32_t channel, bool create) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = sessions_.find(channel);
    if (it != sessions_.end()) return it->second;
    if (!create) return nullptr;
    std::weak_ptr<Connector> weak = shared_from_this();
    // Runs on the session's own thread: the session is ended from another
    // thread, which holds it until its thread has finished.
    auto on_open_failed = [weak, channel] {
        std::thread([weak, channel] {
            if (auto self = weak.lock()) self->end_session(channel);
        }).detach();
    };
    std::shared_ptr<Session> s =
        std::make_shared<Session>(transport_, lookup_, channel, on_open_failed);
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
        std::thread([s] { s->stop(); }).detach();
        return;
    }
    std::shared_ptr<Session> s = session_for(channel, false);
    if (s) s->message(type, payload);
}

void Connector::on_link(bool up) {
    if (up) return;
    std::map<std::uint32_t, std::shared_ptr<Session>> old;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        old.swap(sessions_);
    }
    for (auto& kv : old) {
        std::shared_ptr<Session> s = kv.second;
        std::thread([s] { s->stop(); }).detach();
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

std::size_t Connector::session_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return sessions_.size();
}

void Connector::close_all() {
    std::map<std::uint32_t, std::shared_ptr<Session>> old;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        old.swap(sessions_);
    }
    for (auto& kv : old) kv.second->stop();
}

}  // namespace connector
}  // namespace spancom
