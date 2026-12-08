// Stub (WP-1.1 sub-task 2): tests must fail until sub-task 6.
#include "core/config_store.h"

namespace spancom {
namespace config {

Store::Store(std::wstring path) : path_(std::move(path)), has_active_(false), next_id_(1) {}
LoadReport Store::load() {
    LoadReport r;
    r.error = Error(ErrorCode::internal, "stub");
    return r;
}
Error Store::save(const Config&) { return Error(ErrorCode::internal, "stub"); }
bool Store::has_active() const { return false; }
Config Store::active() const { return Config(); }
int Store::subscribe(Subscriber) { return 0; }
void Store::unsubscribe(int) {}
void Store::activate(const Config&) {}
Result<std::string> read_file(const std::wstring&, std::size_t) {
    return Error(ErrorCode::internal, "stub");
}
Error write_file_atomic(const std::wstring&, const std::string&, const std::wstring&) {
    return Error(ErrorCode::internal, "stub");
}

}  // namespace config
}  // namespace spancom
