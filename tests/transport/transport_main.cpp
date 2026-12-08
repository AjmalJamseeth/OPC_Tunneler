// Test program entry for the transport and TLS tests: starts the crypto
// library first (thread safety, PSA), as the product does.
#include <cstdio>

#include "security/crypto.h"
#include "crash_trace.h"
#include "testrunner.h"

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);  // output survives a crash
    spancom::test::install_crash_trace();
    spancom::security::CryptoScope crypto;
    if (!crypto.status().ok()) {
        std::printf("crypto start-up failed: %s\n", crypto.status().to_string().c_str());
        return 1;
    }
    const char* name = argc > 1 ? argv[1] : nullptr;
    return ::spancom::test::run(name) == 0 ? 0 : 1;
}
