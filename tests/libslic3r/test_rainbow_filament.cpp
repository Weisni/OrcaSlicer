#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include "libslic3r/Config.hpp"
#include "libslic3r/RainbowFilament.hpp"
#include "libslic3r/PresetBundle.hpp"
#include <string>
#include <vector>

using namespace Slic3r;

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
