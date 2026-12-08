// SpanCOM test simulation server (WP-2.1). Test equipment, never shipped.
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
#include <windows.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdio>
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

HANDLE g_done = nullptr;  // set when the last object is gone

// Every object holds the server process: the process ends with the last one.
struct ProcessRef {
    ProcessRef() { CoAddRefServerProcess(); }
    ~ProcessRef() {
        if (CoReleaseServerProcess() == 0) {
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
        start_ = GetTickCount64();
    }
    ~AddressSpace() {
        for (auto& kv : items_) {
            VariantClear(&kv.second->value);
        }
    }
    bool exists(const std::wstring& id) const { return items_.count(id) != 0; }
    VARTYPE canonical(const std::wstring& id) const { return items_.at(id)->canonical; }
    DWORD rights(const std::wstring& id) const { return items_.at(id)->rights; }

    // The current value, converted to vt (VT_EMPTY: canonical).
    HRESULT read(const std::wstring& id, VARTYPE vt, VARIANT* out, FILETIME* stamp) {
        std::lock_guard<std::mutex> lock(mutex_);
        SimItem& it = *items_.at(id);
        if (id == L"Ramp.Int4") {
            it.value.lVal = static_cast<LONG>((GetTickCount64() - start_) / 100);
            it.stamp = now_ft();
        }
        *stamp = it.stamp;
        VariantInit(out);
        return VariantChangeType(out, &it.value, 0, vt == VT_EMPTY ? it.canonical : vt);
    }

    HRESULT write(const std::wstring& id, const VARIANT& v) {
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
        return S_OK;
    }

private:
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
};

// ------------------------------------------------------------ group

class SimGroup : public IOPCItemMgt, public IOPCGroupStateMgt, public IOPCSyncIO {
public:
    SimGroup(std::shared_ptr<AddressSpace> space, const std::wstring& name, OPCHANDLE server,
             OPCHANDLE client, DWORD rate, BOOL active, DWORD lcid)
        : space_(std::move(space)), name_(name), server_handle_(server), client_handle_(client),
          rate_(rate), active_(active), lcid_(lcid) {}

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
            it.client = defs[i].hClient;
            it.active = defs[i].bActive;
            it.requested = defs[i].vtRequestedDataType;
            const OPCHANDLE h = next_item_++;
            items_[h] = it;
            (*results)[i].hServer = h;
            (*results)[i].vtCanonicalDataType = space_->canonical(id);
            (*results)[i].dwAccessRights = space_->rights(id);
        }
        return all_ok ? S_OK : S_FALSE;
    }
    STDMETHODIMP ValidateItems(DWORD, OPCITEMDEF*, BOOL, OPCITEMRESULT**, HRESULT**) override {
        return E_NOTIMPL;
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
        return for_each(n, h, errors, [active](Item& it) { it.active = active; });
    }
    STDMETHODIMP SetClientHandles(DWORD n, OPCHANDLE* h, OPCHANDLE* client,
                                  HRESULT** errors) override {
        if (client == nullptr) return E_INVALIDARG;
        DWORD i = 0;
        return for_each(n, h, errors, [&i, client](Item& it) { it.client = client[i++]; });
    }
    STDMETHODIMP SetDatatypes(DWORD n, OPCHANDLE* h, VARTYPE* types, HRESULT** errors) override {
        if (types == nullptr) return E_INVALIDARG;
        DWORD i = 0;
        return for_each(n, h, errors, [&i, types](Item& it) { it.requested = types[i++]; });
    }
    STDMETHODIMP CreateEnumerator(REFIID, LPUNKNOWN*) override { return E_NOTIMPL; }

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
    STDMETHODIMP SetName(LPCWSTR) override { return E_NOTIMPL; }
    STDMETHODIMP CloneGroup(LPCWSTR, REFIID, LPUNKNOWN*) override { return E_NOTIMPL; }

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
        std::lock_guard<std::mutex> lock(mutex_);
        for (DWORD i = 0; i < n; ++i) {
            auto it = items_.find(h[i]);
            const HRESULT e =
                it == items_.end() ? OPC_E_INVALIDHANDLE : space_->write(it->second.id, v[i]);
            (*errors)[i] = e;
            if (FAILED(e)) all_ok = false;
        }
        return all_ok ? S_OK : S_FALSE;
    }

private:
    static const DWORD kMinRateMs = 100;
    struct Item {
        std::wstring id;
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
                f(it->second);
            }
        }
        return all_ok ? S_OK : S_FALSE;
    }

    ProcessRef process_;
    std::atomic<ULONG> refs_{0};
    std::shared_ptr<AddressSpace> space_;
    std::mutex mutex_;
    std::wstring name_;
    OPCHANDLE server_handle_;
    OPCHANDLE client_handle_;
    DWORD rate_;
    BOOL active_;
    DWORD lcid_;
    FLOAT deadband_ = 0.0f;
    std::map<OPCHANDLE, Item> items_;
    OPCHANDLE next_item_ = 1;
};

// ------------------------------------------------------------ server

