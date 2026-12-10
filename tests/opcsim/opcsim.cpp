// SpanCOM test simulation server (WP-2.1). Test equipment, never shipped.
//
// Built twice: as an out-of-process server (spancom_opcsim.exe, below), and,
// with SPANCOM_OPCSIM_INPROC, as a 32-bit in-process server DLL
// (spancom_opcsim32.dll, WP-2.10) with its own class identifier and ProgID
// (opcsim_ids.h), registered for the current user by DllRegisterServer.
//
// An out-of-process COM server implementing the OPC DA 2.05a custom
// interface for a small address space. Registered for the current user only
// (HKEY_CURRENT_USER\Software\Classes), so no administrator rights are
// needed:
//     spancom-opcsim -regserver      register for the current user
//     spancom-opcsim -unregserver    remove the registration
// COM starts it with -Embedding. It ends when its last object is released.
//
// Address space (item IDs):
//   Static.Int4, Static.R8, Static.String, Static.Bool    read-only constants
//   Writable.Int4, Writable.R8, Writable.String           read and write
//   Ramp.Int4                                             +1 every 100 ms
//   Hang.Read             a read of it blocks until Control.ReleaseHang is
//                         written (from any client), or for 60 s at most
//   Control.ReleaseHang   write anything: releases one blocked read
//   Control.Shutdown      write anything: the server sends IOPCShutdown
//   Tick.Int4             each read gives the next number (1, 2, 3, ...), for
//                         the whole server object: a subscription with
//                         several handles on it shows any gap or reordering
//                         (TC-409)
//   Control.WriteCount    read: how many writes this server object has
//                         carried out on its other items (TC-209, TC-210)
//   Shared.Int4           read and write; one value for the whole process
//                         (every other item is per server object), so a
//                         second client can see a write (review C-01 tests)
//   Control.RefuseAddGroup  write N: the N-th AddGroup from then on (any
//                         client of this process) fails with E_FAIL; for
//                         the rebuild tests of review C-03, M-01, M-02;
//                         also read once at start from the registry:
//                         HKCU, key Software/SpanCOM/TestSim (backslashes),
//                         value RefuseAddGroup (DWORD)
//   Burst.Int4, Control.Burst   write N to Control.Burst (through a group):
//                         that group sends N data changes 1..N on its
//                         Burst.Int4 items, as fast as it can (TC-309);
//                         when all are sent, Burst.Int4 reads as N (so a
//                         test can see that the burst has ended)
#include <windows.h>
#include <ocidl.h>
#include <olectl.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <functional>
#include <thread>
#include <cwchar>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "opc/opc_da.h"
#include "opc/opc_error.h"
#include "opcsim_ids.h"

using Microsoft::WRL::ComPtr;
using namespace spancom::opc;

namespace {

HANDLE g_done = nullptr;     // set when the last object is gone
HANDLE g_release = nullptr;  // releases one read of Hang.Read
std::atomic<long> g_refuse_add_group{0};  // Control.RefuseAddGroup countdown
std::atomic<long> g_shared{0};             // Shared.Int4

// Every object holds the server: an out-of-process server ends with its last
// object; a DLL may be unloaded when the count is 0 (DllCanUnloadNow).
#ifdef SPANCOM_OPCSIM_INPROC
std::atomic<long> g_locks{0};
ULONG sim_addref() { return static_cast<ULONG>(++g_locks); }
ULONG sim_release() { return static_cast<ULONG>(--g_locks); }
#else
ULONG sim_addref() { return CoAddRefServerProcess(); }
ULONG sim_release() { return CoReleaseServerProcess(); }
#endif

struct ProcessRef {
    ProcessRef() { sim_addref(); }
    ~ProcessRef() {
        if (sim_release() == 0) {
            SetEvent(g_done);
        }
    }
};

FILETIME now_ft() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return ft;
}

LPWSTR co_string(const std::wstring& s) {
    LPWSTR p = static_cast<LPWSTR>(CoTaskMemAlloc((s.size() + 1) * sizeof(wchar_t)));
    if (p != nullptr) {
        std::memcpy(p, s.c_str(), (s.size() + 1) * sizeof(wchar_t));
    }
    return p;
}

template <typename T>
T* co_array(DWORD n) {
    T* p = static_cast<T*>(CoTaskMemAlloc(sizeof(T) * (n == 0 ? 1 : n)));
    if (p != nullptr) {
        std::memset(p, 0, sizeof(T) * (n == 0 ? 1 : n));
    }
    return p;
}

// ------------------------------------------------------------ address space

struct SimItem {
    VARTYPE canonical = VT_EMPTY;
    DWORD rights = OPC_READABLE;
    VARIANT value;
    FILETIME stamp = {};
    SimItem() { VariantInit(&value); }
};

class AddressSpace {
public:
    AddressSpace() {
        add(L"Static.Int4", VT_I4, false)->value.lVal = 1234;
        add(L"Static.R8", VT_R8, false)->value.dblVal = 3.25;
        SimItem* s = add(L"Static.String", VT_BSTR, false);
        s->value.bstrVal = SysAllocString(L"hello");
        add(L"Static.Bool", VT_BOOL, false)->value.boolVal = VARIANT_TRUE;
        add(L"Writable.Int4", VT_I4, true)->value.lVal = 0;
        add(L"Writable.R8", VT_R8, true)->value.dblVal = 0.0;
        SimItem* w = add(L"Writable.String", VT_BSTR, true);
        w->value.bstrVal = SysAllocString(L"");
        add(L"Ramp.Int4", VT_I4, false)->value.lVal = 0;
        add(L"Hang.Read", VT_I4, false)->value.lVal = 0;
        add(L"Control.ReleaseHang", VT_BOOL, true)->value.boolVal = VARIANT_FALSE;
        add(L"Control.Shutdown", VT_BOOL, true)->value.boolVal = VARIANT_FALSE;
        add(L"Control.RefuseAddGroup", VT_I4, true)->value.lVal = 0;
        add(L"Shared.Int4", VT_I4, true)->value.lVal = 0;
        add(L"Control.WriteCount", VT_I4, false)->value.lVal = 0;
        add(L"Tick.Int4", VT_I4, false)->value.lVal = 0;
        add(L"Burst.Int4", VT_I4, false)->value.lVal = 0;
        add(L"Control.Burst", VT_I4, true)->value.lVal = 0;
        start_ = GetTickCount64();
    }
    ~AddressSpace() {
        for (auto& kv : items_) {
            VariantClear(&kv.second->value);
        }
    }
    bool exists(const std::wstring& id) const { return items_.count(id) != 0; }
    std::vector<std::wstring> ids() const {
        std::vector<std::wstring> out;
        for (const auto& kv : items_) out.push_back(kv.first);
        return out;
    }
    VARTYPE canonical(const std::wstring& id) const { return items_.at(id)->canonical; }
    DWORD rights(const std::wstring& id) const { return items_.at(id)->rights; }

    // Sets an item's value from inside the server (the end of a burst).
    void set_int(const std::wstring& id, LONG value) {
        std::lock_guard<std::mutex> lock(mutex_);
        SimItem& it = *items_.at(id);
        VariantClear(&it.value);
        it.value.vt = VT_I4;
        it.value.lVal = value;
        it.stamp = now_ft();
    }

    // Called (without a lock) when Control.Shutdown is written.
    void set_shutdown_hook(std::function<void()> hook) {
        std::lock_guard<std::mutex> lock(mutex_);
        shutdown_hook_ = std::move(hook);
    }

    // The current value, converted to vt (VT_EMPTY: canonical).
    HRESULT read(const std::wstring& id, VARTYPE vt, VARIANT* out, FILETIME* stamp) {
        if (id == L"Hang.Read") {
            WaitForSingleObject(g_release, 60000);  // the hang on command
        }
        std::lock_guard<std::mutex> lock(mutex_);
        SimItem& it = *items_.at(id);
        if (id == L"Shared.Int4") it.value.lVal = g_shared;
        if (id == L"Control.WriteCount") it.value.lVal = writes_;
        if (id == L"Tick.Int4") {
            it.value.lVal = ++ticks_;
            it.stamp = now_ft();
        }
        if (id == L"Ramp.Int4") {
            it.value.lVal = static_cast<LONG>((GetTickCount64() - start_) / 100);
            it.stamp = now_ft();
        }
        *stamp = it.stamp;
        VariantInit(out);
        return VariantChangeType(out, &it.value, 0, vt == VT_EMPTY ? it.canonical : vt);
    }

