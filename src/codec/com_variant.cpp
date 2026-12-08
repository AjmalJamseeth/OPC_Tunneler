#include "codec/com_variant.h"

#include <oleauto.h>

#include <cstring>
#include <vector>

#include "codec/tunnel_errors.h"

namespace spancom {
namespace codec {

namespace {

const HRESULT kNotSupported = static_cast<HRESULT>(TUNNEL_E_TYPE_NOT_SUPPORTED);
const HRESULT kTooLarge = static_cast<HRESULT>(TUNNEL_E_TOO_LARGE);

bool element_supported(VARTYPE element) {
    return fixed_size(element) > 0 || element == VT_BSTR || element == VT_DECIMAL ||
           element == VT_VARIANT;
}

Decimal from_com(const DECIMAL& d) {
    Decimal x;
    x.scale = d.scale;
    x.sign = d.sign;
    x.hi32 = d.Hi32;
    x.lo64 = d.Lo64;
    return x;
}

void to_com(const Decimal& x, DECIMAL* d) {
    d->scale = x.scale;
    d->sign = x.sign;
    d->Hi32 = x.hi32;
    d->Lo64 = x.lo64;
}

// Releases a safe array's data lock on every path.
class DataAccess {
public:
    explicit DataAccess(SAFEARRAY* psa) : psa_(psa), data_(nullptr) {
        if (FAILED(SafeArrayAccessData(psa_, &data_))) {
            data_ = nullptr;
        }
    }
    ~DataAccess() {
        if (data_ != nullptr) {
            SafeArrayUnaccessData(psa_);
        }
    }
    DataAccess(const DataAccess&) = delete;
    DataAccess& operator=(const DataAccess&) = delete;
    void* data() const { return data_; }

private:
    SAFEARRAY* psa_;
    void* data_;
};

HRESULT to_value_at(const VARIANT& in, Value* out, const Limits& limits, std::size_t depth) {
    if (depth > limits.max_variant_depth) {
        return kTooLarge;
    }
    const VARTYPE vt = in.vt;
    if ((vt & VT_BYREF) != 0) {
        return kNotSupported;  // a pointer into the client's memory
    }
    Value v;
    v.vt = vt;
    if ((vt & VT_ARRAY) == 0) {
        if (!is_carried_scalar(vt)) {
            return kNotSupported;  // interfaces, records, vectors, unknown types
        }
        if (vt == VT_BSTR) {
            v.str_null = in.bstrVal == nullptr;
            if (!v.str_null) {
                v.str.assign(in.bstrVal, SysStringLen(in.bstrVal));
            }
        } else if (vt == VT_DECIMAL) {
            v.dec = from_com(in.decVal);
        } else if (fixed_size(vt) > 0) {
            std::memcpy(&v.bits, &in.llVal, fixed_size(vt));
        }
        *out = std::move(v);
        return S_OK;
    }
    const VARTYPE element = static_cast<VARTYPE>(vt & VT_TYPEMASK);
    if ((vt & ~(VT_ARRAY | VT_TYPEMASK)) != 0 || !element_supported(element) ||
        in.parray == nullptr) {
        return kNotSupported;
    }
    SAFEARRAY* psa = in.parray;
    const UINT dims = SafeArrayGetDim(psa);
    if (dims == 0 || dims > limits.max_array_dims) {
        return dims == 0 ? kNotSupported : kTooLarge;
    }
    std::shared_ptr<ArrayData> a = std::make_shared<ArrayData>();
    a->element_vt = element;
    std::uint64_t count = 1;
    for (UINT d = 1; d <= dims; ++d) {
        LONG lower = 0;
        LONG upper = 0;
        if (FAILED(SafeArrayGetLBound(psa, d, &lower)) ||
            FAILED(SafeArrayGetUBound(psa, d, &upper))) {
            return kNotSupported;
        }
        ArrayBound b;
        b.lower = lower;
        b.count = static_cast<std::uint32_t>(static_cast<std::int64_t>(upper) - lower + 1);
        count *= b.count;
        if (count > limits.max_array_elements) {
            return kTooLarge;
        }
        a->bounds.push_back(b);
    }
    const std::size_t n = static_cast<std::size_t>(count);
    // The copy below relies on the element size the type implies; the array
    // must agree (review finding R-14).
    const std::size_t expected_size = fixed_size(element) > 0 ? fixed_size(element)
                                      : element == VT_BSTR    ? sizeof(BSTR)
                                      : element == VT_DECIMAL ? sizeof(DECIMAL)
                                                              : sizeof(VARIANT);
    if (SafeArrayGetElemsize(psa) != expected_size) {
        return kNotSupported;
    }
    DataAccess access(psa);
    if (n > 0 && access.data() == nullptr) {
        return kNotSupported;
    }
    if (fixed_size(element) > 0) {
        a->fixed.resize(n * fixed_size(element));
        if (n > 0) {
            std::memcpy(a->fixed.data(), access.data(), a->fixed.size());
        }
    } else if (element == VT_BSTR) {
        const BSTR* p = static_cast<const BSTR*>(access.data());
        a->strings.resize(n);
        a->string_null.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            a->string_null[i] = p[i] == nullptr ? 1 : 0;
            if (p[i] != nullptr) {
                a->strings[i].assign(p[i], SysStringLen(p[i]));
            }
        }
    } else if (element == VT_DECIMAL) {
        const DECIMAL* p = static_cast<const DECIMAL*>(access.data());
        a->decimals.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            a->decimals[i] = from_com(p[i]);
        }
    } else {
        const VARIANT* p = static_cast<const VARIANT*>(access.data());
        a->variants.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            const HRESULT hr = to_value_at(p[i], &a->variants[i], limits, depth + 1);
            if (FAILED(hr)) {
                return hr;
            }
        }
    }
    v.array = a;
    *out = std::move(v);
    return S_OK;
}

}  // namespace

