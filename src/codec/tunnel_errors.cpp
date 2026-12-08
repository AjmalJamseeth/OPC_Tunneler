#include "codec/tunnel_errors.h"

namespace spancom {
namespace codec {

namespace {

struct Text {
    std::uint32_t code;
    const char* text;
};

const Text kTexts[] = {
    {TUNNEL_E_LINK_DOWN, "The link to the paired node is down; the call was not sent."},
    {TUNNEL_E_TIMEOUT, "No answer from the paired node within the call time-out; the call is "
                       "reported as failed."},
    {TUNNEL_E_INTERRUPTED, "The link broke while the call was outstanding; the call is reported "
                           "as failed."},
    {TUNNEL_E_NOT_EXPOSED, "This OPC server is not made available to this node."},
    {TUNNEL_E_READ_ONLY, "Writing is not allowed: the OPC server is made available read-only."},
    {TUNNEL_E_RULE_DENIED, "An item rule of the tunnel does not allow this operation on this "
                           "item."},
    {TUNNEL_E_AUDIT_FAILED, "The write was refused because its audit record could not be "
                            "written."},
    {TUNNEL_E_NOT_LICENSED, "The licence does not cover this feature."},
    {TUNNEL_E_PROTOCOL, "The paired node broke the tunnel protocol; the link was closed."},
    {TUNNEL_E_SERVER_UNAVAILABLE, "The OPC server on the paired node is not available or not "
                                  "responding."},
    {TUNNEL_E_TYPE_NOT_SUPPORTED, "The value's data type cannot be carried by the tunnel."},
    {TUNNEL_E_TOO_LARGE, "The value or request exceeds a size limit of the tunnel."},
    {TUNNEL_E_BUSY, "The tunnel is busy; try again."},
};

}  // namespace

bool is_tunnel_error(std::uint32_t code) {
    return (code & 0xFFFF0000u) == 0xA0A50000u;
}

const char* tunnel_error_text(std::uint32_t code) {
    if (!is_tunnel_error(code)) {
        return nullptr;
    }
    for (const Text& t : kTexts) {
        if (t.code == code) {
            return t.text;
        }
    }
    return "unknown tunnel error";
}

}  // namespace codec
}  // namespace spancom