    HRESULT write(const std::wstring& id, const VARIANT& v) {
        if (id == L"Control.ReleaseHang") {
            SetEvent(g_release);
            return S_OK;
        }
        if (id == L"Control.RefuseAddGroup") {
            VARIANT n;
            VariantInit(&n);
            if (FAILED(VariantChangeType(&n, &v, 0, VT_I4))) return OPC_E_BADTYPE;
            g_refuse_add_group = n.lVal;
            return S_OK;
        }
        if (id == L"Control.Shutdown") {
            std::function<void()> hook;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                hook = shutdown_hook_;
            }
            if (hook) hook();
            return S_OK;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        SimItem& it = *items_.at(id);
        if ((it.rights & OPC_WRITEABLE) == 0) {
            return OPC_E_BADRIGHTS;
        }
        VARIANT converted;
        VariantInit(&converted);
        if (FAILED(VariantChangeType(&converted, &v, 0, it.canonical))) {
            return OPC_E_BADTYPE;
        }
        VariantClear(&it.value);
        it.value = converted;
        it.stamp = now_ft();
        if (id == L"Shared.Int4") g_shared = it.value.lVal;
        ++writes_;
        return S_OK;
    }

private:
    LONG writes_ = 0;  // Control.WriteCount (under mutex_)
    LONG ticks_ = 0;   // Tick.Int4 (under mutex_)
    SimItem* add(const wchar_t* id, VARTYPE vt, bool writable) {
        std::unique_ptr<SimItem> it(new SimItem);
        it->canonical = vt;
        it->value.vt = vt;
        it->rights = OPC_READABLE | (writable ? OPC_WRITEABLE : 0);
        it->stamp = now_ft();
        SimItem* raw = it.get();
        items_[id] = std::move(it);
        return raw;
    }
    std::mutex mutex_;
    std::map<std::wstring, std::unique_ptr<SimItem>> items_;
    ULONGLONG start_ = 0;
    std::function<void()> shutdown_hook_;
};

// ------------------------------------------------------------ connection point

// One connection point with at most one sink, part of its owner object: its
// reference count is the owner's.
template <typename Sink>
class SinkPoint : public IConnectionPoint {
public:
    SinkPoint(IUnknown* owner, IConnectionPointContainer* container)
        : owner_(owner), container_(container) {}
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
        *iid = __uuidof(Sink);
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
        ComPtr<Sink> sink;
        if (FAILED(unk->QueryInterface(__uuidof(Sink), reinterpret_cast<void**>(sink.GetAddressOf())))) {
            return CONNECT_E_CANNOTCONNECT;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        if (sink_) return CONNECT_E_ADVISELIMIT;
        sink_ = sink;
        *cookie = 1;
        return S_OK;
    }
    STDMETHODIMP Unadvise(DWORD cookie) override {
        ComPtr<Sink> old;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (cookie != 1 || !sink_) return CONNECT_E_NOCONNECTION;
            old.Swap(sink_);
        }
        return S_OK;  // the sink is released here, outside the lock
    }
    STDMETHODIMP EnumConnections(IEnumConnections**) override { return E_NOTIMPL; }

    ComPtr<Sink> sink() {
        std::lock_guard<std::mutex> lock(mutex_);
        return sink_;
    }
    void drop() {
        ComPtr<Sink> old;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            old.Swap(sink_);
        }
    }

private:
    IUnknown* owner_;                         // not owned: the point is part of it
    IConnectionPointContainer* container_;    // not owned: the same object
    std::mutex mutex_;
    ComPtr<Sink> sink_;
};

// ------------------------------------------------------------ group

class SimGroup;

// A server object's groups, shared with the groups for CloneGroup and SetName
// (a group may outlive its server object).
struct GroupTable {
    std::mutex mutex;
    std::map<OPCHANDLE, ComPtr<SimGroup>> groups;
    OPCHANDLE next = 1;
    bool name_taken(const std::wstring& n, const SimGroup* except) const;
};

// The attributes of an item (6.7.4), as the item enumerator returns them.
struct ItemAttributes {
    std::wstring path;
    std::wstring id;
    BOOL active = TRUE;
    OPCHANDLE client = 0;
    OPCHANDLE server = 0;
    DWORD rights = 0;
    VARTYPE requested = VT_EMPTY;
    VARTYPE canonical = VT_EMPTY;
};

// IEnumOPCItemAttributes (4.5.8): a snapshot of the group's items.
class AttributeEnum : public IEnumOPCItemAttributes {
public:
    explicit AttributeEnum(std::vector<ItemAttributes> items) : items_(std::move(items)) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IEnumOPCItemAttributes) {
            *ppv = static_cast<IEnumOPCItemAttributes*>(this);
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
    STDMETHODIMP Next(ULONG celt, OPCITEMATTRIBUTES** out, ULONG* fetched) override {
        if (out == nullptr || fetched == nullptr) return E_INVALIDARG;
        *out = nullptr;
        *fetched = 0;
        const std::size_t left = items_.size() - pos_;
        const ULONG n = static_cast<ULONG>(celt < left ? celt : left);
        if (n > 0) {
            *out = co_array<OPCITEMATTRIBUTES>(n);
            if (*out == nullptr) return E_OUTOFMEMORY;
            for (ULONG i = 0; i < n; ++i) {
                const ItemAttributes& a = items_[pos_ + i];
                OPCITEMATTRIBUTES& o = (*out)[i];
                o.szAccessPath = co_string(a.path);
                o.szItemID = co_string(a.id);
                o.bActive = a.active;
                o.hClient = a.client;
                o.hServer = a.server;
                o.dwAccessRights = a.rights;
                o.vtRequestedDataType = a.requested == VT_EMPTY ? a.canonical : a.requested;
                o.vtCanonicalDataType = a.canonical;
                o.dwEUType = OPC_NOENUM;
                VariantInit(&o.vEUInfo);
            }
            pos_ += n;
        }
        *fetched = n;
        return n == celt ? S_OK : S_FALSE;
    }
    STDMETHODIMP Skip(ULONG celt) override {
        pos_ += celt;
        if (pos_ > items_.size()) {
            pos_ = items_.size();
            return S_FALSE;
        }
        return S_OK;
    }
    STDMETHODIMP Reset() override {
        pos_ = 0;
        return S_OK;
    }
    STDMETHODIMP Clone(IEnumOPCItemAttributes** out) override {
        if (out == nullptr) return E_INVALIDARG;
        ComPtr<AttributeEnum> c(new AttributeEnum(items_));
        c->pos_ = pos_;
        *out = c.Detach();
        return S_OK;
    }

private:
    std::atomic<ULONG> refs_{0};
    std::vector<ItemAttributes> items_;
    std::size_t pos_ = 0;
};

