// WP-1.1: JSON reader and writer. Cases follow RFC 8259 (IETF, December
// 2017): section 2 (grammar, whitespace), 4 (objects; duplicate names are
// refused here, which the RFC permits), 5 (arrays), 6 (numbers), 7 (strings
// and escapes), 8.1 (UTF-8).
#include <cmath>
#include <string>

#include "core/json.h"
#include "testrunner.h"

namespace json = spancom::json;

namespace {

bool parses(const std::string& text, json::Value* v = nullptr) {
    json::Value tmp;
    json::ParseError e;
    return json::parse(text, v != nullptr ? v : &tmp, &e);
}

// Parses text that must fail; returns the error.
json::ParseError refused(const std::string& text, const json::Limits& limits = json::Limits()) {
    json::Value v;
    json::ParseError e;
    if (json::parse(text, &v, &e, limits)) {
        e.line = -1;
        e.column = -1;
        e.reason = "(accepted)";
    }
    return e;
}

bool has(const std::string& reason, const char* part) {
    return reason.find(part) != std::string::npos;
}

std::string nested(char open, char close, int depth) {
    return std::string(static_cast<std::size_t>(depth), open) +
           std::string(static_cast<std::size_t>(depth), close);
}

}  // namespace

TEST_CASE("core.json_valid_document") {
    json::Value v;
    CHECK(parses("{\"a\": 1, \"b\": [true, false, null], \"c\": {\"d\": \"e\"}}", &v));
    CHECK(v.is_object());
    CHECK(v.members().size() == 3);
    const json::Value* a = v.find("a");
    CHECK(a != nullptr && a->is_integer() && a->as_integer() == 1);
    const json::Value* b = v.find("b");
    CHECK(b != nullptr && b->is_array() && b->elements().size() == 3);
    if (b != nullptr && b->elements().size() == 3) {
        CHECK(b->line() == 1 && b->column() == 15);
        CHECK(b->elements()[0].is_bool() && b->elements()[0].as_bool());
        CHECK(b->elements()[1].is_bool() && !b->elements()[1].as_bool());
        CHECK(b->elements()[2].is_null());
    }
    const json::Value* c = v.find("c");
    CHECK(c != nullptr && c->find("d") != nullptr && c->find("d")->as_string() == "e");
    CHECK(v.find("zzz") == nullptr);
    // Any value may be the whole document (RFC 8259, section 2).
    CHECK(parses("true"));
    CHECK(parses(" \"x\" "));
    CHECK(parses("[]"));
    CHECK(parses("{}"));
}

TEST_CASE("core.json_positions_multiline") {
    json::Value v;
    CHECK(parses("{\n  \"a\": 1,\n  \"b\": {\n    \"c\": [1, 2]\n  }\n}\n", &v));
    const json::Value* b = v.find("b");
    CHECK(b != nullptr && b->line() == 3 && b->column() == 8);
    const json::Value* c = b != nullptr ? b->find("c") : nullptr;
    CHECK(c != nullptr && c->line() == 4 && c->column() == 10);
    if (c != nullptr && c->elements().size() == 2) {
        CHECK(c->elements()[1].line() == 4 && c->elements()[1].column() == 14);
    }
}

TEST_CASE("core.json_trailing_comma_refused") {
    json::ParseError e = refused("{\n  \"a\": 1,\n  \"b\": 2,\n}");
    CHECK(e.line == 4 && e.column == 1);
    CHECK(has(e.reason, "trailing comma"));
    e = refused("[1, 2,]");
    CHECK(e.line == 1 && e.column == 7);
    CHECK(has(e.reason, "trailing comma"));
}

TEST_CASE("core.json_comment_refused") {
    json::ParseError e = refused("{\n  // a comment\n  \"a\": 1\n}");
    CHECK(e.line == 2 && e.column == 3);
    CHECK(has(e.reason, "comment"));
    e = refused("[1 /* x */]");
    CHECK(e.line == 1 && e.column == 4);
    CHECK(has(e.reason, "comment"));
}

TEST_CASE("core.json_duplicate_key_refused") {
    const json::ParseError e = refused("{\"a\": 1,\n\"a\": 2}");
    CHECK(e.line == 2 && e.column == 1);
    CHECK(has(e.reason, "duplicate key \"a\""));
}

