#pragma once
#include "Config.hpp"
#include "Preset.hpp"
#include "HaMaterialProfilePayload.hpp"
#include <cstddef>
#include <exception>

#include "HaMaterialSource.hpp"
#include "HaStockOverride.hpp"
#include "HaMaterialProfile.hpp"
#include "PrintConfig.hpp"
#include <cstdint>
#include <cctype>
#include <set>
#include <stdexcept>

namespace Slic3r::HaMaterialBinding {

inline constexpr const char *config_key = "ha_material_bindings";

struct Binding {
    std::string spool_uuid, source, printer_id;
    std::string profile_context, profile_name, profile_sha256;
};

// A mounted spool can use a project-local profile with a different preset name.
inline bool matches_roll(const Binding &binding, const std::string &uuid, const std::string &source,
                         const nlohmann::json &snapshot)
{
    return !uuid.empty() && binding.spool_uuid == uuid && !source.empty() && binding.source == source &&
           !binding.printer_id.empty() && snapshot.at("printer_id") == binding.printer_id;
}

template<class Lookup>
std::string cached_display_name(const Binding &binding, const std::string &preset_name,
                               const std::string &source, const std::string &device,
                               const nlohmann::json &snapshot, Lookup lookup)
{
    // Presentation only: an expired roster may name an existing project binding,
    // but must never authorize a new roll selection, synchronization or dispatch.
    try {
        if (source.empty() || device.empty() || binding.spool_uuid.empty() || binding.source != source ||
            !HaMaterialProfile::is_managed_name(binding.profile_name) ||
            (preset_name != binding.profile_name &&
             (!HaMaterialProfile::is_managed_project_name(preset_name) ||
              preset_name.substr(0, 78) != binding.profile_name)) ||
            snapshot.at("printer_id") != binding.printer_id || snapshot.at("provider_printer_id") != device)
            return {};
        for (const auto &spool : snapshot.at("spools")) {
            if (spool.at("uuid") != binding.spool_uuid) continue;
            auto summary = spool.value("material_profile", nlohmann::json());
            if (!binding.profile_context.empty()) {
                // A matching legacy base does not prove this nozzle context was published.
                if (!spool.contains("material_profile_variants")) return {};
                const auto &variants = spool.at("material_profile_variants");
                if (!variants.is_object()) return {};
                const auto variant = variants.find(binding.profile_context);
                if (variant == variants.end()) return {};
                summary = *variant;
            }
            if (summary.is_null()) return {};
            const auto payload = lookup(summary);
            if (payload.is_null() || HaMaterialProfile::profile_summary(payload) !=
                (summary.contains("settings") ? HaMaterialProfile::profile_summary(summary) : summary) ||
                HaMaterialProfile::managed_name(payload) != binding.profile_name)
                return {};
            return payload.at("name").template get<std::string>();
        }
    } catch (const std::exception &) { /* Preserve the existing fallback for incomplete offline metadata. */ }
    return {};
}

inline bool preserves_override(const Binding &binding, const Preset *effective, const Preset *baseline = nullptr)
{
    if (effective && HaMaterialProfile::is_managed_name(binding.profile_name)) {
        const bool same_baseline = effective->name == binding.profile_name ||
            (HaMaterialProfile::is_managed_project_name(effective->name) &&
             effective->name.substr(0, 78) == binding.profile_name);
        if (!binding.profile_context.empty() && same_baseline && baseline &&
            baseline->name == binding.profile_name && HaMaterialProfile::matches_managed_baseline(*effective, *baseline))
            return false;
        return binding.profile_context.empty() || !same_baseline ||
            HaMaterialProfile::managed_name(HaMaterialProfile::capture(*effective)) != binding.profile_name;
    }
    return binding.profile_context.empty() || !effective || effective->name != binding.profile_name ||
        HaMaterialProfile::digest(HaMaterialProfile::capture(*effective)) != binding.profile_sha256;
}
struct Usage {
    size_t project_index;
    std::string material_type;
    int64_t estimated_mg = 0;
};
struct LiveSlot {
    std::string slot, ams_id, slot_id;
    int tray_id = -1;
    bool present = false;
    std::string material_type, color;
};
struct Resolved {
    size_t project_index;
    std::string spool_uuid, slot, ams_id, slot_id;
    int tray_id;
    int64_t estimated_mg;
    int revision;
    std::string color;
    bool manual_external = false;
};
struct ExternalMappingError : std::runtime_error {
    enum Reason { requires_multiple, unsupported, mounted_in_ams, unused_filament };
    explicit ExternalMappingError(Reason reason) : std::runtime_error("Invalid HA manual external mapping"), reason(reason) {}
    Reason reason;
};

inline void validate(const Binding &binding)
{
    if (binding.spool_uuid.empty() && binding.source.empty() && binding.printer_id.empty() &&
        binding.profile_context.empty() && binding.profile_name.empty() && binding.profile_sha256.empty()) return;
    const auto &id = binding.spool_uuid;
    if (id.size() != 36 || binding.source.empty() || binding.source.size() > 2048 ||
        binding.printer_id.empty() || binding.printer_id.size() > 128)
        throw std::runtime_error("Invalid HA material binding");
    for (size_t i = 0; i < id.size(); ++i) {
        const bool separator = i == 8 || i == 13 || i == 18 || i == 23;
        if (separator ? id[i] != '-' : std::string("0123456789abcdef").find(id[i]) == std::string::npos)
            throw std::runtime_error("Invalid HA roll UUID");
    }
    if (!binding.profile_context.empty() && (binding.profile_context.size() > 192 ||
        binding.profile_name.empty() || binding.profile_name.size() > 256 ||
        !HaMaterialProfile::is_sha256(binding.profile_sha256)))
        throw std::runtime_error("Invalid HA project profile baseline");
    if (binding.profile_context.empty() && (!binding.profile_name.empty() || !binding.profile_sha256.empty()))
        throw std::runtime_error("Incomplete HA project profile baseline");
}

inline std::vector<Binding> read(const DynamicPrintConfig &config, size_t count)
{
    if (count > 1024) throw std::runtime_error("Too many project material bindings");
    std::vector<Binding> bindings(count);
    const auto *option = config.option<ConfigOptionStrings>(config_key);
    if (!option) return bindings;
    for (size_t i = 0; i < std::min(count, option->values.size()); ++i) {
        if (option->values[i].empty()) continue;
        if (option->values[i].size() > 4096) throw std::runtime_error("Invalid HA material binding size");
        const auto value = nlohmann::json::parse(option->values[i]);
        if (!value.is_object() || (value.size() != 3 && value.size() != 6)) throw std::runtime_error("Invalid HA material binding fields");
        bindings[i] = {value.at("spool_uuid"), value.at("source"), value.at("printer_id")};
        if (value.size() == 6) {
            bindings[i].profile_context = value.at("profile_context");
            bindings[i].profile_name = value.at("profile_name");
            bindings[i].profile_sha256 = value.at("profile_sha256");
        }
        validate(bindings[i]);
    }
    return bindings;
}

inline void write(DynamicPrintConfig &config, const std::vector<Binding> &bindings)
{
    std::vector<std::string> values;
    for (const auto &binding : bindings) {
        validate(binding);
        nlohmann::json value = {{"spool_uuid", binding.spool_uuid}, {"source", binding.source}, {"printer_id", binding.printer_id}};
        if (!binding.profile_context.empty()) {
            value["profile_context"] = binding.profile_context;
            value["profile_name"] = binding.profile_name;
            value["profile_sha256"] = binding.profile_sha256;
        }
        values.push_back(binding.spool_uuid.empty() ? std::string() : value.dump());
    }
    config.set_key_value(config_key, new ConfigOptionStrings(std::move(values)));
}
inline void set(DynamicPrintConfig &config, size_t index, const Binding &binding, size_t count)
{
    if (index >= count) throw std::runtime_error("Invalid project material index");
    auto bindings = read(config, count);
    bindings[index] = binding;
    write(config, bindings);
}
inline void resize(DynamicPrintConfig &config, size_t count) { write(config, read(config, count)); }
inline void erase(DynamicPrintConfig &config, size_t index, size_t old_count)
{
    if (index >= old_count) throw std::runtime_error("Invalid project material removal");
    auto bindings = read(config, old_count);
    bindings.erase(bindings.begin() + index);
    write(config, bindings);
}
inline void remap(DynamicPrintConfig &config, const std::vector<size_t> &new_to_old, size_t old_count)
{
    const auto original = read(config, old_count);
    std::vector<Binding> bindings;
    for (const auto index : new_to_old) {
        if (index >= original.size()) throw std::runtime_error("Invalid project material remapping");
        bindings.push_back(original[index]);
    }
    write(config, bindings);
}

inline std::string rgb(std::string value)
{
    if (!value.empty() && value.front() == '#') value.erase(value.begin());
    if (value.size() == 8) value.resize(6);
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return char(std::toupper(c)); });
    return value;
}