class SimGroup : public IOPCItemMgt,
                 public IOPCGroupStateMgt,
                 public IOPCSyncIO,
                 public IOPCAsyncIO2,
                 public IConnectionPointContainer {
public:
    SimGroup(std::shared_ptr<AddressSpace> space, const std::wstring& name, OPCHANDLE server,
             OPCHANDLE client, DWORD rate, BOOL active, DWORD lcid)
        : space_(std::move(space)), name_(name), server_handle_(server), client_handle_(client),
          rate_(rate), active_(active), lcid_(lcid),
          point_(static_cast<IOPCItemMgt*>(this), static_cast<IConnectionPointContainer*>(this)) {
        worker_ = std::thread([this] { work(); });
    }
    ~SimGroup() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
        }
        cv_.notify_all();
        worker_.join();
        for (auto& kv : last_sent_) VariantClear(&kv.second);
        point_.drop();
    }

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        *ppv = nullptr;
        if (riid == IID_IUnknown || riid == IID_IOPCItemMgt) {
            *ppv = static_cast<IOPCItemMgt*>(this);
        } else if (riid == IID_IOPCGroupStateMgt) {
            *ppv = static_cast<IOPCGroupStateMgt*>(this);
        } else if (riid == IID_IOPCSyncIO) {
            *ppv = static_cast<IOPCSyncIO*>(this);
        } else if (riid == IID_IOPCAsyncIO2) {
            *ppv = static_cast<IOPCAsyncIO2*>(this);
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

    const std::wstring& name() const { return name_; }
    void set_table(std::weak_ptr<GroupTable> t) { table_ = std::move(t); }

    // IOPCItemMgt
    STDMETHODIMP AddItems(DWORD n, OPCITEMDEF* defs, OPCITEMRESULT** results,
                          HRESULT** errors) override {
        if (n == 0) return E_INVALIDARG;
        if (defs == nullptr || results == nullptr || errors == nullptr) return E_INVALIDARG;
        *results = co_array<OPCITEMRESULT>(n);
        *errors = co_array<HRESULT>(n);
        if (*results == nullptr || *errors == nullptr) return E_OUTOFMEMORY;
        bool all_ok = true;
        std::lock_guard<std::mutex> lock(mutex_);
        for (DWORD i = 0; i < n; ++i) {
            const std::wstring id = defs[i].szItemID ? defs[i].szItemID : L"";
            HRESULT e = S_OK;
            if (id.empty()) {
                e = OPC_E_INVALIDITEMID;
            } else if (!space_->exists(id)) {
                e = OPC_E_UNKNOWNITEMID;
            } else if (defs[i].vtRequestedDataType != VT_EMPTY) {
                VARIANT probe;
                FILETIME ft;
                if (FAILED(space_->read(id, defs[i].vtRequestedDataType, &probe, &ft))) {
                    e = OPC_E_BADTYPE;
                }
                VariantClear(&probe);
            }
            (*errors)[i] = e;
            if (FAILED(e)) {
                all_ok = false;
                continue;
            }
            Item it;
            it.id = id;
            it.path = defs[i].szAccessPath ? defs[i].szAccessPath : L"";
            it.client = defs[i].hClient;
            it.active = defs[i].bActive;
            it.requested = defs[i].vtRequestedDataType;
            const OPCHANDLE h = next_item_++;
            it.server = h;
            items_[h] = it;
            (*results)[i].hServer = h;
            (*results)[i].vtCanonicalDataType = space_->canonical(id);
            (*results)[i].dwAccessRights = space_->rights(id);
        }
        return all_ok ? S_OK : S_FALSE;
    }
    // 4.5.2.2: the checks of AddItems; the group is not changed.
    STDMETHODIMP ValidateItems(DWORD n, OPCITEMDEF* defs, BOOL, OPCITEMRESULT** results,
                               HRESULT** errors) override {
        if (n == 0 || defs == nullptr || results == nullptr || errors == nullptr) return E_INVALIDARG;
        *results = co_array<OPCITEMRESULT>(n);
        *errors = co_array<HRESULT>(n);
        if (*results == nullptr || *errors == nullptr) return E_OUTOFMEMORY;
        bool all_ok = true;
        for (DWORD i = 0; i < n; ++i) {
            const HRESULT e = check(defs[i]);
            (*errors)[i] = e;
            if (FAILED(e)) {
                all_ok = false;
                continue;
            }
            (*results)[i].vtCanonicalDataType = space_->canonical(defs[i].szItemID);
            (*results)[i].dwAccessRights = space_->rights(defs[i].szItemID);
        }
        return all_ok ? S_OK : S_FALSE;
    }
    // The per-item checks of AddItems and ValidateItems (4.5.2.1, 4.5.2.2).
    HRESULT check(const OPCITEMDEF& d) {
        const std::wstring id = d.szItemID ? d.szItemID : L"";
        if (id.empty()) return OPC_E_INVALIDITEMID;
        if (!space_->exists(id)) return OPC_E_UNKNOWNITEMID;
        if (d.vtRequestedDataType != VT_EMPTY) {
            VARIANT probe;
            VariantInit(&probe);
            FILETIME ft;
            const HRESULT hr = id == L"Hang.Read" ? S_OK
                                                  : space_->read(id, d.vtRequestedDataType, &probe, &ft);
            VariantClear(&probe);
            if (FAILED(hr)) return OPC_E_BADTYPE;
        }
        return S_OK;
    }
    STDMETHODIMP RemoveItems(DWORD n, OPCHANDLE* h, HRESULT** errors) override {
        if (n == 0 || h == nullptr || errors == nullptr) return E_INVALIDARG;
        *errors = co_array<HRESULT>(n);
        if (*errors == nullptr) return E_OUTOFMEMORY;
        bool all_ok = true;
        std::lock_guard<std::mutex> lock(mutex_);
        for (DWORD i = 0; i < n; ++i) {
            if (items_.erase(h[i]) == 0) {
                (*errors)[i] = OPC_E_INVALIDHANDLE;
                all_ok = false;
            }
        }
        return all_ok ? S_OK : S_FALSE;
    }
    STDMETHODIMP SetActiveState(DWORD n, OPCHANDLE* h, BOOL active, HRESULT** errors) override {
        return for_each(n, h, errors, [active](Item& it, DWORD) { it.active = active; });
    }
    STDMETHODIMP SetClientHandles(DWORD n, OPCHANDLE* h, OPCHANDLE* client,
                                  HRESULT** errors) override {
        if (client == nullptr) return E_INVALIDARG;
        // By position in the request: an invalid handle before it must not
        // shift the others (found by the TC-315 equality run, WP-2.12).
        return for_each(n, h, errors, [client](Item& it, DWORD i) { it.client = client[i]; });
    }
    STDMETHODIMP SetDatatypes(DWORD n, OPCHANDLE* h, VARTYPE* types, HRESULT** errors) override {
        if (types == nullptr) return E_INVALIDARG;
        return for_each(n, h, errors, [types](Item& it, DWORD i) { it.requested = types[i]; });
    }
    // 4.5.2.7: IEnumOPCItemAttributes only; S_FALSE (and no enumerator)
    // when the group has no items.
    STDMETHODIMP CreateEnumerator(REFIID riid, LPUNKNOWN* unk) override {
        if (unk == nullptr) return E_INVALIDARG;
        *unk = nullptr;
        if (riid != IID_IEnumOPCItemAttributes) return E_INVALIDARG;
        std::vector<ItemAttributes> list;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (const auto& kv : items_) {
                ItemAttributes a;
                a.path = kv.second.path;
                a.id = kv.second.id;
                a.active = kv.second.active;
                a.client = kv.second.client;
                a.server = kv.first;
                a.rights = space_->rights(kv.second.id);
                a.requested = kv.second.requested;
                a.canonical = space_->canonical(kv.second.id);
                list.push_back(a);
            }
        }
        if (list.empty()) return S_FALSE;
        ComPtr<AttributeEnum> e(new AttributeEnum(std::move(list)));
        *unk = static_cast<IEnumOPCItemAttributes*>(e.Detach());
        return S_OK;
    }

    // IOPCGroupStateMgt
    STDMETHODIMP GetState(DWORD* rate, BOOL* active, LPWSTR* name, LONG* bias, FLOAT* deadband,
                          DWORD* lcid, OPCHANDLE* client, OPCHANDLE* server) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (rate) *rate = rate_;
        if (active) *active = active_;
        if (name) *name = co_string(name_);
        if (bias) *bias = 0;
        if (deadband) *deadband = deadband_;
        if (lcid) *lcid = lcid_;
        if (client) *client = client_handle_;
        if (server) *server = server_handle_;
        return S_OK;
    }
    STDMETHODIMP SetState(DWORD* rate, DWORD* revised, BOOL* active, LONG*, FLOAT* deadband,
                          DWORD* lcid, OPCHANDLE* client) override {
        std::lock_guard<std::mutex> lock(mutex_);
        HRESULT hr = S_OK;
        if (rate) {
            rate_ = *rate < kMinRateMs ? kMinRateMs : *rate;
            if (rate_ != *rate) hr = OPC_S_UNSUPPORTEDRATE;
        }
        if (revised) *revised = rate_;
        if (active) active_ = *active;
        if (deadband) deadband_ = *deadband;
        if (lcid) lcid_ = *lcid;
        if (client) client_handle_ = *client;
        return hr;
    }
    STDMETHODIMP SetName(LPCWSTR name) override;
    STDMETHODIMP CloneGroup(LPCWSTR name, REFIID riid, LPUNKNOWN* unk) override;
    // For CloneGroup: the settings and items (4.5.3.4), under the lock.
    void copy_into(SimGroup& out) {
        std::lock_guard<std::mutex> lock(mutex_);
        out.deadband_ = deadband_;
        out.items_ = items_;
        out.next_item_ = next_item_;
    }
    DWORD rate() {
        std::lock_guard<std::mutex> lock(mutex_);
        return rate_;
    }
    OPCHANDLE client_group() {
        std::lock_guard<std::mutex> lock(mutex_);
        return client_handle_;
    }
    DWORD lcid() {
        std::lock_guard<std::mutex> lock(mutex_);
        return lcid_;
    }

    // IOPCSyncIO
    STDMETHODIMP Read(OPCDATASOURCE source, DWORD n, OPCHANDLE* h, OPCITEMSTATE** values,
                      HRESULT** errors) override {
        if (n == 0 || h == nullptr || values == nullptr || errors == nullptr) return E_INVALIDARG;
        if (source != OPC_DS_CACHE && source != OPC_DS_DEVICE) return E_INVALIDARG;
        *values = co_array<OPCITEMSTATE>(n);
        *errors = co_array<HRESULT>(n);
        if (*values == nullptr || *errors == nullptr) return E_OUTOFMEMORY;
        bool all_ok = true;
        std::lock_guard<std::mutex> lock(mutex_);
        for (DWORD i = 0; i < n; ++i) {
            OPCITEMSTATE& st = (*values)[i];
            VariantInit(&st.vDataValue);
            auto it = items_.find(h[i]);
            if (it == items_.end()) {
                (*errors)[i] = OPC_E_INVALIDHANDLE;
                all_ok = false;
                continue;
            }
            st.hClient = it->second.client;
            const HRESULT e =
                space_->read(it->second.id, it->second.requested, &st.vDataValue, &st.ftTimeStamp);
            if (FAILED(e)) {
                (*errors)[i] = OPC_E_BADTYPE;
                st.wQuality = OPC_QUALITY_BAD;
                all_ok = false;
                continue;
            }
            st.wQuality = OPC_QUALITY_GOOD;
        }
        return all_ok ? S_OK : S_FALSE;
    }
    STDMETHODIMP Write(DWORD n, OPCHANDLE* h, VARIANT* v, HRESULT** errors) override {
        if (n == 0 || h == nullptr || v == nullptr || errors == nullptr) return E_INVALIDARG;
        *errors = co_array<HRESULT>(n);
        if (*errors == nullptr) return E_OUTOFMEMORY;
        bool all_ok = true;
        LONG burst = 0;
        std::vector<OPCHANDLE> burst_clients;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (DWORD i = 0; i < n; ++i) {
                auto it = items_.find(h[i]);
                const HRESULT e =
                    it == items_.end() ? OPC_E_INVALIDHANDLE : space_->write(it->second.id, v[i]);
                (*errors)[i] = e;
                if (FAILED(e)) all_ok = false;
                if (SUCCEEDED(e) && it->second.id == L"Control.Burst") {
                    VARIANT c;
                    VariantInit(&c);
                    if (SUCCEEDED(VariantChangeType(&c, &v[i], 0, VT_I4))) burst = c.lVal;
                }
            }
            if (burst > 0) {
                for (const auto& kv : items_) {
                    if (kv.second.id == L"Burst.Int4") burst_clients.push_back(kv.second.client);
                }
            }
        }
        if (burst > 0 && !burst_clients.empty()) {
            const OPCHANDLE group = client_handle_;
            std::shared_ptr<AddressSpace> space = space_;
            post([burst, burst_clients, group, space](IOPCDataCallback* cb) {
                if (cb == nullptr) return;
                const DWORD k = static_cast<DWORD>(burst_clients.size());
                std::vector<OPCHANDLE> clients = burst_clients;
                std::vector<VARIANT> values(k);
                std::vector<WORD> qualities(k, OPC_QUALITY_GOOD);
                std::vector<FILETIME> stamps(k);
                std::vector<HRESULT> errs(k, S_OK);
                for (LONG i = 1; i <= burst; ++i) {
                    const FILETIME ft = now_ft();
                    for (DWORD j = 0; j < k; ++j) {
                        VariantInit(&values[j]);
                        values[j].vt = VT_I4;
                        values[j].lVal = i;
                        stamps[j] = ft;
                    }
                    cb->OnDataChange(0, group, S_OK, S_OK, k, clients.data(), values.data(),
                                     qualities.data(), stamps.data(), errs.data());
                }
                space->set_int(L"Burst.Int4", burst);  // the burst has ended
            });
        }
        return all_ok ? S_OK : S_FALSE;
    }

    // IConnectionPointContainer (4.5.7): IOPCDataCallback only.
    STDMETHODIMP EnumConnectionPoints(IEnumConnectionPoints**) override { return E_NOTIMPL; }
    STDMETHODIMP FindConnectionPoint(REFIID riid, IConnectionPoint** cp) override {
        if (cp == nullptr) return E_POINTER;
        *cp = nullptr;
        if (riid != IID_IOPCDataCallback) return CONNECT_E_NOCONNECTION;
        *cp = &point_;
        point_.AddRef();
        return S_OK;
    }

    // IOPCAsyncIO2 (4.5.6). Results arrive through the callback, from the
    // group's worker thread.
    STDMETHODIMP Read(DWORD n, OPCHANDLE* h, DWORD transid, DWORD* cancel,
                      HRESULT** errors) override {
        if (n == 0 || h == nullptr || cancel == nullptr || errors == nullptr) return E_INVALIDARG;
        if (!point_.sink()) return CONNECT_E_NOCONNECTION;
        std::vector<Item> found;
        const HRESULT hr = collect(n, h, errors, &found);
        if (FAILED(hr)) return hr;
        if (found.empty()) return S_FALSE;
        *cancel = ++next_cancel_;
        post([this, transid, found](IOPCDataCallback* cb) { send_values(cb, transid, found, true); });
        return hr;
    }
    STDMETHODIMP Write(DWORD n, OPCHANDLE* h, VARIANT* v, DWORD transid, DWORD* cancel,
                       HRESULT** errors) override {
        if (n == 0 || h == nullptr || v == nullptr || cancel == nullptr || errors == nullptr) {
            return E_INVALIDARG;
        }
        if (!point_.sink()) return CONNECT_E_NOCONNECTION;
        std::vector<Item> found;
        const HRESULT hr = collect(n, h, errors, &found);
        if (FAILED(hr)) return hr;
        std::vector<VARIANT> values;
        for (DWORD i = 0; i < n; ++i) {
            if (SUCCEEDED((*errors)[i])) {
                VARIANT c;
                VariantInit(&c);
                if (FAILED(VariantCopy(&c, &v[i]))) VariantInit(&c);
                values.push_back(c);
            }
        }
        if (found.empty()) return S_FALSE;
        *cancel = ++next_cancel_;
        const OPCHANDLE group = client_handle_;
        std::shared_ptr<AddressSpace> space = space_;
        post([transid, found, values, group, space](IOPCDataCallback* cb) mutable {
            std::vector<OPCHANDLE> clients;
            std::vector<HRESULT> results;
            bool all_ok = true;
            for (std::size_t i = 0; i < found.size(); ++i) {
                clients.push_back(found[i].client);
                results.push_back(space->write(found[i].id, values[i]));
                if (FAILED(results.back())) all_ok = false;
                VariantClear(&values[i]);
            }
            if (cb != nullptr) {
                cb->OnWriteComplete(transid, group, all_ok ? S_OK : S_FALSE,
                                    static_cast<DWORD>(clients.size()), clients.data(),
                                    results.data());
            }
        });
        return hr;
    }
    STDMETHODIMP Refresh2(OPCDATASOURCE source, DWORD transid, DWORD* cancel) override {
        if (cancel == nullptr) return E_INVALIDARG;
        if (source != OPC_DS_CACHE && source != OPC_DS_DEVICE) return E_INVALIDARG;
        if (!point_.sink()) return CONNECT_E_NOCONNECTION;
        std::vector<Item> active;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!active_) return E_FAIL;  // 4.5.6.3: an inactive group
            for (const auto& kv : items_) {
                if (kv.second.active && kv.second.id != L"Hang.Read") active.push_back(kv.second);
            }
        }
        if (active.empty()) return E_FAIL;  // 4.5.6.3: no active item
        *cancel = ++next_cancel_;
        post([this, transid, active](IOPCDataCallback* cb) { send_values(cb, transid, active, false); });
        return S_OK;
    }
    STDMETHODIMP Cancel2(DWORD) override { return E_FAIL; }  // always too late here
    STDMETHODIMP SetEnable(BOOL enable) override {
        std::lock_guard<std::mutex> lock(mutex_);
        enabled_ = enable;
        return S_OK;
    }
    STDMETHODIMP GetEnable(BOOL* enable) override {
        if (enable == nullptr) return E_INVALIDARG;
        std::lock_guard<std::mutex> lock(mutex_);
        *enable = enabled_;
        return S_OK;
    }

