#include <catch2/catch_test_macros.hpp>
#include "libslic3r/Config.hpp"
#include "libslic3r/HaMaterialBinding.hpp"
#include "libslic3r/HaProjectFilamentName.hpp"
#include "libslic3r/HaLoadingRecipe.hpp"
#include "libslic3r/HaMaterialProfile.hpp"
#include "libslic3r/HaMaterialProfilePayload.hpp"
#include "libslic3r/PresetBundle.hpp"

using namespace Slic3r;
using namespace Slic3r::HaMaterialBinding;
static const std::string roll_a = "11111111-1111-4111-8111-111111111111";
static const std::string roll_b = "22222222-2222-4222-8222-222222222222";
static const std::string source = "http://homeassistant.local:8123/api/quack_material_demo/materials";
static nlohmann::json binding_snapshot()
{
    return {{"schema_version",1},{"demo_mode",true},{"printer_id","duck-poop-demo"},{"captured_unix",std::time(nullptr)},
        {"spools", {{{"uuid",roll_a},{"manufacturer","Vendor"},{"product","PLA"},{"material_type","PLA"},
            {"color","#112233"},{"material_preset","Special PLA"},{"status","active"},{"remaining_mg",10000},{"available_mg",10000}}}},
        {"slots", {{{"id","HT1"},{"spool_uuid",roll_a},{"revision",1}}}}};
}
static std::vector<LiveSlot> live_slots() { return {{"HT1","128","0",128,true,"PLA","112233FF"}}; }
static std::vector<Binding> bindings() { return {{roll_a,source,"duck-poop-demo"}}; }

TEST_CASE("Slicing uses readable HA labels without changing project identity", "[HaMaterialBinding][Regression]")
{
    PresetBundle bundle;
    const std::string base = "HA material [" + std::string(64, 'b') + "]";
    const std::string local = base + " [project filament 2]";
    const auto config = bundle.filaments.default_preset().config;
    bundle.filaments.load_preset("", base, config, false).alias = "Basic @P2S";
    bundle.filaments.load_preset("", local, config, false).alias = "Basic @P2S";
    DynamicPrintConfig project;
    auto &ids = project.option<ConfigOptionStrings>("filament_settings_id", true)->values;
    ids = {"Other", local, base};
    auto sliced = for_slicing(bundle, project);
    const std::vector<std::string> expected{"Other", "Basic @P2S", "Basic @P2S"};
    CHECK(sliced.option<ConfigOptionStrings>("filament_settings_id")->values == expected);
    CHECK(ids[1] == local);
    CHECK(ids[2] == base);
    bundle.filaments.find_preset(local)->alias = "Unsafe\nM900";
    CHECK(for_slicing(bundle, project).option<ConfigOptionStrings>("filament_settings_id")->values[1] == local);
}

TEST_CASE("An imported HA name belongs only to its bound default edit slot", "[HaMaterialBinding][Regression]")
{
    PresetBundle bundle;
    bundle.filament_presets = {PresetBundle::ORCA_DEFAULT_FILAMENT_PLACEHOLDER, "Other"};
    auto &edited = bundle.filaments.get_edited_preset();
    auto &ids = edited.config.option<ConfigOptionStrings>("filament_settings_id", true)->values;
    ids = {"Offline PLA @P2S"};
    CHECK(embedded_filament_name(bundle, 0).empty());
    HaMaterialBinding::write(bundle.project_config, bindings());
    CHECK(embedded_filament_name(bundle, 0) == ids.front());
    CHECK(embedded_filament_name(bundle, 1).empty());
    ids = {"HA material [" + std::string(64, 'b') + "]"};
    CHECK(embedded_filament_name(bundle, 0).empty());
    ids = {"Offline PLA @P2S"};
    bundle.filament_presets.front() = "Local filament";
    CHECK(embedded_filament_name(bundle, 0).empty());
}

TEST_CASE("Mounted roll decoration survives an embedded project profile", "[HaMaterialBinding]")
{
    auto b = bindings().front();
    b.profile_name = "HA material [" + std::string(64, 'b') + "](sample.3mf)";
    auto data = binding_snapshot();
    CHECK(matches_roll(b, roll_a, source, data));
    CHECK_FALSE(matches_roll(b, roll_b, source, data));
    CHECK_FALSE(matches_roll(b, roll_a, "another HA", data));
    data["printer_id"] = "another printer";
    CHECK_FALSE(matches_roll(b, roll_a, source, data));
}

TEST_CASE("Loading progress follows the exact sent slots through confirmation and finish", "[HaMaterialBinding][HaLoadingRecipe]")
{
    using Json = nlohmann::json;
    const Json sent = {{{"slot","A3"},{"spool_uuid",roll_a}}, {{"slot","B2"},{"spool_uuid",roll_b}}};
    Json reply = {{"state","active"},{"id","recipe"},{"complete",false},{"rows",{
        {{"slot","B2"},{"spool_uuid",roll_b},{"done",false},{"state","load"}},
        {{"slot","A3"},{"spool_uuid",roll_a},{"done",true},{"state","done"}}}}};
    auto read = [&] { return HaLoadingRecipe::progress(sent, "recipe", reply); };
    CHECK(read().confirmed == 1);
    CHECK(read().slots.at("A3") == "done");
    CHECK_FALSE(read().finished());
    reply["rows"][0]["done"] = true;
    reply["rows"][0]["state"] = "done";
    CHECK_THROWS(read());
    reply["complete"] = true;
    CHECK(read().confirmed == 2);
    CHECK_FALSE(read().finished());
    reply["state"] = "complete";
    CHECK(read().finished());
    reply["state"] = "cancelled";
    CHECK_FALSE(read().finished());
    CHECK_THROWS(HaLoadingRecipe::progress(sent, "other", reply));
    reply["rows"][0]["spool_uuid"] = roll_a;
    CHECK_THROWS(read());
    reply["rows"][0]["slot"] = "A3";
    CHECK_THROWS(read());
}

