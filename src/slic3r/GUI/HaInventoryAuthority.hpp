#pragma once

#include "HaInventoryDemo.hpp"
#include "I18N.hpp"
#include "libslic3r/HaEarlyReservationCancel.hpp"
#include <exception>
#include <optional>
#include "GUI.hpp"
#include <wx/filefn.h>
#include <mutex>
#include <map>
#include "libslic3r/HaMaterialProfilePayload.hpp"
#include "libslic3r/HaInventoryTransport.hpp"

namespace Slic3r::GUI::HaInventoryAuthority {
using Json = nlohmann::json;

inline bool enabled() { return wxGetApp().app_config->get("ha_material_provider_enabled") == "1"; }
inline std::string endpoint() { return wxGetApp().app_config->get("ha_material_demo_endpoint"); }

struct State {
    std::mutex mutex;
    bool refreshing = false;
    std::string endpoint, local_baseline;
    Json snapshot;
    std::string restored_endpoint;
    std::int64_t acknowledged_revision = -1;
    std::string acknowledged_generation;
};
inline State &state() { static State value; return value; }

// Explicit operations must retain ordering (including durable dispatch
// receipts). If a worker owns the inventory, wait through the cancellable
// foreground event loop. Automatic refreshes use try_authority() only.
inline FilamentInventoryService::AuthorityLock acquire_authority(bool *cancel_after_journal = nullptr)
{
    auto lock = wxGetApp().filament_inventory().try_authority();
    if (lock) return lock;
    if (!wxIsMainThread()) {
        lock.lock();
        return lock;
    }
    do {
        const bool cancelled = HaNetworkOperation::run([mutex = lock.mutex(), durable = cancel_after_journal != nullptr](const auto& cancelled) {
            std::unique_lock<std::recursive_timed_mutex> wait(*mutex, std::defer_lock);
            while (!wait.try_lock_for(std::chrono::milliseconds(50)))
                if (!durable && cancelled()) return true;
            return cancelled();
        });
        if (cancelled) {
            if (!cancel_after_journal) throw std::runtime_error("Home Assistant operation cancelled");
            *cancel_after_journal = true;
        }
        // A mutex must be acquired and released on the same thread.
    } while (!lock.try_lock());
    return lock;
}
inline std::string journal(const std::string &kind) { return data_dir() + "/ha-authority-" + kind + "-pending.json"; }
inline std::string key() { return "quack-authority:" + std::to_string(std::chrono::high_resolution_clock::now().time_since_epoch().count()); }

inline Json read_journal(const std::string &path)
{
    Json value;
    std::ifstream file(path);
    file >> value;
    if (!value.is_object() || !value.contains("payload") || !value.contains("endpoint") || !value.contains("action"))
        throw std::runtime_error("Invalid pending HA operation; preserve it and reconcile the inventory");
    return value;
}

inline void write_inventory_journal(const std::string &path, const Json &record, bool replace)
{
    const auto temporary = path + ".tmp";
    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    file << record.dump();
    file.close();
    if (!file || !wxRenameFile(from_u8(temporary), from_u8(path), replace))
        throw std::runtime_error("Cannot persist the HA inventory operation");
}

struct EarlyReservation {
    std::string launch_key;
    bool journaled = false;
};
inline EarlyReservation*& early_reservation()
{
    static thread_local EarlyReservation* value = nullptr;
    return value;
}

class ReservationStopped : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

inline void save_job_queue(const std::string &url, const Json &requests)
{
    const auto path = journal("job"), temporary = path + ".tmp";
    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    file << Json{{"endpoint", url}, {"action", "provider_job"}, {"requests", requests}}.dump();
    file.close();
    if (!file || !wxRenameFile(from_u8(temporary), from_u8(path), true))
        throw std::runtime_error("Cannot retain the printer outcome for HA reconciliation");
}

inline std::string action_url(const std::string &url, const std::string &action)
{
    const std::string suffix = "/materials";
    if (!boost::algorithm::ends_with(url, suffix) || (action != "provider_apply" && action != "provider_delta" && action != "provider_job"))
        throw std::runtime_error("Invalid HA provider endpoint or operation");
    return url.substr(0, url.size() - suffix.size()) + "/action/" + action;
}

// Caller holds State::mutex. Repeating these commands never resends a print:
// they only reconcile the same durable inventory/job request on the server.
inline Json send(const std::string &url, const std::string &action, const Json &payload,
    const Json *server_snapshot = nullptr)
{
    auto request = payload;
    auto route = action_url(url, action);
    if (action == "provider_job") {
        static const Json no_snapshot;
        const auto &advertised = server_snapshot ? *server_snapshot :
            (state().endpoint == url ? state().snapshot : no_snapshot);
        auto outbound = HaInventoryTransport::provider_job_request(url, payload, advertised);
        route = std::move(outbound.url);
        request = std::move(outbound.body);
    }
    const auto response = ha_inventory_request(route, &request);
    if (action == "provider_delta") validate_ha_inventory_receipt(response, request);
    else validate_ha_material_snapshot(response);
    if(state().endpoint == url && state().snapshot.is_object()) {
        state().acknowledged_revision = std::max(state().acknowledged_revision,response.at("revision").get<std::int64_t>());
        state().acknowledged_generation = state().snapshot.value("_sync_generation",std::string());
    }
    return response;
}

inline void preserve_original_inventory(const std::string &url, const std::string &bundle)
{
    // The stable hash is a filename key, not an authentication mechanism.
    std::uint64_t hash = 14695981039346656037ULL;
    for (const unsigned char c : url) { hash ^= c; hash *= 1099511628211ULL; }
    std::ostringstream name; name << std::hex << hash;
    const auto path = data_dir() + "/ha-authority-original-" + name.str() + ".json";
    if (wxFileExists(from_u8(path))) {
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file || file.tellg() > std::streamoff(HaInventoryTransport::max_bundle_bytes + 4096))
            throw std::runtime_error("The existing HA inventory recovery file exceeds the supported size");
        file.seekg(0);
        Json saved; file >> saved;
        if (saved.at("endpoint") != url || !saved.contains("native_bundle"))
            throw std::runtime_error("Preserve and reconcile the existing HA inventory recovery file before reconnecting");
        return;
    }
    const auto temporary = path + ".tmp";
    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    file << Json{{"endpoint", url}, {"native_bundle", Json::parse(bundle)}}.dump();
    file.close();
    if (!file || !wxRenameFile(from_u8(temporary), from_u8(path), false))
        throw std::runtime_error("Cannot retain the original inventory; the authoritative import was not applied");
}

