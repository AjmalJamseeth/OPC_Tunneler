// The tunnel's own error codes (Part 2, 5.4 "Results"; ADR-0012). HRESULTs
// with the severity and customer bits set and facility 0x0A5, so they cannot
// collide with Microsoft or OPC Foundation codes: 0xA0A5nnnn. Every other
// result is passed through unchanged (DA-007).
#pragma once

#include <cstdint>

namespace spancom {
namespace codec {

const std::uint32_t kTunnelFacility = 0x0A5;

// The link to the paired node is down; the call was not sent (REL-004).
const std::uint32_t TUNNEL_E_LINK_DOWN = 0xA0A50001u;
// No answer within the call time-out; the call is reported as failed (NFR-003).
const std::uint32_t TUNNEL_E_TIMEOUT = 0xA0A50002u;
// The link broke while the call was outstanding; reported as failed (NFR-003).
const std::uint32_t TUNNEL_E_INTERRUPTED = 0xA0A50003u;
// The server is not exposed to this peer (SEC-005).
const std::uint32_t TUNNEL_E_NOT_EXPOSED = 0xA0A50004u;
// Writes are refused: the exposure is read-only (SEC-006).
const std::uint32_t TUNNEL_E_READ_ONLY = 0xA0A50005u;
// An item rule refuses the operation (SEC-007).
const std::uint32_t TUNNEL_E_RULE_DENIED = 0xA0A50006u;
// The audit record could not be written, so the write was refused (Part 2, 5.9).
const std::uint32_t TUNNEL_E_AUDIT_FAILED = 0xA0A50007u;
// The licence does not cover this feature (LIC-003).
const std::uint32_t TUNNEL_E_NOT_LICENSED = 0xA0A50008u;
// The peer broke the protocol; the link is closed.
const std::uint32_t TUNNEL_E_PROTOCOL = 0xA0A50009u;
// The real OPC server is not available or not responding (REL-005).
const std::uint32_t TUNNEL_E_SERVER_UNAVAILABLE = 0xA0A5000Au;
// The value's type cannot be carried (interface, record, by-reference).
const std::uint32_t TUNNEL_E_TYPE_NOT_SUPPORTED = 0xA0A5000Bu;
// The value or request exceeds a protocol limit.
const std::uint32_t TUNNEL_E_TOO_LARGE = 0xA0A5000Cu;
// The tunnel is busy (flow control); try again.
const std::uint32_t TUNNEL_E_BUSY = 0xA0A5000Du;

// True for any code of the tunnel facility.
bool is_tunnel_error(std::uint32_t code);
// Plain-language text of a tunnel code; "unknown tunnel error" for an
// unassigned code of the facility; null for codes of other facilities.
const char* tunnel_error_text(std::uint32_t code);

}  // namespace codec
}  // namespace spancom
