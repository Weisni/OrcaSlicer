#include "FilamentSearchDialog.hpp"
#include "ColorPickerDialog.hpp"
#include "GUI.hpp"
#include "GUI_App.hpp"
#include "GUI_Utils.hpp"
#include "I18N.hpp"
#include "Widgets/Button.hpp"
#include "Widgets/CheckBox.hpp"
#include "Widgets/ComboBox.hpp"
#include "Widgets/DialogButtons.hpp"
#include "Widgets/Label.hpp"
#include "Widgets/TextInput.hpp"
#include "libslic3r/AppConfig.hpp"
#include "libslic3r/FilamentPicker.hpp"

#include <algorithm>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include <wx/colour.h>
#include <wx/defs.h>
#include <wx/event.h>
#include <wx/gdicmn.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/string.h>
#include <wx/textctrl.h>
#include <wx/tglbtn.h>
#include <wx/toplevel.h>
#include <wx/window.h>

namespace Slic3r::GUI {
namespace {
using namespace FilamentPicker;
constexpr auto list_key = "filament_roll_list_format";
constexpr auto selected_key = "filament_roll_selected_format";
constexpr auto link_key = "filament_roll_same_format";

class PickerDialog final : public DPIDialog
{
public:
    PickerDialog(wxWindow *parent, const wxString &title)
        : DPIDialog(parent, wxID_ANY, title, wxDefaultPosition, wxDefaultSize, wxCAPTION | wxCLOSE_BOX)
    {
        SetBackgroundColour(*wxWHITE);
        SetFont(Label::Body_14);
        outer = new wxBoxSizer(wxVERTICAL);
        body = new wxBoxSizer(wxVERTICAL);
        outer->Add(body, 1, wxALL | wxEXPAND, FromDIP(18));
        buttons = new DialogButtons(this, {"OK", "Cancel"}, "OK");
        outer->Add(buttons, 0, wxEXPAND);
        buttons->GetOK()->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { EndModal(wxID_OK); });
        buttons->GetCANCEL()->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { EndModal(wxID_CANCEL); });
    }

    bool show()
    {
        SetSizerAndFit(outer);
        wxGetApp().UpdateDlgDarkUI(this);
        CentreOnParent();
        return ShowModal() == wxID_OK;
    }

    void on_dpi_changed(const wxRect &) override { Fit(); }
    wxStaticText *label(const wxString &text) { return new wxStaticText(this, wxID_ANY, text); }
    wxStaticText *preview(int width)
    {
        auto *line = new wxStaticText(this, wxID_ANY, "", wxDefaultPosition, FromDIP(wxSize(width, 24)),
                                      wxST_ELLIPSIZE_END | wxST_NO_AUTORESIZE);
        body->Add(line, 0, wxEXPAND | wxTOP, FromDIP(6));
        return line;
    }

    ::TextInput *input(const wxString &value, int width)
    {
        return new ::TextInput(this, value, "", "", wxDefaultPosition, FromDIP(wxSize(width, 30)));
    }

    ::Button *button(const wxString &text)
    {
        auto *b = new ::Button(this, text);
        b->SetStyle(ButtonStyle::Regular, ButtonType::Parameter);
        return b;
    }

    wxBoxSizer *body, *outer;
    DialogButtons *buttons;
};

std::wstring saved_format(const char *key)
{
    const auto pattern = from_u8(wxGetApp().app_config->get(key)).ToStdWstring();
    return invalid_field(pattern).empty() ? pattern : default_format;
}

std::optional<wxString> choose_color(wxWindow *parent, const wxString &hex)
{
    const auto initial = filament_color_picker_initial({{}, false, into_u8(hex.Left(7))});
    ColorPickerDialog picker(parent, initial);
    if (picker.ShowModal() != wxID_OK || !picker.selection())
        return {};
    return from_u8(filament_color_picker_result(*picker.selection()).colors.front()).Left(7);
}
} // namespace

FilamentPicker::Labels filament_labels()
{
    return {_L("Not mounted").ToStdWstring(), _L("Single color").ToStdWstring(), _L("Multi-color").ToStdWstring(),
            _L("Rainbow").ToStdWstring(), _L("Yes").ToStdWstring(), _L("No").ToStdWstring()};
}

