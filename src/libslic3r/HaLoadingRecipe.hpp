#pragma once

#include "HaMaterialBinding.hpp"
#include <algorithm>
#include <cstdint>
#include <set>
#include <map>
#include <string>
#include <vector>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace Slic3r::HaLoadingRecipe {
struct Progress {
    std::map<std::string, std::string> slots;
    std::string state;
    size_t confirmed = 0;
    bool finished() const { return state == "complete" && !slots.empty() && confirmed == slots.size(); }
};

inline Progress progress(const nlohmann::json &sent, const std::string &id, const nlohmann::json &reply)
{
    const auto &rows = reply.at("rows");
    if (id.empty() || reply.at("id") != id || !rows.is_array() || rows.empty() || rows.size() != sent.size())
        throw std::runtime_error("Unexpected loading recipe");
    Progress result;
    result.state = reply.at("state").get<std::string>();
    for (const auto &row : rows) {
        const auto slot = row.at("slot").get<std::string>();
        const bool done = row.at("done").get<bool>();
        const auto state = row.at("state").get<std::string>();
        if (done != (state == "done") || !result.slots.emplace(slot, state).second ||
            std::none_of(sent.begin(), sent.end(), [&](const auto &item) {
                return item.at("slot") == slot && item.at("spool_uuid") == row.at("spool_uuid");
            }))
            throw std::runtime_error("Unexpected loading assignment");
        result.confirmed += done;
    }
    if (reply.at("complete").get<bool>() != (result.confirmed == rows.size()))
        throw std::runtime_error("Inconsistent loading progress");
    return result;
}

struct Placement {
    bool mounted = false;
    std::vector<size_t> choices;
    std::string selected;
};

inline std::vector<Placement> placements(const nlohmann::json &preview)
{
    std::vector<Placement> plan(preview.size());
    std::set<std::string> protected_slots;
    // The original v1 preview only distinguishes a present roll from an empty
    // assigned slot in the option label. Unknown labels must remain actionable.
    for (size_t i = 0; i < preview.size(); ++i) {
        const auto &row = preview.at(i);
        for (const auto &option : row.at("choices")) {
            const auto slot = option.at("slot").get<std::string>();
            if (option.at("replace").get<bool>() || row.at("slot") != slot) continue;
            const auto label = option.at("label").get<std::string>();
            if (label == slot + u8" · passt" || label == slot + u8" · einlegen") {
                plan[i].mounted = label == slot + u8" · passt";
                plan[i].selected = slot;
                protected_slots.insert(slot);
            }
        }
    }
    auto used = protected_slots;
    for (size_t i = 0; i < plan.size(); ++i) {
        auto &line = plan[i];
        if (line.mounted) continue;
        const auto &options = preview.at(i).at("choices");
        for (size_t j = 0; j < options.size(); ++j) {
            const auto slot = options[j].at("slot").get<std::string>();
            if (slot == line.selected || !protected_slots.count(slot))
                line.choices.push_back(j);
        }
        auto rank = [&](size_t j) {
            const auto &option = options[j];
            const auto slot = option.at("slot").get<std::string>();
            return std::make_pair(option.at("replace").get<bool>(), HaMaterialSource::slot_rank(slot));
        };
        std::stable_sort(line.choices.begin(), line.choices.end(), [&](size_t a, size_t b) { return rank(a) < rank(b); });
        if (line.selected.empty()) {
            for (size_t j : line.choices) {
                const auto slot = options[j].at("slot").get<std::string>();
                if (used.insert(slot).second) {
                    line.selected = slot;
                    break;
                }
            }
        }
    }
    return plan;
}

struct RollLabel {
    std::string name, color, id;
};

inline RollLabel roll_label(const std::string &text)
{
    RollLabel result{text.substr(0, text.find('\n')), {}, {}};
    const std::string sep = u8" · ";
    const auto id = result.name.rfind(sep + "#");
    if (id == std::string::npos) return result;
    result.id = result.name.substr(id + sep.size());
    result.name.resize(id);
    const auto color = result.name.rfind(sep + "#");
    if (color != std::string::npos && color + sep.size() + 7 == result.name.size()) {
        result.color = result.name.substr(color + sep.size());
        result.name.resize(color);
    }
    return result;
}

// A sliced plate supplies physical extruder totals, including purge and supports.
// An empty map denotes a reviewed project selection without weight estimates.
inline nlohmann::json rows(const std::vector<HaMaterialBinding::Binding> &bindings,
                           const std::string &source, const std::map<size_t, int64_t> &used)
{
    nlohmann::json result = nlohmann::json::array();
    std::map<std::string, size_t> positions;
    if (!used.empty() && used.rbegin()->first >= bindings.size())
        throw std::runtime_error("Unresolved physical filament in the sliced plate");
    for (size_t i = 0; i < bindings.size(); ++i) {
        const auto &b = bindings[i];
        if (!used.empty() && !used.count(i)) continue;
        if (b.spool_uuid.empty() && used.empty()) continue;
        if (b.spool_uuid.empty() || b.source != source || b.printer_id != "duck-poop-demo")
            throw std::runtime_error("Select a roll from the paired HA inventory for filament " + std::to_string(i + 1));
        auto inserted = positions.emplace(b.spool_uuid, result.size());
        if (inserted.second)
            result.push_back({{"spool_uuid", b.spool_uuid}, {"indices", nlohmann::json::array()}, {"estimated_mg", nullptr}});
        auto &entry = result.at(inserted.first->second);
        entry["indices"].push_back(i);
        if (!used.empty()) {
            auto &mass = entry["estimated_mg"];
            if (used.at(i) <= 0 || used.at(i) > 1000000000)
                throw std::runtime_error("Invalid sliced filament weight");
            mass = (mass.is_null() ? int64_t(0) : mass.get<int64_t>()) + used.at(i);
        }
    }
    return result;
}
} // namespace Slic3r::HaLoadingRecipe
