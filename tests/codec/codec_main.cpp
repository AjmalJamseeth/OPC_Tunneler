// Test program entry for the codec tests.
#include <cstdio>

#include "crash_trace.h"
#include "testrunner.h"

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);  // output survives a crash
    spancom::test::install_crash_trace();
    const char* name = argc > 1 ? argv[1] : nullptr;
    return ::spancom::test::run(name) == 0 ? 0 : 1;
}
