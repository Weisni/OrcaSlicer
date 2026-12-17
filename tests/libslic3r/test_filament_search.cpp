#include <catch2/catch_test_macros.hpp>
#include "libslic3r/FilamentSearch.hpp"
#include "libslic3r/FilamentPicker.hpp"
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
