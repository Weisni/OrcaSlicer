#pragma once

#include "HaMaterialProvider.hpp"
#include "DeviceManager.hpp"
#include "I18N.hpp"
#include "DeviceCore/DevManager.h"
#include "DeviceCore/DevFilaSystem.h"
#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/uuid_io.hpp>
#include "libslic3r/ProjectTask.hpp"
#include "libslic3r/HaPrintReservation.hpp"
#include "slic3r/Utils/BBLNetworkPlugin.hpp"
#include <memory>
#include <set>

namespace Slic3r::GUI::HaMaterialPrint {
struct Ticket {
    std::string source, printer_id, profile_context;
    std::string approved_shortage_spool;
    nlohmann::json successor;

    bool without_stock_tracking() const { return !approved_shortage_spool.empty(); }
    std::vector<HaMaterialBinding::Binding> bindings;
    std::vector<HaMaterialBinding::Usage> usages;
    std::vector<HaMaterialBinding::Resolved> expected;
    std::set<size_t> manual_external;
};

// This adapter deliberately describes the paired P2S topology, using the native
// device tray map for actual dispatch indices (AMS HT is 128, never 128 * 4).
inline std::vector<HaMaterialBinding::LiveSlot> live_slots(MachineObject *machine)
{
    if (!machine || !machine->is_connected() || !machine->GetFilaSystem() ||
        std::chrono::system_clock::now() - machine->last_update_time > std::chrono::seconds(60))
        throw std::runtime_error("Refresh the paired printer: current material-slot telemetry is unavailable");
    std::vector<HaMaterialBinding::LiveSlot> slots;
    for (const auto &[tray_index, address] : machine->GetFilaSystem()->GetTrayIndexMap()) {
        const auto ams_id = std::to_string(address.first), slot_id = std::to_string(address.second);
        std::string name;
        DevAmsTray *tray = nullptr;
        if (address.first == 0 && address.second >= 0 && address.second < 4)
            name = "A" + std::to_string(address.second + 1);
        else if (address.first == 128 && address.second == 0) name = "HT1";
        else if (address.first == VIRTUAL_TRAY_MAIN_ID && address.second == 0) name = "EXT";
        else continue;
        if (name == "EXT") {
            for (auto &external : machine->vt_slot) if (external.id == ams_id) { tray = &external; break; }
        } else if (auto *ams = machine->GetFilaSystem()->GetAmsById(ams_id)) tray = ams->GetTray(slot_id);
        if (!tray) continue;
        const bool present = !tray->is_slot_placeholder && tray->is_tray_info_ready() && (name == "EXT" || tray->is_exists);
        slots.push_back({name,ams_id,slot_id,tray_index,present,tray->get_filament_type(),tray->color});
    }
    return slots;
}
inline std::string live_mapping_signature(MachineObject *machine)
{
    try {
        auto signature = nlohmann::json::array();
        for (const auto &slot : live_slots(machine))
            signature.push_back({slot.slot, slot.tray_id, slot.present, slot.material_type});
        return signature.dump();
    } catch (const std::runtime_error &) {
        return {};
    }
}
inline MachineObject *paired_machine(const std::string &id)
{
    auto *manager = wxGetApp().getDeviceManager();
    auto *machine = manager ? manager->get_my_machine(id) : nullptr;
    if (!machine || machine->get_dev_id() != HaMaterialProvider::physical_device_id())
        throw std::runtime_error("Select the physical printer paired with the HA material source");
    return machine;
}
inline std::vector<HaMaterialBinding::Resolved> check(const Ticket &ticket, MachineObject *machine,
    const std::string &job_uuid = {}, bool allow_unmapped = false)
{
    if (!HaMaterialProvider::enabled() || ticket.source != HaMaterialProvider::endpoint() ||
        !machine || ticket.printer_id != machine->get_dev_id())
        throw std::runtime_error("The HA material source or selected printer changed; reopen the print dialog");
    if (!ticket.manual_external.empty() && BBLNetworkPlugin::instance().use_legacy_network())
        throw std::runtime_error(_u8L("Select a current Bambu network plug-in to use Multi-color with external."));
    if (!allow_unmapped) {
        const auto &bundle = *wxGetApp().preset_bundle;
        const auto active_context = HaMaterialProvider::profile_context(bundle);
        for (const auto &usage : ticket.usages) {
            if (usage.project_index >= bundle.filament_presets.size())
                throw std::runtime_error("The project filament list changed; slice again and reopen the print dialog");
            const auto &name = bundle.filament_presets[usage.project_index];
            const auto &edited = bundle.filaments.get_edited_preset();
            const auto *effective = edited.name == name ? &edited : bundle.filaments.find_preset(name);
            if (!effective) throw std::runtime_error("A selected filament profile is missing; select a compatible profile and slice again");
            HaMaterialSource::validate_print_profile(bundle.filaments.get_preset_with_vendor_profile(*effective),
                bundle.printers.get_edited_preset_with_vendor_profile(), usage.material_type, ticket.profile_context, active_context);
        }
    }
    const auto snapshot = allow_unmapped ? HaMaterialProvider::snapshot() : HaMaterialProvider::fresh_snapshot();
    if (ticket.without_stock_tracking() && !snapshot.value("capabilities", nlohmann::json::object()).value("stockless_print_v1", false))
        throw std::runtime_error(_u8L("Update the Quack Materials integration before printing without stock tracking."));
    try {
        return HaMaterialBinding::preflight(ticket.bindings,ticket.usages,snapshot,
            ticket.source,HaMaterialProvider::physical_device_id(),machine->get_dev_id(),live_slots(machine),job_uuid,
            ticket.manual_external,allow_unmapped,ticket.approved_shortage_spool);
    } catch (const HaMaterialBinding::ExternalMappingError &error) {
        switch (error.reason) {
        case HaMaterialBinding::ExternalMappingError::requires_multiple:
            throw std::runtime_error(_u8L("Assign at least two filaments to the external spool for manual changes."));
        case HaMaterialBinding::ExternalMappingError::unsupported:
            throw std::runtime_error(_u8L("Update the Quack Materials integration in Home Assistant to use Multi-color with external."));
        case HaMaterialBinding::ExternalMappingError::mounted_in_ams:
            throw std::runtime_error(_u8L("An HA roll assigned to an AMS slot must use that slot."));
        case HaMaterialBinding::ExternalMappingError::unused_filament:
            throw std::runtime_error(_u8L("The external spool mapping includes a filament unused by this plate."));
        }
        throw;
    }
}
inline std::shared_ptr<Ticket> prepare(const DynamicPrintConfig &config, size_t count,
    const std::vector<HaMaterialBinding::Usage> &usages, MachineObject *machine,
    const std::set<size_t> &manual_external = {}, bool allow_unmapped = false,
    const std::string &approved_shortage_spool = {})
{
    auto ticket = std::make_shared<Ticket>();
    ticket->source = HaMaterialProvider::endpoint(); ticket->printer_id = machine->get_dev_id();
    ticket->profile_context = HaMaterialContext::key(HaMaterialSource::profile_context(config, config));
    ticket->bindings = HaMaterialBinding::read(config,count); ticket->usages = usages;
    ticket->manual_external = manual_external;
    ticket->approved_shortage_spool = approved_shortage_spool;
    ticket->expected = check(*ticket,machine,{},allow_unmapped);
    return ticket;
}
inline std::shared_ptr<Ticket> preview(const DynamicPrintConfig &config,
    const std::vector<FilamentInfo> &filaments, MachineObject *machine, bool validate_all,
    const std::set<size_t> &manual_external = {})
{
    size_t count = 0;
    std::vector<HaMaterialBinding::Usage> usages;
    for (const auto &filament : filaments) {
        if (filament.id < 0) throw std::runtime_error("Invalid project material index");
        count = std::max(count,size_t(filament.id)+1);
        usages.push_back({size_t(filament.id),filament.type,0});
    }
    return prepare(config,count,usages,machine,manual_external,!validate_all);
}
inline std::set<size_t> external_indices(const std::vector<FilamentInfo> &mapping, bool enabled)
{
    std::set<size_t> indices;
    if (enabled) {
        for (const auto &row : mapping)
            if (row.id >= 0 && row.tray_id == VIRTUAL_TRAY_MAIN_ID && row.ams_id == VIRTUAL_AMS_MAIN_ID_STR)
                indices.insert(size_t(row.id));
    }
    return indices;
}
inline void apply_mapping(const Ticket &ticket, const std::vector<FilamentInfo> &filaments,
    std::vector<FilamentInfo> &mapping)
{
    mapping = filaments;
    for (auto &item : mapping) {
        const auto target = std::find_if(ticket.expected.begin(),ticket.expected.end(),[&](const auto &row) { return row.project_index == size_t(item.id); });
        if (target == ticket.expected.end()) {
            item.tray_id = -1;
            item.ams_id.clear();
            item.slot_id.clear();
            continue;
        }
        item.tray_id = target->tray_id; item.ams_id = target->ams_id; item.slot_id = target->slot_id;
        item.color = HaMaterialBinding::rgb(target->color) + "FF"; item.ctype = 0; item.colors.clear();
        item.mapping_result = 0;
    }
}
inline std::vector<HaMaterialBinding::Resolved> verify_mapping(const Ticket &ticket, const std::string &job_uuid,
    bool preparing_stockless = false)
{
    if (job_uuid.empty() && (!preparing_stockless || !ticket.without_stock_tracking()))
        throw std::runtime_error("The HA print reservation is missing");
    const auto current = check(ticket,paired_machine(ticket.printer_id),job_uuid);
    if (current.size() != ticket.expected.size())
        throw std::runtime_error("A printer slot changed after material mapping; reopen the print dialog");
    for (const auto &row : current) {
        const auto expected = std::find_if(ticket.expected.begin(),ticket.expected.end(),[&](const auto &item) { return item.project_index == row.project_index; });
        if (expected == ticket.expected.end() || row.slot != expected->slot || row.revision != expected->revision ||
            row.tray_id != expected->tray_id || row.spool_uuid != expected->spool_uuid ||
            row.manual_external != expected->manual_external)
            throw std::runtime_error("A printer slot changed after material mapping; reopen the print dialog");
    }
    return current;
}
inline nlohmann::json binding_payload(const std::vector<HaMaterialBinding::Resolved> &rows)
{
    auto allocations = nlohmann::json::array();
    for (const auto &row : rows) {
        allocations.push_back({{"filament_index",row.project_index},{"spool_uuid",row.spool_uuid},{"slot",row.slot},{"revision",row.revision}});
        if (row.manual_external) allocations.back()["manual_external"] = true;
    }
    return allocations;
}
inline void reserve_without_stock(const Ticket &ticket, const std::string &print_name, std::string &job_uuid)
{
    const auto allocations = binding_payload(verify_mapping(ticket, {}, true));
    if (!job_uuid.empty()) throw std::runtime_error("An existing HA attempt cannot be reserved twice");
    // Finalize must know the attempted UUID even if HA commits but the reply is lost.
    job_uuid = boost::uuids::to_string(boost::uuids::random_generator()());
    nlohmann::json data = {{"printer_id",ticket.printer_id},{"print_name",print_name},
        {"allocations",allocations},{"confirmed",true}};
    if (!ticket.successor.is_null()) data["successor"] = ticket.successor;
    const auto response = HaInventoryAuthority::provider_job("reserve_untracked",job_uuid,data);
    const auto &reservation = response.at("provider_job");
    if (reservation.at("job_uuid") != job_uuid || reservation.at("printer_id") != ticket.printer_id ||
        reservation.at("status") != "reserved")
        throw std::runtime_error("HA did not confirm this stockless print attempt");
}
inline void before_dispatch(const Ticket &ticket, const std::string &job_uuid, const std::string &print_name,
    const nlohmann::json &preheat = {}, const std::function<void()> &begin_claim = {})
{
    const auto allocations = binding_payload(verify_mapping(ticket,job_uuid));
    nlohmann::json data = {{"printer_id",ticket.printer_id},{"print_name",print_name},{"allocations",allocations}};
    if (!preheat.is_null()) data["preheat"] = preheat;
    // Mark uncertainty only once local mapping validation has succeeded, before
    // the durable authority request can reach HA or lose its reply.
    if (begin_claim) begin_claim();
    const auto response = HaInventoryAuthority::provider_job("prepare_print",job_uuid,data);
    const auto &authorization = response.at("provider_job");
    if (authorization.at("job_uuid") != job_uuid || authorization.at("printer_id") != ticket.printer_id ||
        authorization.at("status") != "prepared")
        throw std::runtime_error("HA did not authorize a new dispatch for this job and printer");
}
// Only call this before any physical dispatch or ambiguous prepare.
inline void release_before_dispatch(const Ticket &ticket, const std::string &job_uuid)
{
    const auto refresh = [&] {
        if (!HaMaterialProvider::enabled() || HaMaterialProvider::endpoint() != ticket.source ||
            HaMaterialProvider::physical_device_id() != ticket.printer_id)
            throw std::runtime_error("Reconnect the Home Assistant source owning this reservation");
        HaInventoryAuthority::refresh_current();
    };
    HaPrintReservation::release_before_dispatch(refresh,[&] {
        if (ticket.without_stock_tracking()) {
            HaInventoryAuthority::provider_job("release_untracked",job_uuid,{{"confirmed",true}});
            return;
        }
        auto &store = wxGetApp().filament_inventory().store();
        const auto job = store.get_job(job_uuid);
        if (job.state == FilamentInventory::JobState::discarded) return;
        if (job.state != FilamentInventory::JobState::reserved || job.printer_id != ticket.printer_id)
            throw std::runtime_error("This Home Assistant print reservation requires review");
        store.discard_job(job_uuid);
    });
}
inline void dispatch_result(const std::string &job_uuid, const std::string &outcome)
{
    HaInventoryAuthority::provider_job("dispatch_result",job_uuid,{{"outcome",outcome}});
}
inline void upload_check(const std::string &device_id)
{
    if (!HaMaterialProvider::enabled()) return;
    paired_machine(device_id);
    HaMaterialProvider::fresh_snapshot();
}
}
