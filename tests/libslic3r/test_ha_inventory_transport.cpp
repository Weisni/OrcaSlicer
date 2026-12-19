#include "libslic3r/HaEarlyReservationCancel.hpp"
#include <catch2/catch_test_macros.hpp>
#include <ctime>
#include "libslic3r/HaInventoryTransport.hpp"

using namespace Slic3r::HaInventoryTransport;

static Json reset_reply(const Json &bundle, const std::string &generation = "generation-one", std::int64_t revision = 1)
{
    Json delta = {{"schema_version", 8}, {"tables", Json::object()}};
    for (const auto &table : tables)
        delta["tables"][table] = {{"upserts", bundle.at("tables").at(table)}, {"deletes", Json::array()}};
    return {{"sync_version", 1}, {"generation", generation}, {"revision", revision},
        {"unchanged", false}, {"reset", true}, {"snapshot", {{"revision", revision}}}, {"native_delta", delta}};
}

static Json transport_inventory()
{
    return {{"schema_version", 8}, {"tables", {
        {"inventory_settings", Json::array({{{"id", 1}, {"currency", "EUR"}}})},
        {"spools", Json::array({{{"id", "roll"}, {"name", "Original"}, {"color_hex", "#123456"}}})},
        {"spool_identifiers", Json::array()}, {"customers", Json::array()},
        {"customer_orders", Json::array()}, {"print_jobs", Json::array()},
        {"allocations", Json::array()}, {"job_identifiers", Json::array()},
        {"stock_events", Json::array()}, {"print_job_manual_overrides", Json::array()}}}};
}

static Json page(const Json &bundle, const std::string &table, size_t cursor, std::int64_t revision)
{
    const auto &all = bundle.at("tables").at(table);
    const size_t end = std::min(cursor + size_t(64), all.size());
    const Json next = end == all.size() ? Json(nullptr) : Json(end);
    return {{"schema_version", 8}, {"revision", revision}, {"table", table},
        {"rows", Json(all.begin() + cursor, all.begin() + end)}, {"total", all.size()}, {"next_cursor", next}};
}

TEST_CASE("Incremental reads reset and apply stable row updates and tombstones", "[HaInventoryTransport]")
{
    const auto initial = merge_sync(Json(), reset_reply(transport_inventory()));
    CHECK(initial["native_bundle"] == transport_inventory());
    auto reply = reset_reply(transport_inventory(), "generation-one", 2);
    reply["reset"] = false;
    reply["native_delta"]["tables"] = {{"spools", {{"upserts", Json::array({{{"id", "roll"}, {"name", "Updated"}}})}, {"deletes", Json::array()}}}};
    const auto updated = merge_sync(initial, reply);
    CHECK(updated["native_bundle"]["tables"]["spools"][0]["name"] == "Updated");
    reply["revision"] = 3; reply["snapshot"]["revision"] = 3;
    reply["native_delta"]["tables"]["spools"] = {{"upserts", Json::array()}, {"deletes", Json::array({"[\"roll\"]"})}};
    CHECK(merge_sync(updated, reply)["native_bundle"]["tables"]["spools"].empty());
    CHECK(initial["native_bundle"] == transport_inventory());
}

TEST_CASE("Unchanged reads require the exact acknowledged generation and revision", "[HaInventoryTransport]")
{
    const auto initial = merge_sync(Json(), reset_reply(transport_inventory()));
    Json unchanged = {{"sync_version", 1}, {"generation", "generation-one"}, {"revision", 1}, {"unchanged", true}, {"reset", false}};
    CHECK(merge_sync(initial, unchanged) == initial);
    CHECK_THROWS(merge_sync(Json(), unchanged));
    unchanged["generation"] = "restored";
    CHECK_THROWS(merge_sync(initial, unchanged));
    CHECK(merge_sync(initial, reset_reply(transport_inventory(), "restored", 0))["_sync_generation"] == "restored");
}

