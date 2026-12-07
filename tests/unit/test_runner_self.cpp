// Proves that the runner counts a failed check, so that a passing run means
// something.
#include "testrunner.h"

TEST_CASE("unit.runner_self") {
    const int before = ::spancom::test::failure_count();
    ::spancom::test::report_failure(__FILE__, __LINE__, "deliberate failure (expected)");
    const int after = ::spancom::test::failure_count();
    // Undo the deliberate failure before checking, so the test passes only if
    // the counter really moved by one.
    ::spancom::test::failure_count() = before;
    CHECK(after == before + 1);
}
