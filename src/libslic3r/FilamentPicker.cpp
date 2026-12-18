#include "FilamentPicker.hpp"
#include "FilamentSearch.hpp"
#include "FilamentMixer.hpp"
#include "TextureToColor/ColorUtils.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cwctype>
#include <ios>
#include <iomanip>
#include <iterator>
#include <locale>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace Slic3r::FilamentPicker {
namespace {
using RGB = tex2color::color_utils::RGB;

std::wstring lower(std::wstring text)
{
    std::transform(text.begin(), text.end(), text.begin(), [](wchar_t c) { return std::towlower(c); });
    return text;
}

RGB rgb(const std::wstring &hex)
{
    RGB result{};
    for (size_t i = 0; i < result.size(); ++i)
        result[i] = std::stoul(hex.substr(1 + i * 2, 2), nullptr, 16);
    return result;
}

std::wstring decimal(double value)
{
    std::wostringstream stream;
    stream.imbue(std::locale::classic());
    stream << std::fixed << std::setprecision(1) << value;
    return stream.str();
}

std::optional<double> number(std::wstring value)
{
    std::replace(value.begin(), value.end(), L',', L'.');
    if (value.empty() || value.find_first_not_of(L"0123456789.") != std::wstring::npos)
        return {};
    std::wistringstream stream(value);
    stream.imbue(std::locale::classic());
    double result;
    if (!(stream >> result) || !stream.eof() || !std::isfinite(result))
        return {};
    return result;
}

std::optional<double> color_distance(const RGB &target, const Row &row)
{
    std::optional<double> best;
    auto compare = [&](const std::wstring &color) {
        if (!valid_color(color))
            return;
        const double delta = tex2color::color_utils::calc_rgb_color_difference_by_ciede2000(target, rgb(color));
        if (std::isfinite(delta) && (!best || delta < *best))
            best = delta;
    };
    for (const auto &color : row.palette)
        compare(color);
    if (!best)
        compare(row.color);
    return best;
}

std::wstring field_value(const std::wstring &field, const Row &row, const Labels &labels, std::optional<double> distance)
{
    if (field == L"AmsSlot") return row.slot.empty() ? labels.unmounted : row.slot;
    if (field == L"MaterialType") return row.material;
    if (field == L"MaterialName") return row.name;
    if (field == L"Manufacturer") return row.manufacturer;
    if (field == L"ProfileFull") return row.profile;
    if (field == L"Profile") {
        auto profile = row.profile.substr(0, row.profile.find(L'@'));
        profile.erase(profile.find_last_not_of(L" ") + 1);
        return profile.empty() ? row.profile : profile;
    }
    if (field == L"MaterialRemainingAmount" && row.remaining_mg)
        return decimal(*row.remaining_mg / 1000.) + L" g";
    if (field == L"MaterialRemainingPercent" && row.remaining_mg && row.nominal_mg && *row.nominal_mg > 0)
        return decimal(100. * *row.remaining_mg / *row.nominal_mg) + L"%";
    if (field == L"MaterialId") return row.uuid.substr(0, 8);
    if (field == L"MaterialUUID") return row.uuid;
    if (field == L"ColorHex") return row.color;
    if (field == L"ColorRGB") return rgb_text(row.color);
    if (field == L"ColorDistance" && distance) return L"ΔE " + decimal(*distance);
    if (field == L"ColorType") return row.rainbow ? labels.rainbow : row.palette.size() > 1 ? labels.multi : labels.solid;
    if (field == L"ProfileAvailable") return row.assigned ? labels.yes : labels.no;
    return {};
}

// Mixed Filament accepts integer percentages with a minimum share of 10%.
int first_share(const std::wstring &mix)
{
    if (mix.size() != 5 || mix[2] != L'/' ||
        (mix.substr(0, 2) + mix.substr(3)).find_first_not_of(L"0123456789") != std::wstring::npos)
        return 0;
    const int first = std::stoi(mix.substr(0, 2));
    return first >= 10 && first <= 90 && first + std::stoi(mix.substr(3)) == 100 ? first : 0;
}

std::vector<Match> recipes(const std::vector<const Row *> &rolls, const RGB &target, int first,
                           std::optional<double> limit)
{
    std::vector<Match> result;
    const auto compare = [&](const Row &a, const Row &b) {
        const std::vector<std::string> colors{std::string(a.color.begin(), a.color.end()),
                                              std::string(b.color.begin(), b.color.end())};
        Match best{a.index, {}, b.index, {}};
        // Measured anchors and the pigment model need not form a unimodal curve.
        // Check every legal integer share and prefer balanced recipes on a tie.
        for (int share = first ? first : 10; share <= (first ? first : 90); ++share) {
            const auto color = blend_color_multi(colors, {share, 100 - share});
            const std::wstring predicted(color.begin(), color.end());
            if (!valid_color(predicted)) continue;
            const double delta = tex2color::color_utils::calc_rgb_color_difference_by_ciede2000(target, rgb(predicted));
            if (!std::isfinite(delta)) continue;
            if (!best.distance || delta < *best.distance ||
                (delta == *best.distance && std::abs(share - 50) < std::abs(best.first_percent - 50)))
                best = {a.index, delta, b.index, predicted, share};
        }
        if (best.distance && (!limit || *best.distance <= *limit))
            result.push_back(best);
    };
    for (size_t i = 0; i < rolls.size(); ++i)
        for (size_t j = i + 1; j < rolls.size(); ++j) {
            const auto &a = *rolls[i];
            const auto &b = *rolls[j];
            if (lower(a.material) != lower(b.material) || (!a.slot.empty() && a.slot == b.slot)) continue;
            compare(a, b);
            if (first && first != 50) compare(b, a);
        }
    return result;
}
} // namespace

