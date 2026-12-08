// WP-1.4: values and COM VARIANT conversion, bit-exact (DA-004, TC-111).
// Types as cited in tests/citations/variant-types.md.
#include <windows.h>
#include <oleauto.h>

#include <cfloat>
#include <climits>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "codec/com_variant.h"
#include "codec/tunnel_errors.h"
#include "codec/value.h"
#include "codec/wire.h"
#include "testrunner.h"

namespace codec = spancom::codec;

namespace {

// Bytes of a fixed-size VARIANT value.
std::size_t variant_fixed_size(VARTYPE vt) {
    switch (vt) {
    case VT_I1: case VT_UI1: return 1;
    case VT_I2: case VT_UI2: case VT_BOOL: return 2;
    case VT_I4: case VT_UI4: case VT_INT: case VT_UINT: case VT_R4: case VT_ERROR: return 4;
    case VT_I8: case VT_UI8: case VT_R8: case VT_CY: case VT_DATE: return 8;
    default: return 0;
    }
}

bool bstr_equal(BSTR a, BSTR b) {
    if (a == nullptr || b == nullptr) {
        return a == b;
    }
    const UINT la = SysStringLen(a);
    return la == SysStringLen(b) && std::memcmp(a, b, la * sizeof(OLECHAR)) == 0;
}

bool decimal_equal(const DECIMAL& a, const DECIMAL& b) {
    return a.scale == b.scale && a.sign == b.sign && a.Hi32 == b.Hi32 && a.Lo64 == b.Lo64;
}

bool variant_equal(const VARIANT& a, const VARIANT& b);

bool array_equal(SAFEARRAY* a, SAFEARRAY* b, VARTYPE element) {
    if (a == nullptr || b == nullptr) {
        return a == b;
    }
    const UINT dims = SafeArrayGetDim(a);
    if (dims != SafeArrayGetDim(b)) {
        return false;
    }
    std::size_t count = 1;
    for (UINT d = 1; d <= dims; ++d) {
        LONG la = 0, ua = 0, lb = 0, ub = 0;
        SafeArrayGetLBound(a, d, &la);
        SafeArrayGetUBound(a, d, &ua);
        SafeArrayGetLBound(b, d, &lb);
        SafeArrayGetUBound(b, d, &ub);
        if (la != lb || ua != ub) {
            return false;
        }
        count *= static_cast<std::size_t>(ua - la + 1);
    }
    VARTYPE ta = 0, tb = 0;
    SafeArrayGetVartype(a, &ta);
    SafeArrayGetVartype(b, &tb);
    if (ta != element || tb != element) {
        return false;
    }
    void* pa = nullptr;
    void* pb = nullptr;
    if (FAILED(SafeArrayAccessData(a, &pa))) {
        return false;
    }
    if (FAILED(SafeArrayAccessData(b, &pb))) {
        SafeArrayUnaccessData(a);
        return false;
    }
    bool same = true;
    if (element == VT_BSTR) {
        for (std::size_t i = 0; i < count && same; ++i) {
            same = bstr_equal(static_cast<BSTR*>(pa)[i], static_cast<BSTR*>(pb)[i]);
        }
    } else if (element == VT_DECIMAL) {
        for (std::size_t i = 0; i < count && same; ++i) {
            same = decimal_equal(static_cast<DECIMAL*>(pa)[i], static_cast<DECIMAL*>(pb)[i]);
        }
    } else if (element == VT_VARIANT) {
        for (std::size_t i = 0; i < count && same; ++i) {
            same = variant_equal(static_cast<VARIANT*>(pa)[i], static_cast<VARIANT*>(pb)[i]);
        }
    } else {
        same = std::memcmp(pa, pb, count * variant_fixed_size(element)) == 0;
    }
    SafeArrayUnaccessData(a);
    SafeArrayUnaccessData(b);
    return same;
}

bool variant_equal(const VARIANT& a, const VARIANT& b) {
    if (a.vt != b.vt) {
        return false;
    }
    if (a.vt & VT_ARRAY) {
        return array_equal(a.parray, b.parray, static_cast<VARTYPE>(a.vt & VT_TYPEMASK));
    }
    switch (a.vt) {
    case VT_EMPTY: case VT_NULL: return true;
    case VT_BSTR: return bstr_equal(a.bstrVal, b.bstrVal);
    case VT_DECIMAL: return decimal_equal(a.decVal, b.decVal);
    default: break;
    }
    const std::size_t n = variant_fixed_size(a.vt);
    return n > 0 && std::memcmp(&a.llVal, &b.llVal, n) == 0;
}

// VARIANT -> value -> bytes -> value -> VARIANT, then bit comparison.
bool round_trip(const VARIANT& in, const char* what) {
    codec::Value v;
    HRESULT hr = codec::to_value(in, &v);
    if (FAILED(hr)) {
        std::printf("    %s: to_value 0x%08lX\n", what, static_cast<unsigned long>(hr));
        return false;
    }
    codec::Writer w;
    codec::encode_value(w, v);
    codec::Reader r(w.data().data(), w.size(), codec::Limits());
    codec::Value back;
    if (!codec::decode_value(r, &back) || !r.expect_end()) {
        std::printf("    %s: decode %s\n", what, r.error().to_string().c_str());
        return false;
    }
    if (!(back == v)) {
        std::printf("    %s: value differs after decoding\n", what);
        return false;
    }
    VARIANT out;
    VariantInit(&out);
    hr = codec::to_variant(back, &out);
    const bool same = SUCCEEDED(hr) && variant_equal(in, out);
    if (!same) {
        std::printf("    %s: VARIANT differs (vt in 0x%04X, out 0x%04X, hr 0x%08lX)\n", what, in.vt,
                    out.vt, static_cast<unsigned long>(hr));
    }
    VariantClear(&out);
    return same;
}

VARIANT with_bits(VARTYPE vt, unsigned long long bits) {
    VARIANT v;
    VariantInit(&v);
    v.vt = vt;
    std::memcpy(&v.llVal, &bits, variant_fixed_size(vt));
    return v;
}

// A one-dimensional safe array of fixed-size elements with the given bytes.
VARIANT fixed_array(VARTYPE element, const void* data, ULONG count, LONG lower = 0) {
    SAFEARRAYBOUND b;
    b.cElements = count;
    b.lLbound = lower;
    VARIANT v;
    VariantInit(&v);
    v.vt = static_cast<VARTYPE>(VT_ARRAY | element);
    v.parray = SafeArrayCreate(element, 1, &b);
    void* p = nullptr;
    if (v.parray != nullptr && SUCCEEDED(SafeArrayAccessData(v.parray, &p))) {
        if (count > 0) {
            std::memcpy(p, data, count * variant_fixed_size(element));
        }
        SafeArrayUnaccessData(v.parray);
    }
    return v;
}

}  // namespace

