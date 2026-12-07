#include "core/version.h"

#ifndef SPANCOM_VERSION_STRING
#error "SPANCOM_VERSION_STRING must be defined by the build"
#endif
#ifndef SPANCOM_VARIANT_NAME
#error "SPANCOM_VARIANT_NAME must be defined by the build"
#endif

namespace spancom {
namespace version {

const char* product_name() { return "SpanCOM OPC Tunneler"; }

const char* number() { return SPANCOM_VERSION_STRING; }

const char* variant() { return SPANCOM_VARIANT_NAME; }

std::string full() {
    std::string s = product_name();
    s += ' ';
    s += number();
    s += " (";
    s += variant();
#if defined(_M_X64)
    s += ", x64";
#elif defined(_M_IX86)
    s += ", x86";
#else
    s += ", unknown architecture";
#endif
    s += ')';
    return s;
}

}  // namespace version
}  // namespace spancom