const Row *row_at(const std::vector<Row> &rows, int index)
{
    const auto it = std::lower_bound(rows.begin(), rows.end(), index,
                                     [](const Row &r, int id) { return r.index < id; });
    return it != rows.end() && it->index == index ? &*it : nullptr;
}

std::vector<int> suggestions(const std::vector<std::wstring> &choices, const std::wstring &input)
{
    std::vector<int> exact, prefix, partial, fuzzy;
    const FilamentSearch terms(input);
    for (int i = 0; i < int(choices.size()); ++i) {
        const auto &value = choices[i];
        if (value == input) exact.push_back(i);
        else if (value.find(input) == 0) prefix.push_back(i);
        else if (value.find(input) != std::wstring::npos) partial.push_back(i);
        else if (terms.matches(value)) fuzzy.push_back(i);
    }
    exact.insert(exact.end(), prefix.begin(), prefix.end());
    if (input.size() == 1 && !exact.empty()) return exact;
    exact.insert(exact.end(), partial.begin(), partial.end());
    exact.insert(exact.end(), fuzzy.begin(), fuzzy.end());
    return exact;
}

bool valid_color(const std::wstring &color)
{
    return color.size() == 7 && color.front() == L'#' &&
           color.find_first_not_of(L"0123456789abcdefABCDEF", 1) == std::wstring::npos;
}

std::wstring rgb_text(const std::wstring &color)
{
    if (!valid_color(color))
        return {};
    const auto c = rgb(color);
    return std::to_wstring(c[0]) + L", " + std::to_wstring(c[1]) + L", " + std::to_wstring(c[2]);
}

std::wstring Row::color_type() const
{
    return rainbow ? L"rainbow" : palette.size() > 1 ? L"multi" : L"solid";
}

std::wstring invalid_field(const std::wstring &pattern)
{
    if (pattern.find_first_not_of(L" \t") == std::wstring::npos)
        return L"[$...]";
    for (size_t start = 0; (start = pattern.find(L"[$", start)) != std::wstring::npos;) {
        const auto end = pattern.find(L']', start);
        if (end == std::wstring::npos)
            return pattern.substr(start);
        const auto field = pattern.substr(start + 2, end - start - 2);
        if (std::find(std::begin(fields), std::end(fields), field) == std::end(fields))
            return pattern.substr(start, end - start + 1);
        start = end + 1;
    }
    return {};
}