TEST_CASE("codec.tc111_scalars") {
    struct Case {
        VARTYPE vt;
        unsigned long long bits;
        const char* what;
    };
    const Case cases[] = {
        {VT_I1, 0x80, "I1 min"}, {VT_I1, 0x7F, "I1 max"}, {VT_I1, 0, "I1 zero"},
        {VT_UI1, 0xFF, "UI1 max"}, {VT_I2, 0x8000, "I2 min"}, {VT_I2, 0x7FFF, "I2 max"},
        {VT_UI2, 0xFFFF, "UI2 max"}, {VT_I4, 0x80000000, "I4 min"}, {VT_I4, 0x7FFFFFFF, "I4 max"},
        {VT_UI4, 0xFFFFFFFF, "UI4 max"}, {VT_INT, 0x80000000, "INT min"},
        {VT_UINT, 0xFFFFFFFF, "UINT max"}, {VT_I8, 0x8000000000000000ull, "I8 min"},
        {VT_I8, 0x7FFFFFFFFFFFFFFFull, "I8 max"}, {VT_UI8, 0xFFFFFFFFFFFFFFFFull, "UI8 max"},
        {VT_R4, 0x00000000, "R4 +0"}, {VT_R4, 0x80000000, "R4 -0"},
        {VT_R4, 0x7F7FFFFF, "R4 max"}, {VT_R4, 0x00000001, "R4 smallest denormal"},
        {VT_R4, 0x7F800000, "R4 +inf"}, {VT_R4, 0xFF800000, "R4 -inf"},
        {VT_R4, 0x7FC12345, "R4 quiet NaN payload"}, {VT_R4, 0x7F800001, "R4 signalling NaN"},
        {VT_R8, 0x0000000000000000ull, "R8 +0"}, {VT_R8, 0x8000000000000000ull, "R8 -0"},
        {VT_R8, 0x7FEFFFFFFFFFFFFFull, "R8 max"}, {VT_R8, 0x0000000000000001ull, "R8 denormal"},
        {VT_R8, 0x7FF0000000000000ull, "R8 +inf"}, {VT_R8, 0xFFF8000000000000ull, "R8 -NaN"},
        {VT_R8, 0x7FF0000000000001ull, "R8 signalling NaN"},
        {VT_CY, 0x8000000000000000ull, "CY min"}, {VT_CY, 0x7FFFFFFFFFFFFFFFull, "CY max"},
        {VT_DATE, 0xC124103400000000ull, "DATE -657434 (year 100)"},
        {VT_DATE, 0x4146909FFFFFFFFFull, "DATE late"}, {VT_DATE, 0x7FF8000000000001ull, "DATE NaN"},
        {VT_BOOL, 0xFFFF, "BOOL true"}, {VT_BOOL, 0x0000, "BOOL false"},
        {VT_BOOL, 0x0001, "BOOL non-canonical 1"}, {VT_ERROR, 0x80004005, "ERROR E_FAIL"},
        {VT_ERROR, 0x00000000, "ERROR S_OK"},
    };
    for (const Case& c : cases) {
        CHECK(round_trip(with_bits(c.vt, c.bits), c.what));
    }
    VARIANT e;
    VariantInit(&e);
    CHECK(round_trip(e, "EMPTY"));
    e.vt = VT_NULL;
    CHECK(round_trip(e, "NULL"));
    VARIANT d;
    VariantInit(&d);
    d.vt = VT_DECIMAL;
    d.decVal.scale = 0;
    d.decVal.sign = 0;
    d.decVal.Hi32 = 0xFFFFFFFFu;
    d.decVal.Lo64 = 0xFFFFFFFFFFFFFFFFull;
    CHECK(round_trip(d, "DECIMAL max"));
    d.vt = VT_DECIMAL;
    d.decVal.scale = 28;
    d.decVal.sign = DECIMAL_NEG;
    d.decVal.Hi32 = 1;
    d.decVal.Lo64 = 0x123456789ABCDEFull;
    CHECK(round_trip(d, "DECIMAL scale 28 negative"));
}

