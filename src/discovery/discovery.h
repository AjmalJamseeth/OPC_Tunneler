// Discovery of the OPC servers installed on this computer (M-08, WP-2.7;
// TUN-005). Reads the component categories that OPC servers register under
// (DA 2.05a 5.1) from the registry: the 64-bit and the 32-bit view of the
// machine's classes, and the current user's classes. (The Component
// Categories Manager shows a process only its own view, so a 64-bit process
// would miss the 32-bit servers that 32-bit reference clients list.) No
// server is started.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/error.h"

namespace spancom {
namespace discovery {

const std::uint32_t kDa10 = 0x1;  // registered under CATID_OPCDAServer10
const std::uint32_t kDa20 = 0x2;  // registered under CATID_OPCDAServer20
const std::uint32_t kView64 = 0x100;    // found in the machine's 64-bit view
const std::uint32_t kView32 = 0x200;    // found in the machine's 32-bit view
const std::uint32_t kViewUser = 0x400;  // found in the current user's classes

struct ServerInfo {
    std::wstring prog_id;      // empty when the class names none
    std::wstring description;  // the class's description
    std::wstring clsid;        // {...}
    std::uint32_t versions = 0;
};

// The DA servers registered on this computer, by ProgID.
Result<std::vector<ServerInfo>> list_da_servers();

}  // namespace discovery
}  // namespace spancom