TEST_CASE("Malformed incremental reads preserve the acknowledged graph", "[HaInventoryTransport]")
{
    const auto initial = merge_sync(Json(), reset_reply(transport_inventory()));
    auto reply = reset_reply(transport_inventory(), "generation-one", 2);
    reply["reset"] = false;
    reply["native_delta"]["tables"]["spools"]["upserts"].push_back(reply["native_delta"]["tables"]["spools"]["upserts"][0]);
    CHECK_THROWS(merge_sync(initial, reply));
    reply = reset_reply(transport_inventory(), "different", 2); reply["reset"] = false;
    CHECK_THROWS(merge_sync(initial, reply));
    reply = reset_reply(transport_inventory(), "generation-one", 2); reply["reset"] = false;
    reply["native_delta"]["tables"]["spools"]["deletes"] = Json::array({"[ \"roll\" ]"});
    CHECK_THROWS(merge_sync(initial, reply));
    reply = reset_reply(transport_inventory()); reply["native_delta"]["tables"].erase("stock_events");
    CHECK_THROWS(merge_sync(initial, reply));
    CHECK(initial["native_bundle"] == transport_inventory());
}

TEST_CASE("Incremental cache identity is independent of storage row order", "[HaInventoryTransport]")
{
    auto source = transport_inventory();
    source["tables"]["spools"].push_back({{"id","second"},{"name","Another"}});
    auto reordered = source;
    std::reverse(reordered["tables"]["spools"].begin(),reordered["tables"]["spools"].end());
    CHECK(canonical_bundle(source) == canonical_bundle(reordered));
    reordered["tables"]["spools"][0]["name"] = "Edited while offline";
    CHECK(canonical_bundle(source) != canonical_bundle(reordered));
}

TEST_CASE("Inventory identity treats omitted allocation actuals as unknown", "[HaInventoryTransport][Regression]")
{
    auto omitted = transport_inventory();
    omitted["tables"]["allocations"].push_back({{"id", "allocation"}, {"estimated_weight_mg", 5000}});
    auto unknown = omitted;
    unknown["tables"]["allocations"][0]["actual_weight_mg"] = nullptr;
    unknown["tables"]["allocations"][0]["actual_material_cost_micros"] = nullptr;
    CHECK(canonical_bundle(omitted) == canonical_bundle(unknown));
    auto measured = unknown;
    measured["tables"]["allocations"][0]["actual_weight_mg"] = 0;
    CHECK(canonical_bundle(measured) != canonical_bundle(unknown));
    auto incomplete = unknown;
    incomplete["tables"]["allocations"][0].erase("estimated_weight_mg");
    CHECK(canonical_bundle(incomplete) != canonical_bundle(unknown));
    CHECK_FALSE(omitted["tables"]["allocations"][0].contains("actual_weight_mg"));
}

TEST_CASE("Incremental reads reject ambiguous compound deletions and oversized rows", "[HaInventoryTransport]")
{
    auto source = transport_inventory();
    source["tables"]["spool_identifiers"].push_back({{"kind","rfid"},{"value","\xC3\xA9"},{"spool_id","roll"}});
    const auto initial = merge_sync(Json(),reset_reply(source));
    auto reply = reset_reply(source,"generation-one",2); reply["reset"] = false;
    reply["native_delta"]["tables"] = {{"spool_identifiers",{{"upserts",Json::array()},{"deletes",Json::array({"[\"rfid\",\"\xC3\xA9\"]"})}}}};
    CHECK(merge_sync(initial,reply)["native_bundle"]["tables"]["spool_identifiers"].empty());
    reply["native_delta"]["tables"]["spool_identifiers"]["deletes"].push_back("[\"rfid\",\"\xC3\xA9\"]");
    CHECK_THROWS(merge_sync(initial,reply));
    reply = reset_reply(source,"generation-one",2);
    reply["native_delta"]["tables"]["spools"]["upserts"][0]["notes"] = std::string(256*1024,'x');
    CHECK_THROWS(merge_sync(initial,reply));
    reply = reset_reply(source,"generation-one",2);
    reply["native_delta"]["tables"]["spools"]["upserts"][0]["id"] = std::string("bad\0id",6);
    CHECK_THROWS(merge_sync(initial,reply));
    reply = reset_reply(source,"generation-one",0);
    CHECK_THROWS(merge_sync(initial,reply));
    reply = reset_reply(source,"generation-one",2);
    reply["snapshot"]["unexpected"] = std::string(4*1024*1024,'x');
    CHECK_THROWS(merge_sync(initial,reply));
}