TEST_CASE("core.json_syntax_errors") {
    json::ParseError e = refused("");
    CHECK(e.line == 1 && e.column == 1 && has(e.reason, "empty"));
    e = refused("   \n  ");
    CHECK(e.line == 2 && e.column == 3 && has(e.reason, "empty"));
    e = refused("{} x");
    CHECK(e.line == 1 && e.column == 4 && has(e.reason, "after the end"));
    e = refused("{\"a\" 1}");
    CHECK(e.line == 1 && e.column == 6 && has(e.reason, "expected ':'"));
    e = refused("{a: 1}");
    CHECK(e.line == 1 && e.column == 2 && has(e.reason, "expected a string key"));
    e = refused("['a']");
    CHECK(e.line == 1 && e.column == 2);
    e = refused("[1 2]");
    CHECK(e.line == 1 && e.column == 4 && has(e.reason, "expected ',' or ']'"));
    e = refused("{\"a\": 1");
    CHECK(e.line == 1 && e.column == 8 && has(e.reason, "end of document"));
    e = refused("\"abc");
    CHECK(e.line == 1 && e.column == 5 && has(e.reason, "end of document"));
    e = refused("tru");
    CHECK(e.line == 1 && e.column == 1);
    e = refused("nul");
    CHECK(e.line == 1 && e.column == 1);
    e = refused("[NaN]");
    CHECK(e.line == 1 && e.column == 2);
    e = refused("[Infinity]");
    CHECK(e.line == 1 && e.column == 2);
}

TEST_CASE("core.json_line_breaks") {
    // CR LF and LF both end a line.
    json::ParseError e = refused("{\r\n\"a\": 1,\r\n}");
    CHECK(e.line == 3 && e.column == 1);
    // Columns count characters: U+00E9 is two bytes, one column.
    e = refused("{\"\xC3\xA9\": 1, x}");
    CHECK(e.line == 1 && e.column == 10);
}

TEST_CASE("core.json_numbers") {
    json::Value v;
    CHECK(parses("-0", &v) && v.is_integer() && v.as_integer() == 0);
    CHECK(parses("12", &v) && v.is_integer() && v.as_integer() == 12);
    CHECK(parses("-9223372036854775808", &v) && v.is_integer() &&
          v.as_integer() == (-9223372036854775807LL - 1));
    CHECK(parses("9223372036854775807", &v) && v.is_integer() &&
          v.as_integer() == 9223372036854775807LL);
    CHECK(parses("9223372036854775808", &v) && v.is_number() && !v.is_integer() &&
          v.as_double() == 9223372036854775808.0);
    CHECK(parses("1.5e3", &v) && v.is_number() && !v.is_integer() && v.as_double() == 1500.0);
    CHECK(parses("2E-1", &v) && v.as_double() == 0.2);
    CHECK(parses("1.0", &v) && !v.is_integer() && v.as_double() == 1.0);
    for (const char* bad : {"01", "1.", ".5", "+1", "1e", "1e+", "-", "--1", "0x10", "1.e3"}) {
        const json::ParseError e = refused(bad);
        CHECK(e.line == 1 && e.column >= 1);
        if (e.reason == "(accepted)") {
            std::printf("    accepted: %s\n", bad);
        }
    }
}

TEST_CASE("core.json_strings_and_escapes") {
    json::Value v;
    CHECK(parses("\"a\\\"b\\\\c\\/d\\b\\f\\n\\r\\t\"", &v));
    CHECK_STR_EQ(v.as_string(), "a\"b\\c/d\b\f\n\r\t");
    CHECK(parses("\"\\u0041\\u00e9\\u20AC\"", &v));
    CHECK_STR_EQ(v.as_string(), "A\xC3\xA9\xE2\x82\xAC");
    CHECK(parses("\"\\uD83D\\uDE00\"", &v));
    CHECK_STR_EQ(v.as_string(), "\xF0\x9F\x98\x80");
    CHECK(parses("\"\\u0000\"", &v) && v.as_string() == std::string(1, '\0'));
    json::ParseError e = refused("\"\\uD800\"");
    CHECK(e.column == 2 && has(e.reason, "surrogate"));
    e = refused("\"\\uDC00\"");
    CHECK(e.column == 2 && has(e.reason, "surrogate"));
    e = refused("\"\\x41\"");
    CHECK(e.column == 2 && has(e.reason, "escape"));
    e = refused("\"\\u12G4\"");
    CHECK(e.column == 2 && has(e.reason, "escape"));
    // Raw control characters must be escaped (RFC 8259, section 7).
    e = refused("\"a\tb\"");
    CHECK(e.column == 3 && has(e.reason, "control character"));
    e = refused("\"a\nb\"");
    CHECK(e.line == 1 && e.column == 3 && has(e.reason, "control character"));
}

TEST_CASE("core.json_utf8_checked") {
    json::Value v;
    CHECK(parses("\"caf\xC3\xA9 \xE2\x82\xAC \xF0\x9F\x98\x80\"", &v));
    for (const char* bad : {"\"\xC3\x28\"", "\"\xC0\xAF\"", "\"\xE0\x80\xAF\"",
                            "\"\xED\xA0\x80\"", "\"\xF4\x90\x80\x80\"", "\"\xFF\"",
                            "\"\x80\"", "\"\xE2\x82\""}) {
        const json::ParseError e = refused(bad);
        CHECK(e.line == 1 && e.column == 2 && has(e.reason, "UTF-8"));
    }
    // Outside strings too.
    const json::ParseError e = refused("[1, \xFF]");
    CHECK(e.column == 5);
}

