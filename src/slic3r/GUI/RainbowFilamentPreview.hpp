#pragma once

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace Slic3r::GUI {

inline constexpr char rainbow_filament_config_key[] = "quack_rainbow_filament_preview";

struct RainbowFilamentPreview {
    std::vector<std::string> colors;
    double spacing = 0;
    bool in_grams = false;
};

inline std::optional<RainbowFilamentPreview> parse_rainbow_filament_preview(const nlohmann::json& value)
{
    if (!value.is_object())
        return std::nullopt;
    const auto colors = value.find("colors");
    const auto spacing = value.find("spacing");
    const auto grams = value.find("grams");
    if (colors == value.end() || !colors->is_array() || colors->size() < 2 || colors->size() > 7 ||
        spacing == value.end() || !spacing->is_number() || grams == value.end() || !grams->is_boolean())
        return std::nullopt;

    RainbowFilamentPreview preview;
    preview.spacing = spacing->get<double>();
    preview.in_grams = grams->get<bool>();
    if (!std::isfinite(preview.spacing) || preview.spacing <= 0)
        return std::nullopt;

    for (const auto& color : *colors) {
        if (!color.is_string())
            return std::nullopt;
        const auto& hex = color.get_ref<const std::string&>();
        if (hex.size() != 7 || hex.front() != '#' ||
            !std::all_of(hex.begin() + 1, hex.end(), [](char c) {
                return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f');
            }))
            return std::nullopt;
        preview.colors.push_back(hex);
    }
    return preview;
}

inline nlohmann::json rainbow_filament_preview_json(const RainbowFilamentPreview& preview)
{
    return {{"colors", preview.colors}, {"spacing", preview.spacing}, {"grams", preview.in_grams}};
}

inline std::optional<RainbowFilamentPreview> load_rainbow_filament_preview(const std::string& data)
{
    if (data.empty() || data.size() > 512)
        return std::nullopt;
    return parse_rainbow_filament_preview(nlohmann::json::parse(data, nullptr, false));
}

} // namespace Slic3r::GUI
