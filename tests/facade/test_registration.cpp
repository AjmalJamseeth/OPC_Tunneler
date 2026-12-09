// WP-2.2: COM registration of the facade's servers (TUN-004, SEC-009), for
// the current user (no administrator rights). Entries per DA 2.05a 5.1 and
// 5.2 (tests/citations/da-2.05a.md).
#include <windows.h>
#include <comcat.h>
#include <sddl.h>
#include <wrl/client.h>

#include <cstdio>
#include <string>

#include "facade/registration.h"
#include "opc/opc_da.h"
#include "testrunner.h"

using Microsoft::WRL::ComPtr;
namespace fac = spancom::facade;
namespace opc = spancom::opc;

namespace {

bool reg_value(const std::wstring& key, const wchar_t* name, std::wstring* out) {
    wchar_t buf[1024] = {};
    DWORD size = sizeof buf;
    if (RegGetValueW(HKEY_CURRENT_USER, (L"Software\\Classes\\" + key).c_str(), name,
                     RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS) {
        return false;
    }
    *out = buf;
    return true;
}

bool reg_exists(const std::wstring& key) {
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, (L"Software\\Classes\\" + key).c_str(), 0, KEY_READ,
                      &k) != ERROR_SUCCESS) {
        return false;
    }
    RegCloseKey(k);
    return true;
}

// Whether the Component Categories Manager lists the class under the OPC DA
// 2.0 category: the way OPC clients find servers (5.1).
bool in_category(const GUID& clsid) {
    ComPtr<ICatInformation> cats;
    if (FAILED(CoCreateInstance(CLSID_StdComponentCategoriesMgr, nullptr, CLSCTX_INPROC_SERVER,
                                IID_ICatInformation, reinterpret_cast<void**>(cats.GetAddressOf())))) {
        return false;
    }
    CATID cat = opc::CATID_OPCDAServer20;
    ComPtr<IEnumCLSID> e;
    if (FAILED(cats->EnumClassesOfCategories(1, &cat, 0, nullptr, &e))) return false;
    CLSID c;
    ULONG got = 0;
    while (e->Next(1, &c, &got) == S_OK) {
        if (c == clsid) return true;
    }
    return false;
}

struct Com {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~Com() {
        if (SUCCEEDED(hr)) CoUninitialize();
    }
};

}  // namespace

TEST_CASE("facade.class_id_is_stable") {
    const GUID a1 = fac::class_id_for("node-a", L"Vendor.Server.1");
    const GUID a2 = fac::class_id_for("node-a", L"Vendor.Server.1");
    const GUID b = fac::class_id_for("node-a", L"Vendor.Server.2");
    const GUID c = fac::class_id_for("node-b", L"Vendor.Server.1");
    std::printf("    %ls\n", fac::guid_text(a1).c_str());
    CHECK(a1 == a2);
    CHECK(!(a1 == b) && !(a1 == c));
    CHECK(((a1.Data3 >> 12) & 0xF) == 5);    // name-based version
    CHECK((a1.Data4[0] & 0xC0) == 0x80);     // RFC 4122 variant
}

TEST_CASE("facade.registration_current_user") {
    Com com;
    const std::wstring prog = L"SpanCOM.Test.Registration.1";
    const GUID clsid = fac::class_id_for("test-node", prog);
    const std::wstring cls = L"CLSID\\" + fac::guid_text(clsid);
    fac::ClassRegistration r;
    r.prog_id = prog;
    r.description = L"SpanCOM tunnel test registration";
    r.local_server = L"\"C:\\nowhere\\spancom.exe\" console";
    const spancom::Error e = fac::register_class(fac::Scope::current_user, clsid, r);
    std::printf("    register: %s\n", e.ok() ? "ok" : e.to_string().c_str());
    CHECK(e.ok());

    // 5.2: the minimum entries.
    std::wstring v;
    CHECK(reg_value(prog, nullptr, &v) && v == r.description);
    CHECK(reg_value(prog + L"\\CLSID", nullptr, &v) && v == fac::guid_text(clsid));
    CHECK(reg_exists(prog + L"\\OPC"));
    CHECK(reg_value(cls, nullptr, &v) && v == r.description);
    CHECK(reg_value(cls + L"\\ProgID", nullptr, &v) && v == prog);
    CHECK(reg_value(cls + L"\\LocalServer32", nullptr, &v) && v == r.local_server);
    CHECK(reg_value(cls, L"AppID", &v) && v == fac::guid_text(fac::kAppId));
    // CLSIDFromProgID finds it (5.2, note 2).
    CLSID found = {};
    CHECK(SUCCEEDED(CLSIDFromProgID(prog.c_str(), &found)) && found == clsid);
    // 5.1: listed under the OPC DA 2.0 category.
    CHECK(in_category(clsid));

    // SEC-009: launch and access for local use only (no remote rights).
    HKEY k = nullptr;
    BYTE sd[512] = {};
    DWORD size = sizeof sd;
    CHECK(RegOpenKeyExW(HKEY_CURRENT_USER,
                        (L"Software\\Classes\\AppID\\" + fac::guid_text(fac::kAppId)).c_str(), 0,
                        KEY_READ, &k) == ERROR_SUCCESS);
    if (k != nullptr) {
        CHECK(RegQueryValueExW(k, L"LaunchPermission", nullptr, nullptr, sd, &size) == ERROR_SUCCESS);
        RegCloseKey(k);
        LPWSTR text = nullptr;
        if (ConvertSecurityDescriptorToStringSecurityDescriptorW(sd, SDDL_REVISION_1,
                                                                 DACL_SECURITY_INFORMATION, &text, nullptr)) {
            std::printf("    launch permission: %ls\n", text);
            const std::wstring t = text;
            LocalFree(text);
        }
        // Every entry grants exactly 0xB = execute | execute local |
        // activate local: none of the remote rights (0x4, 0x10).
        BOOL present = FALSE;
        BOOL defaulted = FALSE;
        PACL dacl = nullptr;
        CHECK(GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted) && present && dacl);
        if (dacl != nullptr) {
            CHECK(dacl->AceCount == 3);
            for (DWORD i = 0; i < dacl->AceCount; ++i) {
                void* ace = nullptr;
                if (GetAce(dacl, i, &ace)) {
                    const DWORD mask = static_cast<ACCESS_ALLOWED_ACE*>(ace)->Mask;
                    CHECK(mask == 0xB);
                }
            }
        }
    }

    // Removal removes it from the category and from ProgID lookup.
    CHECK(fac::unregister_class(fac::Scope::current_user, clsid, prog).ok());
    CHECK(fac::remove_app_id(fac::Scope::current_user).ok());
    CHECK(!reg_exists(prog));
    CHECK(!reg_exists(cls));
    CHECK(FAILED(CLSIDFromProgID(prog.c_str(), &found)));
    CHECK(!in_category(clsid));
}