private:
    static const DWORD kMinRateMs = 100;
    struct Item {
        std::wstring id;
        std::wstring path;
        OPCHANDLE server = 0;
        OPCHANDLE client = 0;
        BOOL active = TRUE;
        VARTYPE requested = VT_EMPTY;
    };
    template <typename F>
    HRESULT for_each(DWORD n, OPCHANDLE* h, HRESULT** errors, F f) {
        if (n == 0 || h == nullptr || errors == nullptr) return E_INVALIDARG;
        *errors = co_array<HRESULT>(n);
        if (*errors == nullptr) return E_OUTOFMEMORY;
        bool all_ok = true;
        std::lock_guard<std::mutex> lock(mutex_);
        for (DWORD i = 0; i < n; ++i) {
            auto it = items_.find(h[i]);
            if (it == items_.end()) {
                (*errors)[i] = OPC_E_INVALIDHANDLE;
                all_ok = false;
            } else {
                f(it->second, i);
            }
        }
        return all_ok ? S_OK : S_FALSE;
    }

    // Valid handles into items; per-item errors as for the other methods.
    HRESULT collect(DWORD n, OPCHANDLE* h, HRESULT** errors, std::vector<Item>* found) {
        *errors = co_array<HRESULT>(n);
        if (*errors == nullptr) return E_OUTOFMEMORY;
        bool all_ok = true;
        std::lock_guard<std::mutex> lock(mutex_);
        for (DWORD i = 0; i < n; ++i) {
            auto it = items_.find(h[i]);
            if (it == items_.end()) {
                (*errors)[i] = OPC_E_INVALIDHANDLE;
                all_ok = false;
            } else {
                found->push_back(it->second);
            }
        }
        return all_ok ? S_OK : S_FALSE;
    }

    // OnReadComplete (read) or OnDataChange (refresh, subscription) with
    // the current values of items.
    void send_values(IOPCDataCallback* cb, DWORD transid, const std::vector<Item>& list,
                     bool read) {
        if (cb == nullptr || list.empty()) return;
        const DWORD n = static_cast<DWORD>(list.size());
        std::vector<OPCHANDLE> clients(n);
        std::vector<VARIANT> values(n);
        std::vector<WORD> qualities(n);
        std::vector<FILETIME> stamps(n);
        std::vector<HRESULT> errors(n);
        bool all_ok = true;
        for (DWORD i = 0; i < n; ++i) {
            clients[i] = list[i].client;
            errors[i] = space_->read(list[i].id, list[i].requested, &values[i], &stamps[i]);
            qualities[i] = SUCCEEDED(errors[i]) ? OPC_QUALITY_GOOD : OPC_QUALITY_BAD;
            if (FAILED(errors[i])) all_ok = false;
        }
        const HRESULT master = all_ok ? S_OK : S_FALSE;
        if (read) {
            cb->OnReadComplete(transid, client_handle_, master, master, n, clients.data(),
                               values.data(), qualities.data(), stamps.data(), errors.data());
        } else {
            cb->OnDataChange(transid, client_handle_, master, master, n, clients.data(),
                             values.data(), qualities.data(), stamps.data(), errors.data());
        }
        for (VARIANT& v : values) VariantClear(&v);
    }

    void post(std::function<void(IOPCDataCallback*)> job) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            jobs_.push_back(std::move(job));
        }
        cv_.notify_all();
    }

    // The group's worker: queued callbacks, and the subscription at the
    // update rate (4.3.3): active items of an active group whose value or
    // quality changed since the last callback. Callbacks are made without
    // the group lock.
    void work() {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ULONGLONG next_update = GetTickCount64();
        for (;;) {
            std::deque<std::function<void(IOPCDataCallback*)>> jobs;
            std::vector<Item> active;
            bool update = false;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                const ULONGLONG now = GetTickCount64();
                const DWORD wait = next_update > now ? static_cast<DWORD>(next_update - now) : 0;
                cv_.wait_for(lock, std::chrono::milliseconds(wait),
                             [this] { return stop_ || !jobs_.empty(); });
                if (stop_) break;
                jobs.swap(jobs_);
                if (GetTickCount64() >= next_update) {
                    next_update = GetTickCount64() + rate_;
                    update = active_ && enabled_;
                    if (update) {
                        for (const auto& kv : items_) {
                            if (kv.second.active && kv.second.id != L"Hang.Read") {
                                Item it = kv.second;
                                it.server = kv.first;
                                active.push_back(it);
                            }
                        }
                    }
                }
            }
            ComPtr<IOPCDataCallback> cb = point_.sink();
            for (auto& job : jobs) job(cb.Get());
            if (update && cb) {
                subscription_cycle(cb.Get(), active);
            }
        }
        if (SUCCEEDED(com)) CoUninitialize();
    }

    void subscription_cycle(IOPCDataCallback* cb, const std::vector<Item>& active) {
        std::vector<Item> changed;
        for (const Item& it : active) {
            if (it.id == L"Tick.Int4") {
                // Always a change; read once only, when sent (each read gives
                // the next number).
                changed.push_back(it);
                continue;
            }
            VARIANT v;
            FILETIME ft;
            if (FAILED(space_->read(it.id, it.requested, &v, &ft))) continue;
            auto last = last_sent_.find(it.server);
            bool differs = last == last_sent_.end();
            if (!differs) {
                differs = VarCmp(&v, &last->second, LOCALE_USER_DEFAULT, 0) != VARCMP_EQ;
                VariantClear(&last->second);
                last->second = v;
            } else {
                last_sent_[it.server] = v;
            }
            if (differs) changed.push_back(it);
        }
        send_values(cb, 0, changed, false);  // transaction 0: a change (4.6.1.1)
    }

    ProcessRef process_;
    std::atomic<ULONG> refs_{0};
    std::shared_ptr<AddressSpace> space_;
    std::mutex mutex_;
    std::condition_variable cv_;
    bool stop_ = false;
    BOOL enabled_ = TRUE;
    std::deque<std::function<void(IOPCDataCallback*)>> jobs_;
    std::map<OPCHANDLE, VARIANT> last_sent_;  // worker thread only
    std::atomic<DWORD> next_cancel_{0};
    std::thread worker_;
    std::wstring name_;
    OPCHANDLE server_handle_;
    OPCHANDLE client_handle_;
    DWORD rate_;
    BOOL active_;
    DWORD lcid_;
    FLOAT deadband_ = 0.0f;
    std::map<OPCHANDLE, Item> items_;
    OPCHANDLE next_item_ = 1;
    SinkPoint<IOPCDataCallback> point_;
    std::weak_ptr<GroupTable> table_;
};