TEST_CASE("AMS recipes combine repeated rolls and exclude unused plate filaments", "[HaMaterialBinding][HaLoadingRecipe]")
{
    auto b = bindings();
    b.push_back({roll_b, source, "duck-poop-demo"});
    b.push_back(b.front());
    b.emplace_back();
    const auto project = HaLoadingRecipe::rows(b, source, {});
    REQUIRE(project.size() == 2);
    CHECK(project[0]["estimated_mg"].is_null());
    const auto plate = HaLoadingRecipe::rows(b, source, {{0, 330}, {2, 710}});
    REQUIRE(plate.size() == 1);
    CHECK(plate[0]["indices"] == nlohmann::json::array({0, 2}));
    CHECK(plate[0]["estimated_mg"] == 1040);
    CHECK_THROWS(HaLoadingRecipe::rows(b, source, {{3, 10}}));
    CHECK_THROWS(HaLoadingRecipe::rows(b, source, {{4, 10}}));
    CHECK_THROWS(HaLoadingRecipe::rows(b, "different", {{0, 10}}));
}

TEST_CASE("The AMS plan protects all six present rolls and proposes the first unrelated tray", "[HaMaterialBinding][HaLoadingRecipe]")
{
    using Json = nlohmann::json;
    const std::vector<std::string> slots{"A1","A2","A3","A4","B1","B2","B3","B4","HT1"};
    Json preview = Json::array();
    for (std::string own : {"A1","A2","B1","","A4","B3","B2"}) {
        Json choices = Json::array();
        for (const auto &slot : slots)
            choices.push_back({{"slot",slot},{"replace",slot != own},
                               {"label",slot + (slot == own ? u8" · passt" : u8" · ersetzen · PLA")}});
        preview.push_back({{"slot",own.empty() ? Json(nullptr) : Json(own)},{"choices",choices}});
    }
    const auto plan = HaLoadingRecipe::placements(preview);
    REQUIRE(plan.size() == 7);
    CHECK(std::count_if(plan.begin(), plan.end(), [](const auto &p){ return p.mounted; }) == 6);
    CHECK_FALSE(plan[3].mounted);
    CHECK(plan[3].choices == std::vector<size_t>{2,7,8});
    CHECK(plan[3].selected == "A3");
    preview[3]["choices"][7]["replace"] = false;
    CHECK(HaLoadingRecipe::placements(preview)[3].selected == "B4");
    preview[0]["choices"][0]["label"] = u8"A1 · einlegen";
    CHECK_FALSE(HaLoadingRecipe::placements(preview)[0].mounted);
}

TEST_CASE("Project roll bindings survive local material overrides and explicit index changes", "[HaMaterialBinding]")
{
    DynamicPrintConfig config;
    set(config,0,{roll_a,source,"duck-poop-demo"},2);
    set(config,1,{roll_b,source,"duck-poop-demo"},2);
    config.set_key_value("filament_settings_id",new ConfigOptionStrings{"Local override","Other"});
    REQUIRE(read(config,2)[0].spool_uuid == roll_a);
    resize(config,3);
    CHECK(read(config,3)[0].spool_uuid == roll_a);
    CHECK(read(config,3)[2].spool_uuid.empty());
    remap(config,{1,0,2},3);
    CHECK(read(config,3)[0].spool_uuid == roll_b);
    erase(config,0,3);
    CHECK(read(config,2)[0].spool_uuid == roll_a);
    CHECK(read(config,2)[1].spool_uuid.empty());
}

TEST_CASE("HA print preflight resolves UUID to the actual current HT slot", "[HaMaterialBinding]")
{
    const auto result = preflight(bindings(),{{0,"PLA",1200}},binding_snapshot(),source,"P2S","P2S",live_slots());
    REQUIRE(result.size()==1);
    CHECK(result[0].spool_uuid==roll_a);
    CHECK(result[0].slot=="HT1");
    CHECK(result[0].tray_id==128);
    CHECK(result[0].estimated_mg==1200);
}

TEST_CASE("HA dialog mapping keeps mounted rolls when some project rolls are not mounted", "[HaMaterialBinding][Regression]")
{
    auto bound = bindings();
    bound.push_back({roll_b, source, "duck-poop-demo"});
    bound.push_back({});
    const std::vector<Usage> usages{{0, "PLA"}, {1, "PLA"}, {2, "PLA"}};
    const auto snapshot = binding_snapshot();
    const auto live = live_slots();
    const auto result = preflight(bound, usages, snapshot, source, "P2S", "P2S", live, {}, {}, true);
    REQUIRE(result.size() == 1);
    CHECK(result.front().project_index == 0);
    CHECK(result.front().tray_id == 128);
    CHECK_THROWS(preflight(bound, usages, snapshot, source, "P2S", "P2S", live));
}

