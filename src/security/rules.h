// Item rules (M-09; SEC-007, WP-3.1, ADR-0028): allow and deny patterns per
// exposure for browse, read and write, applied on the server-side node.
//
//   *  any run of characters (none included);  ?  exactly one character;
//   a pattern starting with ! denies; upper and lower case are alike.
//
// For one operation an item is allowed when it matches at least one allow
// pattern of that operation's list and no deny pattern; an empty list allows
// nothing. An exposure without a rules object has no ItemRules at all and
// allows everything (the caller holds no rules then).
#pragma once

#include <string>
#include <vector>

namespace spancom {
namespace security {

enum class RuleOp { browse = 0, read = 1, write = 2 };

class ItemRules {
public:
    // From the configuration's three lists (UTF-8 patterns).
    static ItemRules from_lists(const std::vector<std::string>& browse, const std::vector<std::string>& read,
                                const std::vector<std::string>& write);

    bool allows(RuleOp op, const std::wstring& item_id) const;

private:
    struct Pattern {
        std::wstring folded;  // upper-case, without the leading !
        bool deny = false;
    };
    std::vector<Pattern> lists_[3];
};

// Upper case, for matching without regard to case (the operating system's
// own mapping, independent of the user's locale).
std::wstring fold_case(const std::wstring& text);

// Whether text matches pattern; both already folded. At most
// (pattern length + 1) * (text length + 1) steps: no backtracking explosion.
bool wildcard_match(const std::wstring& pattern, const std::wstring& text);

}  // namespace security
}  // namespace spancom