bool GroupTable::name_taken(const std::wstring& n, const SimGroup* except) const {
    for (const auto& kv : groups) {
        if (kv.second.Get() != except && kv.second->name() == n) return true;
    }
    return false;
}

// 4.5.3.6: unique among the client's groups.
STDMETHODIMP SimGroup::SetName(LPCWSTR name) {
    if (name == nullptr || *name == 0) return E_INVALIDARG;
    std::shared_ptr<GroupTable> t = table_.lock();
    if (!t) return E_FAIL;
    std::lock_guard<std::mutex> lock(t->mutex);
    if (t->name_taken(name, this)) return OPC_E_DUPLICATENAME;
    name_ = name;
    return S_OK;
}

// 4.5.3.4: a private copy with a unique name (generated when none is given),
// the same settings and items, inactive, and no sink.
STDMETHODIMP SimGroup::CloneGroup(LPCWSTR name, REFIID riid, LPUNKNOWN* unk) {
    if (unk == nullptr) return E_INVALIDARG;
    *unk = nullptr;
    std::shared_ptr<GroupTable> t = table_.lock();
    if (!t) return E_FAIL;
    std::lock_guard<std::mutex> lock(t->mutex);
    std::wstring n = name != nullptr ? name : L"";
    if (n.empty()) {
        do {
            n = L"group-" + std::to_wstring(t->next++);
        } while (t->name_taken(n, nullptr));
    }
    if (t->name_taken(n, nullptr)) return OPC_E_DUPLICATENAME;
    const OPCHANDLE h = t->next++;
    ComPtr<SimGroup> g(new SimGroup(space_, n, h, client_group(), rate(), FALSE, lcid()));
    copy_into(*g.Get());
    g->set_table(table_);
    const HRESULT q = g->QueryInterface(riid, reinterpret_cast<void**>(unk));
    if (FAILED(q)) return E_NOINTERFACE;
    t->groups[h] = g;
    return S_OK;
}

// ------------------------------------------------------------ string enumerator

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
    STDMETHODIMP Next(ULONG celt, LPOLESTR* out, ULONG* fetched) override {
        if (out == nullptr) return E_POINTER;
        ULONG n = 0;
        while (n < celt && pos_ < items_.size()) out[n++] = co_string(items_[pos_++]);
        if (fetched != nullptr) *fetched = n;
        return n == celt ? S_OK : S_FALSE;
    }
    STDMETHODIMP Skip(ULONG celt) override {
        pos_ += celt;
        if (pos_ > items_.size()) {
            pos_ = items_.size();
            return S_FALSE;
        }
        return S_OK;
    }
    STDMETHODIMP Reset() override {
        pos_ = 0;
        return S_OK;
    }
    STDMETHODIMP Clone(IEnumString** out) override {
        if (out == nullptr) return E_POINTER;
        ComPtr<StringEnum> c(new StringEnum(items_));
        c->pos_ = pos_;
        *out = c.Detach();
        return S_OK;
    }

private:
    std::atomic<ULONG> refs_{0};
    std::vector<std::wstring> items_;
    std::size_t pos_ = 0;
};

// ------------------------------------------------------------ object enumerator