TEST_CASE("HA manual external mapping resolves each selected roll independently of the EXT occupant", "[HaMaterialBinding][Regression]")
{
    const std::string roll_c = "33333333-3333-4333-8333-333333333333";
    auto bound = bindings();
    bound.push_back({roll_b, source, "duck-poop-demo"});
    bound.push_back({roll_c, source, "duck-poop-demo"});
    auto snapshot = binding_snapshot();
    auto external = snapshot["spools"][0];
    external["uuid"] = roll_b;
    external["color"] = "#446688";
    snapshot["spools"].push_back(external);
    external["uuid"] = roll_c;
    external["color"] = "#8899AA";
    snapshot["spools"].push_back(external);
    snapshot["slots"].push_back({{"id", "EXT"}, {"spool_uuid", roll_b}, {"revision", 7}});
    auto live = live_slots();
    live.push_back({"EXT", "255", "0", 255, true, "PLA", "446688FF"});
    const std::vector<Usage> usages{{0, "PLA", 1000}, {1, "PLA", 2000}, {2, "PLA", 3000}};
    const std::set<size_t> manual{1, 2};
    CHECK_THROWS(preflight(bound, usages, snapshot, source, "P2S", "P2S", live, {}, manual));
    snapshot["manual_external_mapping"] = true;
    const auto result = preflight(bound, usages, snapshot, source, "P2S", "P2S", live, {}, manual);
    REQUIRE(result.size() == 3);
    CHECK(result[0].slot == "HT1");
    CHECK_FALSE(result[0].manual_external);
    CHECK(result[1].spool_uuid == roll_b);
    CHECK(result[2].spool_uuid == roll_c);
    CHECK(result[2].tray_id == result[1].tray_id);
    CHECK(result[2].estimated_mg == 3000);
    CHECK(result[2].revision == 7);
    CHECK(result[2].color == "#8899AA");
    CHECK(result[2].manual_external);
    CHECK_THROWS(preflight(bound, usages, snapshot, source, "P2S", "P2S", live));
    CHECK_THROWS(preflight(bound, usages, snapshot, source, "P2S", "P2S", live, {}, {0, 2}));
    CHECK_THROWS(preflight(bound, usages, snapshot, source, "P2S", "P2S", live, {}, {2}));
    snapshot["slots"][1]["spool_uuid"] = nullptr;
    live.back().present = false;
    live.back().material_type.clear();
    const auto empty_ext = preflight(bound, usages, snapshot, source, "P2S", "P2S", live, {}, manual);
    REQUIRE(empty_ext.size() == 3);
    CHECK(empty_ext[1].tray_id == 255);
    CHECK(empty_ext[2].tray_id == 255);
    snapshot["spools"][2]["available_mg"] = 2999;
    CHECK_THROWS(preflight(bound, usages, snapshot, source, "P2S", "P2S", live, {}, manual));
}

TEST_CASE("ASA plus physical rolls pass preflight with ASA slicing and ASA printer family", "[HaMaterialBinding]")
{
    auto snapshot = binding_snapshot();
    snapshot["spools"][0]["material_type"] = "ASA+";
    auto live = live_slots();
    live[0].material_type = "ASA";
    const auto result = preflight(bindings(), {{0,"ASA",1200}}, snapshot, source, "P2S", "P2S", live);
    REQUIRE(result.size() == 1);
    CHECK(result[0].spool_uuid == roll_a);
    CHECK(snapshot["spools"][0]["material_type"] == "ASA+");
    CHECK_THROWS(preflight(bindings(), {{0,"ABS",1200}}, snapshot, source, "P2S", "P2S", live));
}

TEST_CASE("Profile baselines round trip alongside legacy physical bindings", "[HaMaterialBinding]")
{
    DynamicPrintConfig config;
    const Binding baseline{roll_a, source, "duck-poop-demo", "Bambu Lab P2S|0.8|high_flow", "ASA profile", std::string(64, 'a')};
    write(config, {baseline, {roll_b, source, "duck-poop-demo"}});
    const auto restored = read(config, 2);
    CHECK(restored[0].profile_context == baseline.profile_context);
    CHECK(restored[0].profile_sha256 == baseline.profile_sha256);
    CHECK(restored[1].profile_context.empty());
    CHECK(restored[1].spool_uuid == roll_b);
    remap(config, {1, 0}, 2);
    CHECK(read(config, 2)[1].profile_name == baseline.profile_name);
}

TEST_CASE("Nozzle changes preserve unsynchronized profile choices and settings", "[HaMaterialBinding]")
{
    PresetBundle bundle;
    auto original = bundle.filaments.get_edited_preset();
    original.name = "ASA standard";
    original.config.set_key_value("filament_type", new ConfigOptionStrings{"ASA"});
    const Binding baseline{roll_a, source, "duck-poop-demo", "Bambu Lab P2S|0.4|standard", original.name,
        HaMaterialProfile::digest(HaMaterialProfile::capture(original))};
    CHECK_FALSE(preserves_override(baseline, &original));
    auto changed = original;
    changed.name = "Local ASA experiment";
    CHECK(preserves_override(baseline, &changed));
    changed = original;
    changed.config.set_key_value("filament_flow_ratio", new ConfigOptionFloats{0.91});
    CHECK(preserves_override(baseline, &changed));
    CHECK(preserves_override({roll_a, source, "duck-poop-demo"}, &original));
    CHECK(preserves_override(baseline, nullptr));
}