inline std::map<std::string, int64_t> reserved_stock(const nlohmann::json &snapshot,
    const std::string &job_uuid, const std::string &target_device)
{
    std::map<std::string, int64_t> result;
    if (job_uuid.empty()) return result;
    const auto fail = [] { throw std::runtime_error("HA no longer authorizes this reserved print; reconcile its status before retrying"); };
    if (snapshot.contains("native_bundle")) {
        const auto &tables = snapshot.at("native_bundle").at("tables");
        const auto &jobs = tables.at("print_jobs");
        const auto job = std::find_if(jobs.begin(), jobs.end(), [&](const auto &item) { return item.at("id") == job_uuid; });
        if (job == jobs.end() || job->at("state") != "reserved" || job->at("printer_id") != target_device) fail();
        for (const auto &allocation : tables.at("allocations"))
            if (allocation.at("job_id") == job_uuid)
                result[allocation.at("spool_id").template get<std::string>()] += allocation.at("estimated_weight_mg").template get<int64_t>();
    } else if (snapshot.contains("jobs")) {
        const auto &jobs = snapshot.at("jobs");
        const auto job = std::find_if(jobs.begin(), jobs.end(), [&](const auto &item) { return item.at("uuid") == job_uuid; });
        if (job == jobs.end() || job->at("state") != "reserved" || !job->at("settlement").is_null()) fail();
        for (const auto &allocation : job->at("allocations"))
            result[allocation.at("spool_uuid").template get<std::string>()] += allocation.at("weight_mg").template get<int64_t>();
    } else fail();
    return result;
}