class UnknownEnum : public IEnumUnknown {
public:
    explicit UnknownEnum(std::vector<ComPtr<IUnknown>> items) : items_(std::move(items)) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IEnumUnknown) {
            *ppv = static_cast<IEnumUnknown*>(this);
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
    STDMETHODIMP Next(ULONG celt, IUnknown** out, ULONG* fetched) override {
        if (out == nullptr) return E_POINTER;
        ULONG n = 0;
        while (n < celt && pos_ < items_.size()) {
            out[n] = items_[pos_++].Get();
            out[n]->AddRef();
            ++n;
        }
        if (fetched != nullptr) *fetched = n;
        return n == celt ? S_OK : S_FALSE;
    }
    STDMETHODIMP Skip(ULONG celt) override {
        pos_ += celt;
        if (pos_ > items_.size()) {
            pos_ = items_.size();
            return S_FALSE;
        }
        return S_OK;
    }
    STDMETHODIMP Reset() override {
        pos_ = 0;
        return S_OK;
    }
    STDMETHODIMP Clone(IEnumUnknown** out) override {
        if (out == nullptr) return E_POINTER;
        ComPtr<UnknownEnum> c(new UnknownEnum(items_));
        c->pos_ = pos_;
        *out = c.Detach();
        return S_OK;
    }

private:
    std::atomic<ULONG> refs_{0};
    std::vector<ComPtr<IUnknown>> items_;
    std::size_t pos_ = 0;
};

// '*' any run, '?' any one character; empty: everything.
bool matches(const wchar_t* filter, const wchar_t* s) {
    if (filter == nullptr || *filter == 0) return true;
    if (*filter == L'*') {
        for (const wchar_t* p = s;; ++p) {
            if (matches(filter + 1, p)) return true;
            if (*p == 0) return false;
        }
    }
    if (*s == 0) return false;
    if (*filter == L'?' || *filter == *s) return matches(filter + 1, s + 1);
    return false;
}

// ------------------------------------------------------------ server