TEST_CASE("Paged authority snapshots retain history larger than the former mirror limits", "[HaInventoryTransport]")
{
    auto expected = transport_inventory();
    for (size_t i = 0; i < 2200; ++i)
        expected["tables"]["stock_events"].push_back({{"id", "event-" + std::to_string(i)},
            {"spool_id", "roll"}, {"delta_mg", 1}, {"note", std::string(600, 'x')}});
    REQUIRE(expected.dump().size() > 1024 * 1024);
    const auto actual = read_bundle(17, [&](const std::string &table, size_t cursor, std::int64_t revision) {
        return page(expected, table, cursor, revision);
    });
    CHECK(actual == expected);
}

TEST_CASE("Paged authority snapshots reject changing revisions and broken pagination", "[HaInventoryTransport]")
{
    const auto source = transport_inventory();
    for (const auto *failure : {"revision", "schema_version", "table", "total", "next_cursor"}) {
        INFO(failure);
        CHECK_THROWS(read_bundle(17, [&](const std::string &table, size_t cursor, std::int64_t revision) {
            auto result = page(source, table, cursor, revision);
            if (std::string(failure) == "table") result[failure] = "unrelated";
            else result[failure] = 99;
            return result;
        }));
    }
    CHECK_THROWS(read_bundle(17, [&](const std::string &table, size_t cursor, std::int64_t revision) {
        auto result = page(source, table, cursor, revision);
        result["rows"].push_back(result["rows"][0]);
        result["total"] = result["rows"].size();
        return result;
    }));
}

TEST_CASE("Paged authority snapshots enforce a bounded resource budget", "[HaInventoryTransport]")
{
    const auto source = transport_inventory();
    CHECK_THROWS(read_bundle(17, [&](const std::string &table, size_t cursor, std::int64_t revision) {
        auto result = page(source, table, cursor, revision);
        result["total"] = 1000000000;
        return result;
    }));
    CHECK_THROWS(read_bundle(17, [&](const std::string &table, size_t cursor, std::int64_t revision) {
        auto result = page(source, table, cursor, revision);
        result["rows"][0]["note"] = std::string(1024 * 1024, 'x');
        return result;
    }));
}

TEST_CASE("Authority deltas carry only touched rows and their HA baselines", "[HaInventoryTransport]")
{
    auto remote = transport_inventory();
    for (int i = 0; i < 2200; ++i)
        remote["tables"]["stock_events"].push_back({{"id", std::to_string(i)}, {"note", std::string(600, 'x')}});
    auto before = remote, after = before;
    after["tables"]["spools"][0]["name"] = "Edited";
    after["tables"]["customers"].push_back({{"id", "customer"}, {"name", "New customer"}});
    const auto delta = changes(remote, before, after);
    REQUIRE(delta.size() == 2);
    CHECK(delta[0]["table"] == "spools");
    CHECK(delta[0]["before"]["name"] == "Original");
    CHECK(delta[0]["after"]["name"] == "Edited");
    CHECK(delta[1]["before"].is_null());
    CHECK(delta[1]["after"]["id"] == "customer");
    CHECK(delta.dump().size() < 1024);
    CHECK(remote["tables"]["spools"][0]["name"] == "Original");
}

TEST_CASE("Authority deltas preserve untouched server fields and ignore timestamp noise", "[HaInventoryTransport]")
{
    auto remote = transport_inventory(), before = remote, after = before;
    remote["tables"]["spools"][0]["color_hex"] = "#FFFFFF";
    after["tables"]["spools"][0]["name"] = "Edited";
    const auto delta = changes(remote, before, after);
    REQUIRE(delta.size() == 1);
    CHECK(delta[0]["before"]["color_hex"] == "#FFFFFF");
    CHECK(delta[0]["after"]["color_hex"] == "#FFFFFF");
    after = before;
    after["tables"]["spools"][0]["updated_at"] = "later";
    CHECK(changes(remote, before, after).empty());
}

TEST_CASE("Authority delta bytes leave room inside the server request envelope", "[HaInventoryTransport][Regression]")
{
    const auto before = transport_inventory();
    auto after = before;
    for (int i = 0; i < 300; ++i)
        after["tables"]["customers"].push_back({{"id",std::to_string(i)},{"name","Customer"},{"notes",std::string(3300,'x')}});
    CHECK_THROWS(changes(before,before,after));
    after["tables"]["customers"].erase(after["tables"]["customers"].begin()+200,after["tables"]["customers"].end());
    CHECK(changes(before,before,after).size() == 200);
}

