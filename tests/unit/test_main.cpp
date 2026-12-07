#include "testrunner.h"

int main(int argc, char** argv) {
    const char* name = argc > 1 ? argv[1] : nullptr;
    const int result = ::spancom::test::run(name);
    return result == 0 ? 0 : 1;
}
