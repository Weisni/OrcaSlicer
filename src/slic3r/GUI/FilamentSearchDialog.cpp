#include "FilamentSearchDialog.hpp"
#include "ColorPickerDialog.hpp"
#include "GUI.hpp"
#include "GUI_App.hpp"
#include "GUI_Utils.hpp"
#include "I18N.hpp"
#include "Widgets/Button.hpp"
#include "Widgets/CheckBox.hpp"
#include <map>
#include <wx/bitmap.h>
#include <wx/brush.h>
#include <wx/dcmemory.h>
#include <wx/imaglist.h>
#include <cstddef>
#include <wx/dcbuffer.h>
#include <wx/listbase.h>
#include <wx/popupwin.h>
#include <wx/listctrl.h>
#include "Widgets/DialogButtons.hpp"
#include "Widgets/Label.hpp"
#include "Widgets/TextInput.hpp"
#include "libslic3r/AppConfig.hpp"
#include "libslic3r/FilamentPicker.hpp"

#include <algorithm>
#include <optional>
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

namespace {
using Options = std::vector<std::pair<std::wstring, wxString>>;

Options choices_for(const std::vector<Row> &rows, std::wstring Row::*member)
{
    std::map<wxString, std::wstring> values;
    for (const auto &row : rows) {
        const auto &value = row.*member;
        if (!value.empty()) values.try_emplace(wxString(value).Lower(), value);
    }
    Options options;
    for (const auto &entry : values) options.emplace_back(entry.second, entry.second);
    return options;
}

// A non-activating popup leaves the caret in the editor while navigating suggestions.
class FilterInput final : public ::TextInput
{
public:
    enum Mode { Choice, Free, Words };

    FilterInput(PickerDialog &dlg, const std::wstring &initial, Options choices, Mode input_mode = Choice, int width = 218)
        : ::TextInput(&dlg, "", "", "drop_down", wxDefaultPosition, dlg.FromDIP(wxSize(width, 30))),
          options(std::move(choices)), mode(input_mode)
    {
        auto *ctrl = GetTextCtrl();
        menu = new wxPopupWindow(this, wxBORDER_SIMPLE);
        menu->SetBackgroundStyle(wxBG_STYLE_PAINT);
        menu->Bind(wxEVT_PAINT, [this](wxPaintEvent &) {
            wxAutoBufferedPaintDC dc(menu);
            const bool dark = wxGetApp().dark_mode();
            dc.SetBackground(wxBrush(dark ? wxColour("#303237") : *wxWHITE));
            dc.Clear();
            dc.SetFont(GetTextCtrl()->GetFont());
            dc.SetPen(*wxTRANSPARENT_PEN);
            const int height = row_height();
            for (int i = first; i < std::min(first + page_size, int(visible.size())); ++i) {
                const int y = (i - first) * height;
                if (i == current) {
                    dc.SetBrush(wxBrush(wxColour("#006B61")));
                    dc.DrawRectangle(0, y, menu->GetClientSize().x, height);
                }
                dc.SetTextForeground(dark || i == current ? *wxWHITE : *wxBLACK);
                dc.DrawText(options[visible[i]].second, FromDIP(8), y + (height - dc.GetCharHeight()) / 2);
            }
        });
        menu->Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent &e) { accept(first + e.GetY() / row_height()); });
        menu->Bind(wxEVT_MOTION, [this](wxMouseEvent &e) { highlight(first + e.GetY() / row_height()); });
        menu->Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent &e) { highlight(current + (e.GetWheelRotation() < 0 ? 1 : -1)); });
        ctrl->SetHint(_L("All"));
        wxString value(initial);
        for (const auto &[key, label] : options) {
            auto text = label.Lower();
            if (mode == Choice && text.CmpNoCase(key) != 0) text += " " + wxString(key).Lower();
            folded.push_back(text.ToStdWstring());
            if (mode == Choice && wxString(initial).CmpNoCase(key) == 0) value = label;
        }
        ctrl->ChangeValue(value);
        ctrl->Bind(wxEVT_TEXT, [this](wxCommandEvent &e) {
            if (!committing && GetTextCtrl()->HasFocus()) show(false);
            e.Skip();
        });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent &) {
            GetTextCtrl()->SetFocus();
            if (menu->IsShown()) menu->Hide();
            else show(true);
        });
        ctrl->Bind(wxEVT_SET_FOCUS, [ctrl](wxFocusEvent &e) { ctrl->SelectAll(); e.Skip(); });
        ctrl->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent &e) {
            if (e.GetWindow() != menu) menu->Hide();
            e.Skip();
        });
        ctrl->Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent &e) {
            const int key = e.GetKeyCode();
            if (key == WXK_DOWN || key == WXK_UP) {
                if (!menu->IsShown()) show(true);
                else highlight(current + (key == WXK_DOWN ? 1 : -1));
            } else if (menu->IsShown() && (key == WXK_RETURN || key == WXK_NUMPAD_ENTER || key == WXK_TAB)) {
                if (key != WXK_TAB || mode == Choice) accept(current);
                menu->Hide();
                if (key == WXK_TAB) GetTextCtrl()->Navigate(e.ShiftDown() ? wxNavigationKeyEvent::IsBackward :
                                                                           wxNavigationKeyEvent::IsForward);
            } else if (key == WXK_ESCAPE && menu->IsShown()) {
                menu->Hide();
            } else e.Skip();
        });
    }

    std::wstring value()
    {
        const auto text = GetTextCtrl()->GetValue().Trim().Trim(false);
        if (mode != Choice || text.empty()) return text.ToStdWstring();
        const auto ids = rank(text);
        return ids.empty() ? text.ToStdWstring() : options[ids.front()].first;
    }

    bool valid()
    {
        const auto text = GetTextCtrl()->GetValue().Trim().Trim(false);
        return mode != Choice || text.empty() || !rank(text).empty();
    }

    bool close() { return menu->Hide(); }