inline std::vector<Resolved> preflight(const std::vector<Binding> &bindings, const std::vector<Usage> &usages,
    const nlohmann::json &snapshot, const std::string &source, const std::string &paired_device,
    const std::string &target_device, const std::vector<LiveSlot> &live,
    const std::string &reserved_job_uuid = {}, const std::set<size_t> &manual_external = {},
    bool allow_unmapped = false, const std::string &approved_shortage_spool = {})
{
    if (paired_device.empty() || paired_device != target_device)
        throw std::runtime_error("Select the physical printer paired with this HA material source");
    const auto printer = snapshot.at("printer_id").get<std::string>();
    const auto slots = HaMaterialSource::parse_snapshot(snapshot, printer);
    const auto reserved = reserved_stock(snapshot, reserved_job_uuid, target_device);
    if (!manual_external.empty()) {
        if (manual_external.size() < 2)
            throw ExternalMappingError(ExternalMappingError::requires_multiple);
        if (!snapshot.value("manual_external_mapping", false))
            throw ExternalMappingError(ExternalMappingError::unsupported);
    }
    if (usages.empty()) throw std::runtime_error("No sliced material usage is available for HA preflight");
    std::set<size_t> seen;
    std::map<std::string, int64_t> totals;
    std::vector<Resolved> resolved;
    const auto resolve = [&](const Usage &usage) -> Resolved {
        const auto &binding = bindings[usage.project_index];
        validate(binding);
        if (binding.spool_uuid.empty() || binding.source != source || binding.printer_id != printer)
            throw std::runtime_error("Select an HA roll for every material used by this plate");
        const auto mounted = std::find_if(slots.begin(), slots.end(), [&](const auto &item) { return item.spool_uuid == binding.spool_uuid; });
        const bool manual = manual_external.count(usage.project_index) != 0;
        if (manual && mounted != slots.end() && mounted->slot != "EXT")
            throw ExternalMappingError(ExternalMappingError::mounted_in_ams);
        const auto slot = manual ? std::find_if(slots.begin(), slots.end(), [](const auto &item) { return item.slot == "EXT"; }) : mounted;
        if (slot == slots.end()) throw std::runtime_error("A selected HA roll is not assigned to a printer slot");
        const auto &spools = snapshot.at("spools");
        const auto spool = std::find_if(spools.begin(), spools.end(), [&](const auto &item) { return item.at("uuid") == binding.spool_uuid; });
        if (spool == spools.end() || spool->value("status", "active") != "active" || spool->at("remaining_mg").template get<int64_t>() <= 0)
            throw std::runtime_error("A selected HA roll is archived or empty");
        const auto device = std::find_if(live.begin(), live.end(), [&](const auto &item) { return item.slot == slot->slot; });
        if (device == live.end() || (!manual && !device->present) || device->tray_id < 0 || device->ams_id.empty() || device->slot_id.empty())
            throw std::runtime_error("The assigned HA slot is not available on the selected printer");
        const auto assignment = manual ? HaMaterialSource::assignment_from_spool(*spool, slot->slot, slot->revision) : *slot;
        if (!HaMaterialSource::same_material_family(usage.material_type, assignment.material_type) ||
            ((!manual || mounted == slot) && device->present &&
             !HaMaterialSource::same_material_family(device->material_type, assignment.material_type)))
            throw std::runtime_error("Sliced material, physical slot and HA roll types do not match");
        auto &total = totals[binding.spool_uuid];
        const auto remaining = spool->at("remaining_mg").template get<int64_t>();
        int64_t available = spool->value("available_mg", remaining);
        const auto credit = reserved.find(binding.spool_uuid);
        if (credit != reserved.end()) available += credit->second;
        HaStockOverride::validate(binding.spool_uuid, slot->slot, total + usage.estimated_mg, remaining, available,
            approved_shortage_spool, manual_external.empty() && (reserved_job_uuid.empty() || !approved_shortage_spool.empty()));
        total += usage.estimated_mg;
        return {usage.project_index, binding.spool_uuid, slot->slot, device->ams_id, device->slot_id,
            device->tray_id, usage.estimated_mg, slot->revision, assignment.color, manual};
    };
    for (const auto &usage : usages) {
        if (usage.project_index >= bindings.size() || !seen.insert(usage.project_index).second ||
            usage.estimated_mg < 0 || usage.estimated_mg > 10000000000LL)
            throw std::runtime_error("Invalid sliced material usage");
        try {
            resolved.push_back(resolve(usage));
        } catch (const std::runtime_error &) {
            if (!allow_unmapped) throw;
        }
    }
    if (!std::includes(seen.begin(), seen.end(), manual_external.begin(), manual_external.end()))
        throw ExternalMappingError(ExternalMappingError::unused_filament);
    return resolved;
}

} // namespace Slic3r::HaMaterialBinding