class SimServer : public IOPCServer, public IOPCCommon {
public:
    SimServer() : space_(std::make_shared<AddressSpace>()), start_(now_ft()) {}

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        *ppv = nullptr;
        if (riid == IID_IUnknown || riid == IID_IOPCServer) {
            *ppv = static_cast<IOPCServer*>(this);
        } else if (riid == IID_IOPCCommon) {
            *ppv = static_cast<IOPCCommon*>(this);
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
    STDMETHODIMP AddGroup(LPCWSTR name, BOOL active, DWORD rate, OPCHANDLE client, LONG*,
                          FLOAT* deadband, DWORD lcid, OPCHANDLE* server, DWORD* revised,
                          REFIID riid, LPUNKNOWN* unk) override {
        if (server == nullptr || revised == nullptr || unk == nullptr) return E_INVALIDARG;
        *unk = nullptr;
        std::lock_guard<std::mutex> lock(mutex_);
        std::wstring n = name != nullptr ? name : L"";
        if (n.empty()) {
            n = L"group-" + std::to_wstring(next_group_);
        }
        for (const auto& kv : groups_) {
            if (kv.second->name() == n) return OPC_E_DUPLICATENAME;
        }
        const OPCHANDLE h = next_group_++;
        const DWORD r = rate < 100 ? 100 : rate;
        ComPtr<SimGroup> g(new SimGroup(space_, n, h, client, r, active, lcid));
        if (deadband != nullptr) {
            DWORD ignored = 0;
            g->SetState(nullptr, &ignored, nullptr, nullptr, deadband, nullptr, nullptr);
        }
        const HRESULT q = g->QueryInterface(riid, reinterpret_cast<void**>(unk));
        if (FAILED(q)) return q;
        groups_[h] = g;
        *server = h;
        *revised = r;
        return r != rate ? OPC_S_UNSUPPORTEDRATE : S_OK;
    }
    STDMETHODIMP GetErrorString(HRESULT error, LCID, LPWSTR* text) override {
        return GetErrorString(error, text);
    }
    STDMETHODIMP GetGroupByName(LPCWSTR name, REFIID riid, LPUNKNOWN* unk) override {
        if (name == nullptr || unk == nullptr) return E_INVALIDARG;
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& kv : groups_) {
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
        std::lock_guard<std::mutex> lock(mutex_);
        (*status)->ftStartTime = start_;
        (*status)->ftCurrentTime = now_ft();
        (*status)->ftLastUpdateTime = now_ft();
        (*status)->dwServerState = OPC_STATUS_RUNNING;
        (*status)->dwGroupCount = static_cast<DWORD>(groups_.size());
        (*status)->wMajorVersion = 1;
        (*status)->szVendorInfo = co_string(L"SpanCOM test simulation server");
        return S_OK;
    }
    STDMETHODIMP RemoveGroup(OPCHANDLE h, BOOL) override {
        std::lock_guard<std::mutex> lock(mutex_);
        return groups_.erase(h) != 0 ? S_OK : E_INVALIDARG;
    }
    STDMETHODIMP CreateGroupEnumerator(OPCENUMSCOPE, REFIID, LPUNKNOWN*) override {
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
    ProcessRef process_;
    std::atomic<ULONG> refs_{0};
    std::shared_ptr<AddressSpace> space_;
    std::mutex mutex_;
    std::map<OPCHANDLE, ComPtr<SimGroup>> groups_;
    OPCHANDLE next_group_ = 1;
    FILETIME start_;
    LCID lcid_ = LOCALE_SYSTEM_DEFAULT;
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
            CoAddRefServerProcess();
        } else if (CoReleaseServerProcess() == 0) {
            SetEvent(g_done);
        }
        return S_OK;
    }
};

std::wstring guid_text(const GUID& g) {
    wchar_t buf[64] = {};
    StringFromGUID2(g, buf, 64);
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

int register_server() {
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const std::wstring clsid = guid_text(spancom::opcsim::CLSID_TestSim);
    const std::wstring base = L"Software\\Classes\\";
    LONG r = set_value(base + L"CLSID\\" + clsid, L"SpanCOM test simulation server");
    if (r == ERROR_SUCCESS) r = set_value(base + L"CLSID\\" + clsid + L"\\LocalServer32",
                                          L"\"" + std::wstring(exe) + L"\"");
    if (r == ERROR_SUCCESS) r = set_value(base + L"CLSID\\" + clsid + L"\\ProgID",
                                          spancom::opcsim::kProgId);
    if (r == ERROR_SUCCESS) r = set_value(base + spancom::opcsim::kProgId + L"\\CLSID", clsid);
    if (r == ERROR_SUCCESS) r = set_value(base + spancom::opcsim::kProgId + L"\\OPC", L"");
    std::printf(r == ERROR_SUCCESS ? "registered for the current user\n"
                                   : "registration failed\n");
    return r == ERROR_SUCCESS ? 0 : 1;
}

int unregister_server() {
    const std::wstring clsid = guid_text(spancom::opcsim::CLSID_TestSim);
    RegDeleteTreeW(HKEY_CURRENT_USER, (L"Software\\Classes\\CLSID\\" + clsid).c_str());
    RegDeleteTreeW(HKEY_CURRENT_USER,
                   (std::wstring(L"Software\\Classes\\") + spancom::opcsim::kProgId).c_str());
    std::printf("unregistered\n");
    return 0;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    const std::wstring arg = argc > 1 ? argv[1] : L"";
    if (arg == L"-regserver" || arg == L"/regserver") return register_server();
    if (arg == L"-unregserver" || arg == L"/unregserver") return unregister_server();
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
    // Default security: any local caller of this user may connect (test only).
    CoInitializeSecurity(nullptr, -1, nullptr, nullptr, RPC_C_AUTHN_LEVEL_DEFAULT,
                         RPC_C_IMP_LEVEL_IDENTIFY, nullptr, EOAC_NONE, nullptr);
    g_done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (g_done == nullptr) {
        CoUninitialize();
        return 1;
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