TEST_CASE("codec.tc111_strings") {
    struct Owned {
        VARIANT v;
        explicit Owned(BSTR b) {
            VariantInit(&v);
            v.vt = VT_BSTR;
            v.bstrVal = b;
        }
        ~Owned() { VariantClear(&v); }
    };
    {
        Owned o(SysAllocString(L""));
        CHECK(round_trip(o.v, "empty string"));
    }
    {
        Owned o(nullptr);
        CHECK(round_trip(o.v, "null BSTR"));
    }
    {
        Owned o(SysAllocStringLen(L"a\0b", 3));
        CHECK(round_trip(o.v, "embedded NUL"));
    }
    {
        Owned o(SysAllocString(L"Temp °C € \U0001F600 中文"));
        CHECK(round_trip(o.v, "non-ASCII"));
    }
    {
        const wchar_t lone[] = {0xD800, L'x', 0xDFFF, 0xDBFF, 0};
        Owned o(SysAllocStringLen(lone, 4));
        CHECK(round_trip(o.v, "unpaired surrogates"));
    }
    {
        const std::wstring big(100000, L'é');
        Owned o(SysAllocStringLen(big.data(), static_cast<UINT>(big.size())));
        CHECK(round_trip(o.v, "100 000 characters"));
    }
}

TEST_CASE("codec.tc111_arrays") {
    // Every fixed-size element type, with boundary values.
    {
        const signed char i1[] = {-128, 0, 127};
        VARIANT v = fixed_array(VT_I1, i1, 3);
        CHECK(round_trip(v, "array I1"));
        VariantClear(&v);
        const unsigned char ui1[] = {0, 255};
        v = fixed_array(VT_UI1, ui1, 2);
        CHECK(round_trip(v, "array UI1"));
        VariantClear(&v);
        const short i2[] = {SHRT_MIN, -1, SHRT_MAX};
        v = fixed_array(VT_I2, i2, 3);
        CHECK(round_trip(v, "array I2"));
        VariantClear(&v);
        const unsigned short ui2[] = {0, USHRT_MAX};
        v = fixed_array(VT_UI2, ui2, 2);
        CHECK(round_trip(v, "array UI2"));
        VariantClear(&v);
        const long i4[] = {LONG_MIN, 0, LONG_MAX};
        v = fixed_array(VT_I4, i4, 3);
        CHECK(round_trip(v, "array I4"));
        VariantClear(&v);
        const unsigned long ui4[] = {0, ULONG_MAX};
        v = fixed_array(VT_UI4, ui4, 2);
        CHECK(round_trip(v, "array UI4"));
        VariantClear(&v);
        const long long i8[] = {LLONG_MIN, LLONG_MAX};
        v = fixed_array(VT_I8, i8, 2);
        CHECK(round_trip(v, "array I8"));
        VariantClear(&v);
        const unsigned long long ui8[] = {0, ULLONG_MAX};
        v = fixed_array(VT_UI8, ui8, 2);
        CHECK(round_trip(v, "array UI8"));
        VariantClear(&v);
        const int ints[] = {INT_MIN, INT_MAX};
        v = fixed_array(VT_INT, ints, 2);
        CHECK(round_trip(v, "array INT"));
        VariantClear(&v);
        const unsigned int uints[] = {0, UINT_MAX};
        v = fixed_array(VT_UINT, uints, 2);
        CHECK(round_trip(v, "array UINT"));
        VariantClear(&v);
        const unsigned int r4bits[] = {0x80000000u, 0x7FC12345u, 0x00000001u, 0x7F800000u};
        v = fixed_array(VT_R4, r4bits, 4);
        CHECK(round_trip(v, "array R4 special bit patterns"));
        VariantClear(&v);
        const unsigned long long r8bits[] = {0x8000000000000000ull, 0x7FF0000000000001ull,
                                             0x0000000000000001ull};
        v = fixed_array(VT_R8, r8bits, 3);
        CHECK(round_trip(v, "array R8 special bit patterns"));
        VariantClear(&v);
        const long long cy[] = {LLONG_MIN, 12345, LLONG_MAX};
        v = fixed_array(VT_CY, cy, 3);
        CHECK(round_trip(v, "array CY"));
        VariantClear(&v);
        const double dates[] = {-657434.0, 0.0, 2958465.0};
        v = fixed_array(VT_DATE, dates, 3);
        CHECK(round_trip(v, "array DATE"));
        VariantClear(&v);
        const short bools[] = {-1, 0, 1};
        v = fixed_array(VT_BOOL, bools, 3);
        CHECK(round_trip(v, "array BOOL"));
        VariantClear(&v);
        const long errs[] = {static_cast<long>(0x80004005), 0};
        v = fixed_array(VT_ERROR, errs, 2);
        CHECK(round_trip(v, "array ERROR"));
        VariantClear(&v);
    }
    // Empty array.
    {
        VARIANT v = fixed_array(VT_R8, nullptr, 0);
        CHECK(round_trip(v, "empty array"));
        VariantClear(&v);
    }
    // Two dimensions with non-zero lower bounds.
    {
        SAFEARRAYBOUND b[2];
        b[0].cElements = 3;
        b[0].lLbound = -2;
        b[1].cElements = 4;
        b[1].lLbound = 5;
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_ARRAY | VT_I4;
        v.parray = SafeArrayCreate(VT_I4, 2, b);
        long* p = nullptr;
        CHECK(SUCCEEDED(SafeArrayAccessData(v.parray, reinterpret_cast<void**>(&p))));
        if (p == nullptr) {
            VariantClear(&v);
            return;
        }
        for (int i = 0; i < 12; ++i) {
            p[i] = i * 1000 - 5;
        }
        SafeArrayUnaccessData(v.parray);
        CHECK(round_trip(v, "2-D array with lower bounds"));
        VariantClear(&v);
    }
    // BSTR array with a null element and an embedded NUL.
    {
        SAFEARRAYBOUND b = {3, 1};
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_ARRAY | VT_BSTR;
        v.parray = SafeArrayCreate(VT_BSTR, 1, &b);
        BSTR* p = nullptr;
        CHECK(SUCCEEDED(SafeArrayAccessData(v.parray, reinterpret_cast<void**>(&p))));
        if (p == nullptr) {
            VariantClear(&v);
            return;
        }
        p[0] = SysAllocString(L"first é");
        p[1] = nullptr;
        p[2] = SysAllocStringLen(L"x\0y", 3);
        SafeArrayUnaccessData(v.parray);
        CHECK(round_trip(v, "array BSTR"));
        VariantClear(&v);
    }
    // DECIMAL array.
    {
        SAFEARRAYBOUND b = {2, 0};
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_ARRAY | VT_DECIMAL;
        v.parray = SafeArrayCreate(VT_DECIMAL, 1, &b);
        DECIMAL* p = nullptr;
        CHECK(SUCCEEDED(SafeArrayAccessData(v.parray, reinterpret_cast<void**>(&p))));
        if (p == nullptr) {
            VariantClear(&v);
            return;
        }
        p[0].scale = 4;
        p[0].sign = 0;
        p[0].Hi32 = 7;
        p[0].Lo64 = 99;
        p[1].scale = 28;
        p[1].sign = DECIMAL_NEG;
        p[1].Hi32 = 0xFFFFFFFFu;
        p[1].Lo64 = 0xFFFFFFFFFFFFFFFFull;
        SafeArrayUnaccessData(v.parray);
        CHECK(round_trip(v, "array DECIMAL"));
        VariantClear(&v);
    }
    // VARIANT array with mixed elements and a nested array.
    {
        SAFEARRAYBOUND b = {4, 0};
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_ARRAY | VT_VARIANT;
        v.parray = SafeArrayCreate(VT_VARIANT, 1, &b);
        VARIANT* p = nullptr;
        CHECK(SUCCEEDED(SafeArrayAccessData(v.parray, reinterpret_cast<void**>(&p))));
        if (p == nullptr) {
            VariantClear(&v);
            return;
        }
        p[0].vt = VT_I4;
        p[0].lVal = -7;
        p[1].vt = VT_BSTR;
        p[1].bstrVal = SysAllocString(L"inner");
        const double inner[] = {1.5, -2.25};
        p[2] = fixed_array(VT_R8, inner, 2);
        // p[3] stays VT_EMPTY
        SafeArrayUnaccessData(v.parray);
        CHECK(round_trip(v, "array VARIANT, mixed and nested"));
        VariantClear(&v);
    }
}