std::wstring filament_format(bool selected)
{
    return saved_format(selected && wxGetApp().app_config->get(link_key) == "0" ? selected_key : list_key);
}

bool edit_filament_formats(wxWindow *parent)
{
    PickerDialog dlg(parent, _L("Filament display"));
    const int gap = dlg.FromDIP(8);
    auto *config = wxGetApp().app_config;
    auto *body = dlg.body;
    body->Add(dlg.label(_L("Roll list")), 0, wxBOTTOM, gap);
    auto *list = dlg.input(saved_format(list_key), 740);
    body->Add(list, 0, wxEXPAND);
    auto *list_preview = dlg.preview(740);
    auto *link = new ::CheckBox(&dlg);
    link->SetValue(config->get(link_key) != "0");
    auto *line = new wxBoxSizer(wxHORIZONTAL);
    line->Add(link, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
    line->Add(dlg.label(_L("Use the same format for the selected roll")), 0, wxALIGN_CENTER_VERTICAL);
    body->Add(line, 0, wxTOP | wxBOTTOM, gap);
    auto *selected = dlg.input(saved_format(selected_key), 740);
    body->Add(selected, 0, wxEXPAND);
    auto *selected_preview = dlg.preview(740);
    body->Add(dlg.label(_L("Click a field to insert it at the cursor. You can also type text and separators.")), 0, wxTOP | wxBOTTOM, gap);

    Row sample;
    sample.slot = L"A1";
    sample.material = L"PLA";
    sample.manufacturer = L"ELEGOO";
    sample.name = L"ELEGOO PLA Basic";
    sample.profile = L"ELEGOO PLA + @BBL P2S 0.8 nozzle";
    sample.uuid = L"5b2d8b02-1234-4321-8765-123456789abc";
    sample.remaining_mg = 217800;
    sample.nominal_mg = 1000000;
    sample.assigned = true;
    sample.color = L"#FF8000";
    const auto labels = filament_labels();
    auto *active = list->GetTextCtrl();
    auto *grid = new wxGridSizer(3, gap / 2, gap);
    for (auto *field : fields) {
        const wxString token = wxString("[$") + field + "]";
        auto *insert = dlg.button(token);
        insert->Bind(wxEVT_BUTTON, [&, token](wxCommandEvent &) {
            active->SetFocus();
            active->WriteText(token);
        });
        grid->Add(insert, 0, wxEXPAND);
    }
    body->Add(grid, 0, wxEXPAND);
    auto *footer = new wxBoxSizer(wxHORIZONTAL);
    auto *reset = dlg.button(_L("Restore defaults"));
    auto *compact = dlg.button(_L("Compact"));
    footer->Add(reset, 0, wxRIGHT, gap);
    footer->Add(compact);
    body->Add(footer, 0, wxTOP, gap);
    const auto refresh = [&] {
        const bool same = link->GetValue();
        selected->Enable(!same);
        if (same) active = list->GetTextCtrl();
        const auto display = [&](wxStaticText *line, wxTextCtrl *ctrl, bool distance) {
            const auto pattern = ctrl->GetValue().ToStdWstring();
            const auto invalid = invalid_field(pattern);
            const auto example = FilamentPicker::format(pattern, sample, labels, distance ? std::optional<double>(2.4) : std::nullopt);
            const bool valid = invalid.empty() && !example.empty();
            const wxString text = valid ? wxString(example) : _L("Invalid display format") + "  " + wxString(invalid);
            line->SetLabelText(text);
            if (line->GetTextExtent(text).x > line->GetSize().x)
                line->SetToolTip(text);
            else
                line->UnsetToolTip();
            return valid;
        };
        const bool ok = display(list_preview, list->GetTextCtrl(), true);
        dlg.buttons->GetOK()->Enable(display(selected_preview, (same ? list : selected)->GetTextCtrl(), false) && ok);
    };
    for (auto *ctrl : {list->GetTextCtrl(), selected->GetTextCtrl()}) {
        ctrl->Bind(wxEVT_SET_FOCUS, [&, ctrl](wxFocusEvent &e) { active = ctrl; e.Skip(); });
        ctrl->Bind(wxEVT_TEXT, [&](wxCommandEvent &e) { refresh(); e.Skip(); });
    }
    link->Bind(wxEVT_TOGGLEBUTTON, [&](wxCommandEvent &e) { refresh(); e.Skip(); });
    reset->Bind(wxEVT_BUTTON, [&](wxCommandEvent &) {
        link->SetValue(true);
        list->GetTextCtrl()->ChangeValue(default_format);
        selected->GetTextCtrl()->ChangeValue(default_format);
        refresh();
    });
    compact->Bind(wxEVT_BUTTON, [&](wxCommandEvent &) { active->SetValue(compact_format); });
    refresh();
    if (!dlg.show()) return false;
    config->set(list_key, into_u8(list->GetTextCtrl()->GetValue()));
    if (!link->GetValue()) config->set(selected_key, into_u8(selected->GetTextCtrl()->GetValue()));
    config->set(link_key, link->GetValue() ? "1" : "0");
    config->save();
    return true;
}

std::optional<wxString> edit_filament_filters(wxWindow *parent, const wxString &input, const std::vector<Row> &rows,
                                             const wxString &project_color, bool pick_color)
{
    auto query = parse(input.ToStdWstring());
    const auto project = project_color.Left(7);
    if (pick_color) {
        const auto color = choose_color(parent, valid_color(query.color) ? wxString(query.color) : project);
        if (!color) return {};
        query.color = color->ToStdWstring();
        return wxString(query.serialize());
    }

    PickerDialog dlg(parent, _L("Filament filters"));
    const int gap = dlg.FromDIP(8);
    auto *grid = new wxFlexGridSizer(2, gap, gap * 2);
    grid->AddGrowableCol(1);
    dlg.body->Add(grid, 1, wxEXPAND);
    auto add = [&](const wxString &title, auto *control) {
        grid->Add(dlg.label(title), 0, wxALIGN_CENTER_VERTICAL);
        grid->Add(control, 1, wxEXPAND);
    };
    auto *words = dlg.input(query.words, 400);
    add(_L("Search"), words);
    using Options = std::vector<std::pair<std::wstring, wxString>>;
    auto choice = [&](const wxString &title, std::wstring &field, Options options) {
        auto *box = new ::ComboBox(&dlg, wxID_ANY, "", wxDefaultPosition, dlg.FromDIP(wxSize(340, 30)), 0, nullptr, wxCB_READONLY);
        box->Append(_L("All"));
        int current = 0;
        for (const auto &[key, label] : options) {
            const int index = box->Append(label);
            if (wxString(field).CmpNoCase(key) == 0) current = index;
        }
        if (!current && !field.empty()) {
            current = box->Append(field);
            options.emplace_back(field, field);
        }
        box->SetSelection(current);
        box->Bind(wxEVT_COMBOBOX, [box, &field, options](wxCommandEvent &e) {
            const int index = box->GetSelection();
            field = index > 0 ? options.at(index - 1).first : L"";
            e.Skip();
        });
        add(title, box);
    };
    auto distinct = [&](auto member) {
        std::set<std::wstring> values;
        for (const auto &row : rows)
            if (!(row.*member).empty()) values.insert(row.*member);
        Options options;
        for (const auto &value : values) options.emplace_back(value, value);
        return options;
    };
    choice(_L("Material"), query.material, distinct(&Row::material));
    choice(_L("Manufacturer"), query.manufacturer, distinct(&Row::manufacturer));
    choice(_L("Availability"), query.availability, {{L"mounted", _L("Mounted")}, {L"inventory", _L("Not mounted")}});
    choice(_L("Position"), query.position, {{L"ams", _L("All AMS")}, {L"a", "AMS A"}, {L"b", "AMS B"}, {L"c", "AMS C"},
                                           {L"d", "AMS D"}, {L"ht", "AMS HT"}, {L"ext", "EXT"}});
    const Options yes_no{{L"yes", _L("Yes")}, {L"no", _L("No")}};
    choice(_L("Assigned profile"), query.profile, yes_no);
    choice(_L("Locally compatible profile"), query.compatible, yes_no);
    const auto labels = filament_labels();
    choice(_L("Color type"), query.color_type, {{L"solid", labels.solid}, {L"multi", labels.multi}, {L"rainbow", labels.rainbow}});
    auto *bounds = new wxBoxSizer(wxHORIZONTAL);
    auto *minimum = dlg.input(query.minimum, 110);
    auto *maximum = dlg.input(query.maximum, 110);
    bounds->Add(dlg.label(query.include_minimum ? ">=" : ">"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
    bounds->Add(minimum, 1, wxRIGHT, 2 * gap);
    bounds->Add(dlg.label(query.include_maximum ? "<=" : "<"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
    bounds->Add(maximum, 1);
    add(_L("Remaining (g)"), bounds);

    auto *colors = new wxBoxSizer(wxHORIZONTAL);
    auto *hex = dlg.input(query.color, 112);
    hex->GetTextCtrl()->SetHint("#RRGGBB");
    auto *pick = dlg.button(_L("Pick color"));
    auto *use_project = dlg.button(_L("Project color"));
    use_project->Enable(valid_color(project.ToStdWstring()));
    colors->Add(hex, 1, wxRIGHT, gap);
    colors->Add(pick, 0, wxRIGHT, gap);
    colors->Add(use_project);
    add(_L("Closest color first"), colors);
    pick->Bind(wxEVT_BUTTON, [&](wxCommandEvent &) {
        const auto value = hex->GetTextCtrl()->GetValue();
        if (const auto color = choose_color(&dlg, value.empty() ? project : value))
            hex->GetTextCtrl()->SetValue(*color);
    });
    use_project->Bind(wxEVT_BUTTON, [&](wxCommandEvent &) { hex->GetTextCtrl()->SetValue(project); });
    auto *limits = new wxBoxSizer(wxHORIZONTAL);
    auto *tolerance = dlg.input(query.tolerance, 80);
    tolerance->GetTextCtrl()->SetHint(_L("All"));
    limits->Add(tolerance, 1);
    for (const wxString &value : std::vector<wxString>{"", "0", "5", "10", "25"}) {
        auto *button = dlg.button(value.empty() ? _L("All") : value == "0" ? _L("Exact") : value);
        button->SetStyle(ButtonStyle::Regular, ButtonType::Compact);
        limits->Add(button, 0, wxLEFT, gap / 2);
        button->Bind(wxEVT_BUTTON, [=](wxCommandEvent &) { tolerance->GetTextCtrl()->SetValue(value); });
    }
    add(_L("Maximum color distance") + wxString(L" (ΔE)"), limits);
    auto *status = dlg.preview(550);
    auto *summary = dlg.preview(550);
    wxString result;
    auto refresh = [&] {
        auto read = [](::TextInput *field) { return field->GetTextCtrl()->GetValue().Trim().Trim(false).ToStdWstring(); };
        query.words = read(words);
        query.minimum = read(minimum);
        query.maximum = read(maximum);
        query.color = read(hex);
        if (!query.color.empty() && query.color.front() != L'#') query.color.insert(0, 1, L'#');
        query.tolerance = read(tolerance);
        result = query.serialize();
        auto parsed = parse(result.ToStdWstring());
        parsed.words = wxString(parsed.words).Lower().ToStdWstring();
        const auto matches = FilamentPicker::find(rows, parsed);
        const auto count = wxString::Format("%zu", matches.size());
        status->SetLabelText(parsed.error.empty() ? _L("Matches") + "  " + count : _L("Invalid filter") + "  " + wxString(parsed.error));
        summary->SetLabelText(result);
        summary->SetToolTip(result);
        dlg.buttons->GetOK()->Enable(parsed.error.empty());
    };
    for (auto *field : {words, minimum, maximum, hex, tolerance})
        field->GetTextCtrl()->Bind(wxEVT_TEXT, [&](wxCommandEvent &e) { refresh(); e.Skip(); });
    dlg.Bind(wxEVT_COMBOBOX, [&](wxCommandEvent &e) { refresh(); e.Skip(); });
    refresh();
    if (!dlg.show()) return {};
    return result;
}
} // namespace Slic3r::GUI
