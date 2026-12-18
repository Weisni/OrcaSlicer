#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include "Config.hpp"
#include "FilamentMixer.hpp"
#include "HaMaterialSource.hpp"
#include "HaMaterialBinding.hpp"
#include "HaInventorySelection.hpp"
#include "PresetBundle.hpp"
#include "RainbowFilamentPreview.hpp"
#include "TriangleSelector.hpp"

namespace Slic3r::HaProjectMaterialSync {

struct Row {
    HaMaterialSource::Assignment assignment;
    std::string resolved_preset;
    std::string resolved_config;
    int64_t remaining_mg = 0;
    int64_t nominal_mg = 1000000;
    bool local_only = false;
};

struct Selection {
    size_t source_index;
    size_t project_index;
    bool color_only;
    bool profile_only = false;
};

struct Project {
    std::vector<std::string> presets, colors;
    std::vector<nlohmann::json> profiles;
    // Missing entries describe physical slots, including legacy project snapshots.
    std::vector<unsigned char> is_mixed;
};

// Compare the reviewed slots before normalization can change their indices.
inline std::vector<int> flushing_volume_updates(const Project &original, const Project &staged,
                                                const std::vector<Selection> &selections,
                                                const std::vector<std::vector<std::string>> &ams_colors,
                                                std::string_view auto_flush)
{
    std::vector<int> updates;
    if (auto_flush == "disabled") return updates;

    for (const auto &selection : selections) {
        const size_t index = selection.project_index;
        if (index >= original.presets.size()) {
            updates.push_back(int(index));
            continue;
        }
        bool color_changed = false;
        if (!selection.profile_only) {
            const auto &new_color = staged.colors[index];
            color_changed = index < ams_colors.size() && !ams_colors[index].empty()
                ? ams_colors[index].size() != 1 || ams_colors[index].front() != new_color
                : original.colors[index] != new_color;
        }
        if (color_changed || (auto_flush == "all" && original.presets[index] != staged.presets[index]))
            updates.push_back(int(index));
    }
    return updates;
}

inline std::vector<Selection> all_occupied_selections(const std::vector<Row> &rows)
{
    std::vector<Selection> selections;
    for (size_t i = 0; i < rows.size(); ++i)
        if (!rows[i].assignment.slot.empty() && !rows[i].assignment.spool_uuid.empty())
            selections.push_back({i, selections.size(), false});
    return selections;
}

inline void extend_project(PresetBundle &bundle, const Project &staged)
{
    const size_t old_count = bundle.filament_presets.size();
    if (staged.presets.empty() || staged.presets.size() != staged.colors.size() || staged.presets.size() < old_count)
        throw std::runtime_error("Project material extension must preserve all existing indices");
    if (staged.presets.size() == old_count) return;
    if (staged.presets.size() > size_t(EnforcerBlockerType::ExtruderMax))
        throw std::runtime_error("The project cannot append more materials than its painting format supports");
    const auto *colors = bundle.project_config.option<ConfigOptionStrings>("filament_colour");
    const auto *types = bundle.project_config.option<ConfigOptionStrings>("filament_colour_type");
    const auto *multi = bundle.project_config.option<ConfigOptionStrings>("filament_multi_colour");
    if (!colors || !types || !multi || colors->values.size() != old_count ||
        types->values.size() != old_count || multi->values.size() != old_count)
        throw std::runtime_error("Project filament color metadata is inconsistent");
    const auto old_types = types->values;
    const auto old_multi = multi->values;
    bundle.set_num_filaments(unsigned(staged.presets.size()),
                             std::vector<std::string>(staged.colors.begin() + old_count, staged.colors.end()));
    // set_num_filaments normalizes every multicolor value, including untouched rows.
    std::copy(old_types.begin(), old_types.end(), bundle.project_config.option<ConfigOptionStrings>("filament_colour_type")->values.begin());
    std::copy(old_multi.begin(), old_multi.end(), bundle.project_config.option<ConfigOptionStrings>("filament_multi_colour")->values.begin());
}

inline void remap_material_references(DynamicPrintConfig &config, const std::map<int, int> &remap)
{
    for (const auto *key : {"support_filament", "support_interface_filament"}) {
        auto *option = config.option<ConfigOptionInt>(key);
        if (!option || option->value <= 0) continue;
        const auto moved = remap.find(option->value - 1);
        if (moved != remap.end()) option->value = moved->second + 1;
    }
}

// Return changed zero-based slot IDs for the caller's model/plate remapping.
// Physical slots keep their relative order and precede all virtual mixed slots.
inline std::map<int, int> normalize_slot_order(PresetBundle &bundle)
{
    const size_t count = bundle.filament_presets.size();
    const auto *mixed = bundle.project_config.option<ConfigOptionBools>("filament_is_mixed");
    std::vector<size_t> order;
    order.reserve(count);
    for (const bool want_mixed : {false, true})
        for (size_t i = 0; i < count; ++i)
            if (bool(mixed && i < mixed->values.size() && mixed->values[i]) == want_mixed)
                order.push_back(i);
    std::map<int, int> remap;
    for (size_t i = 0; i < count; ++i)
        if (order[i] != i) remap.emplace(int(order[i]), int(i));
    if (remap.empty()) return remap;

    // Stage the complete permutation so malformed parallel metadata cannot leave
    // even the caller's private bundle partially reordered.
    auto config = bundle.project_config;
    for (const auto *key : {"filament_is_mixed", "filament_mixed_gradient", "filament_mixed_gradient_per_part"})
        config.option<ConfigOptionBools>(key, true)->values.resize(count, false);
    for (const auto *key : {"filament_mixed_components", "filament_mixed_sublayer_ratios", "filament_mixed_gradient_range",
                            "filament_mixed_gradient_curve", "ha_material_bindings", rainbow_filament_config_key})
        config.option<ConfigOptionStrings>(key, true)->values.resize(count);
    for (const auto *key : {"filament_is_mixed", "filament_mixed_components", "filament_mixed_sublayer_ratios",
                            "filament_mixed_gradient", "filament_mixed_gradient_range", "filament_mixed_gradient_curve",
                            "filament_mixed_gradient_per_part", "filament_colour", "filament_multi_colour",
                            "filament_colour_type", "filament_map", "filament_nozzle_map", "filament_volume_map",
                            "ha_material_bindings", rainbow_filament_config_key}) {
        auto *option = dynamic_cast<ConfigOptionVectorBase *>(config.option(key));
        if (!option || option->size() != count)
            throw std::runtime_error("Project filament metadata does not match its material slots");
        const std::unique_ptr<ConfigOption> original(option->clone());
        for (size_t i = 0; i < count; ++i) option->set_at(original.get(), i, order[i]);
    }
    auto *components = config.option<ConfigOptionStrings>("filament_mixed_components");
    const auto *ordered_mixed = config.option<ConfigOptionBools>("filament_is_mixed");
    for (size_t i = 0; i < count; ++i) {
        if (!ordered_mixed->values[i]) continue;
        auto ids = parse_mixed_components(components->values[i]);
        bool changed = false;
        for (auto &id : ids) {
            if (id < 1 || id > count) continue;
            const auto moved = remap.find(int(id - 1));
            if (moved != remap.end()) { id = unsigned(moved->second + 1); changed = true; }
        }
        if (changed) components->values[i] = format_mixed_components(ids);
    }

    // Each nozzle has a contiguous NxN purge matrix; the input/output vector
    // instead stores one adjacent pair per material. Nozzle settings stay put.
    if (auto *matrix = config.option<ConfigOptionFloats>("flush_volumes_matrix")) {
        const auto original = matrix->values;
        const size_t block_size = count * count;
        if (original.size() % block_size != 0)
            throw std::runtime_error("Project purge matrix does not match its material slots");
        for (size_t block = 0; block < original.size(); block += block_size)
            for (size_t row = 0; row < count; ++row)
                for (size_t col = 0; col < count; ++col)
                    matrix->values[block + row * count + col] = original[block + order[row] * count + order[col]];
    }
    if (auto *volumes = config.option<ConfigOptionFloats>("flush_volumes_vector"); volumes && !volumes->values.empty()) {
        const auto original = volumes->values;
        if (original.size() != count * 2)
            throw std::runtime_error("Project purge volumes do not match its material slots");
        for (size_t i = 0; i < count; ++i)
            for (size_t direction = 0; direction < 2; ++direction)
                volumes->values[2 * i + direction] = original[2 * order[i] + direction];
    }
    auto presets = bundle.filament_presets;
    auto ams_colors = bundle.ams_multi_color_filment;
    ams_colors.resize(count);
    const auto original_ams_colors = ams_colors;
    for (size_t i = 0; i < count; ++i) {
        presets[i] = bundle.filament_presets[order[i]];
        ams_colors[i] = original_ams_colors[order[i]];
    }
    remap_material_references(config, remap);
    bundle.project_config.swap(config);
    bundle.filament_presets.swap(presets);
    bundle.ams_multi_color_filment.swap(ams_colors);
    return remap;
}

struct MixSource {
    std::string uuid, color, material, slot, preset;
};

struct MixRequest {
    std::array<MixSource, 2> sources;
    int first_percent;

