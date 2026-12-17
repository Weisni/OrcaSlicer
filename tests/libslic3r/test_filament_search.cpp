#include <catch2/catch_test_macros.hpp>
#include "libslic3r/FilamentSearch.hpp"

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
