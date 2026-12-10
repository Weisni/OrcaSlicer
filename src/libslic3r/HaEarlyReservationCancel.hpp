#pragma once

#include <stdexcept>
#include <string>
#include <string_view>
#include <nlohmann/json.hpp>

namespace Slic3r::HaEarlyReservationCancel {
using Json = nlohmann::json;

inline Json tracked_job(const Json &payload, const std::string &launch_key)
{
    Json job;
    for (const auto &entry : payload.at("changes")) {
        const auto table = entry.at("table").get<std::string>();
        const auto &after = entry.at("after");
        if (!entry.at("before").is_null() || !after.is_object() ||
            (table != "print_jobs" && table != "allocations"))
            throw std::invalid_argument("Only a new print and its allocations can use early-cancel recovery");
        if (table == "print_jobs") {
            if (!job.is_null() || after.at("idempotency_key") != launch_key ||
                after.at("state") != "reserved" || after.at("id").get<std::string>().empty())
                throw std::invalid_argument("Print reservation does not match the current unstarted attempt");
            job = after;
        }
    }
    if (job.is_null())
        throw std::invalid_argument("No new print reservation to recover");
    for (const auto &entry : payload.at("changes"))
        if (entry.at("table") == "allocations" && entry.at("after").at("job_id") != job.at("id"))
            throw std::invalid_argument("Allocation does not match this reservation");
    return job;
}

inline Json discard_delta(const Json &snapshot, const Json &original, const std::string &reserve_key)
{
    for (const auto &row : snapshot.at("native_bundle").at("tables").at("print_jobs")) {
        if (row.at("id") != original.at("id")) continue;
        if (row.at("idempotency_key") != original.at("idempotency_key") ||
            row.at("printer_id") != original.at("printer_id"))
            throw std::runtime_error("Home Assistant print identity changed; review the reservation");
        if (row.at("state") == "discarded") return nullptr;
        if (row.at("state") != "reserved")
            throw std::runtime_error("Home Assistant already observed this print; review the reservation");
        auto discarded = row;
        discarded["state"] = "discarded";
        // Same immutable outcome each time; a stored compensation is retried
        // verbatim after a lost reply. This timestamp dates the original hold.
        discarded["completed_at"] = row.at("updated_at");
        return {{"request_key","cancel:" + reserve_key},{"revision",snapshot.at("revision")},
                {"changes",Json::array({{{"table","print_jobs"},{"before",row},{"after",discarded}}})}};
    }
    return nullptr;
}

inline bool definitive_row_conflict(unsigned status, std::string_view server_error)
{
    return status == 409 && server_error == "Selected provider row changed; refresh before editing";
}

inline Json refreshed_discard_delta(const Json &snapshot, const Json &original, const std::string &reserve_key,
                                    const Json &rejected)
{
    auto updated = discard_delta(snapshot,original,reserve_key);
    if (updated.is_null()) return updated;
    if (updated.at("revision") <= rejected.at("revision"))
        throw std::runtime_error("Home Assistant did not provide a newer revision for the cancelled print");
    // A changed body must not share the old receipt key; the immutable body
    // and key of each attempt stay together across network errors.
    updated["request_key"] = "cancel:" + reserve_key + ":r" + updated.at("revision").dump();
    return updated;
}
}