TEST_CASE("codec.unsupported_types_refused") {
    codec::Value out;
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_DISPATCH;
    v.pdispVal = nullptr;
    CHECK(codec::to_value(v, &out) == static_cast<HRESULT>(codec::TUNNEL_E_TYPE_NOT_SUPPORTED));
    v.vt = VT_UNKNOWN;
    v.punkVal = nullptr;
    CHECK(codec::to_value(v, &out) == static_cast<HRESULT>(codec::TUNNEL_E_TYPE_NOT_SUPPORTED));
    v.vt = VT_RECORD;
    CHECK(codec::to_value(v, &out) == static_cast<HRESULT>(codec::TUNNEL_E_TYPE_NOT_SUPPORTED));
    long x = 5;
    v.vt = VT_BYREF | VT_I4;
    v.plVal = &x;
    CHECK(codec::to_value(v, &out) == static_cast<HRESULT>(codec::TUNNEL_E_TYPE_NOT_SUPPORTED));
    v.vt = VT_VECTOR | VT_I4;
    CHECK(codec::to_value(v, &out) == static_cast<HRESULT>(codec::TUNNEL_E_TYPE_NOT_SUPPORTED));
    v.vt = 0x0099;  // not a VARENUM value
    CHECK(codec::to_value(v, &out) == static_cast<HRESULT>(codec::TUNNEL_E_TYPE_NOT_SUPPORTED));
    // An array of interfaces.
    SAFEARRAYBOUND b = {1, 0};
    VARIANT a;
    VariantInit(&a);
    a.vt = VT_ARRAY | VT_UNKNOWN;
    a.parray = SafeArrayCreate(VT_UNKNOWN, 1, &b);
    CHECK(codec::to_value(a, &out) == static_cast<HRESULT>(codec::TUNNEL_E_TYPE_NOT_SUPPORTED));
    VariantClear(&a);
    // A value with an unsupported type cannot be turned into a VARIANT either.
    codec::Value bad;
    bad.vt = 9;  // VT_DISPATCH
    VARIANT o;
    VariantInit(&o);
    CHECK(codec::to_variant(bad, &o) == static_cast<HRESULT>(codec::TUNNEL_E_TYPE_NOT_SUPPORTED));
}

