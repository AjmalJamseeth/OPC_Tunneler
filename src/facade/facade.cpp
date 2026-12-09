#include "facade/facade.h"

#include <ocidl.h>
#include <olectl.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <thread>

#include "codec/messages.h"
#include "codec/session.h"
#include "codec/tunnel_errors.h"
#include "core/text.h"
#include "opc/opc_da.h"

namespace spancom {
namespace facade {

using Microsoft::WRL::ComPtr;
namespace msg = codec::msg;

namespace {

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

// ------------------------------------------------------------ session core

// The session's state outside COM: its channel, the client's shutdown sink,
// and the client's callback thread (Part 2, 5.2: callbacks to a client come
// from a thread of its own, so a slow client delays nobody else).
class SessionCore {
public:
    explicit SessionCore(std::uint32_t channel) : channel_(channel) {
        thread_ = std::thread([this] { run(); });
    }
    ~SessionCore() { stop(); }
    std::uint32_t channel() const { return channel_; }

    void set_shutdown_sink(ComPtr<opc::IOPCShutdown> sink) {
        std::lock_guard<std::mutex> lock(mutex_);
        shutdown_ = std::move(sink);
    }
    ComPtr<opc::IOPCShutdown> shutdown_sink() {
        std::lock_guard<std::mutex> lock(mutex_);
        return shutdown_;
    }

    // From the link's threads: queue the callback and return.
    void on_message(std::uint16_t type, const std::string& payload) {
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
        // Data and completions: WP-2.3 and WP-2.4.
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
    void post(std::function<void()> job) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_) return;
            jobs_.push_back(std::move(job));
        }
        cv_.notify_all();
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
            if (SUCCEEDED(com)) job();
        }
        if (SUCCEEDED(com)) CoUninitialize();
    }

    std::uint32_t channel_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> jobs_;
    bool stopping_ = false;
    ComPtr<opc::IOPCShutdown> shutdown_;
    std::thread thread_;
};

namespace {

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
    STDMETHODIMP GetConnectionInterface(IID* iid) override {
        if (iid == nullptr) return E_POINTER;
        *iid = opc::IID_IOPCShutdown;
        return S_OK;
    }
    STDMETHODIMP GetConnectionPointContainer(IConnectionPointContainer** c) override {
        if (c == nullptr) return E_POINTER;
        *c = container_;
        container_->AddRef();
        return S_OK;
    }
    STDMETHODIMP Advise(IUnknown* unk, DWORD* cookie) override {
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
    }
    STDMETHODIMP Unadvise(DWORD cookie) override {
        if (!core_ || cookie != 1 || !core_->shutdown_sink()) return CONNECT_E_NOCONNECTION;
        core_->set_shutdown_sink(ComPtr<opc::IOPCShutdown>());
        return S_OK;
    }
    STDMETHODIMP EnumConnections(IEnumConnections**) override { return E_NOTIMPL; }

private:
    IUnknown* owner_;                       // not owned: the point is part of it
    IConnectionPointContainer* container_;  // not owned: the same object
    std::shared_ptr<SessionCore> core_;
};

// ------------------------------------------------------------ server object

