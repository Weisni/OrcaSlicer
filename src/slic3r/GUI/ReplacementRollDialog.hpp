#pragma once
#include <algorithm>
#include <vector>
#include <utility>
#include <wx/control.h>
#include <wx/dc.h>
#include <wx/dialog.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/vlbox.h>

namespace Slic3r::GUI {

struct ReplacementRollChoice {
    wxString label;
    wxColour color;
};

struct ReplacementRollPalette {
    wxColour background, text, selected_background, selected_text;
};

inline ReplacementRollPalette replacement_roll_palette(bool dark)
{
    // Paint both colors: the native Windows list can otherwise pair a dark-mode
    // foreground with a light selection background.
    return dark ? ReplacementRollPalette{wxColour(35, 38, 42), wxColour(242, 242, 242), wxColour(28, 91, 135), *wxWHITE}
                : ReplacementRollPalette{*wxWHITE, wxColour(27, 30, 34), wxColour(218, 234, 248), wxColour(19, 39, 55)};
}

class ReplacementRollList : public wxVListBox
{
public:
    ReplacementRollList(wxWindow* parent, std::vector<ReplacementRollChoice> choices, bool dark)
        : wxVListBox(parent), m_choices(std::move(choices)), m_palette(replacement_roll_palette(dark))
    {
        SetBackgroundColour(m_palette.background);
        SetForegroundColour(m_palette.text);
        SetItemCount(m_choices.size());
        SetSelection(0);
        const int shown = static_cast<int>(std::min<std::size_t>(m_choices.size(), 8));
        SetMinSize(wxSize(FromDIP(460), shown * OnMeasureItem(0) + FromDIP(4)));
    }

protected:
    wxCoord OnMeasureItem(std::size_t) const override
    {
        return std::max(GetCharHeight() + FromDIP(8), FromDIP(28));
    }

    void OnDrawBackground(wxDC& dc, const wxRect& rect, std::size_t index) const override
    {
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(IsSelected(index) ? m_palette.selected_background : m_palette.background));
        dc.DrawRectangle(rect);
    }

    void OnDrawItem(wxDC& dc, const wxRect& rect, std::size_t index) const override
    {
        const auto& choice = m_choices[index];
        const wxColour text = IsSelected(index) ? m_palette.selected_text : m_palette.text;
        const int margin = FromDIP(8), chip = FromDIP(16);
        const bool roll_row = index >= 2;
        if (roll_row && choice.color.IsOk()) {
            dc.SetPen(wxPen(text));
            dc.SetBrush(wxBrush(choice.color));
            dc.DrawRectangle(rect.x + margin, rect.y + (rect.height - chip) / 2, chip, chip);
        }
        wxRect label = rect;
        const int indent = roll_row ? 2 * margin + chip : margin;
        label.x += indent;
        label.width = std::max(0, rect.width - indent - margin);
        dc.SetFont(GetFont());
        dc.SetTextForeground(text);
        dc.DrawLabel(wxControl::Ellipsize(choice.label, dc, wxELLIPSIZE_END, label.width),
                     label, wxALIGN_CENTER_VERTICAL);
    }

private:
    std::vector<ReplacementRollChoice> m_choices;
    ReplacementRollPalette m_palette;
};

inline int choose_replacement_roll(wxWindow* parent, const wxString& message, const wxString& title,
                                  std::vector<ReplacementRollChoice> choices, bool dark)
{
    wxDialog dialog(parent, wxID_ANY, title);
    const auto palette = replacement_roll_palette(dark);
    dialog.SetBackgroundColour(palette.background);
    dialog.SetForegroundColour(palette.text);

    auto* layout = new wxBoxSizer(wxVERTICAL);
    const int margin = dialog.FromDIP(12);
    auto* explanation = new wxStaticText(&dialog, wxID_ANY, message);
    explanation->SetForegroundColour(palette.text);
    explanation->Wrap(dialog.FromDIP(480));
    layout->Add(explanation, 0, wxEXPAND | wxALL, margin);

    auto* list = new ReplacementRollList(&dialog, std::move(choices), dark);
    list->SetName(title);
    layout->Add(list, 1, wxEXPAND | wxLEFT | wxRIGHT, margin);
    layout->Add(dialog.CreateStdDialogButtonSizer(wxOK | wxCANCEL), 0, wxALIGN_RIGHT | wxALL, margin);

    dialog.SetSizerAndFit(layout);
    dialog.CentreOnParent();
    list->Bind(wxEVT_LISTBOX_DCLICK, [&dialog](wxCommandEvent&) { dialog.EndModal(wxID_OK); });
    list->SetFocus();
    return dialog.ShowModal() == wxID_OK ? list->GetSelection() : wxNOT_FOUND;
}

} // namespace Slic3r::GUI