TEST_CASE("A managed material baseline distinguishes temporary edits from envelope metadata", "[HaMaterialBinding]")
{
    PresetBundle bundle;
    auto original = bundle.filaments.get_edited_preset();
    original.name = "Original PLA label";
    original.config.set_key_value("filament_type", new ConfigOptionStrings{"PLA"});
    const auto payload = HaMaterialProfile::capture(original);
    original.name = HaMaterialProfile::managed_name(payload);
    const Binding baseline{roll_a, source, "duck-poop-demo", "Bambu Lab P2S|0.4|standard", original.name,
        HaMaterialProfile::digest(payload)};
    CHECK_FALSE(preserves_override(baseline,&original));
    auto changed = original;
    changed.config.set_key_value("filament_flow_ratio", new ConfigOptionFloats{0.91});
    CHECK(preserves_override(baseline,&changed));
    CHECK(original.name == changed.name);
}

TEST_CASE("An unchanged HA project instance follows nozzle updates while edited settings stay local", "[HaMaterialBinding][Regression]")
{
    PresetBundle bundle;
    auto original = bundle.filaments.get_edited_preset();
    original.name = "Original PLA label";
    original.config.set_key_value("filament_type", new ConfigOptionStrings{"PLA"});
    original.config.set_key_value("filament_flow_ratio", new ConfigOptionFloats{0.98});
    const auto payload = HaMaterialProfile::capture(original);
    const auto canonical = HaMaterialProfile::managed_name(payload);
    const Binding baseline{roll_a, source, "duck-poop-demo", "Bambu Lab P2S|0.4|standard", canonical,
        HaMaterialProfile::digest(payload)};
    original.name = canonical + " [project filament 2]";
    original.is_project_embedded = true;
    original.config.set_key_value("inherits", new ConfigOptionString(bundle.filaments.default_preset().name));
    CHECK_FALSE(preserves_override(baseline, &original));
    auto changed = original;
    changed.config.set_key_value("filament_flow_ratio", new ConfigOptionFloats{0.91});
    CHECK(preserves_override(baseline, &changed));
    changed = original;
    changed.name = canonical + " [project filament 2] modified";
    CHECK(preserves_override(baseline, &changed));
}

TEST_CASE("Native printer compatibility changes preserve HA bound local overrides and truthful incompatibility", "[HaMaterialBinding][Regression]")
{
    for (const bool dirty : {false, true}) {
        PresetBundle bundle;
        auto printer_config = bundle.printers.default_preset().config;
        printer_config.set_key_value("printer_model", new ConfigOptionString("Bambu Lab P2S"));
        printer_config.set_key_value("nozzle_diameter", new ConfigOptionFloats{0.4});
        bundle.printers.load_preset("", "P2S 0.4 nozzle", printer_config, true);
        printer_config.set_key_value("nozzle_diameter", new ConfigOptionFloats{0.8});
        bundle.printers.load_preset("", "P2S 0.8 nozzle", printer_config, false);
        auto filament_config = bundle.filaments.default_preset().config;
        filament_config.set_key_value("filament_type", new ConfigOptionStrings{"ASA"});
        filament_config.set_key_value("compatible_printers", new ConfigOptionStrings{"P2S 0.8 nozzle"});
        bundle.filaments.load_preset("", "Generic ASA 0.8", filament_config, false);
        filament_config.set_key_value("compatible_printers", new ConfigOptionStrings{"P2S 0.4 nozzle"});
        bundle.filaments.load_preset("", "Local ASA experiment 0.4", filament_config, true);
        bundle.filament_presets = {"Local ASA experiment 0.4"};
        const auto baseline = HaMaterialProfile::digest(HaMaterialProfile::capture(bundle.filaments.get_edited_preset()));
        write(bundle.project_config, {{roll_a, source, "duck-poop-demo", "Bambu Lab P2S|0.4|standard",
            dirty ? "Local ASA experiment 0.4" : "Central ASA 0.4", baseline}});
        if (dirty) bundle.filaments.get_edited_preset().config.set_key_value("filament_flow_ratio", new ConfigOptionFloats{0.91});
        const auto original_config = bundle.filaments.get_edited_preset().config;
        bundle.update_compatible(PresetSelectCompatibleType::Never);
        REQUIRE(bundle.filaments.get_edited_preset().is_compatible);
        bundle.printers.select_preset_by_name("P2S 0.8 nozzle", true);
        bundle.update_compatible(PresetSelectCompatibleType::Always);
        CHECK(bundle.filament_presets[0] == "Local ASA experiment 0.4");
        CHECK(bundle.filaments.get_edited_preset().name == "Local ASA experiment 0.4");
        CHECK(bundle.filaments.get_edited_preset().config == original_config);
        CHECK_FALSE(bundle.filaments.get_edited_preset().is_compatible);
        CHECK_FALSE(bundle.filaments.find_preset("Local ASA experiment 0.4")->is_compatible);
        CHECK(bundle.filaments.find_preset("Generic ASA 0.8")->is_compatible);
        CHECK(read(bundle.project_config, 1)[0].spool_uuid == roll_a);
    }
}