class SimServer : public IOPCServer,
                  public IOPCCommon,
                  public IConnectionPointContainer,
                  public IOPCBrowseServerAddressSpace,
                  public IOPCItemProperties {
public:
    SimServer()
        : space_(std::make_shared<AddressSpace>()),
          start_(now_ft()),
          point_(static_cast<IOPCServer*>(this), static_cast<IConnectionPointContainer*>(this)) {
        // Control.Shutdown: tell the client through IOPCShutdown (4.6.2),
        // from a thread of its own, as a server shutting down would.
        SinkPoint<IOPCShutdown>* point = &point_;
        space_->set_shutdown_hook([point] {
            ComPtr<IOPCShutdown> sink = point->sink();
            if (!sink) return;
            sim_addref();
            std::thread([sink]() mutable {
                const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                wchar_t reason[] = L"test shutdown requested";
                if (SUCCEEDED(com)) sink->ShutdownRequest(reason);
                sink.Reset();
                if (SUCCEEDED(com)) CoUninitialize();
                if (sim_release() == 0) SetEvent(g_done);
            }).detach();
        });
    }
    ~SimServer() {
        space_->set_shutdown_hook(std::function<void()>());  // groups may outlive the server
        point_.drop();
    }

    // IConnectionPointContainer (4.4.5): IOPCShutdown only.
    STDMETHODIMP EnumConnectionPoints(IEnumConnectionPoints**) override { return E_NOTIMPL; }
    STDMETHODIMP FindConnectionPoint(REFIID riid, IConnectionPoint** cp) override {
        if (cp == nullptr) return E_POINTER;
        *cp = nullptr;
        if (riid != IID_IOPCShutdown) return CONNECT_E_NOCONNECTION;
        *cp = &point_;
        point_.AddRef();
        return S_OK;
    }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        *ppv = nullptr;
        if (riid == IID_IUnknown || riid == IID_IOPCServer) {
            *ppv = static_cast<IOPCServer*>(this);
        } else if (riid == IID_IOPCCommon) {
            *ppv = static_cast<IOPCCommon*>(this);
        } else if (riid == IID_IConnectionPointContainer) {
            *ppv = static_cast<IConnectionPointContainer*>(this);
        } else if (riid == IID_IOPCBrowseServerAddressSpace) {
            *ppv = static_cast<IOPCBrowseServerAddressSpace*>(this);
        } else if (riid == IID_IOPCItemProperties) {
            *ppv = static_cast<IOPCItemProperties*>(this);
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

    // IOPCBrowseServerAddressSpace (4.4.8): branches are the part before the
    // dot, leaves the part after it.
    STDMETHODIMP QueryOrganization(OPCNAMESPACETYPE* type) override {
        if (type == nullptr) return E_INVALIDARG;
        *type = OPC_NS_HIERARCHIAL;
        return S_OK;
    }
    STDMETHODIMP ChangeBrowsePosition(OPCBROWSEDIRECTION dir, LPCWSTR name) override {
        std::lock_guard<std::mutex> lock(mutex_);
        const std::wstring n = name != nullptr ? name : L"";
        switch (dir) {
        case OPC_BROWSE_UP:
            if (position_.empty()) return E_FAIL;
            position_.clear();
            return S_OK;
        case OPC_BROWSE_DOWN:
            if (!position_.empty() || !is_branch(n)) return E_INVALIDARG;
            position_ = n;
            return S_OK;
        case OPC_BROWSE_TO:
            if (n.empty()) {
                position_.clear();
                return S_OK;
            }
            if (!is_branch(n)) return E_INVALIDARG;
            position_ = n;
            return S_OK;
        default:
            return E_INVALIDARG;
        }
    }
    STDMETHODIMP BrowseOPCItemIDs(OPCBROWSETYPE type, LPCWSTR filter, VARTYPE vt, DWORD rights,
                                  LPENUMSTRING* out) override {
        if (out == nullptr) return E_INVALIDARG;
        if (type != OPC_BRANCH && type != OPC_LEAF && type != OPC_FLAT) return E_INVALIDARG;
        std::vector<std::wstring> found;
        std::lock_guard<std::mutex> lock(mutex_);
        for (const std::wstring& id : space_->ids()) {
            const std::size_t dot = id.find(L'.');
            const std::wstring branch = id.substr(0, dot);
            const std::wstring leaf = id.substr(dot + 1);
            std::wstring name;
            if (type == OPC_BRANCH) {
                if (!position_.empty()) continue;
                name = branch;
                bool seen = false;
                for (const std::wstring& f : found) seen = seen || f == name;
                if (seen) continue;
            } else {
                if (type == OPC_LEAF && branch != position_) continue;
                if (vt != VT_EMPTY && space_->canonical(id) != vt) continue;
                if (rights != 0 && (space_->rights(id) & rights) != rights) continue;
                name = type == OPC_LEAF ? leaf : id;
            }
            if (matches(filter, name.c_str())) found.push_back(name);
        }
        const bool empty = found.empty();
        ComPtr<StringEnum> e(new StringEnum(std::move(found)));
        *out = e.Detach();
        return empty ? S_FALSE : S_OK;  // 4.4.8.3: S_FALSE with an empty enumerator
    }
    STDMETHODIMP GetItemID(LPWSTR leaf, LPWSTR* id) override {
        if (leaf == nullptr || id == nullptr) return E_INVALIDARG;
        std::lock_guard<std::mutex> lock(mutex_);
        const std::wstring full = position_.empty() ? std::wstring(leaf) : position_ + L"." + leaf;
        if (!space_->exists(full)) return E_INVALIDARG;
        *id = co_string(full);
        return S_OK;
    }
    STDMETHODIMP BrowseAccessPaths(LPCWSTR, LPENUMSTRING*) override { return E_NOTIMPL; }

    // IOPCItemProperties (4.4.6; property IDs from Appendix D).
    STDMETHODIMP QueryAvailableProperties(LPWSTR id, DWORD* count, DWORD** ids, LPWSTR** desc,
                                          VARTYPE** vts) override {
        if (id == nullptr || count == nullptr || ids == nullptr || desc == nullptr || vts == nullptr) {
            return E_INVALIDARG;
        }
        const HRESULT known = item_known(id);
        if (FAILED(known)) return known;
        const DWORD n = static_cast<DWORD>(kProps.size());
        *ids = co_array<DWORD>(n);
        *desc = co_array<LPWSTR>(n);
        *vts = co_array<VARTYPE>(n);
        if (*ids == nullptr || *desc == nullptr || *vts == nullptr) return E_OUTOFMEMORY;
        for (DWORD i = 0; i < n; ++i) {
            (*ids)[i] = kProps[i].id;
            (*desc)[i] = co_string(kProps[i].description);
            (*vts)[i] = kProps[i].vt;
        }
        *count = n;
        return S_OK;
    }
    STDMETHODIMP GetItemProperties(LPWSTR id, DWORD n, DWORD* pids, VARIANT** values,
                                   HRESULT** errors) override {
        if (id == nullptr || n == 0 || pids == nullptr || values == nullptr || errors == nullptr) {
            return E_INVALIDARG;
        }
        const HRESULT known = item_known(id);
        if (FAILED(known)) return known;
        *values = co_array<VARIANT>(n);
        *errors = co_array<HRESULT>(n);
        if (*values == nullptr || *errors == nullptr) return E_OUTOFMEMORY;
        bool all_ok = true;
        for (DWORD i = 0; i < n; ++i) {
            VariantInit(&(*values)[i]);
            (*errors)[i] = property_value(id, pids[i], &(*values)[i]);
            if (FAILED((*errors)[i])) all_ok = false;
        }
        return all_ok ? S_OK : S_FALSE;
    }
    // No property of this server is an item of its own: properties 1 to 6
    // never are (4.4.6), and the others are not either.
    STDMETHODIMP LookupItemIDs(LPWSTR id, DWORD n, DWORD* pids, LPWSTR** out,
                               HRESULT** errors) override {
        if (id == nullptr || n == 0 || pids == nullptr || out == nullptr || errors == nullptr) {
            return E_INVALIDARG;
        }
        const HRESULT known = item_known(id);
        if (FAILED(known)) return known;
        *out = co_array<LPWSTR>(n);
        *errors = co_array<HRESULT>(n);
        if (*out == nullptr || *errors == nullptr) return E_OUTOFMEMORY;
        for (DWORD i = 0; i < n; ++i) (*errors)[i] = OPC_E_INVALID_PID;
        return S_FALSE;
    }

    // IOPCServer
    STDMETHODIMP AddGroup(LPCWSTR name, BOOL active, DWORD rate, OPCHANDLE client, LONG*,
                          FLOAT* deadband, DWORD lcid, OPCHANDLE* server, DWORD* revised,
                          REFIID riid, LPUNKNOWN* unk) override {
        if (server == nullptr || revised == nullptr || unk == nullptr) return E_INVALIDARG;
        *unk = nullptr;
        if (g_refuse_add_group.load() > 0 && g_refuse_add_group.fetch_sub(1) == 1) return E_FAIL;
        std::lock_guard<std::mutex> lock(table_->mutex);
        std::wstring n = name != nullptr ? name : L"";
        if (n.empty()) {
            do {
                n = L"group-" + std::to_wstring(table_->next++);
            } while (table_->name_taken(n, nullptr));
        }
        if (table_->name_taken(n, nullptr)) return OPC_E_DUPLICATENAME;
        const OPCHANDLE h = table_->next++;
        const DWORD r = rate < 100 ? 100 : rate;
        ComPtr<SimGroup> g(new SimGroup(space_, n, h, client, r, active, lcid));
        g->set_table(table_);
        if (deadband != nullptr) {
            DWORD ignored = 0;
            g->SetState(nullptr, &ignored, nullptr, nullptr, deadband, nullptr, nullptr);
        }
        const HRESULT q = g->QueryInterface(riid, reinterpret_cast<void**>(unk));
        if (FAILED(q)) return q;
        table_->groups[h] = g;
        *server = h;
        *revised = r;
        return r != rate ? OPC_S_UNSUPPORTEDRATE : S_OK;
    }
    STDMETHODIMP GetErrorString(HRESULT error, LCID, LPWSTR* text) override {
        return GetErrorString(error, text);
    }
    STDMETHODIMP GetGroupByName(LPCWSTR name, REFIID riid, LPUNKNOWN* unk) override {
        if (name == nullptr || unk == nullptr) return E_INVALIDARG;
        std::lock_guard<std::mutex> lock(table_->mutex);
        for (const auto& kv : table_->groups) {
            if (kv.second->name() == name) {
                return kv.second->QueryInterface(riid, reinterpret_cast<void**>(unk));
            }
        }
        return E_INVALIDARG;
    }
    STDMETHODIMP GetStatus(OPCSERVERSTATUS** status) override {
        if (status == nullptr) return E_INVALIDARG;
        *status = co_array<OPCSERVERSTATUS>(1);
        if (*status == nullptr) return E_OUTOFMEMORY;
        std::lock_guard<std::mutex> lock(table_->mutex);
        (*status)->ftStartTime = start_;
        (*status)->ftCurrentTime = now_ft();
        (*status)->ftLastUpdateTime = now_ft();
        (*status)->dwServerState = OPC_STATUS_RUNNING;
        (*status)->dwGroupCount = static_cast<DWORD>(table_->groups.size());
        (*status)->wMajorVersion = 1;
        (*status)->szVendorInfo = co_string(L"SpanCOM test simulation server");
        return S_OK;
    }
    STDMETHODIMP RemoveGroup(OPCHANDLE h, BOOL) override {
        ComPtr<SimGroup> g;  // released after the lock
        std::lock_guard<std::mutex> lock(table_->mutex);
        auto it = table_->groups.find(h);
        if (it == table_->groups.end()) return E_INVALIDARG;
        g = it->second;
        table_->groups.erase(it);
        return S_OK;
    }
    // 4.4.4.6: the client's groups (this server has no public groups), as
    // group objects or names; S_FALSE with an empty enumerator when there is
    // nothing to enumerate.
    STDMETHODIMP CreateGroupEnumerator(OPCENUMSCOPE scope, REFIID riid, LPUNKNOWN* unk) override {
        if (unk == nullptr) return E_INVALIDARG;
        *unk = nullptr;
        if (scope < OPC_ENUM_PRIVATE_CONNECTIONS || scope > OPC_ENUM_ALL) return E_INVALIDARG;
        if (riid != IID_IEnumUnknown && riid != IID_IEnumString) return E_NOINTERFACE;
        const bool privates = scope != OPC_ENUM_PUBLIC_CONNECTIONS && scope != OPC_ENUM_PUBLIC;
        std::vector<std::wstring> names;
        std::vector<ComPtr<IUnknown>> objects;
        {
            std::lock_guard<std::mutex> lock(table_->mutex);
            for (const auto& kv : table_->groups) {
                if (!privates) break;
                names.push_back(kv.second->name());
                ComPtr<IUnknown> u;
                kv.second->QueryInterface(IID_IUnknown, reinterpret_cast<void**>(u.GetAddressOf()));
                objects.push_back(u);
            }
        }
        const HRESULT result = names.empty() ? S_FALSE : S_OK;
        if (riid == IID_IEnumString) {
            ComPtr<StringEnum> e(new StringEnum(std::move(names)));
            *unk = static_cast<IEnumString*>(e.Detach());
        } else {
            ComPtr<UnknownEnum> e(new UnknownEnum(std::move(objects)));
            *unk = static_cast<IEnumUnknown*>(e.Detach());
        }
        return result;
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
        *count = 1;
        *lcids = co_array<LCID>(1);
        if (*lcids == nullptr) return E_OUTOFMEMORY;
        (*lcids)[0] = LOCALE_SYSTEM_DEFAULT;
        return S_OK;
    }
    STDMETHODIMP GetErrorString(HRESULT error, LPWSTR* text) override {
        if (text == nullptr) return E_INVALIDARG;
        wchar_t buf[64];
        std::swprintf(buf, 64, L"error 0x%08lX", static_cast<unsigned long>(error));
        *text = co_string(buf);
        return S_OK;
    }
    STDMETHODIMP SetClientName(LPCWSTR) override { return S_OK; }

private:
    struct Prop {
        DWORD id;
        const wchar_t* description;
        VARTYPE vt;
    };
    static const std::vector<Prop> kProps;

    bool is_branch(const std::wstring& b) const {
        for (const std::wstring& id : space_->ids()) {
            if (id.substr(0, id.find(L'.')) == b) return true;
        }
        return false;
    }
    HRESULT item_known(LPCWSTR id) const {
        if (id[0] == 0) return OPC_E_INVALIDITEMID;
        return space_->exists(id) ? S_OK : OPC_E_UNKNOWNITEMID;
    }
    HRESULT property_value(const std::wstring& id, DWORD pid, VARIANT* v) {
        switch (pid) {
        case 1:
            v->vt = VT_I2;
            v->iVal = static_cast<SHORT>(space_->canonical(id));
            return S_OK;
        case 2: {
            if (id == L"Hang.Read") {  // never hang here
                v->vt = VT_I4;
                v->lVal = 0;
                return S_OK;
            }
            FILETIME ft;
            return space_->read(id, VT_EMPTY, v, &ft);
        }
        case 3:
            v->vt = VT_I2;
            v->iVal = OPC_QUALITY_GOOD;
            return S_OK;
        case 4: {
            SYSTEMTIME st;
            FileTimeToSystemTime(&start_, &st);
            v->vt = VT_DATE;
            return SystemTimeToVariantTime(&st, &v->date) ? S_OK : E_FAIL;
        }
        case 5:
            v->vt = VT_I4;
            v->lVal = static_cast<LONG>(space_->rights(id));
            return S_OK;
        case 6:
            v->vt = VT_R4;
            v->fltVal = 100.0f;
            return S_OK;
        case 101:
            v->vt = VT_BSTR;
            v->bstrVal = SysAllocString((L"Simulated " + id).c_str());
            return S_OK;
        case 5001:
            v->vt = VT_BSTR;
            v->bstrVal = SysAllocString(L"SpanCOM test simulation (vendor property)");
            return S_OK;
        default:
            return OPC_E_INVALID_PID;
        }
    }

    ProcessRef process_;
    std::atomic<ULONG> refs_{0};
    std::shared_ptr<AddressSpace> space_;
    std::mutex mutex_;
    std::wstring position_;  // browse position: "" (root) or a branch
    std::shared_ptr<GroupTable> table_ = std::make_shared<GroupTable>();
    FILETIME start_;
    LCID lcid_ = LOCALE_SYSTEM_DEFAULT;
    SinkPoint<IOPCShutdown> point_;
};

const std::vector<SimServer::Prop> SimServer::kProps = {
    {1, L"Item Canonical DataType", VT_I2},
    {2, L"Item Value", VT_VARIANT},
    {3, L"Item Quality", VT_I2},
    {4, L"Item Timestamp", VT_DATE},
    {5, L"Item Access Rights", VT_I4},
    {6, L"Server Scan Rate", VT_R4},
    {101, L"Item Description", VT_BSTR},
    {5001, L"Simulation Note", VT_BSTR},
};

// ------------------------------------------------------------ factory and main

class Factory : public IClassFactory {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IClassFactory) {
            *ppv = static_cast<IClassFactory*>(this);
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }   // static object
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override {
        if (outer != nullptr) return CLASS_E_NOAGGREGATION;
        ComPtr<SimServer> s(new SimServer);
        return s->QueryInterface(riid, ppv);
    }
    STDMETHODIMP LockServer(BOOL lock) override {
        if (lock) {
            sim_addref();
        } else if (sim_release() == 0) {
            SetEvent(g_done);
        }
        return S_OK;
    }
};

