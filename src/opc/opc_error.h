// OPC Data Access 2.05a error and status codes (ADR-0020). Transcribed from
// the OPC Data Access Custom Interface Specification 2.05A, Appendix A, and
// the property error code of section 7. Citations: tests/citations/da-2.05a.md.
#pragma once

#include <windows.h>

namespace spancom {
namespace opc {

const HRESULT OPC_E_INVALIDHANDLE = static_cast<HRESULT>(0xC0040001L);
const HRESULT OPC_E_BADTYPE = static_cast<HRESULT>(0xC0040004L);
const HRESULT OPC_E_PUBLIC = static_cast<HRESULT>(0xC0040005L);
const HRESULT OPC_E_BADRIGHTS = static_cast<HRESULT>(0xC0040006L);
const HRESULT OPC_E_UNKNOWNITEMID = static_cast<HRESULT>(0xC0040007L);
const HRESULT OPC_E_INVALIDITEMID = static_cast<HRESULT>(0xC0040008L);
const HRESULT OPC_E_INVALIDFILTER = static_cast<HRESULT>(0xC0040009L);
const HRESULT OPC_E_UNKNOWNPATH = static_cast<HRESULT>(0xC004000AL);
const HRESULT OPC_E_RANGE = static_cast<HRESULT>(0xC004000BL);
const HRESULT OPC_E_DUPLICATENAME = static_cast<HRESULT>(0xC004000CL);
const HRESULT OPC_S_UNSUPPORTEDRATE = static_cast<HRESULT>(0x0004000DL);
const HRESULT OPC_S_CLAMP = static_cast<HRESULT>(0x0004000EL);
const HRESULT OPC_S_INUSE = static_cast<HRESULT>(0x0004000FL);
const HRESULT OPC_E_INVALIDCONFIGFILE = static_cast<HRESULT>(0xC0040010L);
const HRESULT OPC_E_NOTFOUND = static_cast<HRESULT>(0xC0040011L);
const HRESULT OPC_E_INVALID_PID = static_cast<HRESULT>(0xC0040203L);

}  // namespace opc
}  // namespace spancom
