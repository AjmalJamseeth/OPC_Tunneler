// Stub (WP-1.1 sub-task 2): tests must fail until sub-task 4.
#include "core/json.h"

namespace spancom {
namespace json {

const char* type_name(Type) { return ""; }
Value Value::make_null() { return Value(); }
Value Value::make_bool(bool) { return Value(); }
Value Value::make_integer(std::int64_t) { return Value(); }
Value Value::make_number(double) { return Value(); }
Value Value::make_string(std::string) { return Value(); }
Value Value::make_array() { return Value(); }
Value Value::make_object() { return Value(); }
const Value* Value::find(const std::string&) const { return nullptr; }
void Value::push_back(Value) {}
void Value::set(const std::string&, Value) {}
bool parse(const std::string&, Value*, ParseError* error, const Limits&) {
    error->reason = "stub";
    return false;
}
std::string write(const Value&) { return std::string(); }

}  // namespace json
}  // namespace spancom