inline Json recover_pending_locked(const std::string &url, const Json &server_snapshot)
{
    Json last_job_result;
    for (const auto &kind : {std::string("inventory"), std::string("job")}) {
        const auto path = journal(kind);
        if (!wxFileExists(from_u8(path))) continue;
        Json pending; { std::ifstream file(path); file >> pending; }
        if (pending.at("endpoint") != url)
            throw std::runtime_error("Reconnect the HA source owning the pending inventory operation");
        // An early reservation with durable compensation already reconciled
        // its original receipt. Do not retry the original after cancellation.
        if (kind == "inventory" && pending.contains("early_cancel") && pending.contains("compensation"))
            continue;
        const auto requests = pending.contains("requests") ? pending.at("requests") : Json::array({pending.at("payload")});
        for (const auto &request : requests)
            try {
                const auto result = send(url, pending.at("action").get<std::string>(), request, &server_snapshot);
                if (result.contains("provider_job")) last_job_result = result.at("provider_job");
            }
            catch (const HaInventoryRequestError &error) {
                if (error.status != 400 && error.status != 409) throw;
                // A definitive rejection did not change HA; import its current state.
            }
        // Keep the receipt until its current authoritative snapshot is imported.
    }
    return last_job_result;
}

inline void refresh_current();

// Safe for the provider worker: no GUI, AppConfig or native store access. A
// result remains private until refresh() accepts it on the GUI thread.
inline Json fetch_refresh(const std::string &url, const std::string &token)
{
    const std::string suffix = "/materials";
    if (!boost::algorithm::ends_with(url, suffix)) throw std::runtime_error("Configure the HA materials endpoint first");
    Json previous;
    { std::lock_guard<std::mutex> lock(state().mutex); if (state().endpoint == url) previous = state().snapshot; }
    auto sync_url = url.substr(0,url.size()-suffix.size()) + "/sync";
    if(previous.is_object() && previous.contains("_sync_generation"))
        sync_url += "?generation=" + Http::url_encode(previous.at("_sync_generation").get<std::string>()) +
            "&revision=" + previous.at("revision").dump();
    const auto ams_sync_url = sync_url +
        (sync_url.find('?') == std::string::npos ? "?slot_topology=ams" : "&slot_topology=ams");
    try {
        Json reply;
        const auto get_sync = [&](const std::string &target) {
            return ha_inventory_request_raw_with_token(target,token,nullptr,HaInventoryTransport::max_bundle_bytes);
        };
        if (ha_supports_ams_topology(previous)) {
            try { reply = get_sync(ams_sync_url); }
            catch (const HaInventoryRequestError &error) {
                if (error.status != 400) throw;
                // Older integrations reject the opt-in. Do not retry if the
                // current server still advertises it: the 400 is then real.
                reply = get_sync(sync_url);
                if (reply.contains("snapshot") && ha_supports_ams_topology(reply.at("snapshot"))) throw;
            }
        } else {
            reply = get_sync(sync_url);
            if (reply.contains("snapshot") && ha_supports_ams_topology(reply.at("snapshot")))
                reply = get_sync(ams_sync_url);
        }
        auto result = HaInventoryTransport::merge_sync(previous,reply);
        validate_ha_inventory_snapshot(result);
        result["_sync_base_generation"] = previous.is_object() ? previous.value("_sync_generation",std::string()) : std::string();
        result["_sync_endpoint"] = url;
        return result;
    } catch(const HaInventoryRequestError &error) {
        if(error.status != 404 && error.status != 405) throw;
    }
    // Only a missing endpoint enables the old bounded paged protocol.
    auto legacy = HaInventoryTransport::read_snapshot([&]() {
        auto metadata = ha_inventory_request_raw_with_token(url+"?view=provider",token,nullptr,4*1024*1024);
        validate_ha_material_snapshot(metadata);
        if (ha_supports_ams_topology(metadata)) {
            metadata = ha_inventory_request_raw_with_token(url+"?view=provider&slot_topology=ams",token,nullptr,4*1024*1024);
            validate_ha_material_snapshot(metadata);
        }
        return metadata;
    }, [&](const std::string &table,size_t cursor,std::int64_t revision) {
        const auto page_url=url.substr(0,url.size()-suffix.size())+"/native_snapshot?table="+table+
            "&revision="+std::to_string(revision)+"&cursor="+std::to_string(cursor)+"&limit=200";
        try { return ha_inventory_request_raw_with_token(page_url,token,nullptr,256*1024); }
        catch(const HaInventoryRequestError &error) { if(error.status==409) throw HaInventoryTransport::RevisionChanged(); throw; }
    });
    legacy["_sync_endpoint"] = url;
    return legacy;
}