TEST_CASE("Print profile checks allow compatible local ASA overrides and reject wrong nozzles and changed contexts", "[HaMaterialBinding][Regression]")
{
    PresetBundle bundle;
    auto printer = bundle.printers.get_edited_preset();
    printer.name = "P2S 0.8 nozzle";
    printer.config.set_key_value("printer_model", new ConfigOptionString("Bambu Lab P2S"));
    printer.config.set_key_value("nozzle_diameter", new ConfigOptionFloats{0.8});
    const auto active = HaMaterialContext::make("Bambu Lab P2S", 0.8, "high_flow");
    const auto prepared = HaMaterialContext::key(active);
    auto local_config = bundle.filaments.default_preset().config;
    local_config.set_key_value("filament_type", new ConfigOptionStrings{"ASA"});
    local_config.set_key_value("filament_flow_ratio", new ConfigOptionFloats{0.91});
    local_config.set_key_value("compatible_printers", new ConfigOptionStrings{"P2S 0.8 nozzle"});
    // Load a real user preset. A renamed copy of the default sentinel retains
    // is_default=true and deliberately bypasses native compatibility restrictions.
    auto &local = bundle.filaments.load_preset("", "Local ASA settings", local_config, true);
    REQUIRE_FALSE(local.is_default);
    CHECK_NOTHROW(HaMaterialSource::validate_print_profile({local, nullptr}, {printer, nullptr}, "ASA+", prepared, active));
    CHECK_THROWS(HaMaterialSource::validate_print_profile({local, nullptr}, {printer, nullptr}, "ABS", prepared, active));
    CHECK_THROWS(HaMaterialSource::validate_print_profile({local, nullptr}, {printer, nullptr}, "ASA", prepared,
        HaMaterialContext::make("Bambu Lab P2S", 0.8, "standard")));
    local.config.set_key_value("compatible_printers", new ConfigOptionStrings{"P2S 0.4 nozzle"});
    CHECK_THROWS(HaMaterialSource::validate_print_profile({local, nullptr}, {printer, nullptr}, "ASA", prepared, active));
}

TEST_CASE("HA print preflight rejects another printer or source", "[HaMaterialBinding]")
{
    CHECK_THROWS(preflight(bindings(),{{0,"PLA",1}},binding_snapshot(),source,"P2S","Other",live_slots()));
    CHECK_THROWS(preflight(bindings(),{{0,"PLA",1}},binding_snapshot(),"other source","P2S","P2S",live_slots()));
}

TEST_CASE("HA print preflight rejects stale empty changed or unmounted inventory", "[HaMaterialBinding]")
{
    auto snapshot=binding_snapshot();
    snapshot["captured_unix"]=std::time(nullptr)-600;
    CHECK_THROWS(preflight(bindings(),{{0,"PLA",1}},snapshot,source,"P2S","P2S",live_slots()));
    snapshot=binding_snapshot(); snapshot["spools"][0]["status"]="archived";
    CHECK_THROWS(preflight(bindings(),{{0,"PLA",1}},snapshot,source,"P2S","P2S",live_slots()));
    snapshot=binding_snapshot(); snapshot["slots"][0]["spool_uuid"]=nullptr;
    CHECK_THROWS(preflight(bindings(),{{0,"PLA",1}},snapshot,source,"P2S","P2S",live_slots()));
    auto slots=live_slots();slots[0].present=false;
    CHECK_THROWS(preflight(bindings(),{{0,"PLA",1}},binding_snapshot(),source,"P2S","P2S",slots));
    slots=live_slots();slots[0].material_type="PETG";
    CHECK_THROWS(preflight(bindings(),{{0,"PLA",1}},binding_snapshot(),source,"P2S","P2S",slots));
    CHECK_THROWS(preflight(bindings(),{{0,"PETG",1}},binding_snapshot(),source,"P2S","P2S",live_slots()));
}

TEST_CASE("HA preflight aggregates stock across repeated project uses of one physical roll", "[HaMaterialBinding]")
{
    auto bound=bindings();bound.push_back(bound[0]);
    CHECK_THROWS(preflight(bound,{{0,"PLA",6000},{1,"PLA",6000}},binding_snapshot(),source,"P2S","P2S",live_slots()));
    CHECK(preflight(bound,{{0,"PLA",3000},{1,"PLA",4000}},binding_snapshot(),source,"P2S","P2S",live_slots()).size()==2);
}

TEST_CASE("Preset bundle preserves roll identity through count changes and project config serialization", "[HaMaterialBinding]")
{
    PresetBundle bundle;
    bundle.filament_presets = {bundle.filaments.get_selected_preset_name()};
    set(bundle.project_config,0,{roll_a,source,"duck-poop-demo"},1);
    bundle.set_num_filaments(2,std::string("#112233"));
    REQUIRE(bundle.project_config.option<ConfigOptionStrings>(config_key)->values.size()==2);
    CHECK(read(bundle.project_config,2)[0].spool_uuid==roll_a);
    CHECK(read(bundle.project_config,2)[1].spool_uuid.empty());
    set(bundle.project_config,1,{roll_b,source,"duck-poop-demo"},2);
    bundle.update_num_filaments(0);
    CHECK(read(bundle.project_config,1)[0].spool_uuid==roll_b);
    DynamicPrintConfig restored;
    ConfigSubstitutionContext substitutions{ForwardCompatibilitySubstitutionRule::Disable};
    REQUIRE_NOTHROW(restored.set_deserialize(config_key,bundle.project_config.option(config_key)->serialize(),substitutions));
    CHECK(read(restored,1)[0].spool_uuid==roll_b);
}




TEST_CASE("Final HA preflight credits only its own still-reserved allocation", "[HaMaterialBinding]")
{
    auto snapshot=binding_snapshot();
    snapshot["spools"][0]["available_mg"]=1000;
    snapshot["jobs"]=nlohmann::json::array({{{"uuid",roll_b},{"state","reserved"},{"settlement",nullptr},
        {"allocations",nlohmann::json::array({{{"spool_uuid",roll_a},{"weight_mg",9000}}})}}});
    CHECK_THROWS(preflight(bindings(),{{0,"PLA",9000}},snapshot,source,"P2S","P2S",live_slots()));
    CHECK(preflight(bindings(),{{0,"PLA",9000}},snapshot,source,"P2S","P2S",live_slots(),roll_b).size()==1);
    snapshot["jobs"][0]["settlement"]={{"outcome","completed"}};
    CHECK_THROWS(preflight(bindings(),{{0,"PLA",9000}},snapshot,source,"P2S","P2S",live_slots(),roll_b));
}

