// SpanCOM OPC Tunneler service executable (M-01).
// WP-0.1 skeleton: prints name, version and build variant. The service host,
// roles and command line arrive in WP-2.11 and WP-4.1.
#include "core/version.h"

#include <cstdio>

int main() {
    std::printf("%s\n", spancom::version::full().c_str());
    return 0;
}