inline void attach()
{
    auto operation = acquire_authority();
    auto &service = wxGetApp().filament_inventory();
    auto &store = service.store();
    if (!enabled()) {
        store.set_authority_handler({});
        service.set_authority_refresher({});
        std::lock_guard<std::mutex> lock(state().mutex);
        state().snapshot = Json(); state().endpoint.clear(); state().restored_endpoint.clear(); state().local_baseline.clear();
        state().acknowledged_revision = -1; state().acknowledged_generation.clear();
        return;
    }
    const auto url = endpoint();
    bool restore = false;
    { std::lock_guard<std::mutex> lock(state().mutex); restore = state().restored_endpoint != url; state().restored_endpoint = url; }
    if(restore) {
        const auto saved = Json::parse(store.ha_demo_sync_state());
        if(saved.is_object() && saved.value("endpoint",std::string())==url && saved.contains("generation") && saved.contains("provider_snapshot") && saved.contains("native_sha256")) {
            auto snapshot = saved.at("provider_snapshot");
            const auto baseline = store.export_ha_demo_bundle();
            snapshot["native_bundle"] = Json::parse(baseline);
            if(HaMaterialProfile::content_sha256(HaInventoryTransport::canonical_bundle(snapshot.at("native_bundle"))) != saved.at("native_sha256"))
                snapshot = Json();
            if(snapshot.is_object()) {
                snapshot["_sync_generation"] = saved.at("generation");
                validate_ha_inventory_snapshot(snapshot);
                std::lock_guard<std::mutex> lock(state().mutex);
                if(!state().snapshot.is_object() || state().endpoint!=url) {
                    state().endpoint=url; state().snapshot=std::move(snapshot); state().local_baseline=baseline;
                }
            }
        }
    }
    store.set_authority_handler([](const std::string &before, const std::string &after) {
        auto &shared = state();
        std::lock_guard<std::mutex> lock(shared.mutex);
        const auto url = endpoint();
        if (shared.refreshing || !shared.snapshot.is_object() || shared.endpoint != url || shared.local_baseline != before)
            throw std::runtime_error("Refresh the authoritative HA inventory before changing it");
        const auto path = journal("inventory");
        if (wxFileExists(from_u8(path)) || wxFileExists(from_u8(journal("job"))))
            throw std::runtime_error("A previous HA result is pending; refresh to reconcile it before another change");
        const auto changes = HaInventoryTransport::changes(shared.snapshot.at("native_bundle"), Json::parse(before), Json::parse(after));
        if (changes.empty()) { shared.local_baseline = after; return; }
        if (!shared.snapshot.value("capabilities", Json::object()).value("provider_delta", false))
            throw std::runtime_error("Update the HA integration to support transactional row changes");
        const Json payload = {{"request_key", key()}, {"revision", shared.snapshot.at("revision")}, {"changes", changes}};
        auto *early = early_reservation();
        Json record = {{"endpoint",url},{"action","provider_delta"},{"payload",payload}};
        if (early)
            record["early_cancel"] = HaEarlyReservationCancel::tracked_job(payload,early->launch_key);
        write_inventory_journal(path,record,false);
        if (early) early->journaled = true;
        try {
            send(url, "provider_delta", payload);
            shared.local_baseline = after;
        } catch (const HaInventoryRequestError &error) {
            // This is the first live attempt for this journal. A definitive
            // rejection was not committed; never replay a denied new reserve.
            if (error.status == 400 || error.status == 409 || (early && (error.status == 401 || error.status == 403))) {
                if (wxRemoveFile(from_u8(path)) && early) early->journaled = false;
            }
            throw;
        }
    }); // Keep the receipt until a complete authoritative refresh is imported.
    service.set_authority_refresher([] { refresh_current(); });
}

