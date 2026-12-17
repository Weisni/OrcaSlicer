#pragma once

#include <algorithm>
#include <cwctype>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace Slic3r {

// The UI folds both inputs with wxString::Lower() before matching.
class FilamentSearch
{
public:
    explicit FilamentSearch(const std::wstring &query)
    {
        std::wistringstream input(query);
        for (std::wstring term; input >> term;)
            terms.push_back(term);
    }

    bool matches(std::wstring_view row, std::wstring_view uuid = {}) const
    {
        return std::all_of(terms.begin(), terms.end(), [row, uuid](const std::wstring &term) {
            // Short slot names such as A1 frequently occur inside unrelated UUIDs.
            if (row.find(term) != std::wstring_view::npos ||
                (term.size() >= 4 && uuid.find(term) != std::wstring_view::npos))
                return true;
            // Keep short material codes, slots and numeric identifiers precise.
            if (term.size() < 4 || std::iswdigit(term.front()))
                return false;
            constexpr std::wstring_view separators = L" \t|@()[],/+-_";
            for (auto start = row.find_first_not_of(separators); start != std::wstring_view::npos;) {
                const auto end = row.find_first_of(separators, start);
                if (one_edit(term, row.substr(start, end - start)))
                    return true;
                start = row.find_first_not_of(separators, end);
            }
            return false;
        });
    }

private:
    // One insertion, deletion, replacement or adjacent transposition.
    static bool one_edit(std::wstring_view a, std::wstring_view b)
    {
        if (a.size() > b.size())
            a.swap(b);
        if (b.size() > a.size() + 1)
            return false;
        while (!a.empty() && a.front() == b.front()) {
            a.remove_prefix(1);
            b.remove_prefix(1);
        }
        if (a.empty())
            return true;
        if (a.size() != b.size())
            return a == b.substr(1);
        return a.substr(1) == b.substr(1) ||
               (a.size() > 1 && a[0] == b[1] && a[1] == b[0] && a.substr(2) == b.substr(2));
    }

    std::vector<std::wstring> terms;
};

} // namespace Slic3r