TEST_CASE("HA preflight maps the assigned roll despite the printer color approximation", "[HaMaterialBinding][Regression]")
{
    auto snapshot = binding_snapshot();
    snapshot["spools"][0]["color"] = "#FFFFFF";
    snapshot["slots"][0]["id"] = "A1";
    const auto before = snapshot;
    const std::vector<LiveSlot> slots {{"A1","0","0",0,true,"PLA","C1C1C1FF"}};

    const auto result = preflight(bindings(),{{0,"PLA",1200}},snapshot,source,"P2S","P2S",slots);

    REQUIRE(result.size() == 1);
    CHECK(result[0].spool_uuid == roll_a);
    CHECK(result[0].slot == "A1");
    CHECK(result[0].tray_id == 0);
    CHECK(result[0].estimated_mg == 1200);
    CHECK(result[0].color == "#FFFFFF");
    CHECK(snapshot == before);
}

TEST_CASE("Paged authoritative jobs authorize only their own reservation without history size limits", "[HaMaterialBinding][Regression]")
{
    auto snapshot = binding_snapshot();
    snapshot["spools"][0]["available_mg"] = 1000;
    snapshot["native_bundle"] = {{"schema_version",8},{"tables", {
        {"print_jobs", nlohmann::json::array({{{"id",roll_b},{"state","reserved"},{"printer_id","P2S"}}})},
        {"allocations", nlohmann::json::array({{{"job_id",roll_b},{"spool_id",roll_a},{"estimated_weight_mg",9000}}})},
        {"stock_events",nlohmann::json::array({{{"note",std::string(1100000,'x')}}})}}}};
    REQUIRE(preflight(bindings(),{{0,"PLA",9000}},snapshot,source,"P2S","P2S",live_slots(),roll_b).size() == 1);
    CHECK_THROWS(preflight(bindings(),{{0,"PLA",9000}},snapshot,source,"P2S","P2S",live_slots(),roll_a));
    snapshot["native_bundle"]["tables"]["print_jobs"][0]["state"] = "printing";
    CHECK_THROWS(preflight(bindings(),{{0,"PLA",9000}},snapshot,source,"P2S","P2S",live_slots(),roll_b));
    snapshot["native_bundle"]["tables"]["print_jobs"][0]["state"] = "reserved";
    snapshot["native_bundle"]["tables"]["print_jobs"][0]["printer_id"] = "another printer";
    CHECK_THROWS(preflight(bindings(),{{0,"PLA",9000}},snapshot,source,"P2S","P2S",live_slots(),roll_b));
    snapshot["native_bundle"]["tables"]["print_jobs"][0]["printer_id"] = "P2S";
    snapshot["native_bundle"]["tables"]["allocations"][0]["estimated_weight_mg"] = 200;
    CHECK_THROWS(preflight(bindings(),{{0,"PLA",9000}},snapshot,source,"P2S","P2S",live_slots(),roll_b));
}

TEST_CASE("Printer color tolerance retains HA identity and material safety checks", "[HaMaterialBinding][Regression]")
{
    auto slots = live_slots();
    slots[0].color = "C1C1C1FF";
    CHECK_NOTHROW(preflight(bindings(),{{0,"PLA",1}},binding_snapshot(),source,"P2S","P2S",slots));

    slots[0].material_type = "PETG";
    CHECK_THROWS(preflight(bindings(),{{0,"PLA",1}},binding_snapshot(),source,"P2S","P2S",slots));
    slots[0].material_type = "PLA";
    CHECK_THROWS(preflight(bindings(),{{0,"PETG",1}},binding_snapshot(),source,"P2S","P2S",slots));
    CHECK_THROWS(preflight(bindings(),{{0,"PLA",1}},binding_snapshot(),source,"P2S","Other",slots));
    CHECK_THROWS(preflight(bindings(),{{0,"PLA",1}},binding_snapshot(),"other source","P2S","P2S",slots));
    slots[0].present = false;
    CHECK_THROWS(preflight(bindings(),{{0,"PLA",1}},binding_snapshot(),source,"P2S","P2S",slots));
    slots[0].present = true;
    auto snapshot = binding_snapshot();
    snapshot["slots"][0]["spool_uuid"] = nullptr;
    CHECK_THROWS(preflight(bindings(),{{0,"PLA",1}},snapshot,source,"P2S","P2S",slots));
    snapshot = binding_snapshot(); snapshot["spools"][0]["status"] = "archived";
    CHECK_THROWS(preflight(bindings(),{{0,"PLA",1}},snapshot,source,"P2S","P2S",slots));
    snapshot = binding_snapshot(); snapshot["spools"][0]["remaining_mg"] = 0;
    CHECK_THROWS(preflight(bindings(),{{0,"PLA",1}},snapshot,source,"P2S","P2S",slots));
    snapshot = binding_snapshot(); snapshot["captured_unix"] = std::time(nullptr) - 600;
    CHECK_THROWS(preflight(bindings(),{{0,"PLA",1}},snapshot,source,"P2S","P2S",slots));
}

TEST_CASE("HA preflight rejects malformed saved identity", "[HaMaterialBinding]")
{
    DynamicPrintConfig config;
    config.set_key_value(config_key,new ConfigOptionStrings{"{invalid"});
    CHECK_THROWS(read(config,1));
    CHECK_THROWS(set(config,0,{"fake",source,"duck-poop-demo"},1));
}