TEST_CASE("Authority delta limits account for ASCII escaped server receipts", "[HaInventoryTransport][Regression]")
{
    const auto before = transport_inventory();
    auto after = before;
    std::string note;
    for (int i=0; i<1000; ++i) note += "\xC3\xA9";
    for (int i=0; i<200; ++i)
        after["tables"]["customers"].push_back({{"id",std::to_string(i)},{"notes",note}});
    REQUIRE(after.dump().size() < 990000);
    CHECK_THROWS(changes(before,before,after));
    after["tables"]["customers"].erase(after["tables"]["customers"].begin()+50,after["tables"]["customers"].end());
    CHECK(changes(before,before,after).size() == 50);
}

TEST_CASE("Authority deltas retain compound identities and reject ambiguous edits", "[HaInventoryTransport]")
{
    auto before = transport_inventory();
    before["tables"]["job_identifiers"].push_back({{"provider", "printer"}, {"kind", "job"}, {"value", "one"}, {"job_id", "first"}});
    auto after = before;
    after["tables"]["job_identifiers"][0]["job_id"] = "second";
    const auto delta = changes(before, before, after);
    REQUIRE(delta.size() == 1);
    CHECK(delta[0]["before"]["job_id"] == "first");
    CHECK(delta[0]["after"]["job_id"] == "second");
    after["tables"]["job_identifiers"].push_back(after["tables"]["job_identifiers"][0]);
    CHECK_THROWS(changes(before, before, after));
    after = before;
    after["tables"]["spools"].clear();
    const auto removed = changes(before, before, after);
    REQUIRE(removed.size() == 1);
    CHECK(removed[0]["after"].is_null());
    after = before;
    for (size_t i = 0; i < 1001; ++i) after["tables"]["customers"].push_back({{"id", std::to_string(i)}});
    CHECK_THROWS(changes(before, before, after));
}

TEST_CASE("Paged reads restart the whole snapshot after a conflicting revision and stop after repeated conflicts", "[HaInventoryTransport]")
{
    const auto source = transport_inventory();
    int calls = 0;
    const auto metadata = [&] { return Json{{"revision", 17 + calls++}}; };
    const auto snapshot = read_snapshot(metadata, [&](const std::string &table, size_t cursor, std::int64_t revision) {
        if (revision == 17 && table == "spools") throw RevisionChanged();
        return page(source, table, cursor, revision);
    });
    REQUIRE(snapshot.contains("native_bundle"));
    CHECK(snapshot["revision"] == 18);
    CHECK(snapshot["native_bundle"] == source);
    CHECK(calls == 2);
    calls = 0;
    CHECK_THROWS_AS(read_snapshot(metadata, [&](const std::string &, size_t, std::int64_t) -> Json {
        throw RevisionChanged();
    }), RevisionChanged);
    CHECK(calls == 3);
}

TEST_CASE("Authenticated unchanged reads renew cached material freshness", "[HaInventoryTransport][Regression]")
{
    auto initial = merge_sync(Json(), reset_reply(transport_inventory()));
    const auto now = std::time(nullptr);
    initial["captured_unix"] = now - 600;
    const Json unchanged = {{"sync_version", 1}, {"generation", "generation-one"}, {"revision", 1}, {"unchanged", true}, {"reset", false}};
    auto refreshed = merge_sync(initial, unchanged);
    CHECK(refreshed.at("captured_unix").get<std::time_t>() >= now);
    refreshed["captured_unix"] = initial["captured_unix"];
    CHECK(refreshed == initial);
    CHECK(initial["captured_unix"] == now - 600);
    auto wrong_revision = unchanged;
    wrong_revision["revision"] = 2;
    CHECK_THROWS(merge_sync(initial, wrong_revision));
}
TEST_CASE("Authenticated full and delta reads renew material observation age", "[HaInventoryTransport][Regression]")
{
    const auto now = std::time(nullptr);
    auto reply = reset_reply(transport_inventory());
    reply["snapshot"]["captured_unix"] = now - 600;
    const auto original = reply;
    const auto initial = merge_sync(Json(), reply);
    CHECK(initial.at("captured_unix").get<std::time_t>() >= now);
    CHECK(initial.at("native_bundle") == transport_inventory());
    CHECK(reply == original);
    reply["reset"] = false;
    reply["revision"] = 2;
    reply["snapshot"]["revision"] = 2;
    reply["native_delta"]["tables"] = Json::object();
    const auto updated = merge_sync(initial, reply);
    CHECK(updated.at("captured_unix").get<std::time_t>() >= now);
    CHECK(updated.at("native_bundle") == initial.at("native_bundle"));
    reply["snapshot"]["revision"] = 3;
    CHECK_THROWS(merge_sync(initial, reply));
}

