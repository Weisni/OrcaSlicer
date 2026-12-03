#include <catch2/catch_test_macros.hpp>
#include <sstream>
#include "libslic3r/ExternalFilamentPlan.hpp"

using namespace Slic3r;

TEST_CASE("External filament prompts follow the sent G-code", "[external_filament_plan]")
{
    std::istringstream gcode(
        "  M620 S6A ; first filament\r\n  T6\r\n  M621 S6A\r\n"
        "; CHANGE_LAYER\nM620.11 P1 L0 I6 E-18\nM620 S5A\nM400\nT5\nM400\nM621 S5A\n"
        "M620 S2A\nT2\nM621 S2A\n"
        "; CHANGE_LAYER\nM620 S5A\nT5\nM621 S5A\nM620 S6A\nT6\nM621 S6A\n"
        "; CHANGE_LAYER\nM620 S4A\nT3\nM621 S4A\nM620 S2A\nT2\nM621 S2A\n"
        "; CHANGE_LAYER\nG1 X1\n");
    const auto plan = ExternalFilamentPlan::read(gcode, {{3, {"Red", "FF0000"}},
        {4, {"Yellow", "FFFF00"}}, {5, {"Skin Beige", "CDB085"}}, {6, {"Grey", "9FA694"}}});

    CHECK(plan.hint(0, 0).target == 6);
    CHECK(plan.hint(1, 0).candidates == std::vector<int>{6, 5});
    CHECK_FALSE(plan.hint(1, 0).target);
    CHECK(plan.hint(1, 8).target == 5);
    CHECK_FALSE(plan.hint(1, 6).target);
    CHECK_FALSE(plan.hint(1, 12).target);
    CHECK(plan.hint(2, 8).candidates == std::vector<int>{5, 6});
    CHECK_FALSE(plan.hint(2, 8).target);
    CHECK(plan.hint(3, 0).candidates == std::vector<int>{6});
    CHECK(plan.hint(4, 0).candidates.empty());
    CHECK(plan.hint(5, 0).candidates.empty());
    CHECK(plan.filament(5).name == "Skin Beige");
}

TEST_CASE("External filament hints stay with the dispatched job", "[external_filament_plan]")
{
    ExternalFilamentJob job;
    job.project_name = "Color test";
    job.preset_name = "Color test_plate_1";
    job.previous_job_id = "100";
    CHECK_FALSE(job.matches("100", "Color test"));
    CHECK_FALSE(job.matches("0", "Color test"));
    CHECK_FALSE(job.matches("101", "Another job"));
    CHECK(job.matches("101", "Color test_plate_1"));
    CHECK_FALSE(job.matches("102", "Color test"));
    CHECK(job.matches("101", "Color test"));

    job.job_id = "103";
    CHECK_FALSE(job.matches("102", "Color test"));
    CHECK(job.matches("103", ""));
}

TEST_CASE("LAN load pauses resolve by layer and the sent progress markers", "[external_filament_plan]")
{
    std::istringstream gcode(
        "M620 S6A\nT6\nM621 S6A\n; CHANGE_LAYER\nM73 P6 R40\nM620 S5A\nT5\nM621 S5A\n"
        "; CHANGE_LAYER\nM73 R16 P35\nM620 S5A\nT5\nM621 S5A\nM73 P37 R15\nM620 S6A\nT6\nM621 S6A\n"
        "; CHANGE_LAYER\nM73 P46 R14\nM620 S5A\nT5\nM621 S5A\nM620 S2A\nT2\nM621 S2A\n"
        "M73 P49 R13\nM620 S6A\nT6\nM621 S6A\n");
    const auto plan = ExternalFilamentPlan::read(gcode, {{5, {"Beige", "CDB085"}}, {6, {"Grey", "9FA694"}}});

    CHECK(plan.hint(1, 0, 6).target == 5);
    CHECK(plan.hint(2, 0, 35).target == 5);
    CHECK(plan.hint(2, 0, 37).target == 6);
    CHECK(plan.hint(3, 0, 49).target == 6);
    CHECK_FALSE(plan.hint(2, 0, 36).target);
    CHECK_FALSE(plan.hint(3, 0, 46).target);
    CHECK(plan.hint(3, 0, 46).candidates == std::vector<int>{6, 5});
    CHECK(plan.hint(2, 12, 37).target == 5); // G-code cursor takes priority.
}

TEST_CASE("A zero-ID LAN job needs the exact plate and the first new print session", "[external_filament_plan]")
{
    ExternalFilamentJob job;
    job.project_name = "Color test";
    job.preset_name = "Color test_plate_1";
    job.local_gcode_file = "Metadata/plate_1.gcode";
    job.previous_local_session = 10;
    CHECK_FALSE(job.matches("0", "Color test", "/data/Metadata/plate_1.gcode", 10, true));
    CHECK_FALSE(job.matches("0", "Color test", "/data/Metadata/plate_2.gcode", 11, true));
    CHECK_FALSE(job.matches("0", "Another job", "/data/Metadata/plate_1.gcode", 11, true));
    CHECK_FALSE(job.matches("0", "Color test", "/data/Metadata/plate_1.gcode", 11, false));
    CHECK(job.matches("0", "Color test", "/data/Metadata/plate_1.gcode", 11, true));
    CHECK_FALSE(job.matches("0", "Color test", "/data/Metadata/plate_1.gcode", 12, true));
    job.job_id = "101";
    CHECK_FALSE(job.matches("0", "Color test", "/data/Metadata/plate_1.gcode", 11, true));
}