HRESULT to_value(const VARIANT& in, Value* out, const Limits& limits) {
    return to_value_at(in, out, limits, 0);
}

HRESULT to_variant(const Value& in, VARIANT* out) {
    VariantInit(out);
    if (!is_carried(in.vt)) {
        return kNotSupported;
    }
    if (!in.is_array()) {
        if (in.vt == VT_BSTR) {
            BSTR b = nullptr;
            if (!in.str_null) {
                b = SysAllocStringLen(in.str.data(), static_cast<UINT>(in.str.size()));
                if (b == nullptr) {
                    return E_OUTOFMEMORY;
                }
            }
            out->bstrVal = b;
        } else if (in.vt == VT_DECIMAL) {
            to_com(in.dec, &out->decVal);  // overlaps vt: set vt afterwards
        } else if (fixed_size(in.vt) > 0) {
            std::memcpy(&out->llVal, &in.bits, fixed_size(in.vt));
        }
        out->vt = in.vt;
        return S_OK;
    }
    if (!in.array || in.array->bounds.empty()) {
        return kNotSupported;
    }
    const ArrayData& a = *in.array;
    const VARTYPE element = static_cast<VARTYPE>(in.vt & VT_TYPEMASK);
    std::vector<SAFEARRAYBOUND> bounds(a.bounds.size());
    for (std::size_t i = 0; i < a.bounds.size(); ++i) {
        bounds[i].cElements = a.bounds[i].count;
        bounds[i].lLbound = a.bounds[i].lower;
    }
    SAFEARRAY* psa = SafeArrayCreate(element, static_cast<UINT>(bounds.size()), bounds.data());
    if (psa == nullptr) {
        return E_OUTOFMEMORY;
    }
    const std::size_t n = a.element_count();
    HRESULT hr = S_OK;
    {
        DataAccess access(psa);
        if (n > 0 && access.data() == nullptr) {
            hr = E_OUTOFMEMORY;
        } else if (fixed_size(element) > 0) {
            if (a.fixed.size() != n * fixed_size(element)) {
                hr = kNotSupported;
            } else if (n > 0) {
                std::memcpy(access.data(), a.fixed.data(), a.fixed.size());
            }
        } else if (element == VT_BSTR) {
            BSTR* p = static_cast<BSTR*>(access.data());
            for (std::size_t i = 0; i < n && SUCCEEDED(hr); ++i) {
                const bool is_null = i < a.string_null.size() && a.string_null[i] != 0;
                if (!is_null && i < a.strings.size()) {
                    p[i] = SysAllocStringLen(a.strings[i].data(),
                                             static_cast<UINT>(a.strings[i].size()));
                    if (p[i] == nullptr) {
                        hr = E_OUTOFMEMORY;
                    }
                }
            }
        } else if (element == VT_DECIMAL) {
            DECIMAL* p = static_cast<DECIMAL*>(access.data());
            for (std::size_t i = 0; i < n && i < a.decimals.size(); ++i) {
                to_com(a.decimals[i], &p[i]);
            }
        } else {
            VARIANT* p = static_cast<VARIANT*>(access.data());
            for (std::size_t i = 0; i < n && i < a.variants.size() && SUCCEEDED(hr); ++i) {
                hr = to_variant(a.variants[i], &p[i]);
            }
        }
    }
    if (FAILED(hr)) {
        SafeArrayDestroy(psa);
        return hr;
    }
    out->vt = in.vt;
    out->parray = psa;
    return S_OK;
}

}  // namespace codec
}  // namespace spancom