private:
    std::vector<int> rank(const wxString &text) const
    {
        auto term = text.Lower().ToStdWstring();
        if (mode == Free && !term.empty() && term.front() != L'#' && !folded.empty() && folded.front().front() == L'#')
            term.insert(0, 1, L'#');
        auto ids = suggestions(folded, term);
        // A short code such as B or HT is more specific than the translated label.
        for (int i = 0; i < int(options.size()); ++i)
            if (wxString(options[i].first).CmpNoCase(text) == 0) {
                ids.erase(std::remove(ids.begin(), ids.end(), i), ids.end());
                ids.insert(ids.begin(), i);
                break;
            }
        return ids;
    }

    static constexpr int page_size = 7;

    int row_height() const { return GetTextCtrl()->GetCharHeight() + FromDIP(10); }

    void highlight(int index)
    {
        if (visible.empty()) return;
        current = std::clamp(index, 0, int(visible.size()) - 1);
        first = std::clamp(first, std::max(0, current - page_size + 1), current);
        menu->Refresh();
    }

    void show(bool all)
    {
        const auto text = GetTextCtrl()->GetValue();
        const wxString term = mode == Words ? text.AfterLast(' ') : text;
        visible = rank(all ? wxString() : term);
        if (visible.empty() || (!all && term.empty())) {
            menu->Hide();
            return;
        }
        const int height = row_height() * std::min(page_size, int(visible.size()));
        int width = std::max(GetSize().x, FromDIP(195));
        for (int id : visible)
            width = std::max(width, std::min(FromDIP(420), GetTextCtrl()->GetTextExtent(options[id].second).x + FromDIP(20)));
        first = current = 0;
        menu->SetClientSize(width, height);
        menu->Position(ClientToScreen(wxPoint(0, 0)), wxSize(0, GetSize().y));
        menu->Show();
        menu->Refresh();
    }

    void accept(int index)
    {
        if (index < 0 || index >= int(visible.size())) return;
        const auto &item = options[visible[index]];
        auto *ctrl = GetTextCtrl();
        wxString prefix;
        if (mode == Words) {
            const auto text = ctrl->GetValue();
            prefix = text.Left(text.size() - text.AfterLast(' ').size());
        }
        menu->Hide();
        ctrl->SetFocus();
        committing = true;
        ctrl->SetValue(prefix + item.second);
        ctrl->SetInsertionPointEnd();
        committing = false;
    }

    Options options;
    Mode mode;
    std::vector<std::wstring> folded;
    std::vector<int> visible;
    wxPopupWindow *menu;
    int current = 0, first = 0;
    bool committing = false;
};
} // namespace

