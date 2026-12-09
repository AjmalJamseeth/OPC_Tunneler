// WP-2.1: the OPC DA definitions (src/opc, ADR-0020) against the interface
// registration of the OPC Core Components on this computer.
#include <windows.h>

#include <cstdio>
#include <string>
#include <utility>

#include "opc/opc_da.h"
#include "testrunner.h"

namespace opc = spancom::opc;

namespace {

// --- Method count of a C++ interface declaration ---------------------------
// A probe derived from I adds one virtual function, which takes the slot
// after I's last method. Calling it on a fake object whose table entry N
// returns N tells that slot's position, which is I's method count.

template <int N>
int __stdcall slot(void*) {
    return N;
}

template <int... N>
struct SlotTable {
    static void* table[sizeof...(N)];
};
template <int... N>
void* SlotTable<N...>::table[sizeof...(N)] = {reinterpret_cast<void*>(&slot<N>)...};

template <int... N>
void** make_table(std::integer_sequence<int, N...>) {
    return SlotTable<N...>::table;
}

template <typename I>
struct Probe : public I {
    virtual int STDMETHODCALLTYPE spancom_probe_slot() = 0;
};

template <typename I>
int declared_methods() {
    struct Fake {
        void** vtable;
    } fake = {make_table(std::make_integer_sequence<int, 48>())};
    Probe<I>* p = reinterpret_cast<Probe<I>*>(&fake);
    return p->spancom_probe_slot();
}

// --- Registration ------------------------------------------------------------

std::wstring guid_text(const GUID& g) {
    wchar_t buf[64] = {};
    if (StringFromGUID2(g, buf, 64) == 0) return std::wstring();
    return buf;
}

bool reg_string(const std::wstring& key, const wchar_t* value, std::wstring* out) {
    wchar_t buf[256] = {};
    DWORD size = sizeof buf;
    if (RegGetValueW(HKEY_CLASSES_ROOT, key.c_str(), value, RRF_RT_REG_SZ, nullptr, buf, &size) !=
        ERROR_SUCCESS) {
        return false;
    }
    *out = buf;
    return true;
}

bool core_components_installed() {
    std::wstring name;
    return reg_string(L"Interface\\" + guid_text(opc::IID_IOPCServer), nullptr, &name);
}

template <typename I>
void check_interface(const wchar_t* name, const IID& iid, bool registry) {
    CHECK(__uuidof(I) == iid);  // the declaration's identifier equals the constant
    const int declared = declared_methods<I>();
    CHECK(declared == opc::MethodCount<I>::value);
    if (!registry) {
        std::printf("    %-30ls declared %2d\n", name, declared);
        return;
    }
    const std::wstring key = L"Interface\\" + guid_text(iid);
    std::wstring reg_name;
    std::wstring reg_count;
    const bool found = reg_string(key, nullptr, &reg_name);
    const bool counted = reg_string(key + L"\\NumMethods", nullptr, &reg_count);
    std::printf("    %-30ls declared %2d, registered %ls %ls\n", name, declared,
                found ? reg_name.c_str() : L"(missing)", counted ? reg_count.c_str() : L"-");
    CHECK(found);
    CHECK(reg_name == name);
    CHECK(counted && std::stoi(reg_count) == declared);
}

}  // namespace

TEST_CASE("opc.definitions_match_registration") {
    const bool registry = core_components_installed();
    if (!registry) {
        std::printf("    the OPC Core Components are not installed here: only the declared "
                    "method counts are checked\n");
    }
    check_interface<opc::IOPCServer>(L"IOPCServer", opc::IID_IOPCServer, registry);
    check_interface<opc::IOPCServerPublicGroups>(L"IOPCServerPublicGroups",
                                                 opc::IID_IOPCServerPublicGroups, registry);
    check_interface<opc::IOPCBrowseServerAddressSpace>(
        L"IOPCBrowseServerAddressSpace", opc::IID_IOPCBrowseServerAddressSpace, registry);
    check_interface<opc::IOPCGroupStateMgt>(L"IOPCGroupStateMgt", opc::IID_IOPCGroupStateMgt,
                                            registry);
    check_interface<opc::IOPCPublicGroupStateMgt>(L"IOPCPublicGroupStateMgt",
                                                  opc::IID_IOPCPublicGroupStateMgt, registry);
    check_interface<opc::IOPCSyncIO>(L"IOPCSyncIO", opc::IID_IOPCSyncIO, registry);
    check_interface<opc::IOPCAsyncIO>(L"IOPCAsyncIO", opc::IID_IOPCAsyncIO, registry);
    check_interface<opc::IOPCItemMgt>(L"IOPCItemMgt", opc::IID_IOPCItemMgt, registry);
    check_interface<opc::IEnumOPCItemAttributes>(L"IEnumOPCItemAttributes",
                                                 opc::IID_IEnumOPCItemAttributes, registry);
    check_interface<opc::IOPCDataCallback>(L"IOPCDataCallback", opc::IID_IOPCDataCallback,
                                           registry);
    check_interface<opc::IOPCAsyncIO2>(L"IOPCAsyncIO2", opc::IID_IOPCAsyncIO2, registry);
    check_interface<opc::IOPCItemProperties>(L"IOPCItemProperties", opc::IID_IOPCItemProperties,
                                             registry);
    check_interface<opc::IOPCCommon>(L"IOPCCommon", opc::IID_IOPCCommon, registry);
    check_interface<opc::IOPCShutdown>(L"IOPCShutdown", opc::IID_IOPCShutdown, registry);
}

TEST_CASE("opc.structure_layouts") {
    // Structures crossing the proxy are laid out by the proxy from the IDL;
    // a mismatch shows in the later tests. Here: the sizes that follow from
    // the transcribed member lists on this platform.
    std::printf("    OPCITEMDEF %u, OPCITEMRESULT %u, OPCITEMSTATE %u, OPCSERVERSTATUS %u bytes\n",
                static_cast<unsigned>(sizeof(opc::OPCITEMDEF)),
                static_cast<unsigned>(sizeof(opc::OPCITEMRESULT)),
                static_cast<unsigned>(sizeof(opc::OPCITEMSTATE)),
                static_cast<unsigned>(sizeof(opc::OPCSERVERSTATUS)));
#if defined(_M_X64)
    static_assert(sizeof(opc::OPCITEMDEF) == 48, "OPCITEMDEF layout");
    static_assert(sizeof(opc::OPCITEMRESULT) == 24, "OPCITEMRESULT layout");
    static_assert(sizeof(opc::OPCITEMSTATE) == 40, "OPCITEMSTATE layout");
#else
    static_assert(sizeof(opc::OPCITEMDEF) == 28, "OPCITEMDEF layout");
    static_assert(sizeof(opc::OPCITEMRESULT) == 20, "OPCITEMRESULT layout");
    static_assert(sizeof(opc::OPCITEMSTATE) == 32, "OPCITEMSTATE layout");
#endif
}