TEST_CASE("codec.value_limits") {
    codec::Limits l;
    l.max_variant_depth = 2;
    l.max_array_dims = 3;
    l.max_array_elements = 4;
    auto decode_check = [&l](const codec::Writer& w) {
        codec::Reader r(w.data().data(), w.size(), l);
        codec::Value v;
        codec::decode_value(r, &v);
        return r.error().check;
    };
    {   // VARIANT nesting 3 deep (limit 2).
        codec::Writer w;
        for (int i = 0; i < 3; ++i) {
            w.u16(codec::kVtArray | codec::kVtVariant);
            w.u8(1);
            w.u32(1);
            w.i32(0);
        }
        w.u16(codec::kVtEmpty);
        CHECK_STR_EQ(decode_check(w), "limit.variant_depth");
    }
    {   // 4 dimensions (limit 3).
        codec::Writer w;
        w.u16(codec::kVtArray | codec::kVtUi1);
        w.u8(4);
        for (int i = 0; i < 4; ++i) {
            w.u32(1);
            w.i32(0);
        }
        w.u8(0);
        CHECK_STR_EQ(decode_check(w), "limit.array_dims");
    }
    {   // 5 elements (limit 4), in two dimensions (product).
        codec::Writer w;
        w.u16(codec::kVtArray | codec::kVtUi1);
        w.u8(2);
        w.u32(5);
        w.i32(0);
        w.u32(1);
        w.i32(0);
        w.raw("12345", 5);
        CHECK_STR_EQ(decode_check(w), "limit.array_elements");
    }
    {   // Dimension product that overflows 32 bits.
        codec::Writer w;
        w.u16(codec::kVtArray | codec::kVtUi1);
        w.u8(2);
        w.u32(0x10000u);
        w.i32(0);
        w.u32(0x10000u);
        w.i32(0);
        CHECK_STR_EQ(decode_check(w), "limit.array_elements");
    }
    {   // Unknown type, and arrays of EMPTY.
        codec::Writer w;
        w.u16(0x0099);
        CHECK_STR_EQ(decode_check(w), "format.vt");
        codec::Writer w2;
        w2.u16(codec::kVtArray | codec::kVtEmpty);
        w2.u8(1);
        w2.u32(0);
        w2.i32(0);
        CHECK_STR_EQ(decode_check(w2), "format.vt");
    }
    {   // Zero dimensions.
        codec::Writer w;
        w.u16(codec::kVtArray | codec::kVtI4);
        w.u8(0);
        CHECK_STR_EQ(decode_check(w), "format.array_dims");
    }
    // An oversized SAFEARRAY is refused by the conversion too.
    SAFEARRAYBOUND b = {5, 0};
    VARIANT a;
    VariantInit(&a);
    a.vt = VT_ARRAY | VT_UI1;
    a.parray = SafeArrayCreate(VT_UI1, 1, &b);
    codec::Value out;
    CHECK(codec::to_value(a, &out, l) == static_cast<HRESULT>(codec::TUNNEL_E_TOO_LARGE));
    VariantClear(&a);
}

