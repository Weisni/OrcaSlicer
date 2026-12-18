#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace Slic3r::FilamentPicker {

inline constexpr auto default_format = L"[$AmsSlot] | [$MaterialType] | [$MaterialName] | [$Profile] | [$MaterialRemainingAmount] | [$MaterialId]";
inline constexpr auto compact_format = L"[$AmsSlot] - [$MaterialName] ([$MaterialRemainingAmount])";
inline constexpr const wchar_t *fields[] = {
    L"AmsSlot", L"MaterialType", L"MaterialName", L"Manufacturer", L"Profile", L"ProfileFull",
    L"MaterialRemainingAmount", L"MaterialRemainingPercent", L"MaterialId", L"MaterialUUID",
    L"ColorHex", L"ColorRGB", L"ColorDistance", L"ColorType", L"ProfileAvailable"
};

struct Row {
    int index = -1;
    std::wstring slot, material, name, manufacturer, profile, uuid, color;
    std::vector<std::wstring> palette;
    std::optional<int64_t> remaining_mg, nominal_mg;
    bool rainbow = false;
    bool assigned = false;
    bool compatible = false;
    // A profile may have a default color, but is never a physical inventory item.
    bool physical() const { return !uuid.empty() || !slot.empty(); }
    std::wstring color_type() const;
    std::wstring search_text;
};

struct Labels {
    std::wstring unmounted, solid, multi, rainbow, yes, no;
};

struct Query {
    std::wstring words, material, manufacturer, availability, position, profile, color_type, compatible;
    std::wstring minimum, maximum, color, tolerance;
    bool include_minimum = true, include_maximum = true;
    std::wstring mix;
    std::wstring error;
    std::wstring serialize() const;
};

struct Match {
    int index;
    std::optional<double> distance;
    int second = -1;
    std::wstring predicted;
    int first_percent = 0;
};

// The UI passes case-folded strings. Short choices prefer prefixes over substrings.
std::vector<int> suggestions(const std::vector<std::wstring> &choices, const std::wstring &input);
const Row *row_at(const std::vector<Row> &rows, int index);
std::wstring invalid_field(const std::wstring &pattern);
std::wstring format(const std::wstring &pattern, const Row &row, const Labels &labels,
                    std::optional<double> distance = {});
std::wstring search_text(const Row &row);
Query parse(const std::wstring &input);
std::vector<Match> find(const std::vector<Row> &rows, const Query &query);
bool valid_color(const std::wstring &color);
std::wstring rgb_text(const std::wstring &color);

} // namespace Slic3r::FilamentPicker
