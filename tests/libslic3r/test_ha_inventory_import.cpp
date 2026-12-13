#include <catch2/catch_test_macros.hpp>
#include <sqlite3.h>
#include <filesystem>
#include <chrono>
#include "libslic3r/FilamentInventory.hpp"
#include "nlohmann/json.hpp"

using namespace Slic3r::FilamentInventory;
using Json = nlohmann::json;

TEST_CASE("Authoritative imports write only changed rows and roll back invalid graphs", "[HaInventoryImport]")
{
    const auto path = std::filesystem::temp_directory_path() / ("ha-incremental-import-" +
        std::to_string(std::chrono::high_resolution_clock::now().time_since_epoch().count()) + ".sqlite3");
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::error_code error; std::filesystem::remove(path,error); } } cleanup{path};
    Store store(path.string());
    SpoolInput input;
    input.name = "Initial"; input.manufacturer = "Test"; input.material_type = "PLA"; input.color_hex = "#123456";
    input.nominal_capacity_mg = 1000000; input.initial_weight_mg = 1000000;
    store.create_spool(input);
    const auto initial = Json::parse(store.export_ha_demo_bundle());
    sqlite3 *raw = nullptr;
    REQUIRE(sqlite3_open(path.string().c_str(), &raw) == SQLITE_OK);
    struct Close { sqlite3 *db; ~Close() { sqlite3_close(db); } } close{raw};
    REQUIRE(sqlite3_exec(raw,"CREATE TABLE mutation_audit(kind TEXT);"
        "CREATE TRIGGER audit_spool_update AFTER UPDATE ON spools BEGIN INSERT INTO mutation_audit VALUES ('update'); END;"
        "CREATE TRIGGER audit_spool_delete AFTER DELETE ON spools BEGIN INSERT INTO mutation_audit VALUES ('delete'); END;"
        "CREATE TRIGGER audit_stock_insert AFTER INSERT ON stock_events BEGIN INSERT INTO mutation_audit VALUES ('stock'); END;",
        nullptr,nullptr,nullptr) == SQLITE_OK);
    const auto ack = [](const Json &before) { return Json{{"explicit_sync",true},{"endpoint","test"},{"revision",1},{"_expected_local",before}}.dump(); };
    auto updated = initial; updated["tables"]["spools"][0]["name"] = "Changed";
    REQUIRE_NOTHROW(store.import_authoritative_ha_bundle(updated.dump(),ack(initial)));
    REQUIRE_NOTHROW(store.import_authoritative_ha_bundle(updated.dump(),ack(updated)));
    sqlite3_stmt *query = nullptr;
    REQUIRE(sqlite3_prepare_v2(raw,"SELECT kind,COUNT(*) FROM mutation_audit GROUP BY kind",-1,&query,nullptr) == SQLITE_OK);
    REQUIRE(sqlite3_step(query) == SQLITE_ROW);
    CHECK(std::string(reinterpret_cast<const char *>(sqlite3_column_text(query,0))) == "update");
    CHECK(sqlite3_column_int(query,1) == 1);
    CHECK(sqlite3_step(query) == SQLITE_DONE);
    sqlite3_finalize(query);
    auto invalid = updated; invalid["tables"]["spools"].clear();
    CHECK_THROWS(store.import_authoritative_ha_bundle(invalid.dump(),ack(updated)));
    CHECK(Json::parse(store.export_ha_demo_bundle()) == updated);
    auto duplicate = updated; duplicate["tables"]["spools"].push_back(duplicate["tables"]["spools"][0]);
    CHECK_THROWS(store.import_authoritative_ha_bundle(duplicate.dump(),ack(updated)));
    CHECK(Json::parse(store.export_ha_demo_bundle()) == updated);
    CHECK_THROWS(store.import_authoritative_ha_bundle(initial.dump(),ack(initial)));
    auto malformed = updated; malformed["tables"]["spools"][0]["name"] = std::string("bad\0name",8);
    CHECK_THROWS(store.import_authoritative_ha_bundle(malformed.dump(),ack(updated)));
    CHECK(Json::parse(store.export_ha_demo_bundle()) == updated);
    auto removed = updated; removed["tables"]["stock_events"].clear(); removed["tables"]["spools"].clear();
    CHECK_THROWS(store.import_authoritative_ha_bundle(removed.dump(),ack(updated)));
    CHECK(Json::parse(store.export_ha_demo_bundle()) == updated);
    removed["tables"]["spool_identifiers"].clear();
    REQUIRE_NOTHROW(store.import_authoritative_ha_bundle(removed.dump(),ack(updated)));
    CHECK(Json::parse(store.export_ha_demo_bundle()) == removed);
}