TEST_CASE("Recovered print transitions use the newly read HA capabilities when server versions change", "[HaInventoryTransport][Regression]")
{
    const std::string source = "http://localhost:8123/api/quack_material_demo/materials";
    const std::string job = "22222222-2222-4222-8222-222222222222";
    const Json saved = {{"request_key", "same-receipt"}, {"job_uuid", job},
                        {"command", "dispatch_result"}, {"data", {{"outcome", "accepted"}}}};
    const Json old_ha = {{"capabilities", Json::object()}};
    const Json new_ha = {{"capabilities", {{"rest_v1_routes", true}, {"stockless_print_v1", true}}}};
    const auto legacy = provider_job_request(source, saved, old_ha);
    CHECK(legacy.url == "http://localhost:8123/api/quack_material_demo/action/provider_job");
    CHECK(legacy.body.at("job_uuid") == job);
    CHECK(legacy.body.at("command") == "dispatch_result");
    const auto modern = provider_job_request(source, saved, new_ha);
    CHECK(modern.url == "http://localhost:8123/api/quack_materials/v1/print-jobs/" + job + "/transitions/dispatch_result");
    CHECK_FALSE(modern.body.contains("job_uuid"));
    CHECK_FALSE(modern.body.contains("command"));
    CHECK(legacy.body.at("request_key") == modern.body.at("request_key"));
    CHECK(legacy.body.at("data") == modern.body.at("data"));
    CHECK(saved.at("job_uuid") == job);
}

TEST_CASE("Recovery retains unsupported stockless commands rather than sending them to an old HA", "[HaInventoryTransport][Regression]")
{
    const std::string source = "http://localhost:8123/api/quack_materials/materials";
    const Json old_ha = {{"capabilities", Json::object()}};
    const Json new_ha = {{"capabilities", {{"rest_v1_routes", true}, {"stockless_print_v1", true}}}};
    Json saved = {{"request_key", "pending-stockless"}, {"job_uuid", "22222222-2222-4222-8222-222222222222"},
                  {"command", "reserve_untracked"}, {"data", Json::object()}};
    CHECK_THROWS(provider_job_request(source, saved, old_ha));
    CHECK_NOTHROW(provider_job_request(source, saved, new_ha));
    saved["command"] = "release_untracked";
    CHECK_THROWS(provider_job_request(source, saved, old_ha));
    CHECK_NOTHROW(provider_job_request(source, saved, new_ha));
    saved["job_uuid"] = "../../unsafe";
    CHECK_THROWS(provider_job_request(source, saved, new_ha));
}

