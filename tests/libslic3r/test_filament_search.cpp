#include <catch2/catch_test_macros.hpp>
#include "libslic3r/FilamentSearch.hpp"
#include "libslic3r/FilamentPicker.hpp"
#include "libslic3r/FilamentMixer.hpp"
#include <string>
#include <vector>

using Slic3r::FilamentSearch;

TEST_CASE("Filament search requires every partial term across the row", "[FilamentSearch]")
{
    const auto row = L"a1 | pla | elegoo pla basic | elegoo pla + | 217.8 g | 5b2d8b02";
    CHECK(FilamentSearch(L"goo").matches(row));
    CHECK(FilamentSearch(L"  goo   pla  ").matches(row));
    CHECK(FilamentSearch(L"pla goo").matches(row));
    CHECK(FilamentSearch(L"a1 217.8 5b2d").matches(row));
    CHECK(FilamentSearch(L"   ").matches(row));
    CHECK_FALSE(FilamentSearch(L"pla goo").matches(L"a2 | petg | elegoo | generic petg"));
    CHECK_FALSE(FilamentSearch(L"pla goo").matches(L"a3 | pla | sunlu | generic pla"));
    CHECK_FALSE(FilamentSearch(L"a2").matches(row));
    CHECK_FALSE(FilamentSearch(L"pla").matches(L"p2s | silk | asa"));
}

TEST_CASE("Filament search tolerates a single typo within a longer word", "[FilamentSearch]")
{
    const auto row = L"not mounted | pla | elegoo | rapid high flow";
    CHECK(FilamentSearch(L"elegoo rapdi").matches(row));
    CHECK(FilamentSearch(L"elego0 pla").matches(row));
    CHECK(FilamentSearch(L"elgoo").matches(row));
    CHECK(FilamentSearch(L"elegooo").matches(row));
    CHECK_FALSE(FilamentSearch(L"elxxoo").matches(row));
    CHECK_FALSE(FilamentSearch(L"goo").matches(L"gold pla"));
}

TEST_CASE("A roll identifier never matches a mistyped ID or an unrelated slot", "[FilamentSearch]")
{
    const auto row = L"a2 | pla | elegoo | generic pla | 217.8 g";
    const auto uuid = L"abcda1ef-1234-4321-8765-123456789abc";
    CHECK(FilamentSearch(L"abcda1ef pla").matches(row, uuid));
    CHECK(FilamentSearch(uuid).matches(row, uuid));
    CHECK_FALSE(FilamentSearch(L"abcda1ed").matches(row, uuid));
    CHECK_FALSE(FilamentSearch(L"a1").matches(row, uuid));
}

TEST_CASE("Filament templates preserve identity and omit inactive distance", "[FilamentSearch]")
{
    using namespace Slic3r::FilamentPicker;
    const Labels labels{L"Not mounted", L"Solid", L"Multi", L"Rainbow", L"Yes", L"No"};
    Row roll;
    roll.slot = L"A1";
    roll.material = L"PLA";
    roll.name = L"ELEGOO PLA Basic";
    roll.manufacturer = L"ELEGOO";
    roll.profile = L"ELEGOO PLA + @BBL P2S";
    roll.uuid = L"5b2d8b02-1234-4321-8765-123456789abc";
    roll.remaining_mg = 217800;
    roll.nominal_mg = 1000000;
    roll.color = L"#FF8000";
    CHECK(format(default_format, roll, labels) == L"A1 | PLA | ELEGOO PLA Basic | ELEGOO PLA + | 217.8 g | 5b2d8b02");
    CHECK(format(L"[$ColorDistance] | [$MaterialName] ([$ColorDistance])", roll, labels) == roll.name);
    CHECK(format(L"[$ColorDistance] | [$MaterialRemainingPercent]", roll, labels, 4.21) == L"ΔE 4.2 | 21.8%");
    CHECK(format(L"[$ColorHex] [$ColorRGB] [$ColorType] [$ProfileAvailable]", roll, labels) == L"#FF8000 255, 128, 0 Solid No");
    CHECK(format(L"[$ProfileFull] | [$MaterialUUID]", roll, labels) == roll.profile + L" | " + roll.uuid);
    CHECK(invalid_field(default_format).empty());
    CHECK(invalid_field(L"[$MaterialName] [$Bad]") == L"[$Bad]");
    CHECK_FALSE(invalid_field(L"[$MaterialName").empty());
    CHECK_FALSE(invalid_field(L"   ").empty());
    roll.nominal_mg.reset();
    roll.slot.clear();
    CHECK(format(L"[$AmsSlot] [$MaterialRemainingPercent]", roll, labels) == L"Not mounted -");
}