TEST_CASE("Authoritative imports preserve unknown allocation actuals omitted by HA", "[HaInventoryImport][Regression]")
{
    const auto path = std::filesystem::temp_directory_path() / ("ha-null-actuals-" +
        std::to_string(std::chrono::high_resolution_clock::now().time_since_epoch().count()) + ".sqlite3");
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::error_code error; std::filesystem::remove(path,error); } } cleanup{path};
    Store store(path.string());
    SpoolInput spool;
    spool.name = "Test roll"; spool.manufacturer = "Test"; spool.material_type = "PLA";
    spool.color_hex = "#123456"; spool.nominal_capacity_mg = 1000000; spool.initial_weight_mg = 1000000;
    const auto roll = store.create_spool(spool);
    PrintJobInput job; job.idempotency_key = "unknown-actuals"; job.job_name = "Test job";
    store.reserve_job(job, {{roll.id, 0, 5000}});
    const auto initial = Json::parse(store.export_ha_demo_bundle());
    const auto ack = [](const Json &before) { return Json{{"explicit_sync",true},{"revision",1},{"_expected_local",before}}.dump(); };
    auto omitted = initial;
    omitted["tables"]["allocations"][0].erase("actual_weight_mg");
    omitted["tables"]["allocations"][0].erase("actual_material_cost_micros");
    REQUIRE_NOTHROW(store.import_authoritative_ha_bundle(omitted.dump(),ack(initial)));
    CHECK(Json::parse(store.export_ha_demo_bundle()) == initial);
    auto measured = initial;
    measured["tables"]["allocations"][0]["actual_weight_mg"] = 4000;
    measured["tables"]["allocations"][0]["actual_material_cost_micros"] = 80000;
    REQUIRE_NOTHROW(store.import_authoritative_ha_bundle(measured.dump(),ack(initial)));
    REQUIRE_NOTHROW(store.import_authoritative_ha_bundle(omitted.dump(),ack(measured)));
    CHECK(Json::parse(store.export_ha_demo_bundle()) == initial);
    auto incomplete = omitted;
    incomplete["tables"]["allocations"][0].erase("estimated_weight_mg");
    CHECK_THROWS(store.import_authoritative_ha_bundle(incomplete.dump(),ack(initial)));
    CHECK(Json::parse(store.export_ha_demo_bundle()) == initial);
}