TEST_CASE("core.json_byte_order_mark") {
    json::Value v;
    CHECK(parses("\xEF\xBB\xBF{\"a\": 1}", &v));
    CHECK(v.find("a") != nullptr && v.find("a")->column() == 7);
    // Only at the very start.
    CHECK(!parses(" \xEF\xBB\xBF{}"));
}

TEST_CASE("core.json_limits") {
    CHECK(parses(nested('[', ']', 32)));
    json::ParseError e = refused(nested('[', ']', 33));
    CHECK(e.line == 1 && e.column == 33 && has(e.reason, "nesting"));
    CHECK(parses("{\"a\":" + nested('[', ']', 31) + "}"));
    e = refused("{\"a\":" + nested('[', ']', 32) + "}");
    CHECK(has(e.reason, "nesting"));

    json::Limits small;
    small.max_document_bytes = 10;
    e = refused("[1,2,3,4,5]", small);  // 11 bytes
    CHECK(e.line == 0 && has(e.reason, "too large"));

    small = json::Limits();
    small.max_string_bytes = 3;
    CHECK(parses("\"abc\""));
    e = refused("[\"abcd\"]", small);
    CHECK(e.column == 2 && has(e.reason, "string"));

    small = json::Limits();
    small.max_array_elements = 3;
    e = refused("[1,2,3,4]", small);
    CHECK(e.column == 8 && has(e.reason, "elements"));

    small = json::Limits();
    small.max_object_members = 2;
    e = refused("{\"a\":1,\"b\":2,\"c\":3}", small);
    CHECK(e.column == 14 && has(e.reason, "members"));
}

TEST_CASE("core.json_writer") {
    json::Value v;
    CHECK(parses("{\"a\":1,\"b\":[true,null],\"c\":{},\"d\":[],\"e\":\"x\\\"y\",\"f\":-2}", &v));
    CHECK_STR_EQ(json::write(v),
                 "{\n"
                 "  \"a\": 1,\n"
                 "  \"b\": [\n"
                 "    true,\n"
                 "    null\n"
                 "  ],\n"
                 "  \"c\": {},\n"
                 "  \"d\": [],\n"
                 "  \"e\": \"x\\\"y\",\n"
                 "  \"f\": -2\n"
                 "}\n");
    json::Value s = json::Value::make_string(std::string("\"\\/\b\f\n\r\t\x01\x1F\xC3\xA9", 12));
    CHECK_STR_EQ(json::write(s), "\"\\\"\\\\/\\b\\f\\n\\r\\t\\u0001\\u001F\xC3\xA9\"\n");
    CHECK_STR_EQ(json::write(json::Value::make_number(0.1)), "0.1\n");
    CHECK_STR_EQ(json::write(json::Value::make_number(1.5)), "1.5\n");
    CHECK_STR_EQ(json::write(json::Value::make_number(1e300)), "1e+300\n");
    CHECK_STR_EQ(json::write(json::Value::make_integer(-9223372036854775807LL - 1)),
                 "-9223372036854775808\n");
}

TEST_CASE("core.json_writer_round_trip") {
    const std::string doc =
        "{\"n\":{\"x\":[1,2.25,-3e-5,\"\\u00e9\\n\",false,{\"k\":null}]},\"m\":\"\\uD83D\\uDE00\"}";
    json::Value a;
    json::Value b;
    CHECK(parses(doc, &a));
    const std::string text = json::write(a);
    CHECK(parses(text, &b));
    CHECK_STR_EQ(json::write(b), text);
    // Builders.
    json::Value o = json::Value::make_object();
    o.set("one", json::Value::make_integer(1));
    o.set("two", json::Value::make_array());
    o.set("one", json::Value::make_bool(false));  // replaces, keeps position
    CHECK_STR_EQ(json::write(o), "{\n  \"one\": false,\n  \"two\": []\n}\n");
}

TEST_CASE("core.json_writer_double_keeps_type") {
    // Found by the fuzzer (WP-1.8): "-0e2" read as the double -0.0 was
    // written as "-0", which reads back as the integer 0. A double that
    // would print like an integer keeps a fraction part.
    CHECK_STR_EQ(json::write(json::Value::make_number(-0.0)), "-0.0\n");
    CHECK_STR_EQ(json::write(json::Value::make_number(2.0)), "2.0\n");
    CHECK_STR_EQ(json::write(json::Value::make_number(1e15)), "1e+15\n");
    json::Value v;
    CHECK(parses("-0e2", &v) && !v.is_integer());
    json::Value back;
    CHECK(parses(json::write(v), &back) && !back.is_integer() && std::signbit(back.as_double()));
}
