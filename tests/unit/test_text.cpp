// WP-1.1: UTF-8 / UTF-16 conversion.
#include <string>

#include "core/text.h"
#include "testrunner.h"

TEST_CASE("core.text_utf8_round_trip") {
    const std::wstring w = L"caf\u00E9 \u20AC \U0001F600 C:\\data";
    const std::string u = spancom::to_utf8(w);
    CHECK_STR_EQ(u, "caf\xC3\xA9 \xE2\x82\xAC \xF0\x9F\x98\x80 C:\\data");
    CHECK(spancom::from_utf8(u) == w);
    CHECK(spancom::to_utf8(L"").empty());
    CHECK(spancom::from_utf8("").empty());
    // Invalid input does not stop the conversion.
    CHECK(spancom::from_utf8("a\xFF" "b") == L"a\uFFFDb");
}
