// Configuration tool, action layer (M-13, WP-4.2). Not written yet: sub-task 3.
#include "cfgtool/actions.h"

namespace spancom {
namespace cfgtool {

std::wstring quote_arg(const std::wstring& arg) { return arg; }
std::wstring command_text(const Words&) { return std::wstring(); }
Words with_data(Words words, const std::wstring&) { return words; }
Words config_set(const std::string&, const std::string&) { return Words(); }
Words service_action(const std::wstring&, const std::wstring&) { return Words(); }
Words pair_export(const std::string&, const std::string&, unsigned, const std::wstring&) { return Words(); }
Words pair_import(const std::wstring&, const std::string&) { return Words(); }
Words pair_revoke(const std::string&) { return Words(); }
Words expose_add(const std::string&, const std::string&, bool, unsigned) { return Words(); }
Words expose_remove(const std::string&, const std::string&) { return Words(); }
Words expose_rule(const std::string&, const std::string&, const std::string&, const std::string&,
                  const std::string&) {
    return Words();
}
Words remote_add(const std::string&, const std::string&, const std::string&) { return Words(); }
Words remote_remove(const std::string&, const std::string&) { return Words(); }
std::vector<Words> link_changes(const config::Link&, const config::Link&) { return std::vector<Words>(); }
Outcome run(const Words&, const std::wstring&) { return Outcome(); }
std::vector<Row> overview(const std::wstring&, const std::wstring&) { return std::vector<Row>(); }

}  // namespace cfgtool
}  // namespace spancom