TEST_CASE("Existing HA bindings retain verified display names from an expired offline roster", "[HaMaterialBinding][Regression]")
{
    const auto payload = HaMaterialProfile::seal({{"schema_version", 1}, {"name", "Offline PLA nozzle profile"},
        {"material_type", "PLA"}, {"dependencies", {{"inherits", ""}, {"filament_id", ""}, {"vendor", ""}}},
        {"settings", {{"filament_type", "PLA"}, {"filament_flow_ratio", "1.03"}}}});
    const auto summary = HaMaterialProfile::profile_summary(payload);
    const auto name = HaMaterialProfile::managed_name(payload);
    const std::string context = "Bambu Lab P2S|0.4|high_flow";
    const Binding binding{roll_a, source, "printer", context, name, HaMaterialProfile::digest(payload)};
    const nlohmann::json snapshot{{"printer_id", "printer"}, {"provider_printer_id", "device"}, {"captured_unix", 1},
        {"spools", {{{"uuid", roll_a}, {"material_profile_variants", {{context, summary}}}}}}};
    auto lookup = [&](const nlohmann::json &requested) { return requested == summary ? payload : nlohmann::json(); };
    CHECK(cached_display_name(binding, name, source, "device", snapshot, lookup) == "Offline PLA nozzle profile");
    CHECK(cached_display_name(binding, name + " [project filament 1]", source, "device", snapshot, lookup) == "Offline PLA nozzle profile");
    CHECK(cached_display_name(binding, name, "other-source", "device", snapshot, lookup).empty());
    CHECK(cached_display_name(binding, name, source, "other-device", snapshot, lookup).empty());
    auto other = binding;
    other.spool_uuid = roll_b;
    CHECK(cached_display_name(other, name, source, "device", snapshot, lookup).empty());
    other = binding;
    other.profile_context = "Bambu Lab P2S|0.6|standard";
    CHECK(cached_display_name(other, name, source, "device", snapshot, lookup).empty());
    auto matching_base = snapshot;
    matching_base["spools"][0]["material_profile"] = summary;
    CHECK(cached_display_name(other, name, source, "device", matching_base, lookup).empty());
    matching_base["spools"][0].erase("material_profile_variants");
    CHECK(cached_display_name(binding, name, source, "device", matching_base, lookup).empty());
    CHECK(cached_display_name(binding, name, source, "device", snapshot,
        [](const nlohmann::json &) { return nlohmann::json(); }).empty());
    auto changed = payload;
    changed["settings"]["filament_flow_ratio"] = "1.07";
    changed = HaMaterialProfile::seal(changed);
    CHECK(cached_display_name(binding, name, source, "device", snapshot,
        [&](const nlohmann::json &) { return changed; }).empty());
    CHECK(snapshot.at("captured_unix") == 1);
}

TEST_CASE("Broadcast nozzle variants follow their verified HA baseline while real edits remain local", "[HaMaterialBinding][Regression]")
{
    PresetBundle bundle;
    auto original = bundle.filaments.get_edited_preset();
    original.config.set_key_value("filament_extruder_variant", new ConfigOptionStrings{
        "Direct Drive Standard", "Direct Drive High Flow"});
    original.config.set_key_value("filament_flow_ratio", new ConfigOptionFloats{1.02});
    original.config.set_key_value("pressure_advance", new ConfigOptionFloats{0.02});
    original.config.set_key_value("filament_retraction_length", new ConfigOptionFloatsNullable{ConfigOptionFloatsNullable::nil_value()});
    const auto payload = HaMaterialProfile::capture(original);
    original.name = HaMaterialProfile::managed_name(payload);
    const Binding binding{roll_a, source, "duck-poop-demo", "Bambu Lab P2S|0.4|high_flow", original.name,
        HaMaterialProfile::digest(payload)};
    auto expanded = original;
    expanded.config.set_key_value("filament_flow_ratio", new ConfigOptionFloats{1.02, 1.02});
    expanded.config.set_key_value("pressure_advance", new ConfigOptionFloats{0.02, 0.02});
    expanded.config.set_key_value("filament_retraction_length", new ConfigOptionFloatsNullable{
        ConfigOptionFloatsNullable::nil_value(), ConfigOptionFloatsNullable::nil_value()});
    CHECK_FALSE(preserves_override(binding, &expanded, &original));

    auto edited = expanded;
    edited.config.set_key_value("filament_flow_ratio", new ConfigOptionFloats{1.02, 0.98});
    CHECK(preserves_override(binding, &edited, &original));
    edited = expanded;
    edited.config.set_key_value("filament_extruder_variant", new ConfigOptionStrings{
        "Direct Drive High Flow", "Direct Drive Standard"});
    CHECK(preserves_override(binding, &edited, &original));
    edited = expanded;
    edited.config.set_key_value("filament_retraction_length", new ConfigOptionFloatsNullable{
        ConfigOptionFloatsNullable::nil_value(), 0.0});
    CHECK(preserves_override(binding, &edited, &original));
    auto invalid_baseline = original;
    invalid_baseline.config.set_key_value("pressure_advance", new ConfigOptionFloats{0.03});
    CHECK(preserves_override(binding, &expanded, &invalid_baseline));
}

