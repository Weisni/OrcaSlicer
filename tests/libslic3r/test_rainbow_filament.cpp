#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include "libslic3r/Config.hpp"
#include "libslic3r/RainbowFilament.hpp"
#include "libslic3r/HaRainbowFilament.hpp"
#include "libslic3r/PresetBundle.hpp"
#include <string>
#include <vector>

using namespace Slic3r;

TEST_CASE("HA roll changes preserve local rainbow settings and clear stale roll previews", "[RainbowFilament][HaMaterialSource]")
{
    const std::string id_a = "1d1aa340-8c40-42a1-832f-87a6a7dcf94f";
    const std::string id_b = "1d1aa340-8c40-42a1-832f-87a6a7dcf940";
    const std::string millimeters = R"({"colors":["#FF0000","#0000FF"],"grams":false,"spacing":5000.0})";
    const std::string grams = R"({"colors":["#0000FF","#FF0000"],"grams":true,"spacing":2.5})";
    const std::string assigned = HaRainbowFilament::apply_roll("", millimeters, id_a, false, false);
    REQUIRE(load_rainbow_filament_preview(assigned));
    CHECK(load_rainbow_filament_preview(assigned)->spacing == 5000.0);
    CHECK(HaRainbowFilament::apply_roll(assigned, std::nullopt, id_a, true, false) == assigned);
    CHECK(HaRainbowFilament::apply_roll(assigned, std::nullopt, id_b, false, false).empty());
    CHECK(HaRainbowFilament::apply_roll(assigned, std::string(), id_a, true, false).empty());
    CHECK(HaRainbowFilament::apply_roll(millimeters, std::string(), id_b, false, false) == millimeters);
    CHECK(HaRainbowFilament::apply_roll(millimeters, grams, id_a, true, false) == millimeters);
    const auto restored = load_rainbow_filament_preview(HaRainbowFilament::apply_roll(millimeters, grams, id_a, true, true));
    REQUIRE(restored);
    CHECK(restored->in_grams);
    CHECK(restored->colors.front() == "#0000FF");
    CHECK(HaRainbowFilament::edit_in_project(assigned, millimeters, true) == assigned);
    const auto disabled = HaRainbowFilament::edit_in_project(assigned, "", true);
    CHECK_FALSE(load_rainbow_filament_preview(disabled));
    CHECK(HaRainbowFilament::apply_roll(disabled, millimeters, id_a, true, false) == disabled);
    CHECK(HaRainbowFilament::apply_roll(disabled, millimeters, id_a, true, true) == assigned);
    CHECK(HaRainbowFilament::apply_roll(disabled, std::nullopt, id_b, false, false).empty());
}

TEST_CASE("Rainbow filaments interpolate and repeat along the used filament", "[RainbowFilament]")
{
    const RainbowFilamentColor red{255, 0, 0};
    const RainbowFilamentColor green{0, 255, 0};
    const RainbowFilamentColor blue{0, 0, 255};
    const std::vector<RainbowFilamentColor> colors{red, green, blue};

    CHECK(rainbow_filament_color(colors, 100, 0) == red);
    CHECK(rainbow_filament_color(colors, 100, 50) == (RainbowFilamentColor{128, 128, 0}));
    CHECK(rainbow_filament_color(colors, 100, 100) == green);
    CHECK(rainbow_filament_color(colors, 100, 250) == (RainbowFilamentColor{128, 0, 128}));
    CHECK(rainbow_filament_color(colors, 100, 300) == red);
    CHECK_FALSE(rainbow_filament_color(colors, 0, 10).has_value());
    CHECK_FALSE(rainbow_filament_color({red}, 100, 10).has_value());
}

TEST_CASE("Rainbow filament spacing in grams uses filament diameter and density", "[RainbowFilament]")
{
    using Catch::Matchers::WithinAbs;
    CHECK_THAT(rainbow_filament_interval_mm(1, true, 1.75, 1.24), WithinAbs(335.28, 0.01));
    CHECK_THAT(rainbow_filament_interval_mm(100, false, 0, 0), WithinAbs(100, 1e-8));
    CHECK_THAT(rainbow_filament_interval_mm(1, true, 1.75, 0), WithinAbs(0, 1e-8));
}

TEST_CASE("Rainbow filament use excludes retraction and recovery", "[RainbowFilament]")
{
    using Catch::Matchers::WithinAbs;
    RainbowFilamentFeed feed;
    CHECK_THAT(feed.advance(5), WithinAbs(5, 1e-8));
    CHECK_THAT(feed.advance(-2), WithinAbs(0, 1e-8));
    CHECK_THAT(feed.advance(1), WithinAbs(0, 1e-8));
    CHECK_THAT(feed.advance(2), WithinAbs(1, 1e-8));
    CHECK_THAT(feed.consumed(), WithinAbs(6, 1e-8));
}

TEST_CASE("Rainbow settings follow the physical filament slot and survive project serialization", "[RainbowFilament]")
{
    const std::string settings = R"({"colors":["#FF0000","#0000FF"],"grams":true,"spacing":2.5})";
    constexpr char key[] = "quack_rainbow_filament_preview";
    PresetBundle bundle;
    bundle.filament_presets = {bundle.filaments.get_selected_preset_name()};
    bundle.set_num_filaments(2, std::string("#112233"));
    auto& previews = bundle.project_config.option<ConfigOptionStrings>(key)->values;
    REQUIRE(previews.size() == 2);
    CHECK(previews[0].empty());
    previews[1] = settings;

    bundle.update_num_filaments(0);
    REQUIRE(previews.size() == 1);
    CHECK(previews.front() == settings);

    const DynamicPrintConfig config = bundle.full_config();
    const auto* saved = config.option<ConfigOptionStrings>(key);
    REQUIRE(saved != nullptr);
    DynamicPrintConfig restored;
    ConfigSubstitutionContext substitutions{ForwardCompatibilitySubstitutionRule::Disable};
    REQUIRE_NOTHROW(restored.set_deserialize(key, saved->serialize(), substitutions));
    CHECK(restored.option<ConfigOptionStrings>(key)->values == previews);
}