inline Json refresh(const Json &supplied, bool allow_network = true)
{
    auto serialize = acquire_authority();
    attach();
    if (!enabled()) return supplied;
    validate_ha_material_snapshot(supplied);
    if(supplied.value("_sync_endpoint",endpoint()) != endpoint())
        throw std::runtime_error("The HA authority changed during refresh; inventory preserved");
    {
        std::lock_guard<std::mutex> lock(state().mutex);
        if(state().endpoint==endpoint() && supplied.contains("_sync_generation") && state().snapshot.is_object() &&
            state().snapshot.value("_sync_generation",std::string())==supplied.at("_sync_generation") &&
            state().snapshot.at("revision")==supplied.at("revision") &&
            !wxFileExists(from_u8(journal("inventory"))) && !wxFileExists(from_u8(journal("job")))) {
            // Retain the acknowledged graph, but publish the observation age
            // renewed by this authenticated fetch rather than the old cache age.
            state().snapshot["captured_unix"] = supplied.at("captured_unix");
            return state().snapshot;
        }
    }
    auto &store = wxGetApp().filament_inventory().store();
    const auto before = store.export_ha_demo_bundle();
    const auto url = endpoint();
    Json snapshot = supplied;
    std::map<std::string, Json> recovered;
    Json job_result;
    bool fetch_after_recovery = false;
    {
        std::lock_guard<std::mutex> lock(state().mutex);
        state().refreshing = true;
    }
    try {
    {
        std::lock_guard<std::mutex> lock(state().mutex);
        // A GUI GET may have started before a native transaction received its
        // acknowledgement. Never replace that committed cache with older data.
        if (state().endpoint == url && state().snapshot.is_object()) {
            const auto generation = state().snapshot.value("_sync_generation",std::string());
            const auto supplied_generation = snapshot.value("_sync_generation",generation);
            if(snapshot.contains("_sync_base_generation") && supplied_generation != generation &&
                snapshot.at("_sync_base_generation") != generation)
                throw std::runtime_error("A newer HA generation was already imported; refresh again");
            if(supplied_generation == generation && (snapshot.at("revision") < state().snapshot.at("revision") ||
                (state().acknowledged_generation == generation && snapshot.at("revision") < state().acknowledged_revision)))
                fetch_after_recovery = true;
        }
        const bool pending = wxFileExists(from_u8(journal("inventory"))) || wxFileExists(from_u8(journal("job")));
        if(!allow_network && (pending || fetch_after_recovery))
            throw std::runtime_error("Reconcile the pending HA operation before publishing a background refresh");
        if (pending) {
            for (const auto &kind : {std::string("inventory"), std::string("job")}) {
                const auto path = journal(kind);
                if (wxFileExists(from_u8(path))) { std::ifstream file(path); file >> recovered[path]; }
            }
            // The new server may advertise different routes than the cached version.
            job_result = recover_pending_locked(url, snapshot);
            fetch_after_recovery = true;
        } else if (!snapshot.contains("native_bundle") || snapshot.at("native_bundle").is_null()) {
            if (state().endpoint == url && state().snapshot.is_object() &&
                state().snapshot.at("revision") == snapshot.at("revision") && state().local_baseline == before)
                snapshot["native_bundle"] = state().snapshot.at("native_bundle");
            else {
                if(!allow_network) throw std::runtime_error("The background inventory snapshot is incomplete");
                snapshot = ha_inventory_material_snapshot(url, true, &snapshot);
            }
        }
    }
    if(fetch_after_recovery) {
        snapshot = fetch_refresh(url,ha_inventory_token(url));
        validate_ha_inventory_snapshot(snapshot);
        const auto pending = recovered.find(journal("inventory"));
        if (pending != recovered.end() && pending->second.contains("early_cancel")) {
            auto &record = pending->second;
            const auto &original = record.at("early_cancel");
            const auto reserve_key = record.at("payload").at("request_key").get<std::string>();
            const auto necessary = HaEarlyReservationCancel::discard_delta(snapshot,original,reserve_key);
            if (!necessary.is_null()) {
                {
                    std::lock_guard<std::mutex> lock(state().mutex);
                    if (!record.contains("compensation")) {
                        // Retain the exact CAS body before sending: the inverse
                        // response can also be lost or cancelled.
                        record["compensation"] = necessary;
                        write_inventory_journal(pending->first,record,true);
                    }
                }
                bool verify_after_write = true;
                try {
                    std::lock_guard<std::mutex> lock(state().mutex);
                    send(url,"provider_delta",record.at("compensation"));
                } catch (const HaInventoryRequestError &error) {
                    // HA checks the exact receipt before comparing the row.
                    // Only this explicit rejection proves this body did not
                    // apply; neither an unknown 409 nor a timeout may rekey it.
                    if (!HaEarlyReservationCancel::definitive_row_conflict(error.status,error.server_error)) throw;
                    snapshot = fetch_refresh(url,ha_inventory_token(url));
                    validate_ha_inventory_snapshot(snapshot);
                    auto retry = HaEarlyReservationCancel::refreshed_discard_delta(
                        snapshot,original,reserve_key,record.at("compensation"));
                    if (retry.is_null()) {
                        verify_after_write = false;
                    } else {
                        std::lock_guard<std::mutex> lock(state().mutex);
                        record["compensation"] = std::move(retry);
                        write_inventory_journal(pending->first,record,true);
                        // Only one immediate retry; another definitive conflict
                        // can be handled on the next refresh without looping here.
                        send(url,"provider_delta",record.at("compensation"));
                    }
                }
                if (verify_after_write) {
                    snapshot = fetch_refresh(url,ha_inventory_token(url));
                    validate_ha_inventory_snapshot(snapshot);
                }
                if (!HaEarlyReservationCancel::discard_delta(snapshot,original,reserve_key).is_null())
                    throw std::runtime_error("Home Assistant did not release this cancelled print reservation");
            }
        }
        if(!job_result.is_null()) snapshot["provider_job"] = job_result;
        std::lock_guard<std::mutex> lock(state().mutex);
        if(snapshot.value("_sync_generation",std::string()) == state().acknowledged_generation &&
            snapshot.at("revision") < state().acknowledged_revision)
            throw std::runtime_error("HA returned an older revision than the acknowledged inventory");
    }
    // Never hold the network/state mutex while acquiring the native Store lock:
    // native pre-commit callbacks acquire these locks in the opposite order.
    Json acknowledgement = {{"explicit_sync", true}, {"endpoint", url}, {"revision", snapshot.at("revision")},
        {"_expected_local", Json::parse(before)}};
    if(snapshot.contains("_sync_generation")) {
        acknowledgement["generation"] = snapshot.at("_sync_generation");
        acknowledgement["native_sha256"] = HaMaterialProfile::content_sha256(HaInventoryTransport::canonical_bundle(snapshot.at("native_bundle")));
        auto provider = snapshot; provider.erase("native_bundle"); provider.erase("_sync_generation");
        provider.erase("_sync_base_generation");
        acknowledgement["provider_snapshot"] = std::move(provider);
    }
    if (endpoint() != url || !enabled()) throw std::runtime_error("The HA authority changed during refresh; inventory preserved");
    validate_ha_inventory_snapshot(snapshot);
    if (snapshot.at("native_bundle") != acknowledgement.at("_expected_local")) {
        preserve_original_inventory(url, before);
        store.import_authoritative_ha_bundle(snapshot.at("native_bundle").dump(), acknowledgement.dump());
        wxGetApp().filament_inventory().notify_import();
    } else {
        acknowledgement.erase("_expected_local");
        store.save_ha_demo_sync_state(acknowledgement.dump());
    }
    const auto imported = store.export_ha_demo_bundle();
    {
        std::lock_guard<std::mutex> lock(state().mutex);
        state().endpoint = url;
        state().snapshot = snapshot;
        state().acknowledged_revision = snapshot.at("revision").get<std::int64_t>();
        state().acknowledged_generation = snapshot.value("_sync_generation",std::string());
        state().local_baseline = imported;
        for (const auto &[path, value] : recovered) {
            Json current; { std::ifstream file(path); file >> current; }
            if (current != value || !wxRemoveFile(from_u8(path)))
                throw std::runtime_error("HA inventory is refreshed but its durable receipt could not be cleared");
        }
        state().refreshing = false;
    }
    } catch (...) { std::lock_guard<std::mutex> lock(state().mutex); state().refreshing = false; throw; }
    return snapshot;
}