TEST_CASE("Cancelled initial HA reservation yields one idempotent discard and never changes other jobs", "[HaInventoryTransport]")
{
    using namespace Slic3r::HaEarlyReservationCancel;
    const auto row = Json{{"id","our-print"},{"idempotency_key","one-launch"},{"printer_id","P2S-sim"},
                          {"state","reserved"},{"updated_at","2026-12-10T12:00:00Z"}};
    const auto payload = Json{{"request_key","reserve"},{"revision",42},{"changes",Json::array({
        {{"table","print_jobs"},{"before",nullptr},{"after",row}},
        {{"table","allocations"},{"before",nullptr},{"after",{{"job_id","our-print"}}}}
    })}};
    CHECK(tracked_job(payload,"one-launch") == row);
    CHECK_THROWS(tracked_job(payload,"different-launch"));
    auto other = row;
    other["id"] = "unrelated-print";
    auto snapshot = Json{{"revision",43},{"native_bundle",{{"tables",{{"print_jobs",Json::array({other})}}}}}};
    CHECK(discard_delta(snapshot,row,"reserve").is_null()); // Reserve never committed.
    auto &projected = snapshot["native_bundle"]["tables"]["print_jobs"];
    projected.push_back(row); // Server committed, but response was timed out/cancelled.
    const auto inverse = discard_delta(snapshot,row,"reserve");
    CHECK(inverse.at("request_key") == "cancel:reserve");
    REQUIRE(inverse.at("changes").size() == 1);
    CHECK(inverse.at("changes").front().at("before") == row);
    CHECK(inverse.at("changes").front().at("after").at("state") == "discarded");
    CHECK(inverse == discard_delta(snapshot,row,"reserve"));
    projected.back()["state"] = "discarded";
    CHECK(discard_delta(snapshot,row,"reserve").is_null()); // Lost inverse response; verify.
    projected.back()["state"] = "printing";
    CHECK_THROWS(discard_delta(snapshot,row,"reserve")); // Never drop a real attempt or its stock.
    projected.back()["state"] = "reserved";
    projected.back()["printer_id"] = "different-printer";
    CHECK_THROWS(discard_delta(snapshot,row,"reserve"));
}

TEST_CASE("Only definitive early cancel row CAS rejection can rebuild the saved inverse", "[HaInventoryTransport]")
{
    using namespace Slic3r::HaEarlyReservationCancel;
    const auto row = Json{{"id","our-print"},{"idempotency_key","one-launch"},{"printer_id","P2S-sim"},
                          {"state","reserved"},{"updated_at","2026-12-10T12:00:00Z"}};
    auto snapshot = Json{{"revision",43},{"native_bundle",{{"tables",{{"print_jobs",Json::array({row})}}}}}};
    const auto saved = discard_delta(snapshot,row,"reserve");
    const char *row_conflict = "Selected provider row changed; refresh before editing";
    CHECK(definitive_row_conflict(409,row_conflict));
    CHECK_FALSE(definitive_row_conflict(0,row_conflict)); // Timeout or cancellable transport.
    CHECK_FALSE(definitive_row_conflict(409,"Provider request key reused"));
    CHECK_FALSE(definitive_row_conflict(409,""));
    CHECK_THROWS(refreshed_discard_delta(snapshot,row,"reserve",saved)); // No fresh authority.
    snapshot["revision"] = 44;
    auto &projected = snapshot["native_bundle"]["tables"]["print_jobs"].front();
    projected["updated_at"] = "2026-12-10T12:00:05Z";
    const auto new_body = refreshed_discard_delta(snapshot,row,"reserve",saved);
    CHECK(new_body.at("revision") == 44);
    CHECK(new_body.at("request_key") == "cancel:reserve:r44");
    CHECK(saved.at("request_key") == "cancel:reserve");
    CHECK(new_body.at("changes").front().at("before") == projected);
    CHECK(new_body == refreshed_discard_delta(snapshot,row,"reserve",saved));
    projected["state"] = "discarded";
    CHECK(refreshed_discard_delta(snapshot,row,"reserve",saved).is_null());
    projected["state"] = "printing";
    CHECK_THROWS(refreshed_discard_delta(snapshot,row,"reserve",saved));
}

#include "libslic3r/HaDispatchFailure.hpp"

TEST_CASE("HA upload evidence is restricted to known pre-start failures", "[ha][dispatch]")
{
    using Slic3r::HaDispatchFailure::report;
    const Json uncertain = {{"outcome", "uncertain"}};
    for (int code : {-4020, -2130, -4010, -2040, -3090, -2100, -3070}) {
        auto body = report(code, true, true, false);
        CHECK(body.at("outcome") == "uncertain");
        CHECK(body.at("failure").at("phase") == "before_start");
        CHECK(body.at("failure").at("code") == code);
        CHECK(report(code, true, false, false) == uncertain);
        CHECK(report(code, true, true, true) == uncertain);
    }
    for (int code : {-4030, -5010, -2060, -3130, -1, -99999})
        CHECK(report(code, true, true, false) == uncertain);
    CHECK(report(0, true, true, false).at("outcome") == "accepted");
    CHECK(report(-1, false, true, false).at("outcome") == "rejected");
}