std::wstring guid_text(const GUID& g) {
    wchar_t buf[64] = {};
    if (StringFromGUID2(g, buf, 64) == 0) return std::wstring();
    return buf;
}

LONG set_value(const std::wstring& key, const std::wstring& value) {
    HKEY k = nullptr;
    LONG r = RegCreateKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &k,
                             nullptr);
    if (r != ERROR_SUCCESS) return r;
    r = RegSetValueExW(k, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                       static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
    return r;
}

#ifdef SPANCOM_OPCSIM_INPROC
HMODULE g_module = nullptr;
const CLSID& kClsid = spancom::opcsim::CLSID_TestSim32;
const wchar_t* const kProg = spancom::opcsim::kProgId32;
#else
const CLSID& kClsid = spancom::opcsim::CLSID_TestSim;
const wchar_t* const kProg = spancom::opcsim::kProgId;
#endif

LONG set_named(const std::wstring& key, const wchar_t* name, const std::wstring& value) {
    HKEY k = nullptr;
    LONG r = RegCreateKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr);
    if (r != ERROR_SUCCESS) return r;
    r = RegSetValueExW(k, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                       static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
    return r;
}

int register_server() {
    wchar_t exe[MAX_PATH] = {};
#ifdef SPANCOM_OPCSIM_INPROC
    GetModuleFileNameW(g_module, exe, MAX_PATH);
#else
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
#endif
    const std::wstring clsid = guid_text(kClsid);
    const std::wstring base = L"Software\\Classes\\";
    LONG r = set_value(base + L"CLSID\\" + clsid, L"SpanCOM test simulation server");
#ifdef SPANCOM_OPCSIM_INPROC
    // In-process: the DLL, free-threaded like the server's code.
    if (r == ERROR_SUCCESS) r = set_value(base + L"CLSID\\" + clsid + L"\\InprocServer32", exe);
    if (r == ERROR_SUCCESS) r = set_named(base + L"CLSID\\" + clsid + L"\\InprocServer32", L"ThreadingModel", L"Both");
#else
    if (r == ERROR_SUCCESS) r = set_value(base + L"CLSID\\" + clsid + L"\\LocalServer32",
                                          L"\"" + std::wstring(exe) + L"\"");
#endif
    if (r == ERROR_SUCCESS) r = set_value(base + L"CLSID\\" + clsid + L"\\ProgID", kProg);
    if (r == ERROR_SUCCESS) r = set_value(base + kProg + L"\\CLSID", clsid);
    if (r == ERROR_SUCCESS) r = set_value(base + kProg + L"\\OPC", L"");
    // Registered under the OPC DA 2.0 category, as a real server is (5.1).
    if (r == ERROR_SUCCESS) r = set_value(base + L"CLSID\\" + clsid + L"\\Implemented Categories\\" +
                                              guid_text(CATID_OPCDAServer20), L"");
    std::printf(r == ERROR_SUCCESS ? "registered for the current user\n"
                                   : "registration failed\n");
    return r == ERROR_SUCCESS ? 0 : 1;
}

int unregister_server() {
    const std::wstring clsid = guid_text(kClsid);
    RegDeleteTreeW(HKEY_CURRENT_USER, (L"Software\\Classes\\CLSID\\" + clsid).c_str());
    RegDeleteTreeW(HKEY_CURRENT_USER, (std::wstring(L"Software\\Classes\\") + kProg).c_str());
    std::printf("unregistered\n");
    return 0;
}

}  // namespace

#ifdef SPANCOM_OPCSIM_INPROC

// ------------------------------------------------------------ DLL entry points

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = module;
        DisableThreadLibraryCalls(module);
        g_release = CreateEventW(nullptr, FALSE, FALSE, nullptr);  // auto-reset: one read each
        if (g_release == nullptr) return FALSE;
    }
    return TRUE;
}

_Check_return_ STDAPI DllGetClassObject(_In_ REFCLSID clsid, _In_ REFIID riid, _Outptr_ LPVOID* ppv) {
    if (ppv == nullptr) return E_POINTER;
    *ppv = nullptr;
    if (clsid != kClsid) return CLASS_E_CLASSNOTAVAILABLE;
    static Factory factory;
    return factory.QueryInterface(riid, ppv);
}

__control_entrypoint(DllExport) STDAPI DllCanUnloadNow() { return g_locks.load() == 0 ? S_OK : S_FALSE; }

STDAPI DllRegisterServer() { return register_server() == 0 ? S_OK : SELFREG_E_CLASS; }

STDAPI DllUnregisterServer() {
    unregister_server();
    return S_OK;
}

#else

int wmain(int argc, wchar_t** argv) {
    const std::wstring arg = argc > 1 ? argv[1] : L"";
    if (arg == L"-regserver" || arg == L"/regserver") return register_server();
    if (arg == L"-unregserver" || arg == L"/unregserver") return unregister_server();
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
    // Default security: any local caller of this user may connect (test only).
    if (FAILED(CoInitializeSecurity(nullptr, -1, nullptr, nullptr, RPC_C_AUTHN_LEVEL_DEFAULT,
                                    RPC_C_IMP_LEVEL_IDENTIFY, nullptr, EOAC_NONE, nullptr))) {
        // Already set, or refused: COM's defaults apply, which suit a test.
    }
    g_done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_release = CreateEventW(nullptr, FALSE, FALSE, nullptr);  // auto-reset: one read each
    if (g_done == nullptr || g_release == nullptr) {
        CoUninitialize();
        return 1;
    }
    // A countdown for Control.RefuseAddGroup left by a test for the next
    // start of the process (a restart test kills the process, and with it
    // the item's value): HKCU\Software\SpanCOM\TestSim, RefuseAddGroup
    // (DWORD), read once and removed.
    {
        HKEY key = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\SpanCOM\\TestSim", 0, KEY_QUERY_VALUE | KEY_SET_VALUE,
                          &key) == ERROR_SUCCESS) {
            DWORD value = 0;
            DWORD size = sizeof value;
            DWORD type = 0;
            if (RegQueryValueExW(key, L"RefuseAddGroup", nullptr, &type, reinterpret_cast<BYTE*>(&value), &size) ==
                    ERROR_SUCCESS &&
                type == REG_DWORD) {
                g_refuse_add_group = static_cast<long>(value);
                RegDeleteValueW(key, L"RefuseAddGroup");
            }
            RegCloseKey(key);
        }
    }
    static Factory factory;
    DWORD cookie = 0;
    HRESULT hr = CoRegisterClassObject(spancom::opcsim::CLSID_TestSim, &factory,
                                       CLSCTX_LOCAL_SERVER, REGCLS_MULTIPLEUSE | REGCLS_SUSPENDED,
                                       &cookie);
    if (SUCCEEDED(hr)) hr = CoResumeClassObjects();
    if (SUCCEEDED(hr)) {
        // Without -Embedding (started by hand) nothing holds the process:
        // wait for a client for 30 s at most.
        if (arg != L"-Embedding" && arg != L"/Embedding") {
            WaitForSingleObject(g_done, 30000);
        } else {
            WaitForSingleObject(g_done, INFINITE);
        }
        CoRevokeClassObject(cookie);
    }
    CloseHandle(g_done);
    CoUninitialize();
    return SUCCEEDED(hr) ? 0 : 1;
}

#endif  // SPANCOM_OPCSIM_INPROC