std::wstring format(const std::wstring &pattern, const Row &row, const Labels &labels, std::optional<double> distance)
{
    std::wstring result;
    size_t pos = 0;
    while (true) {
        const auto start = pattern.find(L"[$", pos);
        if (start == std::wstring::npos)
            break;
        result.append(pattern, pos, start - pos);
        auto end = pattern.find(L']', start);
        if (end == std::wstring::npos)
            return {};
        const auto field = pattern.substr(start + 2, end - start - 2);
        pos = end + 1;
        if (field == L"ColorDistance" && !distance) {
            // Remove one adjacent divider, leaving unrelated literal text intact.
            if (!result.empty() && result.back() == L'(' && pos < pattern.size() && pattern[pos] == L')') {
                result.pop_back();
                ++pos;
            }
            if (result.empty())
                pos = std::min(pattern.size(), pattern.find_first_not_of(L" |·/-", pos));
            else
                result.erase(result.find_last_not_of(L" |·/-") + 1);
            continue;
        }
        const auto value = field_value(field, row, labels, distance);
        result += value.empty() ? L"-" : value;
    }
    result += pattern.substr(pos);
    return result.empty() ? row.name : result;
}

std::wstring search_text(const Row &row)
{
    std::wstring text = row.slot + L" " + row.material + L" " + row.name + L" " + row.manufacturer +
                        L" " + row.profile + L" " + row.color_type();
    if (row.remaining_mg)
        text += L" " + decimal(*row.remaining_mg / 1000.) + L" g";
    return text;
}

Query parse(const std::wstring &input)
{
    Query q;
    std::wistringstream in(input);
    for (std::wstring token; in >> token;) {
        const auto key = lower(token);
        auto fail = [&] { q.error = token; };
        if (key.front() == L'#') {
            if (!valid_color(key)) fail();
            q.color = token;
        } else if (key.front() == L'~') {
            q.tolerance = key.substr(1);
            if (!number(q.tolerance)) fail();
        } else if (key.front() == L'<' || key.front() == L'>') {
            const bool minimum = key.front() == L'>';
            const bool inclusive = key.size() > 1 && key[1] == L'=';
            auto value = key.substr(inclusive ? 2 : 1);
            if (!value.empty() && value.back() == L'g') value.pop_back();
            if (!number(value)) fail();
            (minimum ? q.minimum : q.maximum) = value;
            (minimum ? q.include_minimum : q.include_maximum) = inclusive;
        } else if (key == L"@mounted" || key == L"@inventory") {
            q.availability = key.substr(1);
        } else if (key == L"@ams" || key == L"@ht" || key == L"@ext" ||
                   (key.size() == 2 && key[0] == L'@' && key[1] >= L'a' && key[1] <= L'd')) {
            q.position = key.substr(1);
        } else if (key.find(L"type:") == 0 || key.find(L"brand:") == 0) {
            auto value = token.substr(token.find(L':') + 1);
            if (!value.empty() && value.front() == L'"') {
                std::wstring tail;
                while ((value.size() < 2 || value.back() != L'"') && in >> tail)
                    value += L" " + tail;
                if (value.size() < 2 || value.back() != L'"') fail();
                value = value.substr(1, value.size() - 2);
            }
            if (value.empty()) fail();
            (key.front() == L't' ? q.material : q.manufacturer) = value;
        } else if (key.find(L"mix:") == 0) {
            q.mix = key.substr(4);
            std::replace(q.mix.begin(), q.mix.end(), L':', L'/');
            if (q.mix != L"auto" && !first_share(q.mix)) fail();
        } else if (key == L"profile:yes" || key == L"profile:no") {
            q.profile = key.substr(8);
        } else if (key == L"compatible:yes" || key == L"compatible:no") {
            q.compatible = key.substr(11);
        } else if (key == L"color:solid" || key == L"color:multi" || key == L"color:rainbow") {
            q.color_type = key.substr(6);
        } else {
            if (!q.words.empty()) q.words += L' ';
            q.words += token;
        }
    }
    if (!q.mix.empty() && q.color.empty()) q.error = L"#RRGGBB";
    if (q.color.empty() && !q.tolerance.empty()) q.error = L"~" + q.tolerance;
    if (!q.minimum.empty() && !q.maximum.empty() && number(q.minimum) > number(q.maximum))
        q.error = L">" + q.minimum + L" <" + q.maximum;
    return q;
}