TEST_CASE("Filament filters combine typed terms, physical constraints and stable color ranking", "[FilamentSearch]")
{
    using namespace Slic3r::FilamentPicker;
    Row roll;
    roll.index = 3;
    roll.uuid = L"abcda1ef-1234-4321-8765-123456789abc";
    roll.slot = L"B2";
    roll.material = L"pla";
    roll.manufacturer = L"elegoo";
    roll.name = L"orange";
    roll.color = L"#ff8100";
    roll.remaining_mg = 301000;
    roll.assigned = roll.compatible = true;
    roll.search_text = search_text(roll);
    auto inventory = roll;
    inventory.index = 5;
    auto rainbow = roll;
    rainbow.slot.clear();
    rainbow.uuid = L"another-uuid";
    rainbow.index = 8;
    rainbow.remaining_mg = 100000;
    rainbow.assigned = rainbow.compatible = false;
    rainbow.rainbow = true;
    rainbow.color = L"#0000FF";
    rainbow.palette = {L"#123456", L"#FF8000"};
    rainbow.search_text = search_text(rainbow);
    Row profile;
    profile.index = 11;
    profile.material = L"petg";
    profile.manufacturer = L"bambu lab";
    profile.search_text = search_text(profile);
    auto multi = profile;
    multi.index = 14;
    multi.slot = L"HT1";
    multi.palette = {L"#FFFFFF", L"#FF8000"};
    multi.search_text = search_text(multi);
    const std::vector<Row> rows{roll, inventory, rainbow, profile, multi};
    auto results = [&](const wchar_t *input) { return find(rows, parse(input)); };
    CHECK(results(L"pla goo").size() == 2);
    CHECK(results(L"pla elgoo").size() == 2);
    CHECK(results(L"pla >200g").size() == 1);
    CHECK(results(L"pla >301g").empty());
    CHECK(results(L"pla >=301,0g <=301g").size() == 1);
    CHECK(results(L"petg @ams").size() == 1);
    CHECK(results(L"pla @B >300g").at(0).index == 3);
    CHECK(results(L"goo pla #FFFFFF >100g").size() == 1);
    CHECK(results(L"pla @inventory profile:no compatible:no color:rainbow").at(0).index == 8);
    CHECK(results(L"type:PLA @mounted color:solid compatible:yes profile:yes").size() == 1);
    CHECK(results(L"brand:\"Bambu Lab\" @ht color:multi").at(0).index == 14);
    CHECK(results(L"@ext").empty());
    CHECK(results(L"profile:no").size() == 2);
    CHECK(results(L"color:solid").size() == 1);
    CHECK(results(L"abcda1ef").size() == 1);
    const auto sorted = results(L"#FF8000");
    REQUIRE(sorted.size() == 4);
    CHECK(sorted[0].index == 8);
    CHECK(sorted[1].index == 14);
    CHECK(sorted[2].index == 3);
    CHECK(sorted[3].index == 11);
    CHECK_FALSE(sorted[3].distance);
    CHECK(results(L"#FF8000 ~0").size() == 2);
    CHECK(results(L"#FF8000 ~10").size() == 3);
    CHECK(results(L"pla #ff8000").at(0).index == 8);
    for (auto *input : {L"~10", L"#12345g", L"#ff8000 ~-3", L">=5g <3g", L">.g", L"brand:\"missing"})
        CHECK_FALSE(parse(input).error.empty());
    const auto query = parse(L"petg brand:\"Bambu Lab\" @HT >33g <=500g #abcdef ~7.5");
    CHECK(parse(query.serialize()).serialize() == query.serialize());
}

TEST_CASE("Filter completions favor prefixes then partial and fuzzy words", "[FilamentSearch]")
{
    using Slic3r::FilamentPicker::suggestions;
    const std::vector<std::wstring> values{L"pla", L"abs", L"asa", L"elegoo", L"pla silk"};
    CHECK(suggestions(values, L"a") == std::vector<int>{1, 2});
    CHECK(suggestions(values, L"goo") == std::vector<int>{3});
    CHECK(suggestions(values, L"elgoo") == std::vector<int>{3});
    CHECK(suggestions(values, L"pla") == std::vector<int>{0, 4});
    CHECK(suggestions(values, L"silk pla") == std::vector<int>{4});
    CHECK(suggestions(values, L"").size() == values.size());
    CHECK(suggestions(values, L"xyz").empty());
}

