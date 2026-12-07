// Minimal unit-test runner. Own code, no third-party dependency (WP-0.1).
//
// Usage in a test file:
//   #include "testrunner.h"
//   TEST_CASE("area.name") { CHECK(1 + 1 == 2); }
//
// The test executable runs every test, or only the one named on the command
// line (CTest registers each test separately). Exit code 0 means all passed.
#pragma once

#include <cstdio>
#include <cstring>
#include <vector>

namespace spancom {
namespace test {

typedef void (*TestFn)();

struct TestEntry {
    const char* name;
    TestFn fn;
};

inline std::vector<TestEntry>& registry() {
    static std::vector<TestEntry> tests;
    return tests;
}

// Number of failed checks since the counter was last read by the runner.
inline int& failure_count() {
    static int count = 0;
    return count;
}

struct Registrar {
    Registrar(const char* name, TestFn fn) {
        TestEntry entry = {name, fn};
        registry().push_back(entry);
    }
};

inline void report_failure(const char* file, int line, const char* expr) {
    std::printf("  FAILED %s(%d): %s\n", file, line, expr);
    ++failure_count();
}

// Runs the named test, or all tests when name is null. Returns the number of
// tests that failed; returns -1 when a named test does not exist.
inline int run(const char* name) {
    int failed_tests = 0;
    int run_tests = 0;
    for (const TestEntry& t : registry()) {
        if (name != nullptr && std::strcmp(name, t.name) != 0) {
            continue;
        }
        ++run_tests;
        failure_count() = 0;
        std::printf("[ RUN  ] %s\n", t.name);
        t.fn();
        if (failure_count() == 0) {
            std::printf("[  OK  ] %s\n", t.name);
        } else {
            std::printf("[ FAIL ] %s (%d failed checks)\n", t.name, failure_count());
            ++failed_tests;
        }
    }
    if (run_tests == 0) {
        std::printf("No test named %s\n", name != nullptr ? name : "(any)");
        return -1;
    }
    std::printf("%d test(s) run, %d failed\n", run_tests, failed_tests);
    return failed_tests;
}

}  // namespace test
}  // namespace spancom

#define SPANCOM_TEST_CAT2(a, b) a##b
#define SPANCOM_TEST_CAT(a, b) SPANCOM_TEST_CAT2(a, b)

#define TEST_CASE(name)                                                        \
    static void SPANCOM_TEST_CAT(spancom_test_fn_, __LINE__)();                \
    static ::spancom::test::Registrar SPANCOM_TEST_CAT(spancom_test_reg_,      \
                                                       __LINE__)(              \
        name, &SPANCOM_TEST_CAT(spancom_test_fn_, __LINE__));                  \
    static void SPANCOM_TEST_CAT(spancom_test_fn_, __LINE__)()

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            ::spancom::test::report_failure(__FILE__, __LINE__, #expr);        \
        }                                                                      \
    } while (0)
