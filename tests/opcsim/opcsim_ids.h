// Identity of the SpanCOM test simulation server (WP-2.1; test equipment).
#pragma once

#include <windows.h>

namespace spancom {
namespace opcsim {

// {5E7C1A90-2B4D-4C1E-9F3A-7D61C0A4B215}
const CLSID CLSID_TestSim = {0x5e7c1a90, 0x2b4d, 0x4c1e, {0x9f, 0x3a, 0x7d, 0x61, 0xc0, 0xa4, 0xb2, 0x15}};
const wchar_t* const kProgId = L"SpanCOM.TestSim.1";

// The same server as a 32-bit in-process DLL (WP-2.10).
// {5E7C1A91-2B4D-4C1E-9F3A-7D61C0A4B215}
const CLSID CLSID_TestSim32 = {0x5e7c1a91, 0x2b4d, 0x4c1e, {0x9f, 0x3a, 0x7d, 0x61, 0xc0, 0xa4, 0xb2, 0x15}};
const wchar_t* const kProgId32 = L"SpanCOM.TestSim32.1";

}  // namespace opcsim
}  // namespace spancom
