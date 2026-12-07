// Product name, version and build variant (M-02). The build hash is added in
// the release procedure (Part 3, 5.5).
#pragma once

#include <string>

namespace spancom {
namespace version {

// "SpanCOM OPC Tunneler"
const char* product_name();
// "major.minor.patch", from the CMake project version.
const char* number();
// "legacy" or "modern".
const char* variant();
// Name, version, variant and architecture in one line, for logs and --version.
std::string full();

}  // namespace version
}  // namespace spancom