TEST_CASE("codec.r07_value_memory_budget") {
    // Review finding R-07: the fit check counted the wire size of each
    // element (2 bytes per VARIANT, 4 per string), but each decoded element
    // takes far more memory. A message of a few megabytes could demand
    // hundreds. Decoding must stop at a memory budget, before allocating.
    auto header = [](codec::Writer& w, std::uint16_t element, std::uint32_t count) {
        w.u16(static_cast<std::uint16_t>(codec::kVtArray | element));
        w.u8(1);       // one dimension
        w.u32(count);  // elements
        w.i32(0);      // lower bound
    };
    auto check_of = [](const codec::Writer& w) {
        codec::Reader r(w.data().data(), w.size(), codec::Limits());
        codec::Value v;
        codec::decode_value(r, &v);
        return r.error().check;
    };
    {   // 4 000 000 empty VARIANTs: 8 MB on the wire.
        codec::Writer w;
        header(w, codec::kVtVariant, 4000000);
        for (std::uint32_t i = 0; i < 4000000; ++i) {
            w.u16(codec::kVtEmpty);
        }
        CHECK_STR_EQ(check_of(w), "limit.memory");
    }
    {   // 3 000 000 empty strings: 12 MB on the wire.
        codec::Writer w;
        header(w, codec::kVtBstr, 3000000);
        for (std::uint32_t i = 0; i < 3000000; ++i) {
            w.string(std::wstring());
        }
        CHECK_STR_EQ(check_of(w), "limit.memory");
    }
    {   // Within the budget: 100 000 VARIANTs decode.
        codec::Writer w;
        header(w, codec::kVtVariant, 100000);
        for (std::uint32_t i = 0; i < 100000; ++i) {
            w.u16(codec::kVtEmpty);
        }
        CHECK_STR_EQ(check_of(w), "");
    }
}

TEST_CASE("codec.r14_array_bounds_in_range") {
    // Review finding R-14: a lower bound plus a count beyond the 32-bit
    // signed range was accepted and passed on to SafeArrayCreate.
    auto check_of = [](std::int32_t lower, std::uint32_t count) {
        codec::Writer w;
        w.u16(static_cast<std::uint16_t>(codec::kVtArray | codec::kVtUi1));
        w.u8(1);
        w.u32(count);
        w.i32(lower);
        for (std::uint32_t i = 0; i < count; ++i) {
            w.u8(0);
        }
        codec::Reader r(w.data().data(), w.size(), codec::Limits());
        codec::Value v;
        codec::decode_value(r, &v);
        return r.error().check;
    };
    CHECK_STR_EQ(check_of(2147483647, 2), "format.array_bounds");
    CHECK_STR_EQ(check_of(2147483646, 2), "");   // ends exactly at the top
    CHECK_STR_EQ(check_of(-5, 3), "");
}