std::wstring Query::serialize() const
{
    std::wstring result = words;
    auto add = [&](const std::wstring &token) {
        if (!result.empty()) result += L' ';
        result += token;
    };
    if (!material.empty()) add(L"type:\"" + material + L"\"");
    if (!manufacturer.empty()) add(L"brand:\"" + manufacturer + L"\"");
    if (!availability.empty()) add(L"@" + availability);
    if (!position.empty()) add(L"@" + position);
    if (!minimum.empty()) add((include_minimum ? L">=" : L">") + minimum + L"g");
    if (!maximum.empty()) add((include_maximum ? L"<=" : L"<") + maximum + L"g");
    if (!profile.empty()) add(L"profile:" + profile);
    if (!compatible.empty()) add(L"compatible:" + compatible);
    if (!color_type.empty()) add(L"color:" + color_type);
    if (!color.empty()) add(color);
    if (!mix.empty()) add(L"mix:" + mix);
    if (!tolerance.empty()) add(L"~" + tolerance);
    return result;
}

std::vector<Match> find(const std::vector<Row> &rows, const Query &q)
{
    std::vector<Match> result;
    if (!q.error.empty()) return result;
    const auto lo = number(q.minimum), hi = number(q.maximum), limit = number(q.tolerance);
    const auto target = valid_color(q.color) ? std::optional<RGB>(rgb(q.color)) : std::nullopt;
    const int first = first_share(q.mix);
    const bool mixing = !q.mix.empty();
    if (mixing && (!target || (!first && q.mix != L"auto"))) return result;
    std::vector<const Row *> rolls;
    const FilamentSearch terms(q.words);
    std::set<std::wstring> seen;
    for (const auto &row : rows) {
        if (!row.uuid.empty() && !seen.insert(row.uuid).second) continue;
        if (!q.material.empty() && lower(row.material) != lower(q.material)) continue;
        if (!q.manufacturer.empty() && lower(row.manufacturer) != lower(q.manufacturer)) continue;
        if (!q.availability.empty() && (!row.physical() || (q.availability == L"mounted") != !row.slot.empty())) continue;
        if (!q.position.empty()) {
            const auto slot = lower(row.slot);
            if (q.position == L"ams" ? (slot.empty() || slot == L"ext") : slot.find(q.position) != 0) continue;
        }
        if (!q.profile.empty() && (!row.physical() || (q.profile == L"yes") != row.assigned)) continue;
        if (!q.compatible.empty() && (q.compatible == L"yes") != row.compatible) continue;
        if (!q.color_type.empty() && (q.color_type != row.color_type() || (row.palette.empty() && !valid_color(row.color)))) continue;
        if (lo || hi) {
            if (!row.remaining_mg) continue;
            const double grams = *row.remaining_mg / 1000.;
            if (lo && (q.include_minimum ? grams < *lo : grams <= *lo)) continue;
            if (hi && (q.include_maximum ? grams > *hi : grams >= *hi)) continue;
        }
        if (!terms.matches(row.search_text, lower(row.uuid))) continue;
        if (mixing) {
            if (row.physical() && !row.material.empty() && row.color_type() == L"solid" &&
                valid_color(row.color) && (!row.remaining_mg || *row.remaining_mg > 0))
                rolls.push_back(&row);
            continue;
        }
        const auto delta = target ? color_distance(*target, row) : std::nullopt;
        if (limit && (!delta || *delta > *limit)) continue;
        result.push_back({row.index, delta, -1, {}});
    }
    if (mixing) result = recipes(rolls, *target, first, limit);
    if (target)
        std::stable_sort(result.begin(), result.end(), [](const Match &a, const Match &b) {
            return a.distance && (!b.distance || *a.distance < *b.distance);
        });
    return result;
}
} // namespace Slic3r::FilamentPicker