inline void refresh_current()
{
    auto serialize = acquire_authority();
    attach();
    if (!enabled()) return;
    Json current;
    current = fetch_refresh(endpoint(),ha_inventory_token(endpoint()));
    refresh(current);
}

template<class Reserve>
std::optional<FilamentInventory::PrintJob> reserve_before_dispatch(const std::string &launch_key, Reserve &&reserve)
{
    EarlyReservation early{launch_key};
    if (early_reservation()) throw std::logic_error("A print reservation is already being prepared");
    std::optional<FilamentInventory::PrintJob> job;
    std::exception_ptr failure;
    bool cancelled = false;
    {
        HaNetworkOperation::Sequence operation;
        early_reservation() = &early;
        try { job = reserve(); }
        catch (...) { failure = std::current_exception(); }
        early_reservation() = nullptr;
        cancelled = operation.was_cancelled();
    }
    if (job && !cancelled && early.journaled) {
        try {
            const auto path = journal("inventory");
            auto record = read_journal(path);
            if (record.at("early_cancel").at("id") != job->id)
                throw std::runtime_error("Home Assistant reserved a different print attempt");
            record.erase("early_cancel");
            write_inventory_journal(path,record,true);
            return job;
        } catch (...) { failure = std::current_exception(); }
    }
    if (early.journaled) {
        // The physical send cannot start from this path. Release any
        // committed hold now, or leave its durable intent for reconnect.
        try { refresh_current(); }
        catch (const std::exception &) {
            throw ReservationStopped(_u8L("Print not sent. Home Assistant will reconcile the cancelled reservation when you reconnect."));
        }
        if (cancelled) return std::nullopt;
        throw ReservationStopped(_u8L("Print not sent. The Home Assistant reservation was released; reopen the send dialog to try again."));
    }
    if (cancelled) return std::nullopt;
    if (failure) std::rethrow_exception(failure);
    return job; // no authoritative mutation (not a new hold)
}

