// JSON reader and writer (M-02; ADR-0010). Strict RFC 8259:
//   - no comments, no trailing commas, no single quotes, no NaN or Infinity;
//   - a duplicate key in one object is refused;
//   - strings must be valid UTF-8 (escapes \uXXXX with surrogate pairs);
//   - a UTF-8 byte-order mark at the very start is skipped (Notepad on older
//     Windows writes one).
// Every value records the line and column (both from 1; a column counts
// characters, so a multi-byte UTF-8 character is one column) where it starts, so
// that later validation can point at it. Limits keep a damaged or hostile
// document from exhausting memory or the stack.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/error.h"

namespace spancom {
namespace json {

struct Limits {
    std::size_t max_document_bytes = 4u * 1024u * 1024u;
    std::size_t max_depth = 32;
    std::size_t max_string_bytes = 64u * 1024u;
    std::size_t max_array_elements = 4096;
    std::size_t max_object_members = 256;
};

enum class Type { null_value, boolean, number, string, array, object };

// "null", "boolean", "number", "string", "array", "object".
const char* type_name(Type type);

class Value;
typedef std::pair<std::string, Value> Member;

class Value {
public:
    Value() = default;

    static Value make_null();
    static Value make_bool(bool b);
    static Value make_integer(std::int64_t i);
    static Value make_number(double d);
    static Value make_string(std::string s);
    static Value make_array();
    static Value make_object();

    Type type() const { return type_; }
    bool is_null() const { return type_ == Type::null_value; }
    bool is_bool() const { return type_ == Type::boolean; }
    bool is_number() const { return type_ == Type::number; }
    bool is_string() const { return type_ == Type::string; }
    bool is_array() const { return type_ == Type::array; }
    bool is_object() const { return type_ == Type::object; }

    bool as_bool() const { return bool_; }
    // True when the number was written without fraction or exponent and fits
    // a signed 64-bit integer.
    bool is_integer() const { return type_ == Type::number && is_integer_; }
    std::int64_t as_integer() const { return integer_; }
    double as_double() const { return number_; }
    const std::string& as_string() const { return string_; }

    const std::vector<Value>& elements() const { return elements_; }
    std::vector<Value>& elements() { return elements_; }
    const std::vector<Member>& members() const { return members_; }
    std::vector<Member>& members() { return members_; }

    // Member of an object by key; null when absent or not an object.
    const Value* find(const std::string& key) const;

    // Builders for the writer. push_back and set keep insertion order; set
    // replaces an existing member with the same key.
    void push_back(Value v);
    void set(const std::string& key, Value v);

    int line() const { return line_; }
    int column() const { return column_; }
    void set_position(int line, int column) {
        line_ = line;
        column_ = column;
    }

private:
    Type type_ = Type::null_value;
    bool bool_ = false;
    bool is_integer_ = false;
    std::int64_t integer_ = 0;
    double number_ = 0.0;
    std::string string_;
    std::vector<Value> elements_;
    std::vector<Member> members_;
    int line_ = 0;
    int column_ = 0;
};

// Where and why parsing stopped.
struct ParseError {
    int line = 0;
    int column = 0;
    std::string reason;
};

// Parses a complete document. On failure returns false and fills *error;
// *out is then unspecified.
bool parse(const std::string& text, Value* out, ParseError* error,
           const Limits& limits = Limits());

// Writes the value as JSON: two-space indentation, members in stored order,
// LF line breaks, a final line break. Strings are escaped as RFC 8259 asks;
// non-ASCII UTF-8 is written as is. Doubles use the shortest form that reads
// back to the same value.
std::string write(const Value& value);

}  // namespace json
}  // namespace spancom
