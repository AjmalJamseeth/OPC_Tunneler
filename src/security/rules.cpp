#include "security/rules.h"

#include <windows.h>

#include "core/text.h"

namespace spancom {
namespace security {

std::wstring fold_case(const std::wstring& text) {
    std::wstring out = text;
    if (!out.empty()) CharUpperBuffW(&out[0], static_cast<DWORD>(out.size()));
    return out;
}

// The classic matcher with one remembered star: on a mismatch it returns to
// the last star and lets it take one more character. Each character of the
// text is compared with each position of the pattern at most once per star
// retry, which bounds the work by the product of the lengths.
bool wildcard_match(const std::wstring& pattern, const std::wstring& text) {
    std::size_t p = 0;
    std::size_t t = 0;
    std::size_t star = std::wstring::npos;  // position after the last star seen
    std::size_t mark = 0;                   // text position when that star was seen
    while (t < text.size()) {
        if (p < pattern.size() && (pattern[p] == L'?' || pattern[p] == text[t])) {
            ++p;
            ++t;
        } else if (p < pattern.size() && pattern[p] == L'*') {
            star = ++p;
            mark = t;
        } else if (star != std::wstring::npos) {
            p = star;
            t = ++mark;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == L'*') ++p;
    return p == pattern.size();
}

ItemRules ItemRules::from_lists(const std::vector<std::string>& browse, const std::vector<std::string>& read,
                                const std::vector<std::string>& write) {
    ItemRules r;
    const std::vector<std::string>* lists[3] = {&browse, &read, &write};
    for (int i = 0; i < 3; ++i) {
        for (const std::string& s : *lists[i]) {
            Pattern p;
            std::wstring w = from_utf8(s);
            if (!w.empty() && w[0] == L'!') {
                p.deny = true;
                w.erase(0, 1);
            }
            p.folded = fold_case(w);
            r.lists_[i].push_back(p);
        }
    }
    return r;
}

bool ItemRules::allows(RuleOp op, const std::wstring& item_id) const {
    const std::vector<Pattern>& list = lists_[static_cast<int>(op)];
    const std::wstring id = fold_case(item_id);
    bool allowed = false;
    for (const Pattern& p : list) {
        if (!wildcard_match(p.folded, id)) continue;
        if (p.deny) return false;  // a deny pattern decides
        allowed = true;
    }
    return allowed;
}

}  // namespace security
}  // namespace spancom