inline Json provider_job(const std::string &command, const std::string &job_uuid, const Json &data)
{
    bool cancelled = false;
    auto serialize = acquire_authority(command == "dispatch_result" ? &cancelled : nullptr);
    if (!enabled()) throw std::runtime_error("Select Home Assistant as the inventory authority first");
    attach();
    Json response;
    {
        std::lock_guard<std::mutex> lock(state().mutex);
        const auto url = endpoint(), path = journal("job");
        const Json payload = {{"request_key", key()}, {"command", command}, {"job_uuid", job_uuid}, {"data", data}};
        Json requests = Json::array();
        if (wxFileExists(from_u8(path))) {
            Json pending; { std::ifstream file(path); file >> pending; }
            if (pending.at("endpoint") != url) throw std::runtime_error("Reconnect the source owning pending printer outcomes");
            requests = pending.contains("requests") ? pending.at("requests") : Json::array({pending.at("payload")});
        }
        // Retain the actual dispatch outcome BEFORE any HTTP call can fail.
        requests.push_back(payload);
        save_job_queue(url, requests);
        if (cancelled) throw std::runtime_error("Dispatch outcome retained for HA reconciliation");
        for (size_t index = 0; index < requests.size(); ++index)
            try { response = send(url, "provider_job", requests.at(index)); }
            catch (const HaInventoryRequestError &error) {
                if (error.status == 400 || error.status == 409) {
                    requests.erase(requests.begin() + index);
                    if (requests.empty()) wxRemoveFile(from_u8(path)); else save_job_queue(url, requests);
                }
                throw;
            }
    }
    return refresh(response);
}

} // namespace Slic3r::GUI::HaInventoryAuthority
