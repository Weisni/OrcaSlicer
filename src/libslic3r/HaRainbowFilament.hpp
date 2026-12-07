#pragma once

#include "RainbowFilamentPreview.hpp"
#include <optional>
#include <string>
#include <nlohmann/json.hpp>

namespace Slic3r::HaRainbowFilament {

inline bool supported(const nlohmann::json &snapshot)
{
    const auto capabilities = snapshot.find("capabilities");
    if (capabilities == snapshot.end() || !capabilities->is_object())
        return false;
    const auto flag = capabilities->find("rainbow_filament_preview_v1");
    return flag != capabilities->end() && flag->is_boolean() && *flag == true;
}

// Missing or malformed data is unknown. An engaged empty value is an explicit removal.
inline std::optional<std::string> read(const nlohmann::json &spool, bool supported)
{
    if (!supported)
        return std::nullopt;
    const auto value = spool.find("rainbow_preview");
    if (value == spool.end())
        return std::nullopt;
    if (value->is_null())
        return std::string();
    if (const auto preview = parse_rainbow_filament_preview(*value))
        return rainbow_filament_preview_json(*preview).dump();
    return std::nullopt;
}

inline nlohmann::json project_value(const std::string &value)
{
    return value.empty() || value.size() > 512 ? nlohmann::json() : nlohmann::json::parse(value, nullptr, false);
}

inline std::string apply_roll(const std::string &existing, const std::optional<std::string> &remote,
                              const std::string &uuid, bool same_roll, bool explicit_roll)
{
    const auto previous = project_value(existing);
    const auto origin = previous.find("ha_roll");
    const bool imported = origin != previous.end() && origin->is_string();
    const bool disabled = previous.contains("ha_disabled");
    if (!remote)
        return ((!same_roll && (imported || disabled)) || (imported && *origin != uuid)) ? std::string() : existing;
    if (remote->empty())
        return imported || (!same_roll && disabled) ? std::string() : existing;

    if (same_roll && !explicit_roll && !imported &&
        (disabled || parse_rainbow_filament_preview(previous)))
        return existing;

    auto palette = project_value(*remote);
    palette["ha_roll"] = uuid;
    return palette.dump();
}

inline std::string edit_in_project(const std::string &before, const std::string &after, bool bound)
{
    const auto previous = load_rainbow_filament_preview(before);
    const auto edited = load_rainbow_filament_preview(after);
    if (previous && edited && previous->colors == edited->colors &&
        previous->spacing == edited->spacing && previous->in_grams == edited->in_grams)
        return before;
    if (after.empty() && previous && bound)
        return R"({"ha_disabled":true})";
    return after;
}

} // namespace Slic3r::HaRainbowFilament