TEST_CASE("Authoritative HA import retains an existing reservation after a smaller weighing", "[HaInventoryImport][Regression]")
{
    const auto path = std::filesystem::temp_directory_path() / ("ha-stock-shortfall-" +
        std::to_string(std::chrono::high_resolution_clock::now().time_since_epoch().count()) + ".sqlite3");
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::error_code error; std::filesystem::remove(path, error); } } cleanup{path};
    Store store(path.string());
    SpoolInput input;
    input.name = "Measured roll"; input.manufacturer = "Test"; input.material_type = "PLA";
    input.color_hex = "#123456"; input.nominal_capacity_mg = 1000000; input.initial_weight_mg = 22000;
    const auto roll = store.create_spool(input);
    PrintJobInput job;
    job.idempotency_key = "original"; job.job_name = "Original";
    store.reserve_job(job, {{roll.id, 0, 20000}});
    const auto original = Json::parse(store.export_ha_demo_bundle());
    auto shortfall = original;
    auto adjustment = original["tables"]["stock_events"][0];
    adjustment["id"] = "799bf64d-15fc-4ed0-95c9-b7ee1a0e6312";
    adjustment["operation_key"] = "ha-fixture-weighing";
    adjustment["event_type"] = "set_remaining";
    adjustment["delta_mg"] = -10000;
    adjustment["balance_after_mg"] = 12000;
    shortfall["tables"]["stock_events"].push_back(adjustment);
    const auto ack = [&original](const char *generation) {
        return Json{{"explicit_sync", true}, {"revision", 2}, {"generation", generation},
                    {"_expected_local", original}}.dump();
    };

    SECTION("HA mirror retains authoritative facts and still rejects new allocation")
    {
        REQUIRE_NOTHROW(store.import_authoritative_ha_bundle(shortfall.dump(), ack("fixture")));
        CHECK(Json::parse(store.export_ha_demo_bundle()) == shortfall);
        const auto weighed = store.get_spool(roll.id);
        CHECK(weighed.current_weight_mg == 12000);
        CHECK(weighed.reserved_weight_mg == 20000);
        CHECK(weighed.available_weight_mg == 0);
        PrintJobInput additional;
        additional.idempotency_key = "second"; additional.job_name = "Additional";
        CHECK_THROWS_AS(store.reserve_job(additional, {{roll.id, 0, 1}}), Error);
        CHECK(Json::parse(store.export_ha_demo_bundle()) == shortfall);
    }
    SECTION("A completed job retains its signed HA balance and later inventory adjustment")
    {
        shortfall["tables"]["print_jobs"][0]["state"] = "completed";
        auto consumed = adjustment;
        consumed["id"] = "4feec035-b17a-4f33-a753-685cbec310ea";
        consumed["operation_key"] = "ha-fixture-consumption";
        consumed["event_type"] = "consumption";
        consumed["job_id"] = shortfall["tables"]["print_jobs"][0]["id"];
        auto &allocation = shortfall["tables"]["allocations"][0];
        consumed["allocation_id"] = allocation["id"];
        allocation["actual_weight_mg"] = 20000;
        allocation["actual_material_cost_micros"] = 400000;
        consumed["delta_mg"] = -20000;
        consumed["balance_after_mg"] = -8000;
        shortfall["tables"]["stock_events"].push_back(consumed);
        REQUIRE_NOTHROW(store.import_authoritative_ha_bundle(shortfall.dump(), ack("fixture")));
        const auto booked = store.get_spool(roll.id);
        CHECK(booked.current_weight_mg == -8000);
        CHECK(booked.reserved_weight_mg == 0);
        CHECK(booked.available_weight_mg == 0);

        auto confirmed = shortfall;
        adjustment["id"] = "b9de80e1-9c19-48ed-a468-d7586cfd5eb8";
        adjustment["operation_key"] = "ha-fixture-inventory-confirmation";
        adjustment["delta_mg"] = 8000;
        adjustment["balance_after_mg"] = 0;
        confirmed["tables"]["stock_events"].push_back(adjustment);
        const auto next = Json{{"explicit_sync", true}, {"revision", 3}, {"_expected_local", shortfall}}.dump();
        REQUIRE_NOTHROW(store.import_authoritative_ha_bundle(confirmed.dump(), next));
        CHECK(store.get_spool(roll.id).current_weight_mg == 0);
        CHECK(Json::parse(store.export_ha_demo_bundle()) == confirmed);
    }
    SECTION("Ordinary import still validates inventory and rolls back")
    {
        CHECK_THROWS_AS(store.import_ha_demo_bundle(shortfall.dump()), Error);
        CHECK(Json::parse(store.export_ha_demo_bundle()) == original);
    }
}