    bool native_ams() const { return sources[0].uuid.empty(); }
};

struct MixPlan {
    std::vector<Selection> additions;
    std::vector<unsigned int> components; // One-based before slot normalization.
    std::vector<int> ratios;
    int existing = -1;
};

inline size_t mix_row(const std::vector<Row> &rows, const MixSource &source)
{
    const auto it = std::find_if(rows.begin(), rows.end(), [&](const Row &row) {
        return row.assignment.spool_uuid == source.uuid && row.assignment.slot == source.slot;
    });
    if (it == rows.end() || it->local_only || it->remaining_mg <= 0 ||
        it->assignment.color != source.color || it->assignment.material_type != source.material ||
        (it->assignment.rainbow_preview && !it->assignment.rainbow_preview->empty()))
        throw std::runtime_error("A mixture source changed or is no longer available. Repeat the search.");
    return size_t(it - rows.begin());
}

inline MixPlan plan_mix(const PresetBundle &bundle, const MixRequest &request,
                        const std::vector<Row> &rows, const std::string &endpoint)
{
    const auto &a = request.sources[0];
    const auto &b = request.sources[1];
    if (request.first_percent < 10 || request.first_percent > 90 || a.material.empty() ||
        !HaMaterialSource::same_material_family(a.material, b.material) ||
        (a.uuid.empty() != b.uuid.empty()) || (!a.uuid.empty() && a.uuid == b.uuid) ||
        (request.native_ams() && (a.slot.empty() || b.slot.empty())) || (!a.slot.empty() && a.slot == b.slot))
        throw std::runtime_error("Select two distinct rolls of the same material for the mixture.");

    const auto count = bundle.filament_presets.size();
    const auto &config = bundle.project_config;
    const auto bindings = HaMaterialBinding::read(config, count);
    const auto *colors = config.option<ConfigOptionStrings>("filament_colour");
    const auto *rainbows = config.option<ConfigOptionStrings>(rainbow_filament_config_key);
    if (!colors || colors->values.size() != count)
        throw std::runtime_error("The project filament colors are inconsistent.");
    MixPlan plan;
    plan.ratios = {request.first_percent, 100 - request.first_percent};
    for (size_t side = 0; side < request.sources.size(); ++side) {
        const auto &source = request.sources[side];
        const size_t row = request.native_ams() ? side : mix_row(rows, source);
        size_t index = 0;
        for (; index < count; ++index) {
            if (bundle.is_mixed_filament(index) || colors->values[index] != source.color ||
                (rainbows && index < rainbows->values.size() && load_rainbow_filament_preview(rainbows->values[index])) ||
                (index < bundle.ams_multi_color_filment.size() && bundle.ams_multi_color_filment[index].size() > 1) ||
                (!plan.components.empty() && plan.components.front() == index + 1))
                continue;
            const auto &binding = bindings[index];
            if (request.native_ams()) {
                if (binding.spool_uuid.empty() && bundle.filament_presets[index] == source.preset) break;
            } else if (binding.spool_uuid == source.uuid && binding.source == endpoint &&
                       binding.printer_id == "duck-poop-demo" &&
                       (binding.profile_context.empty() || binding.profile_context == rows[row].assignment.profile_context_key))
                break;
        }
        if (index == count) {
            index += plan.additions.size();
            plan.additions.push_back({row, index, false});
        }
        plan.components.push_back(unsigned(index + 1));
    }
    if (plan.additions.empty()) {
        plan.existing = find_fixed_mixed_filament(config, plan.components, plan.ratios);
        if (plan.existing < 0)
            plan.existing = find_fixed_mixed_filament(config, {plan.components[1], plan.components[0]},
                                                     {plan.ratios[1], plan.ratios[0]});
    }
    if (plan.existing < 0 && count + plan.additions.size() + 1 > size_t(EnforcerBlockerType::ExtruderMax))
        throw std::runtime_error("There are not enough project slots for the sources and mixed filament.");
    return plan;
}

// Run on the private project copy after physical rolls have been imported.
// A virtual filament references physical slots and never acquires a stock identity.
inline void append_mix(PresetBundle &bundle, const MixPlan &plan, const std::map<int, int> &moves)
{
    auto components = plan.components;
    auto &config = bundle.project_config;
    const size_t count = bundle.filament_presets.size();
    const auto *colors = config.option<ConfigOptionStrings>("filament_colour");
    std::vector<std::string> inputs;
    for (auto &id : components) {
        if (const auto moved = moves.find(int(id) - 1); moved != moves.end()) id = unsigned(moved->second + 1);
        if (!colors || id == 0 || id > count || bundle.is_mixed_filament(id - 1))
            throw std::runtime_error("A physical mixture source is missing from the project.");
        inputs.push_back(colors->values.at(id - 1));
    }
    Project next{bundle.filament_presets, colors->values};
    next.presets.push_back(next.presets.at(components.front() - 1));
    next.colors.push_back(blend_color_multi(inputs, plan.ratios));
    extend_project(bundle, next);
    bundle.filament_presets.at(count) = next.presets.back();
    config.option<ConfigOptionBools>("filament_is_mixed")->values.at(count) = true;
    config.option<ConfigOptionStrings>("filament_mixed_components")->values.at(count) = format_mixed_components(components);
    config.option<ConfigOptionStrings>("filament_mixed_sublayer_ratios")->values.at(count) = format_mixed_ratios(plan.ratios);
    HaMaterialBinding::set(config, count, {}, count + 1);
}

// Stage only explicit mappings. Existing indices and unchecked materials remain
// stable. New full materials may be appended without remapping object/plate indices.
inline Project stage(const Project &project, const std::vector<Row> &reviewed,
                     const std::vector<Row> &fresh, const std::vector<Selection> &selections)
{
    if (project.presets.empty() || project.presets.size() != project.colors.size())
        throw std::runtime_error("Project filament colors and presets do not match");
    Project result = project;
    std::set<size_t> sources, targets;
    for (const auto &selection : selections) {
        if (selection.project_index < project.presets.size() &&
            selection.project_index < project.is_mixed.size() && project.is_mixed[selection.project_index])
            throw std::runtime_error("A physical HA roll cannot replace a virtual mixed filament; select a physical project filament");
        if (selection.color_only && selection.profile_only)
            throw std::runtime_error("Select profile, color or both");
        if (selection.source_index >= reviewed.size())
            throw std::runtime_error("Select an available HA roll for every checked project material");
        if (reviewed[selection.source_index].local_only)
            throw std::runtime_error("Publish this local roll to HA before importing it");
        if (reviewed[selection.source_index].assignment.spool_uuid.empty())
            throw std::runtime_error("An empty HA slot has no material to import");
        if (selection.project_index >= project.presets.size() &&
            (selection.color_only || selection.profile_only))
            throw std::runtime_error("New project materials require both profile and color");
        if (!sources.insert(selection.source_index).second || !targets.insert(selection.project_index).second)
            throw std::runtime_error("Each HA roll and project filament may be mapped only once");
    }
    size_t count = project.presets.size();
    for (const auto target : targets) {
        if (target < project.presets.size()) continue;
        if (target != count++)
            throw std::runtime_error("Append new project materials without gaps");
    }
    result.presets.resize(count);
    result.colors.resize(count);
    for (const auto &selection : selections) {
        const auto &row = reviewed[selection.source_index];
        const auto &a = row.assignment;
        const auto current = std::find_if(fresh.begin(), fresh.end(), [&a](const Row &candidate) {
            return candidate.assignment.slot == a.slot && candidate.assignment.spool_uuid == a.spool_uuid;
        });
        if (current == fresh.end() || current->local_only)
            throw std::runtime_error("HA slot assignment changed during review; reopen synchronization");
        const auto &b = current->assignment;
        if (a.revision != b.revision || a.material_type != b.material_type || a.color != b.color ||
            a.material_preset != b.material_preset || a.manufacturer != b.manufacturer || a.product != b.product ||
            (!selection.profile_only && a.rainbow_preview != b.rainbow_preview) ||
            row.resolved_preset != current->resolved_preset || row.resolved_config != current->resolved_config)
            throw std::runtime_error("HA material or compatible preset changed during review; reopen synchronization");
        if (!selection.color_only) {
            if (row.resolved_preset.empty())
                throw std::runtime_error("No compatible same-type material preset; select color only or install a compatible preset");
            result.presets[selection.project_index] = row.resolved_preset;
        }
        if (!selection.profile_only)
            result.colors[selection.project_index] = a.color;
    }
    return result;
}

// Publish project metadata only. Stock, identity, lifecycle and ledger rows
// cannot enter this payload, even for an all-material operation.
inline nlohmann::json save_changes(const Project &project, const std::vector<Row> &reviewed,
                                  const std::vector<Row> &fresh, const std::vector<Selection> &selections,
                                  const nlohmann::json &remote)
{
    auto validation = selections;
    for (auto &selection : validation) {
        if (selection.color_only && selection.profile_only)
            throw std::runtime_error("Select profile, color or both");
        selection.color_only = true;
        selection.profile_only = false;
    }
    stage(project, reviewed, fresh, validation);
    nlohmann::json changes = nlohmann::json::array();
    for (const auto &selection : selections) {
        const auto &id = reviewed.at(selection.source_index).assignment.spool_uuid;
        const auto *target = HaInventorySelection::spool(remote, id);
        if (!target) throw std::runtime_error("The selected HA roll disappeared; reopen synchronization");
        nlohmann::json change = {{"spool_uuid", id}, {"fields", nlohmann::json::object()},
                                 {"expected", nlohmann::json::object()}};
        const auto add = [&](const std::string &field, const std::string &value) {
            if (target->at(field) != value) {
                change["fields"][field] = value;
                change["expected"][field] = target->at(field);
            }
        };
        if (!selection.color_only) add("filament_preset_id", project.presets.at(selection.project_index));
        if (!selection.profile_only) add("color_hex", project.colors.at(selection.project_index));
        if (!change["fields"].empty()) changes.push_back(std::move(change));
    }
    return changes;
}

} // namespace Slic3r::HaProjectMaterialSync