class FacadeServer : public opc::IOPCServer,
                     public opc::IOPCCommon,
                     public opc::IOPCItemProperties,
                     public IConnectionPointContainer {
public:
    FacadeServer(std::shared_ptr<Facade> facade, const std::wstring& remote)
        : facade_(std::move(facade)),
          remote_(remote),
          point_(static_cast<opc::IOPCServer*>(this), static_cast<IConnectionPointContainer*>(this)) {}

    ~FacadeServer() {
        if (core_) {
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
        const std::uint32_t channel = mux->open_channel();
        core_ = std::make_shared<SessionCore>(channel);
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
    STDMETHODIMP AddGroup(LPCWSTR, BOOL, DWORD, opc::OPCHANDLE, LONG*, FLOAT*, DWORD,
                          opc::OPCHANDLE*, DWORD*, REFIID, LPUNKNOWN*) override {
        return E_NOTIMPL;  // WP-2.3
    }
    STDMETHODIMP GetErrorString(HRESULT error, LCID, LPWSTR* text) override {
        return GetErrorString(error, text);
    }
    STDMETHODIMP GetGroupByName(LPCWSTR, REFIID, LPUNKNOWN*) override { return E_NOTIMPL; }
    STDMETHODIMP GetStatus(opc::OPCSERVERSTATUS** out) override {
        if (out == nullptr) return E_INVALIDARG;
        *out = nullptr;
        std::shared_ptr<link::Mux> mux = facade_->mux();
        if (!core_ || !mux) return E_FAIL;
        std::string body;
        HRESULT hr = call(*mux, core_->channel(), msg::kGetStatus, std::string(),
                          facade_->call_timeout_ms(), &body);
        if (FAILED(hr)) return hr;
        codec::StatusResult st;
        codec::CodecError e;
        if (!codec::decode(body, &st, &e)) return static_cast<HRESULT>(codec::TUNNEL_E_PROTOCOL);
        if (FAILED(static_cast<HRESULT>(st.result))) return static_cast<HRESULT>(st.result);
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
    }
    STDMETHODIMP RemoveGroup(opc::OPCHANDLE, BOOL) override { return E_NOTIMPL; }
    STDMETHODIMP CreateGroupEnumerator(opc::OPCENUMSCOPE, REFIID, LPUNKNOWN*) override {
        return E_NOTIMPL;
    }

    // IOPCCommon
    STDMETHODIMP SetLocaleID(LCID lcid) override {
        lcid_ = lcid;
        return S_OK;
    }
    STDMETHODIMP GetLocaleID(LCID* lcid) override {
        if (lcid == nullptr) return E_INVALIDARG;
        *lcid = lcid_;
        return S_OK;
    }
    STDMETHODIMP QueryAvailableLocaleIDs(DWORD* count, LCID** lcids) override {
        if (count == nullptr || lcids == nullptr) return E_INVALIDARG;
        *lcids = static_cast<LCID*>(CoTaskMemAlloc(sizeof(LCID)));
        if (*lcids == nullptr) return E_OUTOFMEMORY;
        **lcids = LOCALE_SYSTEM_DEFAULT;
        *count = 1;
        return S_OK;
    }
    STDMETHODIMP GetErrorString(HRESULT error, LPWSTR* text) override {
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
    }
    STDMETHODIMP SetClientName(LPCWSTR name) override {
        client_name_ = name != nullptr ? name : L"";
        return S_OK;
    }

    // IOPCItemProperties: WP-2.5.
    STDMETHODIMP QueryAvailableProperties(LPWSTR, DWORD*, DWORD**, LPWSTR**, VARTYPE**) override {
        return E_NOTIMPL;
    }
    STDMETHODIMP GetItemProperties(LPWSTR, DWORD, DWORD*, VARIANT**, HRESULT**) override {
        return E_NOTIMPL;
    }
    STDMETHODIMP LookupItemIDs(LPWSTR, DWORD, DWORD*, LPWSTR**, HRESULT**) override {
        return E_NOTIMPL;
    }

    // IConnectionPointContainer: IOPCShutdown (4.4.5).
    STDMETHODIMP EnumConnectionPoints(IEnumConnectionPoints**) override { return E_NOTIMPL; }
    STDMETHODIMP FindConnectionPoint(REFIID riid, IConnectionPoint** cp) override {
        if (cp == nullptr) return E_POINTER;
        *cp = nullptr;
        if (riid != opc::IID_IOPCShutdown) return CONNECT_E_NOCONNECTION;
        *cp = &point_;
        point_.AddRef();
        return S_OK;
    }

private:
    std::atomic<ULONG> refs_{0};
    std::shared_ptr<Facade> facade_;
    std::wstring remote_;
    std::wstring client_name_;
    LCID lcid_ = LOCALE_SYSTEM_DEFAULT;
    std::shared_ptr<SessionCore> core_;
    ShutdownPoint point_;
};

class Factory : public IClassFactory {
public:
    Factory(std::shared_ptr<Facade> facade, const std::wstring& remote)
        : facade_(std::move(facade)), remote_(remote) {}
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
    STDMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        *ppv = nullptr;
        if (outer != nullptr) return CLASS_E_NOAGGREGATION;
        ComPtr<FacadeServer> s(new FacadeServer(facade_, remote_));
        const HRESULT hr = s->open();
        if (FAILED(hr)) return hr;
        return s->QueryInterface(riid, ppv);
    }
    STDMETHODIMP LockServer(BOOL lock) override {
        if (lock) {
            CoAddRefServerProcess();
        } else {
            CoReleaseServerProcess();
        }
        return S_OK;
    }

private:
    std::atomic<ULONG> refs_{0};
    std::shared_ptr<Facade> facade_;
    std::wstring remote_;
};

}  // namespace

// ------------------------------------------------------------ facade

std::shared_ptr<Facade> Facade::create(std::uint32_t call_timeout_ms) {
    return std::shared_ptr<Facade>(new Facade(call_timeout_ms));
}

Facade::Facade(std::uint32_t call_timeout_ms) : call_timeout_ms_(call_timeout_ms) {}

Facade::~Facade() { detach(); }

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
    ComPtr<Factory> f(new Factory(shared_from_this(), remote_server));
    *out = f.Detach();
    return S_OK;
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
    std::lock_guard<std::mutex> lock(mutex_);
    up_ = up;
    // Link loss and the rebuilding of sessions are WP-2.8 (REL-002, TUN-006).
}

}  // namespace facade
}  // namespace spancom