TEST_CASE("Native preset switching treats verified HA broadcasts as unchanged and preserves real edits", "[HaMaterialBinding][Regression]")
{
    PresetBundle bundle;
    auto original = bundle.filaments.get_edited_preset();
    original.config.set_key_value("filament_extruder_variant", new ConfigOptionStrings{
        "Direct Drive Standard", "Direct Drive High Flow"});
    original.config.set_key_value("filament_flow_ratio", new ConfigOptionFloats{1.02});
    original.name = HaMaterialProfile::managed_name(HaMaterialProfile::capture(original));
    auto expanded = original;
    expanded.config.set_key_value("filament_flow_ratio", new ConfigOptionFloats{1.02, 1.02});
    CHECK_FALSE(PresetCollection::is_dirty(&expanded, &original));
    CHECK(PresetCollection::dirty_options(&expanded, &original, true).empty());
    expanded.config.set_key_value("filament_flow_ratio", new ConfigOptionFloats{1.02, 0.98});
    CHECK(PresetCollection::is_dirty(&expanded, &original));
    CHECK_FALSE(PresetCollection::dirty_options(&expanded, &original, true).empty());

    auto unverified = original;
    unverified.config.set_key_value("filament_flow_ratio", new ConfigOptionFloats{0.98});
    expanded = unverified;
    expanded.config.set_key_value("filament_flow_ratio", new ConfigOptionFloats{0.98, 0.98});
    CHECK(PresetCollection::is_dirty(&expanded, &unverified));
}

TEST_CASE("HA stock confirmation is scoped to the physical rest roll", "[HaMaterialBinding]")
{
    const auto snapshot = binding_snapshot();
    const std::vector<Usage> uses{{0,"PLA",11000}};
    const auto run = [&](const std::string &approved, const auto &state, const auto &slots) {
        return preflight(bindings(), uses, state, source, "P2S", "P2S", slots, {}, {}, false, approved);
    };
    CHECK_THROWS_AS(run({}, snapshot, live_slots()), Slic3r::HaStockOverride::Shortage);
    CHECK_THROWS(run(roll_b, snapshot, live_slots()));
    const auto resolved = run(roll_a, snapshot, live_slots());
    REQUIRE(resolved.size() == 1);
    CHECK(resolved[0].spool_uuid == roll_a);
    CHECK(resolved[0].estimated_mg == 11000);
    CHECK(resolved[0].tray_id == 128);

    auto changed = snapshot;
    changed["spools"][0]["available_mg"] = 9000;
    CHECK_THROWS(run(roll_a, changed, live_slots()));
    changed = snapshot;
    changed["spools"][0]["status"] = "archived";
    CHECK_THROWS(run(roll_a, changed, live_slots()));
    auto missing = live_slots();
    missing[0].present = false;
    CHECK_THROWS(run(roll_a, snapshot, missing));
}

TEST_CASE("Second AMS keeps its physical address and roll distinct", "[HaMaterialBinding][SecondAMS]")
{
    using HaMaterialSource::slot_from_ams_address;
    CHECK(slot_from_ams_address(0, 0) == "A1");
    CHECK(slot_from_ams_address(1, 0) == "B1");
    CHECK(slot_from_ams_address(1, 1) == "B2");
    CHECK(slot_from_ams_address(1, 3) == "B4");
    CHECK(slot_from_ams_address(2, 0) == "C1");
    CHECK(slot_from_ams_address(3, 3) == "D4");
    CHECK(slot_from_ams_address(128, 0) == "HT1");
    CHECK(slot_from_ams_address(131, 0) == "HT4");
    CHECK(slot_from_ams_address(1, 4).empty());
    CHECK(slot_from_ams_address(128, 1).empty());
    CHECK(slot_from_ams_address(4, 0).empty());
    auto snapshot = binding_snapshot();
    auto second = snapshot["spools"][0];
    second["uuid"] = roll_b;
    snapshot["spools"].push_back(second);
    snapshot["slots"] = {{{"id","B2"},{"spool_uuid",roll_b},{"revision",9}},
                         {{"id","B1"},{"spool_uuid",nullptr},{"revision",7}},
                         {{"id","A1"},{"spool_uuid",roll_a},{"revision",3}},
                         {{"id","HT1"},{"spool_uuid",nullptr},{"revision",5}},
                         {{"id","EXT"},{"spool_uuid",nullptr},{"revision",4}}};
    const std::vector<LiveSlot> live{{"B2","1","1",5,true,"PLA","112233FF"},
                                      {"B1","1","0",4,false,"",""},
                                      {"A1","0","0",0,true,"PLA","112233FF"},
                                      {"HT1","128","0",128,false,"",""},
                                      {"EXT","255","0",255,false,"",""}};
    const auto parsed = HaMaterialSource::parse_snapshot(snapshot, "duck-poop-demo");
    REQUIRE(parsed.size() == 5);
    CHECK(parsed[0].slot == "A1");
    CHECK(parsed[1].slot == "B1");
    CHECK(parsed[1].spool_uuid.empty());
    CHECK(parsed[2].slot == "B2");
    const auto result = preflight({{roll_b,source,"duck-poop-demo"}},
        {{0,"PLA",1200}},snapshot,source,"P2S","P2S",live);
    REQUIRE(result.size() == 1);
    CHECK(result[0].spool_uuid == roll_b);
    CHECK(result[0].slot == "B2");
    CHECK(result[0].ams_id == "1");
    CHECK(result[0].slot_id == "1");
    CHECK(result[0].tray_id == 5);
    CHECK(result[0].revision == 9);
    auto missing = live;
    missing.erase(missing.begin());
    CHECK_THROWS(preflight({{roll_b,source,"duck-poop-demo"}},
        {{0,"PLA",1200}},snapshot,source,"P2S","P2S",missing));
}
