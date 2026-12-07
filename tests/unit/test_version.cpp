#include "core/version.h"
#include "testrunner.h"

#include <cctype>
#include <cstring>
#include <string>

namespace {

// True when s has the form digits.digits.digits.
bool is_semver(const char* s) {
    int parts = 0;
    int digits = 0;
    for (const char* p = s;; ++p) {
        if (*p == '.' || *p == '\0') {
            if (digits == 0) {
                return false;
            }
            ++parts;
            digits = 0;
            if (*p == '\0') {
                break;
            }
        } else if (std::isdigit(static_cast<unsigned char>(*p)) != 0) {
            ++digits;
        } else {
            return false;
        }
    }
    return parts == 3;
}

}  // namespace

TEST_CASE("unit.version") {
    CHECK(is_semver(spancom::version::number()));
    // The build system tells the test which variant it expects.
    CHECK(std::strcmp(spancom::version::variant(), SPANCOM_EXPECTED_VARIANT) == 0);
    CHECK(std::strcmp(spancom::version::product_name(), "SpanCOM OPC Tunneler") == 0);
    const std::string full = spancom::version::full();
    CHECK(full.find(spancom::version::number()) != std::string::npos);
    CHECK(full.find(spancom::version::variant()) != std::string::npos);
}

TEST_CASE("unit.version_semver_parser") {
    // The helper above must itself reject bad strings.
    CHECK(is_semver("1.2.3"));
    CHECK(!is_semver("1.2"));
    CHECK(!is_semver("1..3"));
    CHECK(!is_semver("1.2.3a"));
    CHECK(!is_semver(""));
}
