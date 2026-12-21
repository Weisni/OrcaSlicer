#pragma once
#include "PresetBundle.hpp"

namespace Slic3r {
struct ProjectPrinterSelection {
    bool load_project;
    bool ask;
    bool preserve;
};

inline ProjectPrinterSelection project_printer_selection(const PresetBundle &bundle,
                                                         const DynamicPrintConfig &config, bool published)
{
    const auto *printer = config.option<ConfigOptionString>("printer_settings_id");
    const bool named = !published && printer && !printer->value.empty();
    const bool configured = bundle.has_configured_printer_for_project(config);
    const bool matches = bundle.project_printer_matches_selected(config);
    // Matching presets skip the choice dialog. They still need the same guard
    // against connected-printer sync as an explicit "Load project printer".
    return {configured, named && !matches, named && matches && configured};
}
} // namespace Slic3r