std::optional<wxString> edit_filament_filters(wxWindow *parent, const wxString &input, const std::vector<Row> &rows,
                                             const wxString &project_color, bool pick_color, Match &choice)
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
    auto *panes = new wxBoxSizer(wxHORIZONTAL);
    auto *left = new wxBoxSizer(wxVERTICAL);
    auto *right = new wxBoxSizer(wxVERTICAL);
    dlg.body->Add(panes, 1, wxEXPAND);
    panes->Add(left, 0, wxRIGHT | wxEXPAND, gap * 2);
    panes->Add(right, 1, wxEXPAND);
    auto *grid = new wxFlexGridSizer(2, gap, gap * 2);
    left->Add(grid, 0, wxEXPAND);
    std::vector<FilterInput *> editors;
    auto editor = [&](const std::wstring &initial, Options choices, FilterInput::Mode mode = FilterInput::Choice, int width = 218) {
        auto *field = new FilterInput(dlg, initial, std::move(choices), mode, width);
        editors.push_back(field);
        return field;
    };
    auto add = [&](const wxString &title, auto *control, const wxString &syntax) {
        auto *block = new wxBoxSizer(wxVERTICAL);
        block->Add(dlg.label(title), 0, wxBOTTOM, dlg.FromDIP(2));
        block->Add(control, 0, wxEXPAND);
        auto *hint = dlg.label(syntax);
        hint->SetFont(Label::Body_12);
        block->Add(hint, 0, wxTOP, dlg.FromDIP(2));
        grid->Add(block, 0, wxEXPAND);
    };

    auto *words = editor(query.words, choices_for(rows, &Row::name), FilterInput::Words);
    words->GetTextCtrl()->SetHint("pla goo");
    add(_L("Search"), words, "pla goo");
    auto *material = editor(query.material, choices_for(rows, &Row::material));
    add(_L("Material"), material, "type:\"[search]\"");
    auto *brand = editor(query.manufacturer, choices_for(rows, &Row::manufacturer));
    add(_L("Manufacturer"), brand, "brand:\"[search]\"");
    auto *stock = editor(query.availability, {{L"mounted", _L("Mounted")}, {L"inventory", _L("Not mounted")}});
    add(_L("Availability"), stock, "@mounted  /  @inventory");
    auto *position = editor(query.position, {{L"ams", _L("All AMS")}, {L"a", "AMS A"}, {L"b", "AMS B"}, {L"c", "AMS C"},
                                            {L"d", "AMS D"}, {L"ht", "AMS HT"}, {L"ext", "EXT"}});
    add(_L("Position"), position, "@ams  /  @A … @D  /  @ht  /  @ext");
    const auto labels = filament_labels();
    auto *kind = editor(query.color_type, {{L"solid", labels.solid}, {L"multi", labels.multi}, {L"rainbow", labels.rainbow}});
    add(_L("Color type"), kind, "color:solid  /  multi  /  rainbow");
    const Options yes_no{{L"yes", _L("Yes")}, {L"no", _L("No")}};
    auto *assigned = editor(query.profile, yes_no);
    add(_L("Assigned profile"), assigned, "profile:yes  /  profile:no");
    auto *compatible = editor(query.compatible, yes_no);
    add(_L("Locally compatible profile"), compatible, "compatible:yes  /  compatible:no");
    const Options grams{{L"50","50"}, {L"100","100"}, {L"200","200"}, {L"300","300"}, {L"500","500"}, {L"1000","1000"}};
    auto *minimum = editor(query.minimum, grams, FilterInput::Free);
    auto *maximum = editor(query.maximum, grams, FilterInput::Free);
    add(_L("Minimum remaining (g)"), minimum, query.include_minimum ? ">=200g" : ">200g");
    add(_L("Maximum remaining (g)"), maximum, query.include_maximum ? "<=500g" : "<500g");
    auto *hex = editor(query.color, choices_for(rows, &Row::color), FilterInput::Free);
    hex->GetTextCtrl()->SetHint("#RRGGBB");
    add(_L("Closest color first"), hex, "#FF8000");
    auto *tolerance = editor(query.tolerance, {{L"0","0"}, {L"5","5"}, {L"10","10"}, {L"25","25"}}, FilterInput::Free);
    add(_L("Maximum color distance") + wxString(L" (ΔE)"), tolerance, "~0  /  ~5  /  ~10  /  ~25");
    auto *colors = new wxBoxSizer(wxHORIZONTAL);
    auto *pick = dlg.button(_L("Pick color"));
    auto *use_project = dlg.button(_L("Project color"));
    use_project->Enable(valid_color(project.ToStdWstring()));
    colors->Add(pick, 1, wxRIGHT, gap);
    colors->Add(use_project, 1);
    left->Add(colors, 0, wxEXPAND | wxTOP, gap);
    pick->Bind(wxEVT_BUTTON, [&](wxCommandEvent &) {
        const auto value = hex->GetTextCtrl()->GetValue();
        if (const auto color = choose_color(&dlg, value.empty() ? project : value))
            hex->GetTextCtrl()->SetValue(*color);
    });
    use_project->Bind(wxEVT_BUTTON, [&](wxCommandEvent &) { hex->GetTextCtrl()->SetValue(project); });

    auto *mix_line = new wxBoxSizer(wxHORIZONTAL);
    auto *mixed = new ::CheckBox(&dlg);
    mixed->SetValue(!query.mix.empty());
    auto *ratio = editor(query.mix == L"auto" ? L"" : query.mix,
                         {{L"auto","Auto"}, {L"50/50","50/50"}, {L"60/40","60/40"}, {L"70/30","70/30"}, {L"80/20","80/20"},
                          {L"90/10","90/10"}}, FilterInput::Free, 108);
    ratio->GetTextCtrl()->SetHint("Auto");
    mix_line->Add(mixed, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
    mix_line->Add(dlg.label(_L("Mixed filament")), 1, wxALIGN_CENTER_VERTICAL);
    mix_line->Add(dlg.label("mix:auto"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
    mix_line->Add(ratio);
    left->Add(mix_line, 0, wxEXPAND | wxTOP, gap);

    auto *status = new wxStaticText(&dlg, wxID_ANY, _L("Matches"), wxDefaultPosition, dlg.FromDIP(wxSize(526, 20)),
                                    wxST_ELLIPSIZE_END | wxST_NO_AUTORESIZE);
    right->Add(status, 0, wxBOTTOM, gap);
    auto *list = new wxListCtrl(&dlg, wxID_ANY, wxDefaultPosition, dlg.FromDIP(wxSize(526, 290)),
                                wxLC_REPORT | wxLC_SINGLE_SEL | wxBORDER_SIMPLE);
    list->AppendColumn(_L("Color"), wxLIST_FORMAT_LEFT, dlg.FromDIP(102));
    list->AppendColumn(wxString(L"ΔE"), wxLIST_FORMAT_RIGHT, dlg.FromDIP(55));
    list->AppendColumn(_L("Filament"), wxLIST_FORMAT_LEFT, dlg.FromDIP(340));
    const int side = dlg.FromDIP(14);
    auto *swatches = new wxImageList(side, side);
    list->AssignImageList(swatches, wxIMAGE_LIST_SMALL);
    right->Add(list, 1, wxEXPAND);
    auto detail = [&] {
        auto *text = new wxStaticText(&dlg, wxID_ANY, "", wxDefaultPosition, dlg.FromDIP(wxSize(526, 22)),
                                      wxST_ELLIPSIZE_END | wxST_NO_AUTORESIZE);
        right->Add(text, 0, wxEXPAND | wxTOP, gap / 2);
        return text;
    };
    auto *line_a = detail();
    auto *line_b = detail();
    auto *actions = new wxBoxSizer(wxHORIZONTAL);
    auto *add_mix = dlg.button(_L("Add Mixed Filament"));
    actions->Add(add_mix, 2, wxRIGHT, gap);
    auto *use_a = dlg.button(_L("Select"));
    auto *use_b = dlg.button(_L("Select B"));
    actions->Add(use_a, 1, wxRIGHT, gap);
    actions->Add(use_b, 1);
    right->Add(actions, 0, wxTOP | wxEXPAND, gap);
    auto *help = detail();
    auto *summary = dlg.input("", 526);
    summary->GetTextCtrl()->SetEditable(false);
    right->Add(summary, 0, wxEXPAND | wxTOP, gap / 2);

    std::vector<Match> matches;
    const auto pattern = filament_format(false);
    const auto description = [&](const Row &row) {
        return row.uuid.empty() ? row.slot + L" " + row.name : FilamentPicker::format(pattern, row, labels);
    };
    auto selected = [&]() -> const Match * {
        const auto i = list->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
        return i >= 0 && size_t(i) < matches.size() ? &matches[i] : nullptr;
    };
    auto describe = [&] {
        const auto *match = selected();
        const auto *a = match ? row_at(rows, match->index) : nullptr;
        const auto *b = match ? row_at(rows, match->second) : nullptr;
        auto show = [&](wxStaticText *line, const Row *row, bool second) {
            std::wstring text;
            if (row) {
                if (b) {
                    const int share = second ? 100 - match->first_percent : match->first_percent;
                    text = (second ? L"B  " : L"A  ") + std::to_wstring(share) + L"%  ";
                }
                text += description(*row);
            }
            line->SetLabelText(text);
            line->SetToolTip(text);
        };
        show(line_a, a, false);
        show(line_b, b, true);
        add_mix->Enable(b != nullptr);
        use_a->Enable(a != nullptr);
        use_b->Enable(b != nullptr);
    };
    enum class Pick { Result, First, Second };
    auto choose = [&](Pick what) {
        const auto *match = selected();
        if (!match || (what == Pick::Second && match->second < 0)) return;
        choice = *match;
        if (what != Pick::Result) {
            if (what == Pick::Second) choice.index = choice.second;
            choice.second = -1;
        }
        dlg.EndModal(wxID_OK);
    };
    add_mix->Bind(wxEVT_BUTTON, [&](wxCommandEvent &) { choose(Pick::Result); });
    use_a->Bind(wxEVT_BUTTON, [&](wxCommandEvent &) { choose(Pick::First); });
    use_b->Bind(wxEVT_BUTTON, [&](wxCommandEvent &) { choose(Pick::Second); });
    list->Bind(wxEVT_LIST_ITEM_SELECTED, [&](wxListEvent &) { describe(); });
    list->Bind(wxEVT_LIST_ITEM_ACTIVATED, [&](wxListEvent &) { choose(Pick::Result); });
    wxString result;
    auto refresh = [&] {
        const bool mix = mixed->GetValue();
        ratio->Enable(mix);
        query.words = words->value();
        query.material = material->value();
        query.manufacturer = brand->value();
        query.availability = stock->value();
        query.position = position->value();
        query.color_type = kind->value();
        query.profile = assigned->value();
        query.compatible = compatible->value();
        query.minimum = minimum->value();
        query.maximum = maximum->value();
        query.color = hex->value();
        if (!query.color.empty() && query.color.front() != L'#') query.color.insert(0, 1, L'#');
        query.mix = mix ? ratio->value() : L"";
        if (mix && query.mix.empty()) query.mix = L"auto";
        query.tolerance = tolerance->value();
        result = query.serialize();
        auto parsed = parse(result.ToStdWstring());
        for (auto *field : editors)
            if (!field->valid()) parsed.error = field->value();
        for (auto *field : {minimum, maximum, tolerance, ratio, hex})
            if (field->IsEnabled() && field->value().find_first_of(L" \t") != std::wstring::npos)
                parsed.error = field->value();
        parsed.words = wxString(parsed.words).Lower().ToStdWstring();
        // The free-text search can itself include a complete mix command.
        matches = FilamentPicker::find(rows, parsed);
        const auto count = wxString::Format("%zu", matches.size());
        const bool recipes = !parsed.mix.empty();
        status->SetLabelText(parsed.error.empty() ? (recipes ? _L("Estimated mixtures") : _L("Matches")) + "  " + count :
                             _L("Invalid filter") + "  " + wxString(parsed.error).Left(34));
        help->SetLabelText(recipes ? _L("F6: results    Enter: add mix    OK: apply filters") :
                                     _L("F6: results    Enter: select    OK: apply filters"));
        summary->GetTextCtrl()->ChangeValue(result);
        summary->GetTextCtrl()->SetHint(_L("Search"));
        dlg.buttons->GetOK()->Enable(parsed.error.empty());
        add_mix->Show(recipes);
        use_b->Show(recipes);
        use_a->SetLabel(recipes ? _L("Select A") : _L("Select"));
        list->Freeze();
        list->DeleteAllItems();
        swatches->RemoveAll();
        std::map<std::wstring, int> icons;
        for (const auto &match : matches) {
            const auto *a = row_at(rows, match.index);
            const auto *b = row_at(rows, match.second);
            const auto &color = b ? match.predicted : a->color;
            int icon = -1;
            if (valid_color(color)) {
                if (!icons.count(color)) {
                    wxBitmap bitmap(side, side);
                    wxMemoryDC dc(bitmap);
                    dc.SetBackground(wxBrush(wxColour(wxString(color))));
                    dc.Clear();
                    dc.SelectObject(wxNullBitmap);
                    icons[color] = swatches->Add(bitmap);
                }
                icon = icons.at(color);
            }
            const auto index = list->InsertItem(list->GetItemCount(), color, icon);
            list->SetItemTextColour(index, wxGetApp().dark_mode() ? wxColour("#E6E9ED") : wxColour("#26282B"));
            if (match.distance) list->SetItem(index, 1, wxString::Format("%.1f", *match.distance));
            const auto short_name = [](const Row &row) {
                return (row.slot.empty() ? L"" : row.slot + L" ") + row.name;
            };
            const auto name = b ? std::to_wstring(match.first_percent) + L"/" +
                                  std::to_wstring(100 - match.first_percent) + L"  " +
                                  short_name(*a) + L" + " + short_name(*b) : description(*a);
            list->SetItem(index, 2, name);
        }
        if (!matches.empty()) {
            const int state = wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED;
            list->SetItemState(0, state, state);
            list->EnsureVisible(0);
        }
        list->Thaw();
        describe();
        dlg.Layout();
    };
    for (auto *field : editors)
        field->GetTextCtrl()->Bind(wxEVT_TEXT, [&](wxCommandEvent &e) { refresh(); e.Skip(); });
    mixed->Bind(wxEVT_TOGGLEBUTTON, [&](wxCommandEvent &e) {
        if (mixed->GetValue() && hex->value().empty() && valid_color(project.ToStdWstring()))
            hex->GetTextCtrl()->ChangeValue(project);
        refresh();
        e.Skip();
    });
    dlg.Bind(wxEVT_MOVE, [editors](wxMoveEvent &e) {
        for (auto *field : editors) field->close();
        e.Skip();
    });
    dlg.Bind(wxEVT_CHAR_HOOK, [&](wxKeyEvent &e) {
        const int key = e.GetKeyCode();
        if (key == WXK_ESCAPE) {
            for (auto *field : editors)
                if (field->close()) return;
            e.Skip();
        } else if (key == WXK_F6) {
            for (auto *field : editors) field->close();
            if (list->HasFocus()) words->GetTextCtrl()->SetFocus();
            else list->SetFocus();
        } else if ((key == WXK_RETURN || key == WXK_NUMPAD_ENTER) && (list->HasFocus() || e.ControlDown())) {
            choose(e.ShiftDown() ? Pick::Second : Pick::Result);
        } else e.Skip();
    });
    refresh();
    words->GetTextCtrl()->SetFocus();
    if (!dlg.show()) return {};
    return result;
}
} // namespace Slic3r::GUI
