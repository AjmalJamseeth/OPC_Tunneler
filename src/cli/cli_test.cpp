// The test client (M-12, DGN-006, WP-4.9, ADR-0041): browse, read, subscribe
// and, when explicitly enabled, write, against an OPC DA server on this
// computer (a real one, or one of the tunnel's local servers).
#include <windows.h>
#include <ocidl.h>
#include <wrl/client.h>

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "cli/cli.h"
#include "cli/cli_internal.h"
#include "connector/com32_launch.h"
#include "core/text.h"
#include "opc/opc_da.h"
#include "opc/opc_error.h"

namespace spancom {
namespace cli {

namespace {

using Microsoft::WRL::ComPtr;

struct ComScope {
    HRESULT hr;
    ComScope() : hr(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComScope() {
        if (SUCCEEDED(hr)) CoUninitialize();
    }
};

std::string hex(HRESULT hr) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "0x%08lX", static_cast<unsigned long>(hr));
    return buf;
}

std::string vt_name(VARTYPE vt) {
    switch (vt & VT_TYPEMASK) {
        case VT_EMPTY: return "VT_EMPTY";
        case VT_I1: return "VT_I1";
        case VT_UI1: return "VT_UI1";
        case VT_I2: return "VT_I2";
        case VT_UI2: return "VT_UI2";
        case VT_I4: return "VT_I4";
        case VT_UI4: return "VT_UI4";
        case VT_I8: return "VT_I8";
        case VT_UI8: return "VT_UI8";
        case VT_INT: return "VT_INT";
        case VT_UINT: return "VT_UINT";
        case VT_R4: return "VT_R4";
        case VT_R8: return "VT_R8";
        case VT_CY: return "VT_CY";
        case VT_DATE: return "VT_DATE";
        case VT_BSTR: return "VT_BSTR";
        case VT_BOOL: return "VT_BOOL";
        case VT_ERROR: return "VT_ERROR";
        case VT_VARIANT: return "VT_VARIANT";
        default: return "VT_" + std::to_string(vt & VT_TYPEMASK);
    }
}

// The quality in words: the major status and, when not good, the sub-status.
std::string quality_text(WORD q) {
    const WORD major = q & 0xC0;
    const char* m = major == 0xC0 ? "good" : major == 0x40 ? "uncertain" : major == 0x00 ? "bad" : "?";
    std::string s = m;
    if (major != 0xC0 || (q & 0x3C) != 0) {
        char buf[24];
        std::snprintf(buf, sizeof buf, " (0x%02X)", q);
        s += buf;
    }
    return s;
}

std::string time_text(const FILETIME& ft) {
    SYSTEMTIME st;
    if ((ft.dwHighDateTime == 0 && ft.dwLowDateTime == 0) || !FileTimeToSystemTime(&ft, &st)) return "(no time)";
    char buf[40];
    std::snprintf(buf, sizeof buf, "%04u-%02u-%02u %02u:%02u:%02u.%03u UTC", st.wYear, st.wMonth, st.wDay, st.wHour,
                  st.wMinute, st.wSecond, st.wMilliseconds);
    return buf;
}

std::string value_text(const VARIANT& v) {
    if ((v.vt & VT_ARRAY) != 0) return "(array " + vt_name(v.vt) + ")";
    VARIANT t;
    VariantInit(&t);
    std::string s = "?";
    if (SUCCEEDED(VariantChangeType(&t, const_cast<VARIANT*>(&v), 0, VT_BSTR)) && t.bstrVal != nullptr) {
        s = to_utf8(t.bstrVal);
    }
    VariantClear(&t);
    return s;
}

std::string line_of(const std::wstring& id, const VARIANT& v, WORD q, const FILETIME& ft) {
    return to_utf8(id) + " = " + value_text(v) + "  " + vt_name(v.vt) + "  " + quality_text(q) + "  " + time_text(ft);
}

std::vector<std::wstring> split_items(const std::wstring& s) {
    std::vector<std::wstring> out;
    std::wstring cur;
    for (wchar_t ch : s) {
        if (ch == L',') {
            if (!cur.empty()) out.push_back(cur);
            cur.clear();
        } else {
            cur += ch;
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

// A connection to a server on this computer; the 32-bit helper (WP-2.10)
// when a 64-bit program meets a 32-bit in-process server.
struct Connection {
    ComPtr<opc::IOPCServer> server;
    std::unique_ptr<connector::Com32Helper> helper;

    std::string error_text(HRESULT hr) const {
        std::string s = hex(hr);
        LPWSTR text = nullptr;
        if (server && SUCCEEDED(server->GetErrorString(hr, LOCALE_SYSTEM_DEFAULT, &text)) && text != nullptr) {
            std::string t = to_utf8(text);
            while (!t.empty() && (t.back() == '\r' || t.back() == '\n' || t.back() == ' ')) t.pop_back();
            s += " " + t;
        }
        CoTaskMemFree(text);
        return s;
    }
};

HRESULT connect(const std::wstring& prog, Connection* c, std::string* why) {
    CLSID clsid;
    HRESULT hr = CLSIDFromProgID(prog.c_str(), &clsid);
    if (FAILED(hr)) {
        *why = "\"" + to_utf8(prog) + "\" is not a server registered on this computer (" + hex(hr) + ")";
        return hr;
    }
    hr = CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER | CLSCTX_INPROC_SERVER, opc::IID_IOPCServer,
                          reinterpret_cast<void**>(c->server.GetAddressOf()));
    if (SUCCEEDED(hr)) return hr;
    CLSID c32;
    if (connector::needs_com32_helper(hr, prog, &c32)) {
        wchar_t env[MAX_PATH] = {};
        const DWORD n = GetEnvironmentVariableW(L"SPANCOM_COM32_HELPER", env, MAX_PATH);  // ADR-0041 point 5
        const std::wstring helper = n > 0 && n < MAX_PATH ? std::wstring(env) : connector::default_com32_helper();
        if (helper.empty()) {
            *why = "\"" + to_utf8(prog) + "\" is a 32-bit in-process server, and the 32-bit helper "
                   "spancom-com32.exe is not next to this program";
            return hr;
        }
        hr = connector::Com32Helper::start(helper, c32, 30000, &c->helper);
        if (SUCCEEDED(hr)) {
            hr = CoCreateInstance(c->helper->token(), nullptr, CLSCTX_LOCAL_SERVER, opc::IID_IOPCServer,
                                  reinterpret_cast<void**>(c->server.GetAddressOf()));
        }
    }
    if (FAILED(hr)) *why = "\"" + to_utf8(prog) + "\" cannot be started or reached (" + hex(hr) + ")";
    return hr;
}

// A private group with the items; the server's handles and the per-item
// results of adding.
struct Group {
    Connection* conn = nullptr;
    opc::OPCHANDLE handle = 0;
    ComPtr<opc::IOPCItemMgt> items;
    std::vector<opc::OPCHANDLE> server_handles;  // 0 when the item failed
    std::vector<HRESULT> add_errors;
    std::vector<VARTYPE> canonical;

    HRESULT create(Connection* c, const std::vector<std::wstring>& ids, DWORD rate, bool active) {
        conn = c;
        DWORD revised = 0;
        HRESULT hr = c->server->AddGroup(L"spancom test client", active ? TRUE : FALSE, rate, 1, nullptr, nullptr, 0,
                                         &handle, &revised, opc::IID_IOPCItemMgt,
                                         reinterpret_cast<LPUNKNOWN*>(items.GetAddressOf()));
        if (FAILED(hr)) return hr;
        std::vector<std::wstring> copy = ids;
        std::vector<opc::OPCITEMDEF> defs(ids.size());
        for (std::size_t i = 0; i < ids.size(); ++i) {
            defs[i] = opc::OPCITEMDEF();
            defs[i].szItemID = &copy[i][0];
            defs[i].bActive = TRUE;
            defs[i].hClient = static_cast<opc::OPCHANDLE>(i);
        }
        opc::OPCITEMRESULT* res = nullptr;
        HRESULT* err = nullptr;
        hr = items->AddItems(static_cast<DWORD>(ids.size()), defs.data(), &res, &err);
        server_handles.assign(ids.size(), 0);
        add_errors.assign(ids.size(), hr);
        canonical.assign(ids.size(), VT_EMPTY);
        if (SUCCEEDED(hr) && res != nullptr && err != nullptr) {
// The server filled every entry; the analyser cannot see that.
#pragma warning(push)
#pragma warning(disable : 6001)
            for (std::size_t i = 0; i < ids.size(); ++i) {
                add_errors[i] = err[i];
                if (SUCCEEDED(err[i])) {
                    server_handles[i] = res[i].hServer;
                    canonical[i] = res[i].vtCanonicalDataType;
                }
                CoTaskMemFree(res[i].pBlob);
            }
#pragma warning(pop)
        }
        CoTaskMemFree(res);
        CoTaskMemFree(err);
        return hr;
    }
    ~Group() {
        items.Reset();
        if (conn != nullptr && conn->server && handle != 0) conn->server->RemoveGroup(handle, FALSE);
    }
};

// The data callback of a subscription: lines collected as they arrive.
class Sink : public opc::IOPCDataCallback {
public:
    explicit Sink(std::vector<std::wstring> ids) : ids_(std::move(ids)) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (riid == IID_IUnknown || riid == opc::IID_IOPCDataCallback) {
            *ppv = static_cast<opc::IOPCDataCallback*>(this);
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
    STDMETHODIMP OnDataChange(DWORD, opc::OPCHANDLE, HRESULT, HRESULT, DWORD n, opc::OPCHANDLE* c, VARIANT* v,
                              WORD* q, FILETIME* t, HRESULT* e) override {
        std::lock_guard<std::mutex> lock(m_);
        for (DWORD i = 0; i < n; ++i) {
            const std::wstring id = c[i] < ids_.size() ? ids_[c[i]] : L"?";
            if (e != nullptr && FAILED(e[i])) {
                lines_.push_back(to_utf8(id) + ": error " + hex(e[i]));
            } else {
                lines_.push_back(line_of(id, v[i], q[i], t[i]));
            }
            ++changes_;
        }
        return S_OK;
    }
    STDMETHODIMP OnReadComplete(DWORD, opc::OPCHANDLE, HRESULT, HRESULT, DWORD, opc::OPCHANDLE*, VARIANT*, WORD*,
                                FILETIME*, HRESULT*) override {
        return S_OK;
    }
    STDMETHODIMP OnWriteComplete(DWORD, opc::OPCHANDLE, HRESULT, DWORD, opc::OPCHANDLE*, HRESULT*) override {
        return S_OK;
    }
    STDMETHODIMP OnCancelComplete(DWORD, opc::OPCHANDLE) override { return S_OK; }

    std::vector<std::string> take(std::size_t* changes) {
        std::lock_guard<std::mutex> lock(m_);
        *changes = changes_;
        std::vector<std::string> out;
        out.swap(lines_);
        return out;
    }

private:
    std::atomic<ULONG> refs_{0};
    std::vector<std::wstring> ids_;
    std::mutex m_;
    std::vector<std::string> lines_;
    std::size_t changes_ = 0;
};

std::vector<std::wstring> strings_of(IEnumString* e) {
    std::vector<std::wstring> out;
    if (e == nullptr) return out;
    for (;;) {
        LPOLESTR s = nullptr;
        ULONG got = 0;
        if (e->Next(1, &s, &got) != S_OK || got == 0) break;
        out.push_back(s != nullptr ? s : L"");
        CoTaskMemFree(s);
    }
    return out;
}

int cmd_browse(const Command& c, Connection& conn) {
    ComPtr<opc::IOPCBrowseServerAddressSpace> b;
    HRESULT hr = conn.server.As(&b);
    if (FAILED(hr)) return fail(c, "the server does not offer browsing (" + hex(hr) + ")");
    if (c.flag(L"--flat")) {
        ComPtr<IEnumString> e;
        hr = b->BrowseOPCItemIDs(opc::OPC_FLAT, L"", VT_EMPTY, 0, e.GetAddressOf());
        if (FAILED(hr)) return fail(c, "browse: " + conn.error_text(hr));
        const std::vector<std::wstring> all = strings_of(e.Get());
        for (const std::wstring& id : all) c.say(to_utf8(id));
        c.say(std::to_string(all.size()) + " item(s)");
        return kExitOk;
    }
    // To the branch, one level at a time from the root.
    hr = b->ChangeBrowsePosition(opc::OPC_BROWSE_TO, L"");
    const std::wstring branch = c.opt(L"--branch");
    std::wstring part;
    for (std::size_t i = 0; SUCCEEDED(hr) && i <= branch.size(); ++i) {
        if (i == branch.size() || branch[i] == L'.') {
            if (!part.empty()) hr = b->ChangeBrowsePosition(opc::OPC_BROWSE_DOWN, part.c_str());
            part.clear();
        } else {
            part += branch[i];
        }
    }
    if (FAILED(hr)) return fail(c, "there is no branch \"" + to_utf8(branch) + "\" (" + conn.error_text(hr) + ")");
    ComPtr<IEnumString> e;
    std::size_t n = 0;
    if (SUCCEEDED(b->BrowseOPCItemIDs(opc::OPC_BRANCH, L"", VT_EMPTY, 0, e.GetAddressOf()))) {
        for (const std::wstring& s : strings_of(e.Get())) {
            c.say("branch " + to_utf8(s));
            ++n;
        }
    }
    e.Reset();
    if (SUCCEEDED(b->BrowseOPCItemIDs(opc::OPC_LEAF, L"", VT_EMPTY, 0, e.GetAddressOf()))) {
        for (const std::wstring& s : strings_of(e.Get())) {
            std::wstring leaf = s;
            LPWSTR id = nullptr;
            std::string full;
            if (SUCCEEDED(b->GetItemID(&leaf[0], &id)) && id != nullptr) full = "  (" + to_utf8(id) + ")";
            CoTaskMemFree(id);
            c.say("item " + to_utf8(s) + full);
            ++n;
        }
    }
    c.say(std::to_string(n) + " entr" + (n == 1 ? "y" : "ies") + (branch.empty() ? " at the root" : " in " + to_utf8(branch)));
    return kExitOk;
}

int cmd_read(const Command& c, Connection& conn) {
    const std::vector<std::wstring> ids = split_items(c.opt(L"--items"));
    if (ids.empty()) return usage_error(c, "--items needs at least one item ID");
    Group g;
    HRESULT hr = g.create(&conn, ids, 1000, true);
    if (FAILED(hr)) return fail(c, "the group cannot be made: " + conn.error_text(hr));
    bool all_ok = true;
    std::vector<opc::OPCHANDLE> hs;
    std::vector<std::size_t> idx;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (g.server_handles[i] != 0) {
            hs.push_back(g.server_handles[i]);
            idx.push_back(i);
        } else {
            c.say(to_utf8(ids[i]) + ": error " + conn.error_text(g.add_errors[i]));
            all_ok = false;
        }
    }
    if (!hs.empty()) {
        ComPtr<opc::IOPCSyncIO> sync;
        hr = g.items.As(&sync);
        opc::OPCITEMSTATE* st = nullptr;
        HRESULT* errs = nullptr;
        if (SUCCEEDED(hr)) {
            hr = sync->Read(c.flag(L"--cache") ? opc::OPC_DS_CACHE : opc::OPC_DS_DEVICE, static_cast<DWORD>(hs.size()),
                            hs.data(), &st, &errs);
        }
        if (FAILED(hr) || st == nullptr || errs == nullptr) {
            CoTaskMemFree(st);
            CoTaskMemFree(errs);
            return fail(c, "read: " + conn.error_text(hr));
        }
        for (std::size_t k = 0; k < hs.size(); ++k) {
            if (FAILED(errs[k])) {
                c.say(to_utf8(ids[idx[k]]) + ": error " + conn.error_text(errs[k]));
                all_ok = false;
            } else {
                c.say(line_of(ids[idx[k]], st[k].vDataValue, st[k].wQuality, st[k].ftTimeStamp));
            }
            VariantClear(&st[k].vDataValue);
        }
        CoTaskMemFree(st);
        CoTaskMemFree(errs);
    }
    return all_ok ? kExitOk : kExitFailed;
}

int cmd_subscribe(const Command& c, Connection& conn) {
    const std::vector<std::wstring> ids = split_items(c.opt(L"--items"));
    if (ids.empty()) return usage_error(c, "--items needs at least one item ID");
    std::uint64_t rate = 1000;
    std::uint64_t seconds = 10;
    if (c.has(L"--rate") && (!parse_number(c.opt(L"--rate"), 3600000, &rate) || rate < 10)) {
        return usage_error(c, "--rate must be a number of milliseconds from 10 to 3600000");
    }
    if (c.has(L"--seconds") && (!parse_number(c.opt(L"--seconds"), 3600, &seconds) || seconds == 0)) {
        return usage_error(c, "--seconds must be a number from 1 to 3600");
    }
    Group g;
    HRESULT hr = g.create(&conn, ids, static_cast<DWORD>(rate), true);
    if (FAILED(hr)) return fail(c, "the group cannot be made: " + conn.error_text(hr));
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (g.server_handles[i] == 0) c.say(to_utf8(ids[i]) + ": error " + conn.error_text(g.add_errors[i]));
    }
    ComPtr<IConnectionPointContainer> cpc;
    ComPtr<IConnectionPoint> cp;
    hr = g.items.As(&cpc);
    if (SUCCEEDED(hr)) hr = cpc->FindConnectionPoint(opc::IID_IOPCDataCallback, &cp);
    ComPtr<Sink> sink(new Sink(ids));
    DWORD cookie = 0;
    if (SUCCEEDED(hr)) hr = cp->Advise(sink.Get(), &cookie);
    if (FAILED(hr)) return fail(c, "the subscription cannot be made: " + conn.error_text(hr));
    c.say("subscribed at " + std::to_string(rate) + " ms; the changes of " + std::to_string(seconds) + " s:");
    Sleep(static_cast<DWORD>(seconds * 1000));
    cp->Unadvise(cookie);
    std::size_t changes = 0;
    for (const std::string& l : sink->take(&changes)) c.say(l);
    c.say(std::to_string(changes) + " change(s) in " + std::to_string(seconds) + " s");
    return kExitOk;
}

// The value as the type: false when the text is not one.
bool to_variant(const std::wstring& text, VARTYPE vt, VARIANT* out) {
    VariantInit(out);
    if (vt == VT_BSTR) {
        out->vt = VT_BSTR;
        out->bstrVal = SysAllocString(text.c_str());
        return out->bstrVal != nullptr;
    }
    if (vt == VT_BOOL) {
        if (text == L"true" || text == L"1") {
            out->vt = VT_BOOL;
            out->boolVal = VARIANT_TRUE;
            return true;
        }
        if (text == L"false" || text == L"0") {
            out->vt = VT_BOOL;
            out->boolVal = VARIANT_FALSE;
            return true;
        }
        return false;
    }
    const std::string s = to_utf8(text);
    if (s.empty()) return false;
    char* end = nullptr;
    errno = 0;
    if (vt == VT_R8 || vt == VT_R4) {
        const double d = std::strtod(s.c_str(), &end);
        if (errno != 0 || end == nullptr || *end != 0) return false;
        out->vt = VT_R8;
        out->dblVal = d;
        return true;
    }
    const long long n = std::strtoll(s.c_str(), &end, 10);
    if (errno != 0 || end == nullptr || *end != 0 || n < -2147483648LL || n > 2147483647LL) return false;
    out->vt = VT_I4;
    out->lVal = static_cast<LONG>(n);
    return true;
}

int cmd_write(const Command& c, Connection& conn) {
    const std::wstring id = c.opt(L"--item");
    std::vector<std::wstring> ids(1, id);
    Group g;
    HRESULT hr = g.create(&conn, ids, 1000, false);
    if (FAILED(hr)) return fail(c, "the group cannot be made: " + conn.error_text(hr));
    if (g.server_handles[0] == 0) return fail(c, to_utf8(id) + ": error " + conn.error_text(g.add_errors[0]));
    VARTYPE vt = g.canonical[0];
    const std::wstring type = c.opt(L"--type");
    if (!type.empty()) {
        if (type == L"i4") vt = VT_I4;
        else if (type == L"r8") vt = VT_R8;
        else if (type == L"bool") vt = VT_BOOL;
        else if (type == L"string") vt = VT_BSTR;
        else return usage_error(c, "--type must be i4, r8, bool or string");
    }
    if (vt != VT_BSTR && vt != VT_BOOL && vt != VT_R8 && vt != VT_R4) vt = VT_I4;  // integers as i4
    VARIANT v;
    if (!to_variant(c.opt(L"--value"), vt, &v)) {
        return usage_error(c, "\"" + c.opt_utf8(L"--value") + "\" is not a value of type " + vt_name(vt));
    }
    ComPtr<opc::IOPCSyncIO> sync;
    hr = g.items.As(&sync);
    HRESULT* errs = nullptr;
    opc::OPCHANDLE h = g.server_handles[0];
    if (SUCCEEDED(hr)) hr = sync->Write(1, &h, &v, &errs);
    const HRESULT item = errs != nullptr ? errs[0] : hr;
    CoTaskMemFree(errs);
    VariantClear(&v);
    if (FAILED(hr) || FAILED(item)) return fail(c, "write " + to_utf8(id) + ": " + conn.error_text(FAILED(hr) ? hr : item));
    c.say("written: " + to_utf8(id) + " = " + c.opt_utf8(L"--value") + " (" + vt_name(vt) + ")");
    return kExitOk;
}

}  // namespace

int test_client_command(const Command& c) {
    if (c.sub == L"write" && !c.flag(L"--enable-write")) {
        // DGN-006, ADR-0041 point 2: nothing is written unless asked for.
        return usage_error(c, "test write writes to a real OPC server; add --enable-write to do it");
    }
    ComScope com;
    if (FAILED(com.hr) && com.hr != RPC_E_CHANGED_MODE) return fail(c, "COM cannot be started (" + hex(com.hr) + ")");
    Connection conn;
    std::string why;
    if (FAILED(connect(c.opt(L"--server"), &conn, &why))) return fail(c, why);
    if (c.sub == L"browse") return cmd_browse(c, conn);
    if (c.sub == L"read") return cmd_read(c, conn);
    if (c.sub == L"subscribe") return cmd_subscribe(c, conn);
    return cmd_write(c, conn);
}

}  // namespace cli
}  // namespace spancom
