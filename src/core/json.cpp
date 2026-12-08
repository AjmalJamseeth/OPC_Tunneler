#include "core/json.h"

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace spancom {
namespace json {

const char* type_name(Type type) {
    switch (type) {
    case Type::null_value: return "null";
    case Type::boolean: return "boolean";
    case Type::number: return "number";
    case Type::string: return "string";
    case Type::array: return "array";
    case Type::object: return "object";
    }
    return "unknown";
}

Value Value::make_null() { return Value(); }

Value Value::make_bool(bool b) {
    Value v;
    v.type_ = Type::boolean;
    v.bool_ = b;
    return v;
}

Value Value::make_integer(std::int64_t i) {
    Value v;
    v.type_ = Type::number;
    v.is_integer_ = true;
    v.integer_ = i;
    v.number_ = static_cast<double>(i);
    return v;
}

Value Value::make_number(double d) {
    Value v;
    v.type_ = Type::number;
    v.number_ = d;
    return v;
}

Value Value::make_string(std::string s) {
    Value v;
    v.type_ = Type::string;
    v.string_ = std::move(s);
    return v;
}

Value Value::make_array() {
    Value v;
    v.type_ = Type::array;
    return v;
}

Value Value::make_object() {
    Value v;
    v.type_ = Type::object;
    return v;
}

const Value* Value::find(const std::string& key) const {
    if (type_ != Type::object) {
        return nullptr;
    }
    for (const Member& m : members_) {
        if (m.first == key) {
            return &m.second;
        }
    }
    return nullptr;
}

void Value::push_back(Value v) { elements_.push_back(std::move(v)); }

void Value::set(const std::string& key, Value v) {
    for (Member& m : members_) {
        if (m.first == key) {
            m.second = std::move(v);
            return;
        }
    }
    members_.push_back(Member(key, std::move(v)));
}

namespace {

class Parser {
public:
    Parser(const std::string& text, const Limits& limits, ParseError* error)
        : t_(text), limits_(limits), error_(error), pos_(0), line_(1), column_(1), depth_(0) {}

    bool run(Value* out) {
        if (t_.size() > limits_.max_document_bytes) {
            error_->line = 0;
            error_->column = 0;
            error_->reason = "document too large (" + std::to_string(t_.size()) +
                             " bytes; the limit is " +
                             std::to_string(limits_.max_document_bytes) + ")";
            return false;
        }
        if (t_.size() >= 3 && static_cast<unsigned char>(t_[0]) == 0xEF &&
            static_cast<unsigned char>(t_[1]) == 0xBB && static_cast<unsigned char>(t_[2]) == 0xBF) {
            pos_ = 3;  // byte-order mark: skipped, no column
        }
        skip_whitespace();
        if (at_end()) {
            return fail("empty document: expected a JSON value");
        }
        if (!parse_value(out)) {
            return false;
        }
        skip_whitespace();
        if (!at_end()) {
            return fail("unexpected text after the end of the document");
        }
        return true;
    }

private:
    bool at_end() const { return pos_ >= t_.size(); }
    unsigned char peek() const { return static_cast<unsigned char>(t_[pos_]); }

    // Consumes one byte and keeps line and column. CR LF, LF and a lone CR
    // each end a line; UTF-8 continuation bytes do not count as columns.
    void advance() {
        const unsigned char c = peek();
        ++pos_;
        if (c == '\n') {
            ++line_;
            column_ = 1;
        } else if (c == '\r') {
            if (!at_end() && peek() == '\n') {
                return;  // the LF ends the line
            }
            ++line_;
            column_ = 1;
        } else if ((c & 0xC0) != 0x80) {
            ++column_;
        }
    }

    bool fail(const std::string& reason) { return fail_at(line_, column_, reason); }

    bool fail_at(int line, int column, const std::string& reason) {
        error_->line = line;
        error_->column = column;
        error_->reason = reason;
        return false;
    }

    void skip_whitespace() {
        while (!at_end()) {
            const unsigned char c = peek();
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                advance();
            } else {
                break;
            }
        }
    }

    bool fail_unexpected() {
        if (at_end()) {
            return fail("unexpected end of document");
        }
        const unsigned char c = peek();
        if (c == '/') {
            return fail("comments are not allowed in JSON");
        }
        if (c == '\'') {
            return fail("strings must use double quotes");
        }
        if (c >= 0x21 && c < 0x7F) {
            return fail(std::string("unexpected character '") + static_cast<char>(c) + "'");
        }
        return fail("unexpected character (byte " + std::to_string(c) + ")");
    }

    bool parse_value(Value* out) {
        skip_whitespace();
        if (at_end()) {
            return fail("unexpected end of document");
        }
        const int line = line_;
        const int column = column_;
        bool ok = false;
        switch (peek()) {
        case '{': ok = parse_object(out); break;
        case '[': ok = parse_array(out); break;
        case '"': {
            std::string s;
            ok = parse_string(&s);
            if (ok) {
                *out = Value::make_string(std::move(s));
            }
            break;
        }
        case 't': ok = parse_literal("true", out); break;
        case 'f': ok = parse_literal("false", out); break;
        case 'n': ok = parse_literal("null", out); break;
        default:
            if (peek() == '-' || (peek() >= '0' && peek() <= '9')) {
                ok = parse_number(out);
            } else {
                return fail_unexpected();
            }
        }
        if (ok) {
            out->set_position(line, column);
        }
        return ok;
    }

    bool parse_literal(const char* word, Value* out) {
        const std::string w = word;
        if (t_.compare(pos_, w.size(), w) != 0) {
            return fail("unknown word: expected true, false or null");
        }
        for (std::size_t i = 0; i < w.size(); ++i) {
            advance();
        }
        if (w == "true") {
            *out = Value::make_bool(true);
        } else if (w == "false") {
            *out = Value::make_bool(false);
        } else {
            *out = Value::make_null();
        }
        return true;
    }

    bool enter() {
        if (depth_ >= limits_.max_depth) {
            return fail("nesting deeper than " + std::to_string(limits_.max_depth) + " levels");
        }
        ++depth_;
        return true;
    }

    bool parse_object(Value* out) {
        if (!enter()) {
            return false;
        }
        advance();  // {
        *out = Value::make_object();
        skip_whitespace();
        if (!at_end() && peek() == '}') {
            advance();
            --depth_;
            return true;
        }
        for (;;) {
            skip_whitespace();
            if (at_end()) {
                return fail("unexpected end of document");
            }
            if (peek() == '}') {
                return fail("trailing comma is not allowed");
            }
            if (peek() != '"') {
                if (peek() == '/') {
                    return fail_unexpected();
                }
                return fail("expected a string key");
            }
            const int key_line = line_;
            const int key_column = column_;
            if (out->members().size() >= limits_.max_object_members) {
                return fail("more than " + std::to_string(limits_.max_object_members) +
                            " members in one object");
            }
            std::string key;
            if (!parse_string(&key)) {
                return false;
            }
            if (out->find(key) != nullptr) {
                return fail_at(key_line, key_column, "duplicate key \"" + key + "\"");
            }
            skip_whitespace();
            if (at_end() || peek() != ':') {
                if (!at_end() && peek() == '/') {
                    return fail_unexpected();
                }
                return at_end() ? fail("unexpected end of document")
                                : fail("expected ':' after the key");
            }
            advance();
            Value v;
            if (!parse_value(&v)) {
                return false;
            }
            out->members().push_back(Member(std::move(key), std::move(v)));
            skip_whitespace();
            if (at_end()) {
                return fail("unexpected end of document");
            }
            if (peek() == ',') {
                advance();
                continue;
            }
            if (peek() == '}') {
                advance();
                --depth_;
                return true;
            }
            if (peek() == '/') {
                return fail_unexpected();
            }
            return fail("expected ',' or '}'");
        }
    }

    bool parse_array(Value* out) {
        if (!enter()) {
            return false;
        }
        advance();  // [
        *out = Value::make_array();
        skip_whitespace();
        if (!at_end() && peek() == ']') {
            advance();
            --depth_;
            return true;
        }
        for (;;) {
            skip_whitespace();
            if (at_end()) {
                return fail("unexpected end of document");
            }
            if (peek() == ']') {
                return fail("trailing comma is not allowed");
            }
            if (out->elements().size() >= limits_.max_array_elements) {
                return fail("more than " + std::to_string(limits_.max_array_elements) +
                            " elements in one array");
            }
            Value v;
            if (!parse_value(&v)) {
                return false;
            }
            out->elements().push_back(std::move(v));
            skip_whitespace();
            if (at_end()) {
                return fail("unexpected end of document");
            }
            if (peek() == ',') {
                advance();
                continue;
            }
            if (peek() == ']') {
                advance();
                --depth_;
                return true;
            }
            if (peek() == '/') {
                return fail_unexpected();
            }
            return fail("expected ',' or ']'");
        }
    }

    static int hex_value(unsigned char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }

    // Reads 4 hex digits at pos_ + offset without consuming; -1 if invalid.
    long read_hex4(std::size_t offset) const {
        if (pos_ + offset + 4 > t_.size()) {
            return -1;
        }
        long v = 0;
        for (std::size_t i = 0; i < 4; ++i) {
            const int h = hex_value(static_cast<unsigned char>(t_[pos_ + offset + i]));
            if (h < 0) {
                return -1;
            }
            v = v * 16 + h;
        }
        return v;
    }

    static void append_utf8(std::string* s, unsigned long cp) {
        if (cp < 0x80) {
            *s += static_cast<char>(cp);
        } else if (cp < 0x800) {
            *s += static_cast<char>(0xC0 | (cp >> 6));
            *s += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            *s += static_cast<char>(0xE0 | (cp >> 12));
            *s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            *s += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            *s += static_cast<char>(0xF0 | (cp >> 18));
            *s += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            *s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            *s += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    // Length of a valid UTF-8 sequence at pos_ (RFC 3629, section 4), or 0.
    std::size_t utf8_length() const {
        const std::size_t left = t_.size() - pos_;
        auto at = [this](std::size_t i) { return static_cast<unsigned char>(t_[pos_ + i]); };
        auto cont = [&](std::size_t i, unsigned char lo, unsigned char hi) {
            return i < left && at(i) >= lo && at(i) <= hi;
        };
        const unsigned char c = at(0);
        if (c >= 0xC2 && c <= 0xDF) {
            return cont(1, 0x80, 0xBF) ? 2 : 0;
        }
        if (c == 0xE0) {
            return cont(1, 0xA0, 0xBF) && cont(2, 0x80, 0xBF) ? 3 : 0;
        }
        if ((c >= 0xE1 && c <= 0xEC) || c == 0xEE || c == 0xEF) {
            return cont(1, 0x80, 0xBF) && cont(2, 0x80, 0xBF) ? 3 : 0;
        }
        if (c == 0xED) {  // excludes the surrogate range U+D800..U+DFFF
            return cont(1, 0x80, 0x9F) && cont(2, 0x80, 0xBF) ? 3 : 0;
        }
        if (c == 0xF0) {
            return cont(1, 0x90, 0xBF) && cont(2, 0x80, 0xBF) && cont(3, 0x80, 0xBF) ? 4 : 0;
        }
        if (c >= 0xF1 && c <= 0xF3) {
            return cont(1, 0x80, 0xBF) && cont(2, 0x80, 0xBF) && cont(3, 0x80, 0xBF) ? 4 : 0;
        }
        if (c == 0xF4) {
            return cont(1, 0x80, 0x8F) && cont(2, 0x80, 0xBF) && cont(3, 0x80, 0xBF) ? 4 : 0;
        }
        return 0;
    }

    bool parse_string(std::string* out) {
        const int start_line = line_;
        const int start_column = column_;
        advance();  // opening quote
        out->clear();
        for (;;) {
            if (out->size() > limits_.max_string_bytes) {
                return fail_at(start_line, start_column,
                               "string longer than " + std::to_string(limits_.max_string_bytes) +
                                   " bytes");
            }
            if (at_end()) {
                return fail("unexpected end of document inside a string");
            }
            const unsigned char c = peek();
            if (c == '"') {
                advance();
                if (out->size() > limits_.max_string_bytes) {
                    return fail_at(start_line, start_column,
                                   "string longer than " +
                                       std::to_string(limits_.max_string_bytes) + " bytes");
                }
                return true;
            }
            if (c < 0x20) {
                return fail("control character in a string must be written as an escape");
            }
            if (c == '\\') {
                if (!parse_escape(out)) {
                    return false;
                }
                continue;
            }
            if (c < 0x80) {
                *out += static_cast<char>(c);
                advance();
                continue;
            }
            const std::size_t n = utf8_length();
            if (n == 0) {
                return fail("invalid UTF-8 in a string");
            }
            for (std::size_t i = 0; i < n; ++i) {
                *out += t_[pos_];
                advance();
            }
        }
    }

    bool parse_escape(std::string* out) {
        const int line = line_;
        const int column = column_;
        if (pos_ + 1 >= t_.size()) {
            advance();
            return fail("unexpected end of document inside a string");
        }
        const unsigned char e = static_cast<unsigned char>(t_[pos_ + 1]);
        char simple = 0;
        switch (e) {
        case '"': simple = '"'; break;
        case '\\': simple = '\\'; break;
        case '/': simple = '/'; break;
        case 'b': simple = '\b'; break;
        case 'f': simple = '\f'; break;
        case 'n': simple = '\n'; break;
        case 'r': simple = '\r'; break;
        case 't': simple = '\t'; break;
        case 'u': break;
        default:
            return fail_at(line, column, "invalid escape sequence in a string");
        }
        if (simple != 0) {
            *out += simple;
            advance();
            advance();
            return true;
        }
        const long first = read_hex4(2);
        if (first < 0) {
            return fail_at(line, column, "invalid \\u escape: four hexadecimal digits expected");
        }
        unsigned long cp = static_cast<unsigned long>(first);
        std::size_t consumed = 6;
        if (cp >= 0xDC00 && cp <= 0xDFFF) {
            return fail_at(line, column, "lone low surrogate in a \\u escape");
        }
        if (cp >= 0xD800 && cp <= 0xDBFF) {
            const long second = (pos_ + 7 < t_.size() && t_[pos_ + 6] == '\\' &&
                                 t_[pos_ + 7] == 'u')
                                    ? read_hex4(8)
                                    : -1;
            if (second < 0xDC00 || second > 0xDFFF) {
                return fail_at(line, column, "lone high surrogate in a \\u escape");
            }
            cp = 0x10000 + ((cp - 0xD800) << 10) + (static_cast<unsigned long>(second) - 0xDC00);
            consumed = 12;
        }
        append_utf8(out, cp);
        for (std::size_t i = 0; i < consumed; ++i) {
            advance();
        }
        return true;
    }

    bool is_digit_at(std::size_t p) const {
        return p < t_.size() && t_[p] >= '0' && t_[p] <= '9';
    }

    bool parse_number(Value* out) {
        const std::size_t start = pos_;
        std::size_t p = pos_;
        bool negative = false;
        if (t_[p] == '-') {
            negative = true;
            ++p;
        }
        if (!is_digit_at(p)) {
            return fail("invalid number: a digit must follow '-'");
        }
        if (t_[p] == '0') {
            ++p;
        } else {
            while (is_digit_at(p)) {
                ++p;
            }
        }
        bool integral = true;
        if (p < t_.size() && t_[p] == '.') {
            integral = false;
            ++p;
            if (!is_digit_at(p)) {
                return fail("invalid number: a digit must follow '.'");
            }
            while (is_digit_at(p)) {
                ++p;
            }
        }
        if (p < t_.size() && (t_[p] == 'e' || t_[p] == 'E')) {
            integral = false;
            ++p;
            if (p < t_.size() && (t_[p] == '+' || t_[p] == '-')) {
                ++p;
            }
            if (!is_digit_at(p)) {
                return fail("invalid number: a digit must follow the exponent");
            }
            while (is_digit_at(p)) {
                ++p;
            }
        }
        const std::string text = t_.substr(start, p - start);
        while (pos_ < p) {
            advance();
        }
        if (integral) {
            // Magnitude in unsigned arithmetic; fits when <= 2^63 - 1 (or 2^63
            // when negative).
            const std::uint64_t limit =
                negative ? 9223372036854775808ULL : 9223372036854775807ULL;
            std::uint64_t m = 0;
            bool fits = true;
            for (std::size_t i = negative ? 1 : 0; i < text.size(); ++i) {
                const std::uint64_t d = static_cast<std::uint64_t>(text[i] - '0');
                if (m > (limit - d) / 10) {
                    fits = false;
                    break;
                }
                m = m * 10 + d;
            }
            if (fits) {
                std::int64_t v;
                if (negative) {
                    v = (m == 9223372036854775808ULL)
                            ? (-9223372036854775807LL - 1)
                            : -static_cast<std::int64_t>(m);
                } else {
                    v = static_cast<std::int64_t>(m);
                }
                *out = Value::make_integer(v);
                return true;
            }
        }
        errno = 0;
        const double d = std::strtod(text.c_str(), nullptr);
        if (!std::isfinite(d)) {
            return fail_at(line_, column_ - static_cast<int>(text.size()),
                           "number out of range");
        }
        *out = Value::make_number(d);
        return true;
    }

    const std::string& t_;
    const Limits& limits_;
    ParseError* error_;
    std::size_t pos_;
    int line_;
    int column_;
    std::size_t depth_;
};

void write_string(const std::string& s, std::string* out) {
    static const char hex[] = "0123456789ABCDEF";
    *out += '"';
    for (char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        switch (c) {
        case '"': *out += "\\\""; break;
        case '\\': *out += "\\\\"; break;
        case '\b': *out += "\\b"; break;
        case '\f': *out += "\\f"; break;
        case '\n': *out += "\\n"; break;
        case '\r': *out += "\\r"; break;
        case '\t': *out += "\\t"; break;
        default:
            if (c < 0x20) {
                *out += "\\u00";
                *out += hex[c >> 4];
                *out += hex[c & 0x0F];
            } else {
                *out += ch;
            }
        }
    }
    *out += '"';
}

std::string format_double(double d) {
    if (!std::isfinite(d)) {
        return "null";  // JSON cannot express it
    }
    char buf[40];
    for (int precision = 15; precision <= 17; ++precision) {
        std::snprintf(buf, sizeof buf, "%.*g", precision, d);
        if (std::strtod(buf, nullptr) == d) {
            break;
        }
    }
    std::string s = buf;
    // A double that prints like an integer ("2", "-0") would read back as an
    // integer, losing its type and the sign of zero: keep a fraction part
    // (found by the fuzzer, WP-1.8).
    if (s.find_first_of(".eE") == std::string::npos) {
        s += ".0";
    }
    return s;
}

void write_value(const Value& v, int indent, std::string* out) {
    const std::string pad(static_cast<std::size_t>(indent) * 2u, ' ');
    const std::string inner(static_cast<std::size_t>(indent + 1) * 2u, ' ');
    switch (v.type()) {
    case Type::null_value: *out += "null"; break;
    case Type::boolean: *out += v.as_bool() ? "true" : "false"; break;
    case Type::number:
        *out += v.is_integer() ? std::to_string(v.as_integer()) : format_double(v.as_double());
        break;
    case Type::string: write_string(v.as_string(), out); break;
    case Type::array:
        if (v.elements().empty()) {
            *out += "[]";
            break;
        }
        *out += "[\n";
        for (std::size_t i = 0; i < v.elements().size(); ++i) {
            *out += inner;
            write_value(v.elements()[i], indent + 1, out);
            *out += (i + 1 < v.elements().size()) ? ",\n" : "\n";
        }
        *out += pad + "]";
        break;
    case Type::object:
        if (v.members().empty()) {
            *out += "{}";
            break;
        }
        *out += "{\n";
        for (std::size_t i = 0; i < v.members().size(); ++i) {
            *out += inner;
            write_string(v.members()[i].first, out);
            *out += ": ";
            write_value(v.members()[i].second, indent + 1, out);
            *out += (i + 1 < v.members().size()) ? ",\n" : "\n";
        }
        *out += pad + "}";
        break;
    }
}

}  // namespace

bool parse(const std::string& text, Value* out, ParseError* error, const Limits& limits) {
    ParseError ignored;
    Parser parser(text, limits, error != nullptr ? error : &ignored);
    return parser.run(out);
}

std::string write(const Value& value) {
    std::string out;
    write_value(value, 0, &out);
    out += '\n';
    return out;
}

}  // namespace json
}  // namespace spancom
