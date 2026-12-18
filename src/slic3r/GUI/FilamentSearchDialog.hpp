#pragma once

#include <optional>
#include <string>
#include <vector>
#include <wx/string.h>
#include "libslic3r/FilamentPicker.hpp"

class wxWindow;

namespace Slic3r::GUI {

FilamentPicker::Labels filament_labels();
std::wstring filament_format(bool selected);
bool edit_filament_formats(wxWindow *parent);
std::optional<wxString> edit_filament_filters(wxWindow *parent, const wxString &input,
                                             const std::vector<FilamentPicker::Row> &rows,
                                             const wxString &project_color, bool pick_color, FilamentPicker::Match &choice);
} // namespace Slic3r::GUI