TEST_CASE("Mix search compares both orientations and limits the predicted blend only", "[FilamentSearch]")
{
    using namespace Slic3r::FilamentPicker;
    Row a;
    a.index = 4;
    a.slot = L"A1";
    a.material = L"PLA";
    a.color = L"#ffffff";
    a.uuid = L"roll-a";
    a.remaining_mg = 300000;
    Row b = a;
    b.index = 7;
    b.slot = L"B2";
    b.uuid = L"roll-b";
    b.color = L"#000000";
    b.remaining_mg = 100000;
    Row copy = a;
    copy.index = 8;
    Row other = b;
    other.index = 12;
    other.material = L"PETG";
    other.uuid = L"roll-c";
    other.slot.clear();
    Row profile = a;
    profile.index = 15;
    profile.slot.clear();
    profile.uuid.clear();
    const std::vector<Row> rows{a, b, copy, other, profile};
    CHECK(row_at(rows, 7) == &rows[1]);
    CHECK_FALSE(row_at(rows, 5));
    const auto both = find(rows, parse(L"#ffffff mix:70/30"));
    REQUIRE(both.size() == 2);
    CHECK(both.front().distance < both.back().distance);
    CHECK(both.front().index == both.back().second);
    CHECK(both.front().second == both.back().index);
    const auto target = Slic3r::blend_color_multi({"#000000", "#FFFFFF"}, {70, 30});
    const auto exact = parse(std::wstring(target.begin(), target.end()) + L" mix:70/30 ~0");
    CHECK(parse(exact.serialize()).mix == L"70/30");
    CHECK(parse(L"pla #123456 mix:70:30").serialize() == L"pla #123456 mix:70/30");
    const auto result = find(rows, exact);
    REQUIRE(result.size() == 1);
    CHECK(result.front().index == 7);
    CHECK(result.front().second == 4);
    CHECK(result.front().distance == 0.);
    CHECK(find(rows, parse(L"#ffffff mix:50/50")).size() == 1);
    CHECK(find(rows, parse(L"#ffffff mix:50/50 >100g")).empty());
    b.rainbow = true;
    CHECK(find({a,b}, exact).empty());
    b.rainbow = false;
    b.remaining_mg = 0;
    CHECK(find({a,b}, exact).empty());
    for (auto *bad : {L"mix:50/50", L"#112233 mix:09/91", L"#112233 mix:50/40", L"#112233 mix:7//30", L"#112233 mix:"})
        CHECK_FALSE(parse(bad).error.empty());
}

TEST_CASE("Automatic mixtures minimize color distance independently for each roll pair", "[FilamentSearch]")
{
    using namespace Slic3r::FilamentPicker;
    Row white;
    white.index = 0;
    white.uuid = L"a";
    white.material = L"PLA";
    white.color = L"#FFFFFF";
    Row black = white;
    black.index = 1;
    black.uuid = L"b";
    black.color = L"#000000";
    Row red = white;
    red.index = 2;
    red.uuid = L"c";
    red.color = L"#FF0000";

    const auto target = Slic3r::blend_color_multi({"#FFFFFF", "#000000"}, {37, 63});
    const std::wstring hex(target.begin(), target.end());
    const auto query = parse(hex + L" mix:Auto");
    REQUIRE(query.error.empty());
    CHECK(parse(query.serialize()).mix == L"auto");
    CHECK_FALSE(parse(L"mix:auto").error.empty());
    CHECK_FALSE(parse(hex + L" mix:automatic").error.empty());
    CHECK(find({white, black}, parse(hex + L" mix:70/30 ~0")).empty());
    const auto exact = find({white, black}, parse(hex + L" mix:auto ~0"));
    REQUIRE(exact.size() == 1);
    CHECK(exact.front().first_percent == 37);
    CHECK(exact.front().predicted == hex);
    CHECK(exact.front().distance == 0.);

    const std::vector<Row> rows{white, black, red};
    const auto matches = find(rows, query);
    REQUIRE(matches.size() == 3);
    CHECK(matches[0].distance <= matches[1].distance);
    CHECK(matches[1].distance <= matches[2].distance);
    CHECK(matches[0].first_percent != matches[1].first_percent);
    for (const auto &match : matches) {
        REQUIRE(match.index < match.second);
        REQUIRE(match.distance.has_value());
        const std::vector<Row> pair{rows.at(match.index), rows.at(match.second)};
        // Compare with a complete sweep of the explicit ratio mode.
        double minimum = 1000.;
        for (int share = 10; share <= 90; ++share) {
            const auto ratio = std::to_wstring(share) + L"/" + std::to_wstring(100 - share);
            const auto fixed = find(pair, parse(hex + L" mix:" + ratio));
            REQUIRE_FALSE(fixed.empty());
            const auto &forward = fixed.front().index == match.index ? fixed.front() : fixed.back();
            if (*forward.distance < minimum) minimum = *forward.distance;
            if (share == match.first_percent) CHECK(match.predicted == forward.predicted);
        }
        CHECK(*match.distance == minimum);
    }

    const auto light = find({white, black}, parse(L"#FFFFFF mix:auto"));
    const auto dark = find({white, black}, parse(L"#000000 mix:auto"));
    REQUIRE(light.size() == 1);
    REQUIRE(dark.size() == 1);
    CHECK(light.front().first_percent == 90);
    CHECK(dark.front().first_percent == 10);
    black.color = white.color;
    // Even identical input colors can shift slightly in the pigment model.
    const auto midpoint = Slic3r::blend_color_multi({"#FFFFFF", "#FFFFFF"}, {50, 50});
    const auto tied = find({white, black}, parse(std::wstring(midpoint.begin(), midpoint.end()) + L" mix:auto ~0"));
    REQUIRE(tied.size() == 1);
    CHECK(tied.front().first_percent == 50);
    black.remaining_mg = 0;
    CHECK(find({white, black}, query).empty());
}
