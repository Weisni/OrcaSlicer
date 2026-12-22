#pragma once

#include "HaMaterialBinding.hpp"
#include "HaMaterialProfilePayload.hpp"
#include "PresetBundle.hpp"
#include <cstddef>
#include <string>

namespace Slic3r::HaMaterialBinding {
// Only change the slicing copy. Project persistence and HA lookups need the
// content-addressed keys even when two different presets share a label.
inline DynamicPrintConfig for_slicing(const PresetBundle &bundle, DynamicPrintConfig config)
{
    auto *ids = config.option<ConfigOptionStrings>("filament_settings_id");
    if (!ids)
        return config;
    for (auto &id : ids->values) {
        if (!HaMaterialProfile::is_managed_name(id))
            continue;
        const auto *preset = bundle.filaments.find_preset(id);
        if (!preset || preset->name != id)
            continue;
        const auto &label = preset->alias;
        if (!label.empty() && !HaMaterialProfile::is_managed_name(label) &&
            label.find_first_of("\r\n\0", 0, 3) == std::string::npos)
            id = label;
    }
    return config;
}

// Only the first external filament is loaded into the editable parent.
// Other slots keep their own external preset names. Never use a display
// name to choose a preset or to establish an HA association.
inline std::string embedded_filament_name(const PresetBundle &bundle, size_t index)
{
    const auto &edited = bundle.filaments.get_edited_preset();
    if (index != 0 || bundle.filament_presets.empty() ||
        edited.name != PresetBundle::ORCA_DEFAULT_FILAMENT_PLACEHOLDER ||
        bundle.filament_presets.front() != edited.name)
        return {};
    const auto *ids = edited.config.option<ConfigOptionStrings>("filament_settings_id");
    const auto *bindings = bundle.project_config.option<ConfigOptionStrings>(config_key);
    if (!ids || ids->values.size() != 1 || !bindings || bindings->values.empty() || bindings->values.front().empty())
        return {};
    const auto &name = ids->values.front();
    if (name.empty() || name == edited.name || HaMaterialProfile::is_managed_name(name) ||
        name.find_first_of("\r\n\0", 0, 3) != std::string::npos)
        return {};
    return name;
}
}
