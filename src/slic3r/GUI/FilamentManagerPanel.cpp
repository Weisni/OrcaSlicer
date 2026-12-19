#include "I18N.hpp"
#include "FilamentManagerPanel.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <sstream>

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/choicdlg.h>
#include <wx/clipbrd.h>
#include <wx/cmndata.h>
#include <wx/dataobj.h>
#include <wx/dataview.h>
#include <wx/dc.h>
#include <wx/dialog.h>
#include <wx/display.h>
#include <wx/icon.h>
#include <wx/msgdlg.h>
#include <wx/scrolwin.h>
#include <wx/settings.h>
#include <wx/srchctrl.h>
#include <wx/simplebook.h>
#include <wx/sizer.h>
#include <wx/statbmp.h>
#include <wx/statbox.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/tokenzr.h>
#include <wx/treectrl.h>
#include <wx/treelist.h>
#include <wx/wrapsizer.h>

#include "BitmapComboBox.hpp"
#include "ColorPickerDialog.hpp"
#include "GUI_App.hpp"
#include "GUI_Utils.hpp"
#include "CustomerOrderDialogs.hpp"
#include "CustomerInvoiceDialog.hpp"
#include "FilamentAllocationDialog.hpp"
#include "FilamentInventoryService.hpp"
#include "HaInventoryDemo.hpp"
#include "HaInventoryExplicit.hpp"
#include "HaInventoryAuthority.hpp"
#include "HaMaterialProvider.hpp"
#include "FilamentSpoolEditor.hpp"
#include "Widgets/Button.hpp"
#include "Widgets/StateColor.hpp"
#include "Widgets/TabCtrl.hpp"
#include "wxExtensions.hpp"

namespace Slic3r::GUI {

namespace {

using namespace FilamentInventory;

std::string make_operation_key(const char *prefix, const std::string &entity_id)
{
    static std::atomic<std::uint64_t> sequence {0};
    const auto now = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    return std::string(prefix) + ":" + entity_id + ":" + std::to_string(now) + ":" +
           std::to_string(sequence.fetch_add(1, std::memory_order_relaxed));
}

bool parse_number(wxString text, double &value)
{
    text.Trim(true).Trim(false);
    text.Replace(",", ".");
    wxString normalized = text;
    normalized.Replace(",", ".");
    return !normalized.empty() && normalized.ToCDouble(&value) && std::isfinite(value);
}

bool grams_to_milligrams(double grams, Milligrams &result)
{
    const long double milligrams = static_cast<long double>(grams) * 1'000.0L;
    if (!std::isfinite(grams) || milligrams < 0.0L ||
        milligrams > static_cast<long double>(std::numeric_limits<Milligrams>::max()))
        return false;
    result = static_cast<Milligrams>(std::llround(milligrams));
    return true;
}

bool currency_to_micros(wxString text, MoneyMicros &result)
{
    double amount = 0.0;
    if (!parse_number(text, amount) || amount < 0.0)
        return false;
    const long double micros = static_cast<long double>(amount) * 1'000'000.0L;
    if (micros > static_cast<long double>(std::numeric_limits<MoneyMicros>::max()))
        return false;
    result = static_cast<MoneyMicros>(std::llround(micros));
    return true;
}

wxString format_weight(Milligrams milligrams, bool show_sign = false)
{
    const double grams = static_cast<double>(milligrams) / 1'000.0;
    if (show_sign)
        return wxString::Format("%+.1f g", grams);
    return wxString::Format("%.1f g", grams);
}

wxString format_money(MoneyMicros micros, const std::string &currency = "EUR")
{
    return wxString::Format("%.2f %s", micros / 1'000'000.0, from_u8(currency));
}

wxString format_optional_money(
    const std::optional<MoneyMicros> &micros, const std::string &currency = "EUR")
{
    return micros ? format_money(*micros, currency) : wxString::FromUTF8("\xE2\x80\x94");
}

wxString format_duration(std::int64_t seconds)
{
    if (seconds <= 0)
        return wxString::FromUTF8("\xE2\x80\x94");
    const std::int64_t rounded_minutes = (seconds + 30) / 60;
    const std::int64_t hours = rounded_minutes / 60;
    const std::int64_t minutes = rounded_minutes % 60;
    return hours > 0 ?
               wxString::Format("%lld h %02lld min",
                                static_cast<long long>(hours),
                                static_cast<long long>(minutes)) :
               wxString::Format("%lld min", static_cast<long long>(minutes));
}

wxString format_tracked_duration(
    const std::optional<std::int64_t> &seconds)
{
    if (!seconds)
        return wxString::FromUTF8("\xE2\x80\x94");
    if (*seconds < 60)
        return wxString::Format(
            "%lld sec", static_cast<long long>(*seconds));
    return format_duration(*seconds);
}

wxString em_dash()
{
    return wxString::FromUTF8("\xE2\x80\x94");
}

wxString em_dash_separator()
{
    return wxString::FromUTF8(" \xE2\x80\x94 ");
}

wxString mark_estimate(wxString value, bool fully_confirmed)
{
    return fully_confirmed || value == em_dash() ?
               value :
               wxString::FromUTF8("\xE2\x89\x88 ") + value;
}

std::optional<Milligrams> warning_threshold(const Spool &spool)
{
    if (spool.warning_mode == WarningMode::none)
        return std::nullopt;
    if (spool.warning_mode == WarningMode::grams)
        return spool.warning_value;

    const long double value =
        static_cast<long double>(spool.nominal_capacity_mg) *
        static_cast<long double>(spool.warning_value) / 10'000.0L;
    return static_cast<Milligrams>(std::llround(value));
}

bool is_low_stock(const Spool &spool)
{
    if (spool.reserved_weight_mg > spool.current_weight_mg)
        return true;
    const std::optional<Milligrams> threshold = warning_threshold(spool);
    return threshold && spool.available_weight_mg <= *threshold;
}

long fill_level_percent(const Spool &spool)
{
    if (spool.nominal_capacity_mg <= 0)
        return 0;

    const long double percentage =
        static_cast<long double>(spool.current_weight_mg) * 100.0L /
        static_cast<long double>(spool.nominal_capacity_mg);
    return static_cast<long>(std::llround(std::clamp(percentage, 0.0L, 100.0L)));
}

wxString warning_description(const Spool &spool)
{
    if (spool.current_weight_mg < 0)
        return _L("Negative book balance") + ": " + format_weight(spool.current_weight_mg);
    if (spool.reserved_weight_mg > spool.current_weight_mg)
        return _L("Reservation shortfall") + ": " +
               format_weight(spool.reserved_weight_mg - spool.current_weight_mg);
    const std::optional<Milligrams> threshold = warning_threshold(spool);
    if (!threshold)
        return _L("Off");

    wxString threshold_text = spool.warning_mode == WarningMode::grams ?
                              format_weight(*threshold) :
                              wxString::Format("%.1f%%", static_cast<double>(spool.warning_value) / 100.0);
    return is_low_stock(spool) ? _L("Low") + " (" + threshold_text + ")" : threshold_text;
}

void append_row(wxDataViewListCtrl *list, std::initializer_list<wxString> cells)
{
    wxVector<wxVariant> values;
    values.reserve(cells.size());
    for (const wxString &cell : cells)
        values.emplace_back(cell);
    list->AppendItem(values);
}

void style_data_view(wxDataViewCtrl *list)
{
    list->SetRowHeight(list->FromDIP(42));
    wxGetApp().UpdateDVCDarkUI(list);
    list->SetBackgroundColour(StateColor::darkModeColorFor(wxColour("#FFFFFF")));
    list->SetForegroundColour(StateColor::darkModeColorFor(wxColour("#262E30")));
    list->SetAlternateRowColour(StateColor::darkModeColorFor(wxColour("#F8F8F8")));
}

wxString customer_order_label(const CustomerOrder &order)
{
    wxString label = from_u8(order.order_number);
    if (!order.title.empty()) {
        if (!label.empty())
            label += em_dash_separator();
        label += from_u8(order.title);
    }
    return label;
}

int customer_order_status_rank(CustomerOrderStatus status)
{
    switch (status) {
    case CustomerOrderStatus::active:    return 0;
    case CustomerOrderStatus::draft:     return 1;
    case CustomerOrderStatus::completed: return 2;
    case CustomerOrderStatus::cancelled: return 3;
    }
    return 4;
}

wxString customer_order_status_label(const CustomerOrder &order)
{
    wxString label;
    switch (order.status) {
    case CustomerOrderStatus::active:    label = _L("Active"); break;
    case CustomerOrderStatus::draft:     label = _L("Draft"); break;
    case CustomerOrderStatus::completed: label = _L("Completed"); break;
    case CustomerOrderStatus::cancelled: label = _L("Cancelled"); break;
    }
    return label + (order.archived ? " / " + _L("Archived") : wxString {});
}

// Keep the status readable without relying on colour alone, including selection
// and archived records. The stored value remains the full accessible label.
class OrderStatusRenderer : public wxDataViewCustomRenderer
{
public:
    explicit OrderStatusRenderer(wxWindow *view)
        : wxDataViewCustomRenderer("string", wxDATAVIEW_CELL_INERT), m_view(view) {}

    bool SetValue(const wxVariant &value) override { m_label = value.GetString(); return true; }
    bool GetValue(wxVariant &value) const override { value = m_label; return true; }
    wxSize GetSize() const override
    {
        const wxSize text_size = m_view->GetTextExtent(m_label);
        return wxSize(text_size.x + m_view->FromDIP(16),
                      std::max(m_view->FromDIP(30), text_size.y + m_view->FromDIP(10)));
    }
#if wxUSE_ACCESSIBILITY
    wxString GetAccessibleDescription() const override { return m_label; }
#endif
    bool Render(wxRect cell, wxDC *dc, int) override
    {
        const bool dark = wxGetApp().dark_mode();
        wxColour background(dark ? "#41464F" : "#EEF0F4");
        wxColour foreground(dark ? "#D7DBE3" : "#4C5668");
        if (m_label.StartsWith(_L("Active"))) {
            background = wxColour(dark ? "#184C48" : "#DCF4EF");
            foreground = wxColour(dark ? "#80E3CF" : "#006B5C");
        } else if (m_label.StartsWith(_L("Completed"))) {
            background = wxColour(dark ? "#263F59" : "#E6EFFA");
            foreground = wxColour(dark ? "#A7CFFC" : "#24598A");
        } else if (m_label.StartsWith(_L("Cancelled"))) {
            background = wxColour(dark ? "#523D38" : "#F9EBE6");
            foreground = wxColour(dark ? "#EDB7A6" : "#8A4A35");
        }
        const int padding = m_view->FromDIP(8);
        const wxSize text_size = dc->GetTextExtent(m_label);
        const int height = std::min(cell.height, text_size.y + m_view->FromDIP(10));
        const int width = std::min(cell.width, text_size.x + 2 * padding);
        const wxRect badge(cell.x, cell.y + (cell.height - height) / 2, width, height);
        wxDCBrushChanger brush(*dc, wxBrush(background));
        wxDCPenChanger pen(*dc, *wxTRANSPARENT_PEN);
        wxDCTextColourChanger text_colour(*dc, foreground);
        dc->DrawRoundedRectangle(badge, m_view->FromDIP(5));
        const wxString text = wxControl::Ellipsize(m_label, *dc, wxELLIPSIZE_END,
                                                  std::max(1, width - 2 * padding));
        dc->DrawText(text, badge.x + padding, badge.y + (height - text_size.y) / 2);
        return true;
    }
private:
    wxWindow *m_view;
    wxString m_label;
};

Button *management_button(wxWindow *parent, const wxString &label, bool primary = false)
{
    auto *button = new Button(parent, label);
    button->SetStyle(primary ? ButtonStyle::Confirm : ButtonStyle::Regular, ButtonType::Window);
    button->SetMinSize(parent->FromDIP(wxSize(-1, 32)));
    return button;
}

wxStaticText *add_summary_card(wxWindow *parent, wxBoxSizer *row, const wxString &caption)
{
    auto *card = new wxPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE);
    const wxColour background = StateColor::darkModeColorFor(wxColour("#F8F8F8"));
    card->SetBackgroundColour(background);

    auto *card_sizer = new wxBoxSizer(wxVERTICAL);
    auto *caption_text = new wxStaticText(card, wxID_ANY, caption);
    caption_text->SetBackgroundColour(background);
    caption_text->SetForegroundColour(
        StateColor::darkModeColorFor(wxColour("#6B6B6B")));
    auto *value = new wxStaticText(card, wxID_ANY, "0");
    value->SetBackgroundColour(background);
    value->SetForegroundColour(StateColor::darkModeColorFor(wxColour("#262E30")));
    wxFont value_font = value->GetFont();
    value_font.SetWeight(wxFONTWEIGHT_BOLD);
    value_font.SetPointSize(value_font.GetPointSize() + 2);
    value->SetFont(value_font);

    card_sizer->Add(caption_text, 0, wxBOTTOM, parent->FromDIP(4));
    card_sizer->Add(value);
    card->SetSizer(card_sizer);
    card_sizer->SetSizeHints(card);

    row->Add(card, 1, wxEXPAND | wxALL, parent->FromDIP(6));
    return value;
}

class SpoolEditorDialog : public wxDialog
{
public:
    SpoolEditorDialog(
        wxWindow *parent, const Spool *spool, const SpoolInput *defaults = nullptr,
        const std::vector<SpoolIdentifierInput> *identifier_defaults = nullptr)
        : wxDialog(parent, wxID_ANY, spool ? _L("Edit filament spool") : _L("Add filament spool"),
                   wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
        , m_create(spool == nullptr)
    {
        auto *root = new wxBoxSizer(wxVERTICAL);
        auto *description = new wxStaticText(
            this, wxID_ANY,
            _L("Describe the physical spool and its current stock. The selected sRGB colour is stored with the spool."));
        description->Wrap(FromDIP(720));
        root->Add(description, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(16));

        auto *columns = new wxBoxSizer(wxHORIZONTAL);
        auto *left_column = new wxBoxSizer(wxVERTICAL);
        auto *right_column = new wxBoxSizer(wxVERTICAL);

        const auto make_grid = [this]() {
            auto *grid = new wxFlexGridSizer(2, FromDIP(8), FromDIP(12));
            grid->AddGrowableCol(1, 1);
            return grid;
        };
        const auto add_text_row =
            [this](wxFlexGridSizer *grid, const wxString &label, wxTextCtrl *&control,
                   const wxString &value = {}) {
                grid->Add(new wxStaticText(this, wxID_ANY, label), 0, wxALIGN_CENTER_VERTICAL);
                control = new wxTextCtrl(
                    this, wxID_ANY, value, wxDefaultPosition, wxSize(FromDIP(250), -1));
                grid->Add(control, 1, wxEXPAND);
            };

        auto *basic_box = new wxStaticBoxSizer(wxVERTICAL, this, _L("Spool details"));
        auto *basic_grid = make_grid();
        add_text_row(basic_grid, _L("Name"), m_name);
        add_text_row(basic_grid, _L("Manufacturer"), m_manufacturer);
        add_text_row(basic_grid, _L("Material type"), m_material);
        basic_grid->Add(
            new wxStaticText(this, wxID_ANY, _L("sRGB colour")), 0, wxALIGN_CENTER_VERTICAL);
        auto *color_row = new wxBoxSizer(wxHORIZONTAL);
        m_color_swatch = new wxPanel(
            this, wxID_ANY, wxDefaultPosition, wxSize(FromDIP(38), FromDIP(24)),
            wxBORDER_SIMPLE);
        m_color_swatch->SetMinSize(wxSize(FromDIP(38), FromDIP(24)));
        m_color_swatch->SetToolTip(_L("Click to choose the spool colour"));
        m_color_text = new wxStaticText(this, wxID_ANY, "#FFFFFF");
        m_color_text->SetMinSize(wxSize(FromDIP(72), -1));
        m_color_button = new wxButton(this, wxID_ANY, _L("Choose..."));
        m_color_button->SetToolTip(_L("Open the system sRGB colour picker"));
        color_row->Add(m_color_swatch, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
        color_row->Add(m_color_text, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
        color_row->Add(m_color_button, 1, wxALIGN_CENTER_VERTICAL);
        basic_grid->Add(color_row, 1, wxEXPAND);
        basic_box->Add(basic_grid, 1, wxEXPAND | wxALL, FromDIP(10));
        left_column->Add(basic_box, 0, wxEXPAND | wxBOTTOM, FromDIP(10));

        auto *stock_box = new wxStaticBoxSizer(wxVERTICAL, this, _L("Stock and properties"));
        auto *stock_grid = make_grid();
        add_text_row(stock_grid, _L("Nominal fill (g)"), m_capacity, "1000");
        add_text_row(stock_grid, _L("Current fill (g)"), m_remaining, "1000");
        add_text_row(stock_grid, _L("Diameter (mm)"), m_diameter, "1.75");
        add_text_row(stock_grid, _L("Density (g/cm³)"), m_density, "1.24");
        stock_box->Add(stock_grid, 1, wxEXPAND | wxALL, FromDIP(10));
        left_column->Add(stock_box, 0, wxEXPAND);

        auto *warning_box = new wxStaticBoxSizer(wxVERTICAL, this, _L("Low-stock warning"));
        auto *warning_grid = make_grid();
        warning_grid->Add(
            new wxStaticText(this, wxID_ANY, _L("Warning type")), 0, wxALIGN_CENTER_VERTICAL);
        m_warning_mode = new wxChoice(this, wxID_ANY);
        m_warning_mode->Append(_L("Off"));
        m_warning_mode->Append(_L("Grams"));
        m_warning_mode->Append(_L("Percent"));
        m_warning_mode->SetSelection(0);
        warning_grid->Add(m_warning_mode, 1, wxEXPAND);
        warning_grid->Add(
            new wxStaticText(this, wxID_ANY, _L("Warning threshold")),
            0, wxALIGN_CENTER_VERTICAL);
        auto *warning_value_row = new wxBoxSizer(wxHORIZONTAL);
        m_warning_value = new wxTextCtrl(
            this, wxID_ANY, "0", wxDefaultPosition, wxSize(FromDIP(180), -1));
        m_warning_unit = new wxStaticText(this, wxID_ANY, {});
        m_warning_unit->SetMinSize(wxSize(FromDIP(16), -1));
        warning_value_row->Add(m_warning_value, 1, wxRIGHT, FromDIP(8));
        warning_value_row->Add(m_warning_unit, 0, wxALIGN_CENTER_VERTICAL);
        warning_grid->Add(warning_value_row, 1, wxEXPAND);
        warning_box->Add(warning_grid, 0, wxEXPAND | wxALL, FromDIP(10));
        auto *warning_help = new wxStaticText(
            this, wxID_ANY,
            _L("Show a warning when the available material reaches this limit."));
        warning_help->Wrap(FromDIP(300));
        warning_box->Add(
            warning_help, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(10));
        right_column->Add(warning_box, 0, wxEXPAND | wxBOTTOM, FromDIP(10));

        auto *advanced_box = new wxStaticBoxSizer(wxVERTICAL, this, _L("Advanced"));
        auto *advanced_grid = make_grid();
        add_text_row(advanced_grid, _L("Exact material preset name"), m_preset_id);
        auto *choose_preset = new wxButton(this, wxID_ANY, "Choose installed material preset");
        advanced_grid->Add(choose_preset); advanced_grid->AddSpacer(1);
        choose_preset->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) {
            wxArrayString choices;
            for(const auto &preset:wxGetApp().preset_bundle->filaments)
                if(preset.is_visible && preset.is_compatible &&
                   preset.config.opt_string("filament_type", 0u) == std::string(m_material->GetValue().ToUTF8().data()))
                    choices.Add(from_u8(preset.name));
            if (choices.empty()) {
                wxMessageBox("No installed compatible profile matches this material type. Enter the material type first, or install its profile.",
                    "Material profile", wxOK | wxICON_INFORMATION, this);
                return;
            }
            wxSingleChoiceDialog picker(this,"Choose the exact installed filament/material preset", "Material profile", choices);
            if(picker.ShowModal()==wxID_OK) m_preset_id->SetValue(picker.GetStringSelection());
        });
        auto *identity_help = new wxStaticText(this,wxID_ANY,spool ? "Roll UUID: "+from_u8(spool->id) : "Roll UUID: generated automatically on Save. Publish the new roll through Synchronize HA inventory to create its label.");
        identity_help->Wrap(FromDIP(300));
        advanced_grid->Add(identity_help,0,wxEXPAND); advanced_grid->AddSpacer(1);
        add_text_row(
            advanced_grid, _L("Material price (EUR/kg)"), m_material_price, "20.00");
        advanced_box->Add(advanced_grid, 1, wxEXPAND | wxALL, FromDIP(10));
        right_column->Add(advanced_box, 0, wxEXPAND | wxBOTTOM, FromDIP(10));

        if (m_create) {
            auto *tags_box = new wxStaticBoxSizer(wxVERTICAL, this, _L("Tags (optional)"));
            auto *tags_grid = make_grid();
            add_text_row(tags_grid, _L("NFC tag UID"), m_nfc_uid);
            add_text_row(tags_grid, _L("Bambu RFID UID"), m_bambu_uid);
            tags_box->Add(tags_grid, 0, wxEXPAND | wxALL, FromDIP(10));
            auto *tag_help = new wxStaticText(
                this, wxID_ANY,
                _L("Tags can also be assigned later from the spool overview."));
            tag_help->Wrap(FromDIP(300));
            tags_box->Add(
                tag_help, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(10));
            right_column->Add(tags_box, 0, wxEXPAND);
            if (identifier_defaults != nullptr) {
                for (const SpoolIdentifierInput &identifier : *identifier_defaults) {
                    if (identifier.kind == IdentifierKind::nfc_uid)
                        m_nfc_uid->SetValue(from_u8(identifier.value));
                    else if (identifier.kind == IdentifierKind::bambu_tag_uid)
                        m_bambu_uid->SetValue(from_u8(identifier.value));
                }
            }
        }

        columns->Add(left_column, 1, wxEXPAND | wxRIGHT, FromDIP(10));
        columns->Add(right_column, 1, wxEXPAND);
        root->Add(columns, 1, wxEXPAND | wxALL, FromDIP(16));

        set_color(wxColour(255, 255, 255));
        m_color_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { choose_color(); });
        m_color_swatch->Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent &) { choose_color(); });
        m_warning_mode->Bind(
            wxEVT_CHOICE, [this](wxCommandEvent &) { update_warning_controls(); });

        if (defaults != nullptr) {
            m_manufacturer->SetValue(from_u8(defaults->manufacturer));
            m_material->SetValue(from_u8(defaults->material_type));
            m_name->SetValue(from_u8(defaults->name));
            m_preset_id->SetValue(from_u8(defaults->filament_preset_id));
            m_material_price->SetValue(wxString::Format(
                "%.2f", defaults->material_price_per_kg_micros / 1'000'000.0));
            m_diameter->SetValue(wxString::Format("%.3f", defaults->diameter_mm));
            m_density->SetValue(wxString::Format("%.3f", defaults->density_g_cm3));
            m_capacity->SetValue(
                wxString::Format("%.3f", defaults->nominal_capacity_mg / 1'000.0));
            m_remaining->SetValue(
                wxString::Format("%.3f", defaults->initial_weight_mg / 1'000.0));
            set_color_from_hex(from_u8(defaults->color_hex));
            m_warning_mode->SetSelection(
                defaults->warning_mode == WarningMode::none ? 0 :
                defaults->warning_mode == WarningMode::grams ? 1 : 2);
            if (defaults->warning_mode == WarningMode::grams)
                m_warning_value->SetValue(
                    wxString::Format("%.3f", defaults->warning_value / 1'000.0));
            else if (defaults->warning_mode == WarningMode::percent)
                m_warning_value->SetValue(
                    wxString::Format("%.2f", defaults->warning_value / 100.0));
        } else if (spool != nullptr) {
            m_manufacturer->SetValue(from_u8(spool->manufacturer));
            m_material->SetValue(from_u8(spool->material_type));
            m_name->SetValue(from_u8(spool->name));
            m_preset_id->SetValue(from_u8(spool->filament_preset_id));
            m_material_price->SetValue(wxString::Format(
                "%.2f", spool->material_price_per_kg_micros / 1'000'000.0));
            m_diameter->SetValue(wxString::Format("%.3f", spool->diameter_mm));
            m_density->SetValue(wxString::Format("%.3f", spool->density_g_cm3));
            m_capacity->SetValue(wxString::Format("%.3f", spool->nominal_capacity_mg / 1'000.0));
            m_remaining->SetValue(wxString::Format("%.3f", spool->current_weight_mg / 1'000.0));
            set_color_from_hex(from_u8(spool->color_hex));
            m_warning_mode->SetSelection(
                spool->warning_mode == WarningMode::none ? 0 :
                spool->warning_mode == WarningMode::grams ? 1 : 2);
            if (spool->warning_mode == WarningMode::grams)
                m_warning_value->SetValue(wxString::Format("%.3f", spool->warning_value / 1'000.0));
            else if (spool->warning_mode == WarningMode::percent)
                m_warning_value->SetValue(wxString::Format("%.2f", spool->warning_value / 100.0));
        }

        update_warning_controls();
        root->Add(
            CreateSeparatedButtonSizer(wxOK | wxCANCEL), 0,
            wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(12));
        SetSizerAndFit(root);
        SetMinSize(wxSize(FromDIP(760), GetSize().y));
        wxGetApp().UpdateDarkUI(this);
        set_color(m_color_value);
        CentreOnParent();
    }

    bool read(SpoolInput &input, std::vector<SpoolIdentifierInput> &identifiers, wxString &error) const
    {
        try {
            input.manufacturer     = into_u8(m_manufacturer->GetValue());
            input.material_type    = into_u8(m_material->GetValue());
            input.name             = into_u8(m_name->GetValue());
            input.filament_preset_id = into_u8(m_preset_id->GetValue());

            double diameter = 0.0;
            double density = 0.0;
            double capacity = 0.0;
            double remaining = 0.0;
            if (!parse_number(m_diameter->GetValue(), diameter) ||
                !parse_number(m_density->GetValue(), density) ||
                !parse_number(m_capacity->GetValue(), capacity) ||
                !parse_number(m_remaining->GetValue(), remaining))
                throw Error(ErrorCode::validation, "Diameter, density and fill levels must be valid numbers");

            input.diameter_mm   = diameter;
            input.density_g_cm3 = density;
            if (!grams_to_milligrams(capacity, input.nominal_capacity_mg) ||
                input.nominal_capacity_mg <= 0 ||
                !grams_to_milligrams(remaining, input.initial_weight_mg))
                throw Error(ErrorCode::validation, "Fill levels are outside the supported range");

            input.color_hex = canonical_color(
                ColorModel::hex,
                into_u8(m_color_value.GetAsString(wxC2S_HTML_SYNTAX)));
            if (!currency_to_micros(
                    m_material_price->GetValue(),
                    input.material_price_per_kg_micros))
                throw Error(
                    ErrorCode::validation,
                    "Material price must be a non-negative amount");
            input.price_currency = "EUR";

            const int warning_selection = m_warning_mode->GetSelection();
            input.warning_mode = warning_selection == 1 ? WarningMode::grams :
                                 warning_selection == 2 ? WarningMode::percent :
                                                          WarningMode::none;
            input.warning_value = 0;
            if (input.warning_mode != WarningMode::none) {
                double warning = 0.0;
                if (!parse_number(m_warning_value->GetValue(), warning) || warning < 0.0)
                    throw Error(ErrorCode::validation, "Warning threshold must be a non-negative number");
                if (input.warning_mode == WarningMode::grams) {
                    if (!grams_to_milligrams(warning, input.warning_value))
                        throw Error(ErrorCode::validation, "Warning threshold is outside the supported range");
                } else {
                    if (warning > 100.0)
                        throw Error(ErrorCode::validation, "Percentage warning threshold must not exceed 100");
                    input.warning_value = static_cast<std::int64_t>(std::llround(warning * 100.0));
                }
            }

            identifiers.clear();
            if (m_create && m_nfc_uid != nullptr && !m_nfc_uid->GetValue().Trim().empty())
                identifiers.push_back({IdentifierKind::nfc_uid, into_u8(m_nfc_uid->GetValue())});
            if (m_create && m_bambu_uid != nullptr && !m_bambu_uid->GetValue().Trim().empty())
                identifiers.push_back({IdentifierKind::bambu_tag_uid, into_u8(m_bambu_uid->GetValue())});
            return true;
        } catch (const std::exception &exception) {
            error = from_u8(exception.what());
            return false;
        }
    }

private:
    void choose_color()
    {
        const ColorRGBA initial(m_color_value.Red(), m_color_value.Green(), m_color_value.Blue(), static_cast<unsigned char>(255));
        ColorPickerDialog dialog(this, initial);
        if (dialog.ShowModal() == wxID_OK && dialog.selection()) {
            const auto &color = std::get<ColorRGBA>(*dialog.selection());
            set_color(wxColour(static_cast<unsigned char>(std::lround(color.r() * 255.f)),
                               static_cast<unsigned char>(std::lround(color.g() * 255.f)),
                               static_cast<unsigned char>(std::lround(color.b() * 255.f))));
        }
    }

    void set_color_from_hex(const wxString &hex)
    {
        const wxColour color(hex);
        if (color.IsOk())
            set_color(color);
    }

    void set_color(const wxColour &color)
    {
        if (!color.IsOk())
            return;

        m_color_value = color;
        if (m_color_text != nullptr)
            m_color_text->SetLabel(m_color_value.GetAsString(wxC2S_HTML_SYNTAX).Upper());
        if (m_color_swatch != nullptr) {
            m_color_swatch->SetBackgroundColour(m_color_value);
            m_color_swatch->Refresh();
        }
    }

    void update_warning_controls()
    {
        const int selection = m_warning_mode != nullptr ? m_warning_mode->GetSelection() : 0;
        if (m_warning_value != nullptr)
            m_warning_value->Enable(selection != 0);
        if (m_warning_unit != nullptr)
            m_warning_unit->SetLabel(selection == 1 ? "g" : selection == 2 ? "%" : wxString {});
    }

    bool        m_create {false};
    wxTextCtrl *m_manufacturer {nullptr};
    wxTextCtrl *m_material {nullptr};
    wxTextCtrl *m_name {nullptr};
    wxTextCtrl *m_preset_id {nullptr};
    wxTextCtrl *m_material_price {nullptr};
    wxTextCtrl *m_diameter {nullptr};
    wxTextCtrl *m_density {nullptr};
    wxTextCtrl *m_capacity {nullptr};
    wxTextCtrl *m_remaining {nullptr};
    wxColour    m_color_value {255, 255, 255};
    wxPanel    *m_color_swatch {nullptr};
    wxStaticText *m_color_text {nullptr};
    wxButton   *m_color_button {nullptr};
    wxChoice   *m_warning_mode {nullptr};
    wxTextCtrl *m_warning_value {nullptr};
    wxStaticText *m_warning_unit {nullptr};
    wxTextCtrl *m_nfc_uid {nullptr};
    wxTextCtrl *m_bambu_uid {nullptr};
};

class IdentifierEditorDialog : public wxDialog
{
public:
    IdentifierEditorDialog(
        wxWindow *parent, const Spool &spool, const std::vector<SpoolIdentifier> &identifiers)
        : wxDialog(parent, wxID_ANY, _L("Manage spool tags"), wxDefaultPosition, wxDefaultSize,
                   wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
    {
        wxString nfc_uids;
        wxString bambu_uids;
        for (const SpoolIdentifier &identifier : identifiers) {
            wxString *target = identifier.kind == IdentifierKind::nfc_uid ? &nfc_uids :
                               identifier.kind == IdentifierKind::bambu_tag_uid ? &bambu_uids :
                                                                                 nullptr;
            if (target == nullptr)
                continue;
            if (!target->empty())
                *target += "\n";
            *target += from_u8(identifier.value);
        }

        auto *root = new wxBoxSizer(wxVERTICAL);
        root->Add(new wxStaticText(
                      this, wxID_ANY,
                      _L("Enter one hardware UID per line. Empty fields remove the corresponding physical tag assignments.")),
                  0, wxEXPAND | wxALL, FromDIP(12));

        auto *grid = new wxFlexGridSizer(2, FromDIP(8), FromDIP(12));
        grid->AddGrowableCol(1, 1);
        grid->Add(new wxStaticText(this, wxID_ANY, _L("NFC tag UIDs")),
                  0, wxALIGN_TOP | wxTOP, FromDIP(4));
        m_nfc_uids = new wxTextCtrl(
            this, wxID_ANY, nfc_uids, wxDefaultPosition, wxSize(FromDIP(320), FromDIP(72)),
            wxTE_MULTILINE);
        grid->Add(m_nfc_uids, 1, wxEXPAND);
        grid->Add(new wxStaticText(this, wxID_ANY, _L("Bambu RFID UIDs")),
                  0, wxALIGN_TOP | wxTOP, FromDIP(4));
        m_bambu_uids = new wxTextCtrl(
            this, wxID_ANY, bambu_uids, wxDefaultPosition, wxSize(FromDIP(320), FromDIP(72)),
            wxTE_MULTILINE);
        grid->Add(m_bambu_uids, 1, wxEXPAND);
        root->Add(grid, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(12));

        root->Add(new wxStaticText(
                      this, wxID_ANY,
                      _L("NDEF payload for this spool:") + "\nquackslicer://spool/" +
                          from_u8(spool.id)),
                  0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(12));
        root->Add(CreateSeparatedButtonSizer(wxOK | wxCANCEL),
                  0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(12));
        SetSizerAndFit(root);
        SetMinSize(wxSize(FromDIP(520), GetSize().y));
        CentreOnParent();
    }

    std::vector<SpoolIdentifierInput> identifiers() const
    {
        std::vector<SpoolIdentifierInput> result;
        append_identifiers(result, IdentifierKind::nfc_uid, m_nfc_uids->GetValue());
        append_identifiers(result, IdentifierKind::bambu_tag_uid, m_bambu_uids->GetValue());
        return result;
    }

private:
    static void append_identifiers(
        std::vector<SpoolIdentifierInput> &target, IdentifierKind kind, wxString text)
    {
        text.Replace(";", "\n");
        wxStringTokenizer tokenizer(text, "\r\n", wxTOKEN_STRTOK);
        while (tokenizer.HasMoreTokens()) {
            wxString value = tokenizer.GetNextToken();
            value.Trim(true).Trim(false);
            if (!value.empty())
                target.push_back({kind, into_u8(value)});
        }
    }

    wxTextCtrl *m_nfc_uids {nullptr};
    wxTextCtrl *m_bambu_uids {nullptr};
};

wxString material_summary_label(const MaterialUsageSummary &summary)
{
    wxString label;
    if (!summary.manufacturer.empty())
        label = from_u8(summary.manufacturer);
    if (!summary.material_type.empty()) {
        if (!label.empty())
            label += wxString::FromUTF8(" \xC2\xB7 ");
        label += from_u8(summary.material_type);
    }
    if (!summary.filament_preset_id.empty()) {
        if (!label.empty())
            label += wxString::FromUTF8(" \xC2\xB7 ");
        label += from_u8(summary.filament_preset_id);
    }
    if (label.empty() && !summary.spool_name.empty())
        label = from_u8(summary.spool_name);
    return label.empty() ? _L("Unknown filament") : label;
}

wxString allocation_material_label(const Allocation &allocation)
{
    wxString label =
        _L("Filament") +
        wxString::Format(" %d", allocation.filament_index + 1);
    if (!allocation.spool_name.empty())
        label += em_dash_separator() + from_u8(allocation.spool_name);

    wxString metadata;
    for (const std::string *part : {
             &allocation.manufacturer, &allocation.material_type,
             &allocation.filament_preset_id}) {
        if (part->empty())
            continue;
        if (!metadata.empty())
            metadata += wxString::FromUTF8(" \xC2\xB7 ");
        metadata += from_u8(*part);
    }
    if (!metadata.empty())
        label += em_dash_separator() + metadata;
    return label;
}

wxBitmap material_color_swatch(
    wxWindow *window, const std::string &color_hex)
{
    const wxColour color(from_u8(color_hex));
    const std::string display_color =
        color.IsOk() ? color_hex : "#636363";
    const wxBitmap *swatch = get_extruder_color_icon(
        std::vector<std::string> {display_color}, false, "",
        window->FromDIP(24), window->FromDIP(18));
    return swatch != nullptr ? *swatch : wxNullBitmap;
}

class MaterialBreakdownDialog final : public wxDialog
{
public:
    MaterialBreakdownDialog(
        wxWindow *parent, Store &store,
        std::vector<FilamentInventory::PrintJob> jobs,
        const wxString &heading_label)
        : wxDialog(
              parent, wxID_ANY, _L("Material breakdown"),
              wxDefaultPosition, wxDefaultSize,
              wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
    {
        auto *root = new wxBoxSizer(wxVERTICAL);
        auto *heading = new wxStaticText(
            this, wxID_ANY, heading_label);
        wxFont heading_font = heading->GetFont();
        heading_font.SetWeight(wxFONTWEIGHT_BOLD);
        heading_font.SetPointSize(heading_font.GetPointSize() + 2);
        heading->SetFont(heading_font);
        root->Add(
            heading, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(14));

        auto *view_bar = new wxBoxSizer(wxHORIZONTAL);
        view_bar->Add(
            new wxStaticText(this, wxID_ANY, _L("View")),
            0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
        auto *view_choice = new wxChoice(this, wxID_ANY);
        view_choice->Append(_L("By print job"));
        view_choice->Append(_L("By amount"));
        view_choice->SetSelection(0);
        view_bar->Add(view_choice, 0, wxALIGN_CENTER_VERTICAL);
        view_bar->AddStretchSpacer();
        root->Add(
            view_bar, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(14));

        auto *value_hint = new wxStaticText(
            this, wxID_ANY,
            jobs.empty() ?
                _L("No tracked print jobs are assigned to this order.") :
                _L("Values marked with \xE2\x89\x88 include sliced estimates; "
                   "completed allocations use confirmed values. Discarded jobs "
                   "show their booking but are excluded from totals. Material "
                   "prices follow the referenced spool UUID; legacy currency "
                   "changes retain the booked price."));
        value_hint->Wrap(FromDIP(500));
        root->Add(
            value_hint, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP | wxBOTTOM,
            FromDIP(14));

        auto *views = new wxSimplebook(
            this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE);
        enum JobTreeColumn : unsigned int {
            job_material_column = 0,
            spool_uuid_column,
            price_per_kg_column,
            printer_column,
            duration_column,
            amount_column,
            material_cost_column,
            electricity_cost_column,
            total_cost_column,
            started_column,
            completed_column
        };
        auto *job_tree = new wxTreeListCtrl(
            views, wxID_ANY, wxDefaultPosition, wxDefaultSize,
            wxTL_DEFAULT_STYLE);
        job_tree->AppendColumn(
            _L("Print job / filament"), FromDIP(360), wxALIGN_LEFT);
        job_tree->AppendColumn(
            _L("Spool UUID"), FromDIP(290), wxALIGN_LEFT);
        job_tree->AppendColumn(
            _L("Price / kg"), FromDIP(125), wxALIGN_RIGHT);
        job_tree->AppendColumn(
            _L("Printer"), FromDIP(160), wxALIGN_LEFT);
        job_tree->AppendColumn(
            _L("Duration"), FromDIP(125), wxALIGN_RIGHT);
        job_tree->AppendColumn(
            _L("Amount"), FromDIP(130), wxALIGN_RIGHT);
        job_tree->AppendColumn(
            _L("Material cost"), FromDIP(130), wxALIGN_RIGHT);
        job_tree->AppendColumn(
            _L("Electricity estimate"), FromDIP(140), wxALIGN_RIGHT);
        job_tree->AppendColumn(
            _L("Total cost"), FromDIP(130), wxALIGN_RIGHT);
        job_tree->AppendColumn(
            _L("Started"), FromDIP(180), wxALIGN_LEFT);
        job_tree->AppendColumn(
            _L("Completed"), FromDIP(180), wxALIGN_LEFT);
        style_data_view(job_tree->GetDataView());

        auto *amount_list = new wxDataViewListCtrl(
            views, wxID_ANY, wxDefaultPosition, wxDefaultSize,
            wxDV_ROW_LINES | wxBORDER_NONE);
        amount_list->AppendIconTextColumn(
            _L("Filament"), wxDATAVIEW_CELL_INERT, FromDIP(500));
        amount_list->AppendTextColumn(
            _L("Amount"), wxDATAVIEW_CELL_INERT, FromDIP(150),
            wxALIGN_RIGHT);
        amount_list->AppendTextColumn(
            _L("Material cost"), wxDATAVIEW_CELL_INERT, FromDIP(150),
            wxALIGN_RIGHT);
        style_data_view(amount_list);

        views->AddPage(job_tree, wxEmptyString, true);
        views->AddPage(amount_list, wxEmptyString);
        root->Add(
            views, 1, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(14));

        struct JobBreakdown {
            FilamentInventory::PrintJob job;
            CostSummary costs;
        };
        std::vector<JobBreakdown> job_breakdowns;
        job_breakdowns.reserve(jobs.size());
        for (const FilamentInventory::PrintJob &job : jobs)
            job_breakdowns.push_back({job, store.job_cost_summary(job.id)});
        const std::vector<MaterialUsageSummary> amount_summaries =
            summarize_material_usage(jobs);

        std::map<std::string, int> color_image_indices;
        wxWithImages::Images color_images;
        const auto register_color =
            [&](const std::string &color_hex) {
                const auto existing =
                    color_image_indices.find(color_hex);
                if (existing != color_image_indices.end())
                    return existing->second;
                const wxBitmap swatch =
                    material_color_swatch(job_tree, color_hex);
                if (!swatch.IsOk())
                    return static_cast<int>(wxWithImages::NO_IMAGE);
                const int index = static_cast<int>(color_images.size());
                color_images.emplace_back(wxBitmapBundle::FromBitmap(swatch));
                color_image_indices.emplace(color_hex, index);
                return index;
            };
        for (const JobBreakdown &breakdown : job_breakdowns)
            for (const Allocation &allocation : breakdown.job.allocations)
                (void) register_color(allocation.color_hex);
        for (const MaterialUsageSummary &material : amount_summaries)
            (void) register_color(material.color_hex);
        if (!color_images.empty())
            job_tree->SetImages(color_images);

        wxTreeListItem first_job;
        for (const JobBreakdown &breakdown : job_breakdowns) {
            wxString job_label = from_u8(
                breakdown.job.job_name.empty() ?
                    breakdown.job.id :
                    breakdown.job.job_name);
            job_label += em_dash_separator() +
                         from_u8(to_string(breakdown.job.state));
            const wxTreeListItem job_item =
                job_tree->AppendItem(job_tree->GetRootItem(), job_label);
            job_tree->SetItemText(
                job_item, printer_column,
                breakdown.job.printer_id.empty() ?
                    em_dash() :
                    from_u8(breakdown.job.printer_id));
            job_tree->SetItemText(
                job_item, started_column,
                breakdown.job.started_at.empty() ?
                    em_dash() :
                    from_u8(breakdown.job.started_at));
            job_tree->SetItemText(
                job_item, completed_column,
                breakdown.job.completed_at.empty() ?
                    em_dash() :
                    from_u8(breakdown.job.completed_at));

            if (!first_job.IsOk() && !breakdown.job.allocations.empty())
                first_job = job_item;

            Milligrams total_weight = 0;
            bool weight_fully_confirmed = true;
            bool cost_fully_confirmed = true;
            for (const Allocation &allocation : breakdown.job.allocations) {
                const wxTreeListItem material_item = job_tree->AppendItem(
                    job_item, allocation_material_label(allocation),
                    register_color(allocation.color_hex));
                job_tree->SetItemText(
                    material_item, spool_uuid_column,
                    allocation.spool_id.empty() ?
                        em_dash() :
                        from_u8(allocation.spool_id));
                job_tree->SetItemText(
                    material_item, price_per_kg_column,
                    format_money(
                        allocation.material_price_per_kg_micros,
                        allocation.cost_currency));
                if (breakdown.job.state == JobState::discarded) {
                    job_tree->SetItemText(
                        material_item, amount_column,
                        mark_estimate(
                            format_weight(allocation.estimated_weight_mg),
                            false));
                    job_tree->SetItemText(
                        material_item, material_cost_column, em_dash());
                    continue;
                }

                const Milligrams weight =
                    allocation.actual_weight_mg.value_or(
                        allocation.estimated_weight_mg);
                const MoneyMicros cost =
                    allocation.actual_material_cost_micros.value_or(
                        allocation.estimated_material_cost_micros);
                const bool weight_confirmed =
                    allocation.actual_weight_mg.has_value();
                const bool cost_confirmed =
                    allocation.actual_material_cost_micros.has_value();
                total_weight += weight;
                weight_fully_confirmed &= weight_confirmed;
                cost_fully_confirmed &= cost_confirmed;
                job_tree->SetItemText(
                    material_item, amount_column,
                    mark_estimate(
                        format_weight(weight), weight_confirmed));
                job_tree->SetItemText(
                    material_item, material_cost_column,
                    mark_estimate(
                        format_money(cost, allocation.cost_currency),
                        cost_confirmed));
            }
            if (breakdown.job.state == JobState::discarded) {
                for (unsigned int column = duration_column;
                     column <= total_cost_column; ++column)
                    job_tree->SetItemText(job_item, column, em_dash());
                continue;
            }
            job_tree->SetItemText(
                job_item, duration_column,
                breakdown.job.actual_runtime_seconds ?
                    format_tracked_duration(
                        breakdown.job.actual_runtime_seconds) :
                    mark_estimate(
                        format_duration(
                            breakdown.job.estimated_runtime_seconds),
                        false));
            job_tree->SetItemText(
                job_item, amount_column,
                mark_estimate(
                    format_weight(total_weight), weight_fully_confirmed));
            job_tree->SetItemText(
                job_item, material_cost_column,
                mark_estimate(
                    format_money(
                        breakdown.costs.material_cost_micros,
                        breakdown.costs.currency),
                    cost_fully_confirmed));
            job_tree->SetItemText(
                job_item, electricity_cost_column,
                format_money(
                    breakdown.costs.electricity_cost_micros,
                    breakdown.costs.currency));
            job_tree->SetItemText(
                job_item, total_cost_column,
                mark_estimate(
                    format_money(
                        breakdown.costs.total_cost_micros,
                        breakdown.costs.currency),
                    false));
        }
        if (first_job.IsOk())
            job_tree->Expand(first_job);

        for (const MaterialUsageSummary &material : amount_summaries) {
            const wxBitmap swatch =
                material_color_swatch(amount_list, material.color_hex);
            wxIcon icon;
            if (swatch.IsOk())
                icon.CopyFromBitmap(swatch);
            wxVariant filament;
            filament << wxDataViewIconText(
                material_summary_label(material), icon);
            wxVector<wxVariant> values;
            values.reserve(3);
            values.emplace_back(filament);
            values.emplace_back(
                mark_estimate(
                    format_weight(material.best_known_weight_mg),
                    material.weight_fully_confirmed));
            values.emplace_back(
                mark_estimate(
                    format_money(
                        material.best_known_material_cost_micros,
                        material.cost_currency),
                    material.cost_fully_confirmed));
            amount_list->AppendItem(values);
        }

        view_choice->Bind(
            wxEVT_CHOICE,
            [views](wxCommandEvent &event) {
                views->SetSelection(event.GetSelection());
            });
        auto *close = new wxButton(this, wxID_CLOSE, _L("Close"));
        close->Bind(
            wxEVT_BUTTON,
            [this](wxCommandEvent &) { EndModal(wxID_CLOSE); });
        auto *button_row = new wxBoxSizer(wxHORIZONTAL);
        button_row->AddStretchSpacer();
        button_row->Add(close);
        root->Add(button_row, 0, wxEXPAND | wxALL, FromDIP(14));

        SetSizer(root);
        const wxSize work_area = wxDisplay(this).GetClientArea().GetSize();
        const wxSize maximum_size(
            std::max(1, work_area.x - FromDIP(32)),
            std::max(1, work_area.y - FromDIP(32)));
        const wxSize dialog_size(
            std::min(FromDIP(1'200), maximum_size.x),
            std::min(FromDIP(560), maximum_size.y));
        SetMinSize(wxSize(
            std::min(FromDIP(560), dialog_size.x),
            std::min(FromDIP(340), dialog_size.y)));
        SetSize(dialog_size);
        CentreOnParent();
    }
};

class PrintJobEditorDialog final : public wxDialog
{
public:
    PrintJobEditorDialog(
        wxWindow *parent, Store &store,
        const FilamentInventory::PrintJob &job)
        : wxDialog(
              parent, wxID_ANY, _L("Edit print job"),
              wxDefaultPosition, wxDefaultSize,
              wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
        , m_store(store)
        , m_job(job)
        , m_reserved(job.state == JobState::reserved)
    {
        auto *root = new wxBoxSizer(wxVERTICAL);
        auto *body = new wxScrolledWindow(
            this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
            wxVSCROLL);
        body->SetScrollRate(0, FromDIP(10));
        auto *content = new wxBoxSizer(wxVERTICAL);
        auto *heading = new wxStaticText(
            body, wxID_ANY,
            from_u8(job.job_name.empty() ? job.id : job.job_name) +
                em_dash_separator() + from_u8(to_string(job.state)));
        wxFont heading_font = heading->GetFont();
        heading_font.SetWeight(wxFONTWEIGHT_BOLD);
        heading_font.SetPointSize(heading_font.GetPointSize() + 1);
        heading->SetFont(heading_font);
        content->Add(
            heading, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP,
            FromDIP(14));

        auto *hint = new wxStaticText(
            body, wxID_ANY,
            m_reserved ?
                _L("Correct the customer order and the reserved print "
                   "parameters before printing starts.") :
                _L("The customer order and descriptive job data can be "
                   "corrected afterwards. Runtime, power, and material "
                   "assignments are locked once printing has started."));
        hint->Wrap(FromDIP(680));
        content->Add(
            hint, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP,
            FromDIP(14));

        auto *details_box = new wxStaticBoxSizer(
            wxVERTICAL, body, _L("Job and customer order"));
        auto *details = new wxFlexGridSizer(
            2, FromDIP(8), FromDIP(12));
        details->AddGrowableCol(1, 1);
        const auto add_text_row =
            [this, body, details](
                const wxString &label, wxTextCtrl *&control,
                const wxString &value) {
                details->Add(
                    new wxStaticText(body, wxID_ANY, label),
                    0, wxALIGN_CENTER_VERTICAL);
                control = new wxTextCtrl(
                    body, wxID_ANY, value, wxDefaultPosition,
                    wxSize(FromDIP(480), -1));
                details->Add(control, 1, wxEXPAND);
            };
        add_text_row(_L("Job name"), m_job_name, from_u8(job.job_name));
        add_text_row(
            _L("Project file"), m_project_path,
            from_u8(job.project_path));
        add_text_row(
            _L("Printer ID"), m_printer_id, from_u8(job.printer_id));

        details->Add(
            new wxStaticText(body, wxID_ANY, _L("Customer order")),
            0, wxALIGN_TOP | wxTOP, FromDIP(4));
        auto *order_controls = new wxBoxSizer(wxVERTICAL);
        m_customer_order = new wxChoice(body, wxID_ANY);
        order_controls->Add(
            m_customer_order, 0, wxEXPAND | wxBOTTOM, FromDIP(6));
        auto *order_actions = new wxBoxSizer(wxHORIZONTAL);
        auto *new_customer = new wxButton(
            body, wxID_ANY, _L("New customer..."));
        auto *new_order = new wxButton(
            body, wxID_ANY, _L("New order..."));
        order_actions->Add(
            new_customer, 0, wxRIGHT, FromDIP(8));
        order_actions->Add(new_order);
        order_controls->Add(order_actions, 0, wxALIGN_LEFT);
        details->Add(order_controls, 1, wxEXPAND);
        new_customer->Bind(
            wxEVT_BUTTON,
            [this](wxCommandEvent &) { create_customer(); });
        new_order->Bind(
            wxEVT_BUTTON,
            [this](wxCommandEvent &) { create_customer_order(); });
        m_customer_order->Bind(
            wxEVT_CHOICE,
            [this](wxCommandEvent &event) {
                m_preferred_customer_id.clear();
                event.Skip();
            });
        refresh_customer_orders(
            job.customer_order_id.value_or(std::string()));

        add_text_row(
            _L("Estimated runtime (minutes)"), m_runtime_minutes,
            wxString::Format(
                "%.2f",
                static_cast<double>(job.estimated_runtime_seconds) / 60.0));
        add_text_row(
            _L("Machine power (W)"), m_machine_power,
            wxString::Format(
                "%lld",
                static_cast<long long>(job.machine_power_watts)));
        m_runtime_minutes->Enable(m_reserved);
        m_machine_power->Enable(m_reserved);
        m_printer_id->Enable(m_reserved);
        if (!m_reserved) {
            m_runtime_minutes->SetToolTip(
                _L("Runtime is locked after printing starts."));
            m_machine_power->SetToolTip(
                _L("Machine power is locked after printing starts."));
            m_printer_id->SetToolTip(
                _L("The recorded printer ID is locked after printing starts."));
        }
        details_box->Add(details, 1, wxEXPAND | wxALL, FromDIP(10));
        content->Add(
            details_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP,
            FromDIP(14));

        auto *materials_box = new wxStaticBoxSizer(
            wxVERTICAL, body, _L("Filament parameters"));
        auto *material_hint = new wxStaticText(
            body, wxID_ANY,
            m_reserved ?
                _L("The physical spool and estimated amount can still be "
                   "corrected before printing starts.") :
                _L("Material assignments and booked amounts are shown for "
                   "reference and cannot be changed after printing starts."));
        material_hint->Wrap(FromDIP(680));
        materials_box->Add(
            material_hint, 0, wxEXPAND | wxALL, FromDIP(10));

        auto *scroll = new wxScrolledWindow(
            body, wxID_ANY, wxDefaultPosition,
            wxSize(-1, FromDIP(190)), wxVSCROLL);
        scroll->SetScrollRate(0, FromDIP(10));
        auto *material_grid = new wxFlexGridSizer(
            4, FromDIP(8), FromDIP(10));
        material_grid->AddGrowableCol(1, 1);
        for (const wxString &label : {
                 _L("Filament"), _L("Physical spool"),
                 _L("Estimated (g)"), _L("Confirmed")}) {
            auto *column = new wxStaticText(scroll, wxID_ANY, label);
            wxFont font = column->GetFont();
            font.SetWeight(wxFONTWEIGHT_BOLD);
            column->SetFont(font);
            material_grid->Add(
                column, 0, wxALIGN_CENTER_VERTICAL);
        }

        m_spools = m_store.list_spools();
        for (const Allocation &allocation : job.allocations) {
            const auto existing_spool = std::find_if(
                m_spools.begin(), m_spools.end(),
                [&allocation](const Spool &spool) {
                    return spool.id == allocation.spool_id;
                });
            if (existing_spool == m_spools.end())
                m_spools.emplace_back(
                    m_store.get_spool(allocation.spool_id));
        }

        for (const Allocation &allocation : job.allocations) {
            auto *filament = new wxBoxSizer(wxHORIZONTAL);
            const wxBitmap swatch = material_color_swatch(
                scroll, allocation.color_hex);
            if (swatch.IsOk())
                filament->Add(
                    new wxStaticBitmap(
                        scroll, wxID_ANY, swatch),
                    0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));
            filament->Add(
                new wxStaticText(
                    scroll, wxID_ANY,
                    allocation_material_label(allocation)),
                0, wxALIGN_CENTER_VERTICAL);
            material_grid->Add(
                filament, 0, wxALIGN_CENTER_VERTICAL);

            auto *spool_choice = new BitmapComboBox(
                scroll, wxID_ANY, wxEmptyString,
                wxDefaultPosition, wxSize(FromDIP(360), -1),
                0, nullptr, wxCB_READONLY);
            int selection = wxNOT_FOUND;
            for (std::size_t index = 0; index < m_spools.size(); ++index) {
                const Spool &spool = m_spools[index];
                wxString label =
                    FilamentAllocationDetail::format_spool_choice_label(
                        spool);
                if (spool.status == SpoolStatus::archived)
                    label += em_dash_separator() + _L("archived");
                spool_choice->Append(
                    label, material_color_swatch(
                               spool_choice, spool.color_hex));
                if (spool.id == allocation.spool_id)
                    selection = static_cast<int>(index);
            }
            spool_choice->SetSelection(selection);
            spool_choice->Enable(m_reserved);
            material_grid->Add(
                spool_choice, 1,
                wxEXPAND | wxALIGN_CENTER_VERTICAL);
            auto *estimated_weight = new wxTextCtrl(
                scroll, wxID_ANY,
                wxString::Format(
                    "%.3f",
                    static_cast<double>(
                        allocation.estimated_weight_mg) /
                        1'000.0),
                wxDefaultPosition, wxSize(FromDIP(95), -1));
            estimated_weight->Enable(m_reserved);
            material_grid->Add(
                estimated_weight, 0,
                wxALIGN_CENTER_VERTICAL | wxALIGN_RIGHT);
            material_grid->Add(
                new wxStaticText(
                    scroll, wxID_ANY,
                    allocation.actual_weight_mg ?
                        format_weight(*allocation.actual_weight_mg) :
                        em_dash()),
                0, wxALIGN_CENTER_VERTICAL | wxALIGN_RIGHT);
            m_allocation_controls.push_back(
                {allocation.filament_index,
                 spool_choice, estimated_weight});
        }
        scroll->SetSizer(material_grid);
        materials_box->Add(
            scroll, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM,
            FromDIP(10));
        content->Add(
            materials_box, 1,
            wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(14));
        body->SetSizer(content);
        root->Add(body, 1, wxEXPAND);

        auto *buttons = CreateStdDialogButtonSizer(wxOK | wxCANCEL);
        root->Add(
            buttons, 0, wxEXPAND | wxALL, FromDIP(14));
        SetSizer(root);
        const wxSize work_area =
            wxDisplay(this).GetClientArea().GetSize();
        const wxSize maximum_size(
            std::max(1, work_area.x - FromDIP(32)),
            std::max(1, work_area.y - FromDIP(32)));
        const wxSize dialog_size(
            std::min(FromDIP(850), maximum_size.x),
            std::min(FromDIP(650), maximum_size.y));
        SetMinSize(wxSize(
            std::min(FromDIP(720), dialog_size.x),
            std::min(FromDIP(440), dialog_size.y)));
        SetSize(dialog_size);
        body->FitInside();
        CentreOnParent();
    }

    bool read(PrintJobUpdateInput &input, wxString &error) const
    {
        input.job_name = into_u8(m_job_name->GetValue());
        input.project_path = into_u8(m_project_path->GetValue());
        input.printer_id = into_u8(m_printer_id->GetValue());
        input.customer_order_id = selected_customer_order_id();

        double runtime_minutes = 0.0;
        if (!parse_number(
                m_runtime_minutes->GetValue(), runtime_minutes) ||
            runtime_minutes < 0.0 ||
            static_cast<long double>(runtime_minutes) * 60.0L >
                static_cast<long double>(
                    std::numeric_limits<std::int64_t>::max())) {
            error = _L("Please enter a valid non-negative runtime.");
            return false;
        }
        input.estimated_runtime_seconds =
            static_cast<std::int64_t>(
                std::llround(runtime_minutes * 60.0));

        double machine_power = 0.0;
        if (!parse_number(
                m_machine_power->GetValue(), machine_power) ||
            machine_power < 0.0 ||
            std::floor(machine_power) != machine_power ||
            static_cast<long double>(machine_power) >
                static_cast<long double>(
                    std::numeric_limits<std::int64_t>::max())) {
            error = _L("Please enter a valid non-negative whole number "
                       "for machine power.");
            return false;
        }
        input.machine_power_watts =
            static_cast<std::int64_t>(machine_power);

        input.allocations.clear();
        for (const AllocationControls &controls :
             m_allocation_controls) {
            const int selection =
                controls.spool_choice->GetSelection();
            if (selection < 0 ||
                static_cast<std::size_t>(selection) >=
                    m_spools.size()) {
                error = _L("Please select a physical spool for every "
                           "filament.");
                return false;
            }
            double grams = 0.0;
            Milligrams estimated_weight_mg = 0;
            if (!parse_number(
                    controls.estimated_weight->GetValue(), grams) ||
                !grams_to_milligrams(
                    grams, estimated_weight_mg) ||
                estimated_weight_mg <= 0) {
                error = wxString::Format(
                    _L("Please enter a positive estimated amount for "
                       "filament %d."),
                    controls.filament_index + 1);
                return false;
            }
            input.allocations.push_back(
                {m_spools[static_cast<std::size_t>(selection)].id,
                 controls.filament_index,
                 estimated_weight_mg});
        }
        return true;
    }

private:
    struct AllocationControls {
        int filament_index {0};
        BitmapComboBox *spool_choice {nullptr};
        wxTextCtrl *estimated_weight {nullptr};
    };

    void refresh_customer_orders(
        const std::string &preferred_order_id = {})
    {
        std::string selected_order_id = preferred_order_id;
        if (selected_order_id.empty() &&
            m_customer_order != nullptr) {
            const int selection =
                m_customer_order->GetSelection();
            if (selection > 0 &&
                static_cast<std::size_t>(selection) <=
                    m_orders.size())
                selected_order_id =
                    m_orders[
                        static_cast<std::size_t>(selection - 1)].id;
        }

        m_orders = m_store.list_customer_orders({}, false);
        m_orders.erase(
            std::remove_if(
                m_orders.begin(), m_orders.end(),
                [this](const CustomerOrder &order) {
                    return order.currency != m_job.cost_currency;
                }),
            m_orders.end());
        if (m_job.customer_order_id &&
            std::none_of(
                m_orders.begin(), m_orders.end(),
                [this](const CustomerOrder &order) {
                    return order.id == *m_job.customer_order_id;
                }))
            m_orders.emplace_back(
                m_store.get_customer_order(
                    *m_job.customer_order_id));

        std::map<std::string, std::string> customer_names;
        for (const Customer &customer :
             m_store.list_customers(true))
            customer_names.emplace(customer.id, customer.name);

        m_customer_order->Clear();
        m_customer_order->Append(_L("No customer order"));
        int selected_row = 0;
        for (std::size_t index = 0;
             index < m_orders.size(); ++index) {
            const CustomerOrder &order = m_orders[index];
            const auto customer =
                customer_names.find(order.customer_id);
            wxString label =
                customer != customer_names.end() ?
                    from_u8(customer->second) +
                        em_dash_separator() :
                    wxString {};
            label += from_u8(
                order.order_number.empty() ?
                    order.title : order.order_number);
            if (!order.title.empty() &&
                !order.order_number.empty())
                label += em_dash_separator() +
                         from_u8(order.title);
            if (order.status == CustomerOrderStatus::completed ||
                order.status == CustomerOrderStatus::cancelled)
                label += em_dash_separator() +
                         from_u8(to_string(order.status));
            m_customer_order->Append(label);
            if (order.id == selected_order_id)
                selected_row = static_cast<int>(index) + 1;
        }
        m_customer_order->SetSelection(selected_row);
        Layout();
    }

    std::optional<std::string>
    selected_customer_order_id() const
    {
        const int selection =
            m_customer_order != nullptr ?
                m_customer_order->GetSelection() : 0;
        if (selection <= 0 ||
            static_cast<std::size_t>(selection) >
                m_orders.size())
            return std::nullopt;
        return m_orders[
            static_cast<std::size_t>(selection - 1)].id;
    }

    void create_customer()
    {
        const auto customer =
            edit_customer_interactively(this, m_store);
        if (!customer)
            return;
        m_preferred_customer_id = customer->id;
        refresh_customer_orders();
    }

    void create_customer_order()
    {
        if (m_store.list_customers().empty()) {
            wxMessageBox(
                _L("Create the customer first, then add the order."),
                _L("Customer order"), wxOK | wxICON_INFORMATION,
                this);
            return;
        }

        std::string preferred_customer_id =
            m_preferred_customer_id;
        const int selection =
            m_customer_order->GetSelection();
        if (preferred_customer_id.empty() && selection > 0 &&
            static_cast<std::size_t>(selection) <=
                m_orders.size())
            preferred_customer_id =
                m_orders[
                    static_cast<std::size_t>(selection - 1)]
                    .customer_id;
        const auto order = edit_customer_order_interactively(
            this, m_store, nullptr, preferred_customer_id,
            m_job.cost_currency);
        if (!order)
            return;
        m_preferred_customer_id.clear();
        if (order->currency != m_job.cost_currency) {
            wxMessageBox(
                wxString::Format(
                    _L("The new order uses %s, but this print job uses %s. "
                       "Only orders with the same currency can be assigned."),
                    from_u8(order->currency),
                    from_u8(m_job.cost_currency)),
                _L("Customer order"), wxOK | wxICON_INFORMATION, this);
            refresh_customer_orders();
            return;
        }
        refresh_customer_orders(order->id);
    }

    Store &m_store;
    FilamentInventory::PrintJob m_job;
    bool m_reserved {false};
    wxTextCtrl *m_job_name {nullptr};
    wxTextCtrl *m_project_path {nullptr};
    wxTextCtrl *m_printer_id {nullptr};
    wxChoice *m_customer_order {nullptr};
    wxTextCtrl *m_runtime_minutes {nullptr};
    wxTextCtrl *m_machine_power {nullptr};
    std::vector<CustomerOrder> m_orders;
    std::vector<Spool> m_spools;
    std::vector<AllocationControls> m_allocation_controls;
    std::string m_preferred_customer_id;
};

} // namespace

std::optional<Spool> create_filament_spool_interactively(
    wxWindow *parent, FilamentInventory::Store &store, const SpoolInput *defaults,
    const std::vector<SpoolIdentifierInput> *identifier_defaults)
{
    SpoolEditorDialog dialog(parent, nullptr, defaults, identifier_defaults);
    while (dialog.ShowModal() == wxID_OK) {
        SpoolInput input;
        std::vector<SpoolIdentifierInput> identifiers;
        wxString error;
        if (!dialog.read(input, identifiers, error)) {
            wxMessageBox(error, _L("Filament Manager"), wxOK | wxICON_WARNING, parent);
            continue;
        }
        try {
            return store.create_spool(input, identifiers);
        } catch (const std::exception &exception) {
            wxMessageBox(
                from_u8(exception.what()), _L("Filament Manager"),
                wxOK | wxICON_ERROR, parent);
        }
    }
    return std::nullopt;
}

FilamentManagerPanel::FilamentManagerPanel(wxWindow *parent, wxWindowID id,
                                           const wxPoint &position, const wxSize &size,
                                           long style)
    : wxPanel(parent, id, position, size, style)
    , m_refresh_timer(this)
    , m_order_search_timer(this)
{
    auto *root = new wxBoxSizer(wxVERTICAL);
    const wxColour page_background =
        StateColor::darkModeColorFor(wxColour("#FFFFFF"));
    const wxColour header_background =
        StateColor::darkModeColorFor(wxColour("#F8F8F8"));
    SetBackgroundColour(page_background);

    auto *header = new wxPanel(this, wxID_ANY);
    header->SetBackgroundColour(header_background);
    auto *header_sizer = new wxBoxSizer(wxHORIZONTAL);
    auto *heading = new wxStaticText(header, wxID_ANY, _L("Filament Manager"));
    heading->SetBackgroundColour(header_background);
    heading->SetForegroundColour(
        StateColor::darkModeColorFor(wxColour("#262E30")));
    wxFont heading_font = heading->GetFont();
    heading_font.SetWeight(wxFONTWEIGHT_BOLD);
    heading_font.SetPointSize(heading_font.GetPointSize() + 4);
    heading->SetFont(heading_font);
    header_sizer->Add(
        heading, 0, wxALIGN_CENTER_VERTICAL | wxALL, FromDIP(16));

    auto *description = new wxStaticText(
        header, wxID_ANY,
        _L("Manage filament stock, print jobs, customers, orders, and invoices."),
        wxDefaultPosition, wxDefaultSize, wxST_ELLIPSIZE_END | wxST_NO_AUTORESIZE);
    description->SetMinSize(wxSize(1, -1));
    description->SetBackgroundColour(header_background);
    description->SetForegroundColour(
        StateColor::darkModeColorFor(wxColour("#6B6B6B")));
    header_sizer->Add(
        description, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(16));
    header->SetSizer(header_sizer);
    root->Add(
        header, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(16));

    m_tabs = new TabCtrl(
        this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
        wxTR_NO_BUTTONS | wxTR_HIDE_ROOT | wxTR_SINGLE | wxTR_NO_LINES |
            wxBORDER_NONE | wxWANTS_CHARS | wxTR_FULL_ROW_HIGHLIGHT);
    m_tabs->SetBackgroundColour(page_background);
    root->Add(
        m_tabs, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(16));

    m_pages = new wxSimplebook(
        this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE);
    m_pages->SetBackgroundColour(page_background);

    auto *spools_page = new wxPanel(m_pages);
    spools_page->SetBackgroundColour(page_background);
    auto *spools_sizer = new wxBoxSizer(wxVERTICAL);
    auto *spools_heading = new wxStaticText(spools_page, wxID_ANY, _L("Physical spools"));
    wxFont spools_heading_font = spools_heading->GetFont();
    spools_heading_font.SetWeight(wxFONTWEIGHT_BOLD);
    spools_heading_font.SetPointSize(spools_heading_font.GetPointSize() + 1);
    spools_heading->SetFont(spools_heading_font);
    spools_sizer->Add(
        spools_heading, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(12));
    auto *spools_help = new wxStaticText(
        spools_page, wxID_ANY,
        _L("Double-click a spool to edit its properties, colour, stock level, and warning."));
    spools_sizer->Add(
        spools_help, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(6));

    auto *summary = new wxBoxSizer(wxHORIZONTAL);
    m_active_spools_value =
        add_summary_card(spools_page, summary, _L("Active spools"));
    m_available_value =
        add_summary_card(spools_page, summary, _L("Available material"));
    m_reserved_value =
        add_summary_card(spools_page, summary, _L("Reserved material"));
    m_low_stock_value =
        add_summary_card(spools_page, summary, _L("Low stock"));
    spools_sizer->Add(
        summary, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(4));

    auto *spool_buttons = new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES);
    m_add_button = new wxButton(spools_page, wxID_ANY, _L("Add spool"));
    m_edit_button = new wxButton(spools_page, wxID_ANY, _L("Edit"));
    m_remaining_button = new wxButton(spools_page, wxID_ANY, _L("Set remaining"));
    m_archive_button = new wxButton(spools_page, wxID_ANY, _L("Archive"));
    m_identifiers_button = new wxButton(spools_page, wxID_ANY, _L("Manage tags"));
    m_copy_nfc_button = new wxButton(spools_page, wxID_ANY, _L("Copy NFC payload"));
    auto *refresh_spools_button = new wxButton(spools_page, wxID_ANY, _L("Refresh"));
    m_add_button->SetToolTip(_L("Register a physical filament spool"));
    m_edit_button->SetToolTip(_L("Edit the selected spool"));
    m_remaining_button->SetToolTip(_L("Correct the current stock level"));
    m_identifiers_button->SetToolTip(_L("Assign NFC or Bambu RFID identifiers"));
    m_copy_nfc_button->SetToolTip(_L("Copy the NFC link for the selected spool"));
    m_archive_button->SetToolTip(_L("Hide a spool that is no longer in use"));
    spool_buttons->Add(m_add_button, 0, wxRIGHT, FromDIP(12));
    for (wxButton *button : {
             m_edit_button, m_remaining_button, m_identifiers_button, m_copy_nfc_button})
        spool_buttons->Add(button, 0, wxRIGHT, FromDIP(8));
    spool_buttons->Add(m_archive_button, 0, wxRIGHT, FromDIP(8));
    spool_buttons->Add(refresh_spools_button);
    m_ha_inventory_button = new wxButton(spools_page, wxID_ANY, _L("Synchronize HA inventory"));
    m_ha_profile_button = new wxButton(spools_page, wxID_ANY, _L("Publish profile association"));
    spool_buttons->Add(m_ha_inventory_button, 0, wxLEFT, FromDIP(8));
    spool_buttons->Add(m_ha_profile_button, 0, wxLEFT, FromDIP(8));
    spools_sizer->Add(spool_buttons, 0, wxEXPAND | wxALL, FromDIP(10));
    m_ha_status = new wxStaticText(spools_page, wxID_ANY, wxEmptyString);
    spools_sizer->Add(m_ha_status, 0, wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(10));

    m_spool_list = new wxDataViewListCtrl(spools_page, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                          wxDV_ROW_LINES | wxBORDER_NONE);
    m_spool_list->AppendIconTextColumn(
        _L("Spool"), wxDATAVIEW_CELL_INERT, FromDIP(210));
    m_spool_list->AppendTextColumn(
        _L("Spool UUID"), wxDATAVIEW_CELL_INERT, FromDIP(290));
    m_spool_list->AppendTextColumn(_L("Manufacturer"), wxDATAVIEW_CELL_INERT, FromDIP(140));
    m_spool_list->AppendTextColumn(_L("Material"), wxDATAVIEW_CELL_INERT, FromDIP(90));
    m_spool_list->AppendTextColumn(
        _L("Price/kg"), wxDATAVIEW_CELL_INERT, FromDIP(100), wxALIGN_RIGHT);
    m_spool_list->AppendProgressColumn(
        _L("Fill level"), wxDATAVIEW_CELL_INERT, FromDIP(125), wxALIGN_CENTER);
    m_spool_list->AppendTextColumn(
        _L("Remaining / capacity"), wxDATAVIEW_CELL_INERT, FromDIP(150), wxALIGN_RIGHT);
    m_spool_list->AppendTextColumn(
        _L("Reserved"), wxDATAVIEW_CELL_INERT, FromDIP(100), wxALIGN_RIGHT);
    m_spool_list->AppendTextColumn(
        _L("Available"), wxDATAVIEW_CELL_INERT, FromDIP(100), wxALIGN_RIGHT);
    m_spool_list->AppendTextColumn(_L("Warning"), wxDATAVIEW_CELL_INERT, FromDIP(240));
    m_spool_list->AppendTextColumn(_L("Identifiers"), wxDATAVIEW_CELL_INERT, FromDIP(140));
    style_data_view(m_spool_list);
    spools_sizer->Add(m_spool_list, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(10));
    spools_page->SetSizer(spools_sizer);

    auto *jobs_page = new wxPanel(m_pages);
    jobs_page->SetBackgroundColour(page_background);
    auto *jobs_sizer = new wxBoxSizer(wxVERTICAL);
    auto *job_buttons = new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES);
    m_confirm_button = new wxButton(jobs_page, wxID_ANY, _L("Confirm estimated usage"));
    m_correct_button = new wxButton(jobs_page, wxID_ANY, _L("Correct and confirm"));
    m_review_button = new wxButton(jobs_page, wxID_ANY, _L("Review manually"));
    m_discard_button = new wxButton(jobs_page, wxID_ANY, _L("Discard"));
    m_edit_job_button = new wxButton(
        jobs_page, wxID_ANY, _L("Edit print job..."));
    m_job_materials_button = new wxButton(
        jobs_page, wxID_ANY, _L("Material details..."));
    auto *refresh_jobs_button = new wxButton(jobs_page, wxID_ANY, _L("Refresh"));
    for (wxButton *button : {
             m_confirm_button, m_correct_button, m_review_button,
             m_discard_button, m_edit_job_button,
             m_job_materials_button, refresh_jobs_button})
        job_buttons->Add(button, 0, wxRIGHT, FromDIP(8));
    m_edit_job_button->SetToolTip(
        _L("Assign or correct the customer order and tracked job parameters"));
    m_job_materials_button->SetToolTip(
        _L("Show booked spools, materials, colours, amounts, and costs"));
    jobs_sizer->Add(job_buttons, 0, wxEXPAND | wxALL, FromDIP(10));

    m_job_list = new wxDataViewListCtrl(jobs_page, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                        wxDV_ROW_LINES | wxBORDER_NONE);
    m_job_list->AppendTextColumn(_L("Job"), wxDATAVIEW_CELL_INERT, FromDIP(220));
    m_job_list->AppendTextColumn(_L("Customer order"), wxDATAVIEW_CELL_INERT, FromDIP(210));
    m_job_list->AppendTextColumn(_L("State"), wxDATAVIEW_CELL_INERT, FromDIP(110));
    m_job_list->AppendTextColumn(_L("Printer"), wxDATAVIEW_CELL_INERT, FromDIP(160));
    m_job_list->AppendTextColumn(_L("Filaments"), wxDATAVIEW_CELL_INERT, FromDIP(90));
    m_job_list->AppendTextColumn(_L("Reserved"), wxDATAVIEW_CELL_INERT, FromDIP(110));
    m_job_list->AppendTextColumn(_L("Runtime"), wxDATAVIEW_CELL_INERT, FromDIP(110));
    m_job_list->AppendTextColumn(_L("Est. cost"), wxDATAVIEW_CELL_INERT, FromDIP(110));
    m_job_list->AppendTextColumn(_L("Created"), wxDATAVIEW_CELL_INERT, FromDIP(190));
    style_data_view(m_job_list);
    jobs_sizer->Add(m_job_list, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(10));
    jobs_page->SetSizer(jobs_sizer);

    auto *history_page = new wxPanel(m_pages);
    history_page->SetBackgroundColour(page_background);
    auto *history_sizer = new wxBoxSizer(wxVERTICAL);
    auto *refresh_history_button = new wxButton(history_page, wxID_ANY, _L("Refresh"));
    history_sizer->Add(refresh_history_button, 0, wxALL, FromDIP(10));
    m_history_list = new wxDataViewListCtrl(history_page, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                            wxDV_ROW_LINES | wxBORDER_NONE);
    m_history_list->AppendTextColumn(_L("Time"), wxDATAVIEW_CELL_INERT, FromDIP(190));
    m_history_list->AppendTextColumn(_L("Spool"), wxDATAVIEW_CELL_INERT, FromDIP(180));
    m_history_list->AppendTextColumn(_L("Type"), wxDATAVIEW_CELL_INERT, FromDIP(120));
    m_history_list->AppendTextColumn(_L("Change"), wxDATAVIEW_CELL_INERT, FromDIP(100));
    m_history_list->AppendTextColumn(_L("Balance"), wxDATAVIEW_CELL_INERT, FromDIP(100));
    m_history_list->AppendTextColumn(_L("Note"), wxDATAVIEW_CELL_INERT, FromDIP(320));
    style_data_view(m_history_list);
    history_sizer->Add(m_history_list, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(10));
    history_page->SetSizer(history_sizer);

    m_pages->AddPage(spools_page, wxEmptyString, true);
    m_pages->AddPage(jobs_page, wxEmptyString);
    m_pages->AddPage(history_page, wxEmptyString);

    auto *job_history_page = new wxPanel(m_pages);
    job_history_page->SetBackgroundColour(page_background);
    auto *job_history_sizer = new wxBoxSizer(wxVERTICAL);
    auto *job_history_toolbar = new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES);
    m_edit_job_history_button = new wxButton(
        job_history_page, wxID_ANY, _L("Edit print job..."));
    m_job_history_materials_button = new wxButton(
        job_history_page, wxID_ANY, _L("Material details..."));
    auto *refresh_job_history_button = new wxButton(
        job_history_page, wxID_ANY, _L("Refresh"));
    m_edit_job_history_button->SetToolTip(
        _L("Assign or correct the customer order and tracked job parameters"));
    m_job_history_materials_button->SetToolTip(
        _L("Show booked spools, materials, colours, amounts, and costs"));
    job_history_toolbar->Add(
        m_edit_job_history_button, 0, wxRIGHT, FromDIP(8));
    job_history_toolbar->Add(
        m_job_history_materials_button, 0, wxRIGHT, FromDIP(8));
    job_history_toolbar->Add(refresh_job_history_button);
    job_history_sizer->Add(job_history_toolbar, 0, wxEXPAND | wxALL, FromDIP(10));
    m_job_history_list = new wxDataViewListCtrl(
        job_history_page, wxID_ANY, wxDefaultPosition, wxDefaultSize,
        wxDV_ROW_LINES | wxBORDER_NONE);
    m_job_history_list->AppendTextColumn(_L("Job"), wxDATAVIEW_CELL_INERT, FromDIP(220));
    m_job_history_list->AppendTextColumn(_L("Customer order"), wxDATAVIEW_CELL_INERT, FromDIP(210));
    m_job_history_list->AppendTextColumn(_L("State"), wxDATAVIEW_CELL_INERT, FromDIP(110));
    m_job_history_list->AppendTextColumn(_L("Printer"), wxDATAVIEW_CELL_INERT, FromDIP(160));
    m_job_history_list->AppendTextColumn(_L("Estimated"), wxDATAVIEW_CELL_INERT, FromDIP(110));
    m_job_history_list->AppendTextColumn(_L("Actual"), wxDATAVIEW_CELL_INERT, FromDIP(110));
    m_job_history_list->AppendTextColumn(
        _L("Estimated duration"), wxDATAVIEW_CELL_INERT, FromDIP(125));
    m_job_history_list->AppendTextColumn(
        _L("Tracked duration"), wxDATAVIEW_CELL_INERT, FromDIP(125));
    m_job_history_list->AppendTextColumn(_L("Total cost"), wxDATAVIEW_CELL_INERT, FromDIP(110));
    m_job_history_list->AppendTextColumn(_L("Created"), wxDATAVIEW_CELL_INERT, FromDIP(190));
    m_job_history_list->AppendTextColumn(_L("Completed"), wxDATAVIEW_CELL_INERT, FromDIP(190));
    style_data_view(m_job_history_list);
    job_history_sizer->Add(
        m_job_history_list, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(10));
    job_history_page->SetSizer(job_history_sizer);
    m_pages->AddPage(job_history_page, wxEmptyString);

    // Orders own the available height. Customer administration lives on its own
    // page, so neither a second table nor cached wrap heights separate filters
    // from the results. Only the result list receives a stretch proportion.
    auto *orders_page = new wxPanel(m_pages);
    orders_page->SetBackgroundColour(page_background);
    auto *orders_sizer = new wxBoxSizer(wxVERTICAL);
    auto *orders_heading = new wxBoxSizer(wxHORIZONTAL);
    auto *orders_title = new wxStaticText(orders_page, wxID_ANY, _L("Orders"));
    orders_title->SetFont(heading_font);
    orders_heading->Add(orders_title, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(16));
    m_add_order_button = management_button(orders_page, _L("Add order"), true);
    auto *refresh_customers_button = management_button(orders_page, _L("Refresh"));
    auto *cost_settings_button = management_button(orders_page, _L("Cost settings..."));
    orders_heading->Add(m_add_order_button, 0, wxLEFT, FromDIP(8));
    orders_heading->Add(refresh_customers_button, 0, wxLEFT, FromDIP(8));
    orders_heading->Add(cost_settings_button, 0, wxLEFT, FromDIP(8));
    orders_sizer->Add(orders_heading, 0, wxEXPAND | wxALL, FromDIP(12));

    auto *order_filters = new wxBoxSizer(wxHORIZONTAL);
    m_order_search = new wxSearchCtrl(orders_page, wxID_ANY);
    m_order_search->SetDescriptiveText(_L("Search orders or customers"));
    m_order_search->SetMinSize(FromDIP(wxSize(280, 32)));
    m_order_search->SetMaxSize(FromDIP(wxSize(520, -1)));
    m_order_search->ShowCancelButton(true);
    order_filters->Add(m_order_search, 1, wxEXPAND | wxRIGHT, FromDIP(12));
    m_order_status_filter = new wxChoice(orders_page, wxID_ANY);
    for (const wxString &label : {_L("All statuses"), _L("Active"), _L("Draft"),
                                  _L("Completed"), _L("Cancelled")})
        m_order_status_filter->Append(label);
    m_order_status_filter->SetSelection(0);
    m_order_status_filter->SetToolTip(_L("Filter orders by status"));
    order_filters->Add(m_order_status_filter, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
    m_order_filter = new wxChoice(orders_page, wxID_ANY);
    m_order_filter->Append(_L("Not archived"));
    m_order_filter->Append(_L("Archived"));
    m_order_filter->Append(_L("All orders"));
    m_order_filter->SetSelection(0);
    m_order_filter->SetToolTip(_L("Show or hide archived orders"));
    order_filters->Add(m_order_filter, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(12));
    m_order_cost_details = new wxCheckBox(orders_page, wxID_ANY, _L("Cost details"));
    m_order_cost_details->SetToolTip(_L("Show weight, material, electricity, wear, design, discount and quoted price columns."));
    order_filters->Add(m_order_cost_details, 0, wxALIGN_CENTER_VERTICAL);
    orders_sizer->Add(order_filters, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(12));

    m_order_list = new wxDataViewListCtrl(
        orders_page, wxID_ANY, wxDefaultPosition, wxDefaultSize,
        wxDV_ROW_LINES | wxBORDER_NONE);
    m_order_list->AppendColumn(new wxDataViewColumn(_L("Status"),
        new OrderStatusRenderer(m_order_list), 0, FromDIP(175), wxALIGN_LEFT,
        wxDATAVIEW_COL_RESIZABLE));
    m_order_list->AppendTextColumn(_L("Order"), wxDATAVIEW_CELL_INERT, FromDIP(240));
    m_order_list->AppendTextColumn(_L("Customer"), wxDATAVIEW_CELL_INERT, FromDIP(160));
    m_order_list->AppendTextColumn(_L("Print jobs"), wxDATAVIEW_CELL_INERT, FromDIP(80), wxALIGN_RIGHT);
    m_order_list->AppendTextColumn(_L("Duration"), wxDATAVIEW_CELL_INERT, FromDIP(110), wxALIGN_RIGHT);
    m_order_list->AppendTextColumn(_L("Internal cost"), wxDATAVIEW_CELL_INERT, FromDIP(120), wxALIGN_RIGHT);
    m_order_list->AppendTextColumn(_L("Calculated invoice"), wxDATAVIEW_CELL_INERT, FromDIP(145), wxALIGN_RIGHT);
    m_order_list->AppendTextColumn(_L("Invoice"), wxDATAVIEW_CELL_INERT, FromDIP(120));
    m_order_list->AppendTextColumn(_L("Weight"), wxDATAVIEW_CELL_INERT, FromDIP(100), wxALIGN_RIGHT);
    m_order_list->AppendTextColumn(_L("Material cost"), wxDATAVIEW_CELL_INERT, FromDIP(120), wxALIGN_RIGHT);
    m_order_list->AppendTextColumn(_L("Electricity estimate"), wxDATAVIEW_CELL_INERT, FromDIP(145), wxALIGN_RIGHT);
    m_order_list->AppendTextColumn(_L("Wear & reserves"), wxDATAVIEW_CELL_INERT, FromDIP(140), wxALIGN_RIGHT);
    m_order_list->AppendTextColumn(_L("Design & other"), wxDATAVIEW_CELL_INERT, FromDIP(130), wxALIGN_RIGHT);
    m_order_list->AppendTextColumn(_L("Discount"), wxDATAVIEW_CELL_INERT, FromDIP(100), wxALIGN_RIGHT);
    m_order_list->AppendTextColumn(_L("Quoted"), wxDATAVIEW_CELL_INERT, FromDIP(120), wxALIGN_RIGHT);
    for (unsigned int column = 8; column < m_order_list->GetColumnCount(); ++column)
        m_order_list->GetColumn(column)->SetHidden(true);
    m_order_list->Bind(wxEVT_SIZE, [this](wxSizeEvent &event) {
        const int extra = std::max(0, event.GetSize().x - FromDIP(1150) -
            wxSystemSettings::GetMetric(wxSYS_VSCROLL_X, m_order_list) - FromDIP(2));
        m_order_list->GetColumn(1)->SetWidth(FromDIP(240) + std::min(extra * 3 / 4, FromDIP(480)));
        m_order_list->GetColumn(2)->SetWidth(FromDIP(160) + std::min(extra / 4, FromDIP(160)));
        m_order_list->GetColumn(7)->SetWidth(FromDIP(120));
        event.Skip();
    });
    style_data_view(m_order_list);
    orders_sizer->Add(m_order_list, 1, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(12));

    m_order_summary = new wxStaticText(orders_page, wxID_ANY, wxEmptyString,
        wxDefaultPosition, wxDefaultSize, wxST_ELLIPSIZE_END | wxST_NO_AUTORESIZE);
    m_order_summary->SetMinSize(wxSize(1, -1));
    m_order_summary->SetForegroundColour(StateColor::darkModeColorFor(wxColour("#6B6B6B")));
    orders_sizer->Add(m_order_summary, 0, wxEXPAND | wxALL, FromDIP(12));

    auto *order_actions = new wxPanel(orders_page);
    order_actions->SetBackgroundColour(header_background);
    auto *actions_sizer = new wxBoxSizer(wxVERTICAL);
    m_selected_order_label = new wxStaticText(order_actions, wxID_ANY, _L("Select an order"),
        wxDefaultPosition, wxDefaultSize, wxST_ELLIPSIZE_END | wxST_NO_AUTORESIZE);
    m_selected_order_label->SetMinSize(wxSize(1, -1));
    m_selected_order_label->SetFont(m_selected_order_label->GetFont().Bold());
    actions_sizer->Add(m_selected_order_label, 0, wxEXPAND | wxALL, FromDIP(12));
    auto *order_toolbar = new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES);
    m_edit_order_button = management_button(order_actions, _L("Edit order"));
    m_invoice_button = management_button(order_actions, _L("Invoice..."));
    m_material_breakdown_button = management_button(order_actions, _L("Material breakdown..."));
    m_recalculate_costs_button = management_button(order_actions, _L("Recalculate costs..."));
    for (Button *button : {m_edit_order_button, m_invoice_button,
                           m_material_breakdown_button, m_recalculate_costs_button})
        order_toolbar->Add(button, 0, wxRIGHT | wxBOTTOM, FromDIP(8));
    order_toolbar->AddSpacer(FromDIP(12));
    m_activate_order_button = management_button(order_actions, _L("Activate"), true);
    m_complete_order_button = management_button(order_actions, _L("Complete"), true);
    m_archive_order_button = management_button(order_actions, _L("Archive order"));
    m_cancel_order_button = management_button(order_actions, _L("Cancel order"));
    m_delete_order_button = management_button(order_actions, _L("Delete draft"));
    for (Button *button : {m_activate_order_button, m_complete_order_button,
                           m_archive_order_button, m_cancel_order_button, m_delete_order_button})
        order_toolbar->Add(button, 0, wxRIGHT | wxBOTTOM, FromDIP(8));
    actions_sizer->Add(order_toolbar, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(12));
    order_actions->SetSizer(actions_sizer);
    orders_sizer->Add(order_actions, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(12));
    orders_page->SetSizer(orders_sizer);
    m_pages->AddPage(orders_page, wxEmptyString);

    auto *customers_page = new wxPanel(m_pages);
    customers_page->SetBackgroundColour(page_background);
    auto *customers_sizer = new wxBoxSizer(wxVERTICAL);
    auto *customer_heading = new wxStaticText(customers_page, wxID_ANY, _L("Customers"));
    customer_heading->SetFont(heading_font);
    customers_sizer->Add(customer_heading, 0, wxALL, FromDIP(12));
    auto *customer_toolbar = new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES);
    auto *add_customer_button = management_button(customers_page, _L("Add customer"), true);
    m_edit_customer_button = management_button(customers_page, _L("Edit customer"));
    m_archive_customer_button = management_button(customers_page, _L("Archive customer"));
    for (Button *button : {add_customer_button, m_edit_customer_button, m_archive_customer_button})
        customer_toolbar->Add(button, 0, wxRIGHT | wxBOTTOM, FromDIP(8));
    customers_sizer->Add(customer_toolbar, 0, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(12));
    m_customer_list = new wxDataViewListCtrl(
        customers_page, wxID_ANY, wxDefaultPosition, wxDefaultSize,
        wxDV_ROW_LINES | wxBORDER_NONE);
    m_customer_list->AppendTextColumn(_L("Customer"), wxDATAVIEW_CELL_INERT, FromDIP(240));
    m_customer_list->AppendTextColumn(_L("Contact"), wxDATAVIEW_CELL_INERT, FromDIP(180));
    m_customer_list->AppendTextColumn(_L("Email"), wxDATAVIEW_CELL_INERT, FromDIP(240));
    m_customer_list->AppendTextColumn(_L("Phone"), wxDATAVIEW_CELL_INERT, FromDIP(150));
    m_customer_list->AppendTextColumn(_L("Accumulated cost"), wxDATAVIEW_CELL_INERT, FromDIP(150), wxALIGN_RIGHT);
    style_data_view(m_customer_list);
    customers_sizer->Add(m_customer_list, 1, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(12));
    auto *customer_help = new wxStaticText(customers_page, wxID_ANY,
        _L("Double-click a customer to edit. Select a customer here to prefill your next new order."));
    customer_help->SetForegroundColour(StateColor::darkModeColorFor(wxColour("#6B6B6B")));
    customers_sizer->Add(customer_help, 0, wxALL, FromDIP(12));
    customers_page->SetSizer(customers_sizer);
    m_pages->AddPage(customers_page, wxEmptyString);

    m_tabs->AppendItem(_L("Spools"));
    m_tabs->AppendItem(_L("Open print jobs"));
    m_tabs->AppendItem(_L("Stock history"));
    m_tabs->AppendItem(_L("Job history"));
    m_tabs->AppendItem(_L("Orders"));
    m_tabs->AppendItem(_L("Customers"));
    m_tabs->Bind(wxEVT_TAB_SEL_CHANGED, [this](wxCommandEvent &event) {
        const int selection = event.GetSelection();
        if (selection >= 0 && selection < static_cast<int>(m_pages->GetPageCount()))
            m_pages->SetSelection(selection);
        for (unsigned int index = 0; index < m_tabs->GetCount(); ++index)
            m_tabs->SetItemBold(index, static_cast<int>(index) == selection);
    });
    m_tabs->SelectItem(0);

    root->Add(
        m_pages, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(16));
    SetSizer(root);

    m_add_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { add_spool(); });
    m_edit_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { edit_spool(); });
    m_remaining_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { set_remaining(); });
    m_archive_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { archive_spool(); });
    m_identifiers_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) {
        manage_identifiers();
    });
    m_copy_nfc_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { copy_nfc_link(); });
    refresh_spools_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { refresh(); });
    m_ha_inventory_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { synchronize_ha_inventory(false); });
    m_ha_profile_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { synchronize_ha_inventory(true); });
    refresh_jobs_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { refresh(); });
    refresh_history_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { refresh(); });
    refresh_job_history_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { refresh(); });
    m_confirm_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { confirm_job(false); });
    m_correct_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { confirm_job(true); });
    m_review_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { review_job(); });
    m_discard_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { discard_job(); });
    m_edit_job_button->Bind(
        wxEVT_BUTTON,
        [this](wxCommandEvent &) { edit_selected_job(false); });
    m_job_materials_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) {
        show_selected_job_materials(false);
    });
    m_edit_job_history_button->Bind(
        wxEVT_BUTTON,
        [this](wxCommandEvent &) { edit_selected_job(true); });
    m_job_history_materials_button->Bind(
        wxEVT_BUTTON, [this](wxCommandEvent &) {
            show_selected_job_materials(true);
        });
    add_customer_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { add_customer(); });
    m_edit_customer_button->Bind(
        wxEVT_BUTTON, [this](wxCommandEvent &) { edit_customer(); });
    m_archive_customer_button->Bind(
        wxEVT_BUTTON, [this](wxCommandEvent &) { archive_customer(); });
    m_add_order_button->Bind(
        wxEVT_BUTTON, [this](wxCommandEvent &) { add_customer_order(); });
    m_edit_order_button->Bind(
        wxEVT_BUTTON, [this](wxCommandEvent &) { edit_customer_order(); });
    m_material_breakdown_button->Bind(
        wxEVT_BUTTON, [this](wxCommandEvent &) { show_material_breakdown(); });
    m_invoice_button->Bind(
        wxEVT_BUTTON, [this](wxCommandEvent &) { show_invoice(); });
    m_activate_order_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) {
        set_customer_order_status(CustomerOrderStatus::active);
    });
    m_complete_order_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) {
        set_customer_order_status(CustomerOrderStatus::completed);
    });
    m_cancel_order_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) {
        set_customer_order_status(CustomerOrderStatus::cancelled);
    });
    m_delete_order_button->Bind(
        wxEVT_BUTTON, [this](wxCommandEvent &) { delete_customer_order(); });
    m_archive_order_button->Bind(
        wxEVT_BUTTON, [this](wxCommandEvent &) { archive_or_restore_customer_order(); });
    const auto filter_orders = [this]() {
        m_order_search_timer.Stop();
        auto operation = wxGetApp().filament_inventory().try_authority();
        if (!operation) {
            m_order_search_timer.StartOnce(200);
            return;
        }
        if (!initialize_store())
            return;
        try {
            refresh_customers_and_orders();
            update_button_state();
        } catch (const std::exception &error) {
            show_error(error);
        }
    };
    m_order_status_filter->Bind(wxEVT_CHOICE, [filter_orders](wxCommandEvent &) { filter_orders(); });
    m_order_cost_details->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent &) {
        for (unsigned int column = 8; column < m_order_list->GetColumnCount(); ++column)
            m_order_list->GetColumn(column)->SetHidden(!m_order_cost_details->GetValue());
        m_order_list->GetParent()->Layout();
    });
    m_order_filter->Bind(wxEVT_CHOICE, [filter_orders](wxCommandEvent &) { filter_orders(); });
    m_order_search->Bind(wxEVT_TEXT, [this](wxCommandEvent &) {
        m_order_search_timer.StartOnce(200);
    });
    Bind(wxEVT_TIMER, [filter_orders](wxTimerEvent &) { filter_orders(); }, m_order_search_timer.GetId());
    m_order_search->Bind(wxEVT_SEARCHCTRL_CANCEL_BTN, [this, filter_orders](wxCommandEvent &) {
        m_order_search->ChangeValue(wxEmptyString);
        filter_orders();
    });
    cost_settings_button->Bind(
        wxEVT_BUTTON, [this](wxCommandEvent &) { edit_cost_settings(); });
    m_recalculate_costs_button->Bind(
        wxEVT_BUTTON, [this](wxCommandEvent &) { recalculate_costs(); });
    refresh_customers_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { refresh(); });
    m_spool_list->Bind(wxEVT_DATAVIEW_SELECTION_CHANGED,
        [this](wxDataViewEvent &) { update_button_state(); });
    m_job_list->Bind(wxEVT_DATAVIEW_SELECTION_CHANGED,
        [this](wxDataViewEvent &) { update_button_state(); });
    m_job_history_list->Bind(wxEVT_DATAVIEW_SELECTION_CHANGED,
        [this](wxDataViewEvent &) { update_button_state(); });
    m_customer_list->Bind(wxEVT_DATAVIEW_SELECTION_CHANGED,
        [this](wxDataViewEvent &) { update_button_state(); });
    m_order_list->Bind(wxEVT_DATAVIEW_SELECTION_CHANGED,
        [this](wxDataViewEvent &) { update_button_state(); });
    m_spool_list->Bind(wxEVT_DATAVIEW_ITEM_ACTIVATED,
        [this](wxDataViewEvent &) { edit_spool(); });
    m_job_list->Bind(wxEVT_DATAVIEW_ITEM_ACTIVATED,
        [this](wxDataViewEvent &) { show_selected_job_materials(false); });
    m_job_history_list->Bind(wxEVT_DATAVIEW_ITEM_ACTIVATED,
        [this](wxDataViewEvent &) { show_selected_job_materials(true); });
    m_customer_list->Bind(wxEVT_DATAVIEW_ITEM_ACTIVATED,
        [this](wxDataViewEvent &) { edit_customer(); });
    m_order_list->Bind(wxEVT_DATAVIEW_ITEM_ACTIVATED,
        [this](wxDataViewEvent &) { edit_customer_order(); });
    Bind(wxEVT_TIMER, [this](wxTimerEvent &) {
        if (IsShownOnScreen() && (m_refresh_deferred || (m_store != nullptr &&
            wxGetApp().filament_inventory().revision() != m_seen_service_revision)))
            refresh_cached();
    }, m_refresh_timer.GetId());
    m_refresh_timer.Start(5'000);

    m_refresh_buttons = {
        refresh_spools_button, refresh_jobs_button, refresh_history_button,
        refresh_job_history_button, refresh_customers_button
    };
    update_button_state();
}

bool FilamentManagerPanel::initialize_store()
{
    if (m_store)
        return true;
    if (m_store_initialization_attempted)
        return false;
    m_store_initialization_attempted = true;
    try {
        m_store = &wxGetApp().filament_inventory().store();
        HaInventoryAuthority::attach();
        return true;
    } catch (const std::exception &error) {
        m_store_error = error.what();
        if (!m_store_error_reported) {
            m_store_error_reported = true;
            show_error(error);
        }
        update_button_state();
        return false;
    }
}

bool FilamentManagerPanel::Show(bool show)
{
    const bool result = wxPanel::Show(show);
    if (show) {
        refresh_cached();
        if (HaMaterialProvider::enabled()) HaMaterialProvider::refresh_if_due(true);
    }
    return result;
}

void FilamentManagerPanel::refresh_cached()
{
    auto operation = wxGetApp().filament_inventory().try_authority();
    m_refresh_deferred = !operation;
    if (!operation || !initialize_store()) return;
    try {
        render_inventory();
    } catch (const std::exception &error) {
        show_error(error);
    }
}

void FilamentManagerPanel::refresh()
{
    if (!initialize_store())
        return;
    try {
        auto operation = HaInventoryAuthority::acquire_authority();
        HaInventoryAuthority::refresh_current();
        render_inventory();
    } catch (const std::exception &error) {
        show_error(error);
    }
}

void FilamentManagerPanel::render_inventory()
{
    const auto revision = wxGetApp().filament_inventory().revision();
    refresh_spools();
    refresh_jobs();
    refresh_history();
    refresh_job_history();
    refresh_customers_and_orders();
    update_button_state();
    m_seen_service_revision = revision;
}

void FilamentManagerPanel::refresh_spools()
{
    std::string selected_spool_id;
    const int selected_row = selected_spool_row();
    if (selected_row >= 0 && selected_row < static_cast<int>(m_spools.size()))
        selected_spool_id = m_spools[static_cast<std::size_t>(selected_row)].id;

    m_spools = m_store->list_spools();
    m_spool_list->DeleteAllItems();
    std::map<std::string, std::pair<bool, bool>> physical_tags;
    for (const SpoolIdentifier &identifier : m_store->list_identifiers()) {
        auto &tags = physical_tags[identifier.spool_id];
        tags.first  = tags.first || identifier.kind == IdentifierKind::nfc_uid;
        tags.second = tags.second || identifier.kind == IdentifierKind::bambu_tag_uid;
    }

    long double available_total_mg = 0.0L;
    long double reserved_total_mg = 0.0L;
    std::size_t low_stock_count = 0;
    int restored_row = wxNOT_FOUND;
    for (std::size_t row = 0; row < m_spools.size(); ++row) {
        const Spool &spool = m_spools[row];
        const auto found = physical_tags.find(spool.id);
        const bool has_nfc = found != physical_tags.end() && found->second.first;
        const bool has_bambu = found != physical_tags.end() && found->second.second;
        wxString identifiers;
        if (has_nfc) identifiers += "NFC";
        if (has_bambu) {
            if (!identifiers.empty())
                identifiers += ", ";
            identifiers += "Bambu";
        }

        wxBitmap spool_bitmap =
            create_scaled_bitmap("filament_green", m_spool_list, 30, false, spool.color_hex);
        wxIcon spool_icon;
        spool_icon.CopyFromBitmap(spool_bitmap);
        wxVariant spool_cell;
        spool_cell << wxDataViewIconText(from_u8(spool.name), spool_icon);

        wxVector<wxVariant> values;
        values.reserve(11);
        values.emplace_back(spool_cell);
        values.emplace_back(from_u8(spool.id));
        values.emplace_back(from_u8(spool.manufacturer));
        values.emplace_back(from_u8(spool.material_type));
        values.emplace_back(
            format_money(spool.material_price_per_kg_micros, spool.price_currency));
        values.emplace_back(fill_level_percent(spool));
        values.emplace_back(
            format_weight(std::max<Milligrams>(0, spool.current_weight_mg)) + " / " +
            format_weight(spool.nominal_capacity_mg));
        values.emplace_back(format_weight(spool.reserved_weight_mg));
        values.emplace_back(format_weight(spool.available_weight_mg));
        values.emplace_back(warning_description(spool));
        values.emplace_back(identifiers);
        m_spool_list->AppendItem(values);

        available_total_mg += static_cast<long double>(spool.available_weight_mg);
        reserved_total_mg += static_cast<long double>(spool.reserved_weight_mg);
        if (is_low_stock(spool))
            ++low_stock_count;
        if (!selected_spool_id.empty() && spool.id == selected_spool_id)
            restored_row = static_cast<int>(row);
    }

    if (restored_row != wxNOT_FOUND)
        m_spool_list->SelectRow(static_cast<unsigned int>(restored_row));

    const auto format_total = [](long double milligrams) {
        if (std::abs(milligrams) >= 1'000'000.0L)
            return wxString::Format("%.2f kg", static_cast<double>(milligrams / 1'000'000.0L));
        return wxString::Format("%.1f g", static_cast<double>(milligrams / 1'000.0L));
    };
    m_active_spools_value->SetLabel(wxString::Format("%zu", m_spools.size()));
    m_available_value->SetLabel(format_total(available_total_mg));
    m_reserved_value->SetLabel(format_total(reserved_total_mg));
    m_low_stock_value->SetLabel(wxString::Format("%zu", low_stock_count));
    m_low_stock_value->SetForegroundColour(StateColor::darkModeColorFor(
        wxColour(low_stock_count > 0 ? "#FF6F00" : "#262E30")));
}

void FilamentManagerPanel::refresh_jobs()
{
    const int selected_row = selected_job_row();
    const std::string selected_id = selected_row >= 0 &&
        static_cast<std::size_t>(selected_row) < m_jobs.size() ? m_jobs[selected_row].id : std::string {};
    m_jobs = m_store->list_open_jobs();
    m_job_list->DeleteAllItems();

    std::map<std::string, CustomerOrder> orders;
    for (const CustomerOrder &order : m_store->list_customer_orders({}, true, true))
        orders.emplace(order.id, order);
    std::map<std::string, Customer> customers;
    for (const Customer &customer : m_store->list_customers(true))
        customers.emplace(customer.id, customer);

    for (const PrintJob &job : m_jobs) {
        long double total_mg = 0.0L;
        for (const Allocation &allocation : job.allocations)
            total_mg += static_cast<long double>(allocation.estimated_weight_mg);

        wxString order_label = wxString::FromUTF8("\xE2\x80\x94");
        if (job.customer_order_id) {
            const auto order = orders.find(*job.customer_order_id);
            if (order != orders.end()) {
                const auto customer = customers.find(order->second.customer_id);
                order_label = customer != customers.end() ?
                                  from_u8(customer->second.name) +
                                      em_dash_separator() :
                                  wxString {};
                order_label += from_u8(
                    order->second.order_number.empty() ?
                        order->second.title : order->second.order_number);
            }
        }
        const CostSummary costs = m_store->job_cost_summary(job.id);
        append_row(m_job_list, {
            from_u8(job.job_name),
            order_label,
            from_u8(to_string(job.state)),
            from_u8(job.printer_id),
            wxString::Format("%zu", job.allocations.size()),
            wxString::Format("%.1f g", static_cast<double>(total_mg / 1'000.0L)),
            format_duration(job.estimated_runtime_seconds),
            format_money(costs.total_cost_micros, costs.currency),
            from_u8(job.created_at)
        });
        if (job.id == selected_id)
            m_job_list->SelectRow(m_job_list->GetItemCount() - 1);
    }
}

void FilamentManagerPanel::refresh_history()
{
    m_history_list->DeleteAllItems();
    std::map<std::string, std::string> spool_names;
    for (const Spool &spool : m_store->list_spools(true))
        spool_names.emplace(spool.id, spool.name);

    for (const StockEvent &event : m_store->list_stock_events({}, 1'000)) {
        const auto name = spool_names.find(event.spool_id);
        append_row(m_history_list, {
            from_u8(event.created_at),
            name != spool_names.end() ? from_u8(name->second) : from_u8(event.spool_id),
            from_u8(event.event_type),
            format_weight(event.delta_mg, true),
            format_weight(event.balance_after_mg),
            from_u8(event.note)
        });
    }
}

void FilamentManagerPanel::refresh_job_history()
{
    const int selected_row = selected_job_history_row();
    const std::string selected_id = selected_row >= 0 &&
        static_cast<std::size_t>(selected_row) < m_job_history.size() ? m_job_history[selected_row].id : std::string {};
    m_job_history = m_store->list_jobs(true, 1'000);
    m_job_history_list->DeleteAllItems();
    std::map<std::string, CustomerOrder> orders;
    for (const CustomerOrder &order : m_store->list_customer_orders({}, true, true))
        orders.emplace(order.id, order);
    std::map<std::string, Customer> customers;
    for (const Customer &customer : m_store->list_customers(true))
        customers.emplace(customer.id, customer);

    for (const PrintJob &job : m_job_history) {
        Milligrams estimated = 0;
        Milligrams actual = 0;
        bool has_actual = true;
        for (const Allocation &allocation : job.allocations) {
            estimated += allocation.estimated_weight_mg;
            if (allocation.actual_weight_mg)
                actual += *allocation.actual_weight_mg;
            else
                has_actual = false;
        }
        wxString order_label = wxString::FromUTF8("\xE2\x80\x94");
        if (job.customer_order_id) {
            const auto order = orders.find(*job.customer_order_id);
            if (order != orders.end()) {
                const auto customer = customers.find(order->second.customer_id);
                order_label = customer != customers.end() ?
                                  from_u8(customer->second.name) +
                                      em_dash_separator() :
                                  wxString {};
                order_label += from_u8(
                    order->second.order_number.empty() ?
                        order->second.title : order->second.order_number);
            }
        }
        const CostSummary costs = m_store->job_cost_summary(job.id);
        append_row(m_job_history_list, {
            from_u8(job.job_name),
            order_label,
            from_u8(to_string(job.state)),
            from_u8(job.printer_id),
            format_weight(estimated),
            has_actual ? format_weight(actual) : em_dash(),
            format_duration(job.estimated_runtime_seconds),
            format_tracked_duration(job.actual_runtime_seconds),
            format_money(costs.total_cost_micros, costs.currency),
            from_u8(job.created_at),
            job.completed_at.empty() ? em_dash() : from_u8(job.completed_at)
        });
        if (job.id == selected_id)
            m_job_history_list->SelectRow(m_job_history_list->GetItemCount() - 1);
    }
}

void FilamentManagerPanel::refresh_customers_and_orders()
{
    const int customer_row = selected_customer_row();
    const std::string selected_customer_id = customer_row >= 0 &&
        static_cast<std::size_t>(customer_row) < m_customers.size() ? m_customers[customer_row].id : std::string {};
    std::string selected_order_id;
    const int selected_row = selected_order_row();
    if (selected_row >= 0 &&
        selected_row < static_cast<int>(m_customer_orders.size()))
        selected_order_id =
            m_customer_orders[static_cast<std::size_t>(selected_row)].id;

    m_customers = m_store->list_customers();
    m_customer_orders = m_store->list_customer_orders({}, true, true);
    m_archived_order_ids.clear();
    for (const CustomerOrder &order : m_customer_orders) {
        if (order.archived)
            m_archived_order_ids.insert(order.id);
    }
    m_customer_list->DeleteAllItems();
    m_order_list->DeleteAllItems();

    std::map<std::string, Customer> customers;
    for (const Customer &customer : m_store->list_customers(true))
        customers.emplace(customer.id, customer);
    for (const Customer &customer : m_customers) {
        const CostSummary costs = m_store->customer_cost_summary(customer.id);
        append_row(m_customer_list, {
            from_u8(customer.name),
            from_u8(customer.contact_name),
            from_u8(customer.email),
            from_u8(customer.phone),
            format_money(costs.total_cost_micros, costs.currency)
        });
        if (customer.id == selected_customer_id)
            m_customer_list->SelectRow(m_customer_list->GetItemCount() - 1);
    }

    const std::size_t total_orders = m_customer_orders.size();
    const int filter = m_order_filter->GetSelection();
    const int status_filter = m_order_status_filter->GetSelection();
    wxString search = m_order_search->GetValue();
    search.Trim(true).Trim(false);
    search.MakeLower();
    m_customer_orders.erase(
        std::remove_if(m_customer_orders.begin(), m_customer_orders.end(),
            [&](const CustomerOrder &order) {
                if ((filter == 0 && order.archived) || (filter == 1 && !order.archived))
                    return true;
                if (status_filter > 0 && customer_order_status_rank(order.status) != status_filter - 1)
                    return true;
                const auto customer = customers.find(order.customer_id);
                const wxString searchable = from_u8(order.order_number + " " + order.title + " " + order.notes) +
                    " " + (customer != customers.end() ? from_u8(customer->second.name) : wxString {});
                return !search.empty() && !searchable.Lower().Contains(search);
            }),
        m_customer_orders.end());

    // Sort the backing vector, not just the view: selection/actions use its
    // indexes. Refresh and filtering must preserve the same status/name order.
    std::sort(m_customer_orders.begin(), m_customer_orders.end(),
        [](const CustomerOrder &left, const CustomerOrder &right) {
            const int left_rank = customer_order_status_rank(left.status);
            const int right_rank = customer_order_status_rank(right.status);
            if (left_rank != right_rank)
                return left_rank < right_rank;
            const int by_name = customer_order_label(left).CmpNoCase(customer_order_label(right));
            return by_name != 0 ? by_name < 0 : left.id < right.id;
        });

    std::map<std::string, std::int64_t> duration_by_order;
    std::map<std::string, Milligrams> weight_by_order;
    std::set<std::string> orders_with_estimated_duration;
    std::set<std::string> orders_with_estimated_weight;
    std::set<std::string> orders_with_estimated_material_cost;
    std::set<std::string> orders_with_estimated_total_cost;
    m_order_job_counts.clear();
    m_orders_with_open_jobs.clear();
    for (const PrintJob &job : m_store->list_jobs(true, 0)) {
        if (!job.customer_order_id)
            continue;
        const std::string &order_id = *job.customer_order_id;
        ++m_order_job_counts[order_id];
        if (job.state == JobState::reserved ||
            job.state == JobState::printing ||
            job.state == JobState::needs_review)
            m_orders_with_open_jobs.emplace(order_id);
        if (job.state != JobState::discarded) {
            orders_with_estimated_total_cost.emplace(order_id);
            const std::int64_t duration =
                job.actual_runtime_seconds ?
                    *job.actual_runtime_seconds :
                    job.estimated_runtime_seconds;
            duration_by_order[order_id] += duration;
            if (!job.actual_runtime_seconds)
                orders_with_estimated_duration.emplace(order_id);
            for (const Allocation &allocation : job.allocations) {
                weight_by_order[order_id] +=
                    allocation.actual_weight_mg.value_or(
                        allocation.estimated_weight_mg);
                if (!allocation.actual_weight_mg)
                    orders_with_estimated_weight.emplace(order_id);
                if (!allocation.actual_material_cost_micros)
                    orders_with_estimated_material_cost.emplace(order_id);
            }
        }
    }

    int restored_row = wxNOT_FOUND;
    for (std::size_t row = 0; row < m_customer_orders.size(); ++row) {
        const CustomerOrder &order = m_customer_orders[row];
        const auto customer = customers.find(order.customer_id);
        const CostSummary costs = m_store->customer_order_cost_summary(order.id);
        append_row(m_order_list, {
            customer_order_status_label(order),
            customer_order_label(order),
            customer != customers.end() ? from_u8(customer->second.name) : from_u8(order.customer_id),
            wxString::Format("%zu", m_order_job_counts[order.id]),
            mark_estimate(format_duration(duration_by_order[order.id]),
                          orders_with_estimated_duration.count(order.id) == 0),
            mark_estimate(format_money(costs.total_cost_micros, costs.currency),
                          orders_with_estimated_total_cost.count(order.id) == 0),
            format_money(costs.calculated_invoice_micros, costs.currency),
            format_optional_money(order.invoice_amount_micros, order.currency),
            mark_estimate(format_weight(weight_by_order[order.id]),
                          orders_with_estimated_weight.count(order.id) == 0),
            mark_estimate(format_money(costs.material_cost_micros, costs.currency),
                          orders_with_estimated_material_cost.count(order.id) == 0),
            format_money(costs.electricity_cost_micros, costs.currency),
            format_money(costs.machine_wear_cost_micros + costs.maintenance_cost_micros +
                             costs.repair_reserve_cost_micros, costs.currency),
            format_money(costs.design_cost_micros + costs.other_cost_micros, costs.currency),
            format_money(costs.discount_micros, costs.currency),
            format_optional_money(order.quoted_price_micros, order.currency)
        });
        if (!selected_order_id.empty() && order.id == selected_order_id)
            restored_row = static_cast<int>(row);
    }

    if (restored_row == wxNOT_FOUND && !m_customer_orders.empty())
        restored_row = 0;
    if (restored_row != wxNOT_FOUND)
        m_order_list->SelectRow(static_cast<unsigned int>(restored_row));

    wxString summary = wxString::Format(_L("Showing %zu of %zu orders."), m_customer_orders.size(), total_orders);
    if (m_customer_orders.empty())
        summary = total_orders == 0 ? _L("No orders yet. Add a customer on the Customers tab, then create an order.") :
                                    _L("No matching orders. Change the status/archive filters or clear the search.");
    summary += "  " + _L("Sorted by status, then order A-Z.");
    m_order_summary->SetLabel(summary);
    m_order_summary->SetToolTip(summary);
    m_order_summary->GetParent()->Layout();
}

int FilamentManagerPanel::selected_spool_row() const
{
    return m_spool_list != nullptr ? m_spool_list->GetSelectedRow() : wxNOT_FOUND;
}

int FilamentManagerPanel::selected_job_row() const
{
    return m_job_list != nullptr ? m_job_list->GetSelectedRow() : wxNOT_FOUND;
}

int FilamentManagerPanel::selected_job_history_row() const
{
    return m_job_history_list != nullptr ?
               m_job_history_list->GetSelectedRow() :
               wxNOT_FOUND;
}

int FilamentManagerPanel::selected_customer_row() const
{
    return m_customer_list != nullptr ? m_customer_list->GetSelectedRow() : wxNOT_FOUND;
}

int FilamentManagerPanel::selected_order_row() const
{
    return m_order_list != nullptr ? m_order_list->GetSelectedRow() : wxNOT_FOUND;
}

void FilamentManagerPanel::update_button_state()
{
    const wxString provider_status = _L("Edits are saved directly in Home Assistant. Rejected edits leave the previous state unchanged.");
    if (HaInventoryAuthority::enabled())
        m_ha_status->SetLabel(provider_status);
    else if (m_ha_status->GetLabel().empty() || m_ha_status->GetLabel() == provider_status)
        m_ha_status->SetLabel(_L("HA transfers are manual. Local edits remain pending until explicitly published."));
    const bool store_ready = m_store != nullptr;
    const bool spool_selected = selected_spool_row() >= 0 &&
                                static_cast<size_t>(selected_spool_row()) < m_spools.size();
    const bool job_selected = selected_job_row() >= 0 &&
                              static_cast<size_t>(selected_job_row()) < m_jobs.size();
    const bool history_job_selected =
        selected_job_history_row() >= 0 &&
        static_cast<std::size_t>(selected_job_history_row()) <
            m_job_history.size();
    const bool customer_selected =
        selected_customer_row() >= 0 &&
        static_cast<size_t>(selected_customer_row()) < m_customers.size();
    const bool order_selected =
        selected_order_row() >= 0 &&
        static_cast<size_t>(selected_order_row()) < m_customer_orders.size();
    const CustomerOrder *selected_order =
        order_selected ?
            &m_customer_orders[static_cast<std::size_t>(selected_order_row())] :
            nullptr;
    const std::size_t selected_order_job_count =
        selected_order != nullptr ?
            m_order_job_counts[selected_order->id] :
            0;
    const bool selected_order_has_open_jobs =
        selected_order != nullptr &&
        m_orders_with_open_jobs.count(selected_order->id) != 0;
    const bool order_editable = store_ready && order_selected && !selected_order->archived;
    const bool history_order_archived = history_job_selected &&
        m_job_history[selected_job_history_row()].customer_order_id &&
        m_archived_order_ids.count(*m_job_history[selected_job_history_row()].customer_order_id) != 0;
    m_selected_order_label->SetLabel(selected_order != nullptr ?
        customer_order_label(*selected_order) + em_dash_separator() + customer_order_status_label(*selected_order) :
        _L("Select an order to view its details and available actions"));
    m_selected_order_label->SetToolTip(m_selected_order_label->GetLabel());
    m_add_button->Enable(store_ready);
    m_ha_inventory_button->Enable(store_ready && ha_inventory_demo_enabled() && !HaInventoryAuthority::enabled());
    m_ha_profile_button->Enable(store_ready && ha_inventory_demo_enabled() && !HaInventoryAuthority::enabled() && selected_spool_row() >= 0);
    for (wxWindow *button : m_refresh_buttons)
        button->Enable(store_ready);
    for (wxButton *button : {m_edit_button, m_remaining_button, m_archive_button,
                             m_identifiers_button, m_copy_nfc_button})
        button->Enable(store_ready && spool_selected);

    const JobState selected_state =
        job_selected ? m_jobs[selected_job_row()].state : JobState::completed;
    const bool needs_review = job_selected && selected_state == JobState::needs_review;
    m_confirm_button->Enable(store_ready && needs_review);
    m_correct_button->Enable(store_ready && needs_review);
    m_review_button->Enable(
        store_ready && job_selected &&
        (selected_state == JobState::reserved || selected_state == JobState::printing));
    m_discard_button->Enable(
        store_ready && job_selected &&
        (selected_state == JobState::reserved || selected_state == JobState::needs_review));
    m_edit_job_button->Enable(store_ready && job_selected);
    m_job_materials_button->Enable(store_ready && job_selected);
    m_edit_job_history_button->Enable(
        store_ready && history_job_selected && !history_order_archived);
    m_edit_job_history_button->SetToolTip(history_order_archived ?
        _L("Restore the archived customer order before editing this print job.") :
        _L("Assign or correct the customer order and tracked job parameters"));
    m_job_history_materials_button->Enable(
        store_ready && history_job_selected);

    m_edit_customer_button->Enable(store_ready && customer_selected);
    m_archive_customer_button->Enable(store_ready && customer_selected);
    m_add_order_button->Enable(store_ready && !m_customers.empty());
    m_edit_order_button->Enable(order_editable);
    m_material_breakdown_button->Enable(
        store_ready && order_selected && selected_order_job_count > 0);
    m_invoice_button->Enable(store_ready && order_selected);
    m_recalculate_costs_button->Enable(order_editable);
    m_archive_order_button->SetLabel(selected_order != nullptr && selected_order->archived ?
        _L("Restore order") : _L("Archive order"));
    m_archive_order_button->Enable(store_ready && order_selected &&
        (selected_order->archived ||
         ((selected_order->status == CustomerOrderStatus::completed ||
           selected_order->status == CustomerOrderStatus::cancelled) && !selected_order_has_open_jobs)));
    m_archive_order_button->SetToolTip(selected_order != nullptr && selected_order->archived ?
        _L("Return this order to the unarchived list. Its status and history are preserved.") :
        _L("Archive a completed or cancelled order after all print jobs have been resolved. History and costs are kept."));
    m_edit_order_button->SetToolTip(selected_order != nullptr && selected_order->archived ?
        _L("Restore this order before editing it.") : _L("Edit the selected customer order"));
    m_delete_order_button->Enable(
        order_editable &&
        selected_order->status == CustomerOrderStatus::draft &&
        selected_order_job_count == 0);
    m_activate_order_button->Enable(
        order_editable &&
        selected_order->status == CustomerOrderStatus::draft);
    m_complete_order_button->Enable(
        order_editable &&
        selected_order->status == CustomerOrderStatus::active &&
        !selected_order_has_open_jobs);
    m_cancel_order_button->Enable(
        order_editable &&
        (selected_order->status == CustomerOrderStatus::draft ||
         selected_order->status == CustomerOrderStatus::active) &&
        !selected_order_has_open_jobs);
}

void FilamentManagerPanel::add_spool()
{
    if (!initialize_store())
        return;
    if (create_filament_spool_interactively(this, *m_store))
        refresh();
}

void FilamentManagerPanel::edit_spool()
{
    if (!initialize_store())
        return;
    const int row = selected_spool_row();
    if (row < 0 || static_cast<size_t>(row) >= m_spools.size())
        return;
    const Spool spool = m_spools[row];
    SpoolEditorDialog dialog(this, &spool);
    while (dialog.ShowModal() == wxID_OK) {
        SpoolInput input;
        std::vector<SpoolIdentifierInput> ignored_identifiers;
        wxString error;
        if (!dialog.read(input, ignored_identifiers, error)) {
            wxMessageBox(error, _L("Filament Manager"), wxOK | wxICON_WARNING, this);
            continue;
        }
        try {
            m_store->update_spool(spool.id, input, make_operation_key("ui-edit", spool.id));
            refresh();
            return;
        } catch (const std::exception &exception) {
            show_error(exception);
        }
    }
}

void FilamentManagerPanel::synchronize_ha_inventory(bool profile_only)
{
    if (!initialize_store()) return;
    std::string id;
    if (profile_only) {
        const int row = selected_spool_row();
        if (row < 0 || row >= static_cast<int>(m_spools.size())) return;
        id = m_spools.at(row).id;
    }
    try {
        const bool applied = synchronize_ha_inventory_explicit(this, *m_store, id);
        m_ha_status->SetLabel(applied ? _L("Selected HA transfer completed. Other local edits remain pending.") :
            _L("No data transferred. Local edits remain available for manual review."));
        refresh();
    } catch (const std::exception &error) {
        m_ha_status->SetLabel(_L("HA transfer incomplete. Local edits and any pending request are retained."));
        show_error(error);
    }
}

void FilamentManagerPanel::set_remaining()
{
    if (!initialize_store())
        return;
    const int row = selected_spool_row();
    if (row < 0 || static_cast<size_t>(row) >= m_spools.size())
        return;
    const Spool &spool = m_spools[row];
    wxTextEntryDialog dialog(
        this, _L("Enter the measured remaining filament weight in grams."),
        _L("Set remaining filament"),
        wxString::Format("%.3f", spool.current_weight_mg / 1'000.0));
    if (dialog.ShowModal() != wxID_OK)
        return;

    double grams = 0.0;
    Milligrams milligrams = 0;
    if (!parse_number(dialog.GetValue(), grams) || !grams_to_milligrams(grams, milligrams)) {
        wxMessageBox(_L("Please enter a valid non-negative weight."), _L("Filament Manager"),
                     wxOK | wxICON_WARNING, this);
        return;
    }
    try {
        m_store->set_remaining(spool.id, milligrams, make_operation_key("ui-scale", spool.id),
                               "Manually measured fill level");
        refresh();
    } catch (const std::exception &error) {
        show_error(error);
    }
}

void FilamentManagerPanel::archive_spool()
{
    if (!initialize_store())
        return;
    const int row = selected_spool_row();
    if (row < 0 || static_cast<size_t>(row) >= m_spools.size())
        return;
    const Spool &spool = m_spools[row];
    if (wxMessageBox(
            _L("Archive spool") + " \"" + from_u8(spool.name) + "\"?",
            _L("Filament Manager"), wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION, this) != wxYES)
        return;
    try {
        m_store->archive_spool(spool.id);
        refresh();
    } catch (const std::exception &error) {
        show_error(error);
    }
}

void FilamentManagerPanel::manage_identifiers()
{
    if (!initialize_store())
        return;
    const int row = selected_spool_row();
    if (row < 0 || static_cast<size_t>(row) >= m_spools.size())
        return;
    const Spool &spool = m_spools[row];
    try {
        IdentifierEditorDialog dialog(this, spool, m_store->list_identifiers(spool.id));
        if (dialog.ShowModal() != wxID_OK)
            return;
        m_store->replace_physical_identifiers(spool.id, dialog.identifiers());
        refresh();
    } catch (const std::exception &error) {
        show_error(error);
    }
}

void FilamentManagerPanel::copy_nfc_link()
{
    if (!initialize_store())
        return;
    const int row = selected_spool_row();
    if (row < 0 || static_cast<size_t>(row) >= m_spools.size())
        return;
    const wxString link = "quackslicer://spool/" + from_u8(m_spools[row].id);
    if (!wxTheClipboard->Open()) {
        wxMessageBox(_L("Could not open the clipboard."), _L("Filament Manager"),
                     wxOK | wxICON_WARNING, this);
        return;
    }
    wxTheClipboard->SetData(new wxTextDataObject(link));
    wxTheClipboard->Close();
}

void FilamentManagerPanel::review_job()
{
    if (!initialize_store())
        return;
    const int row = selected_job_row();
    if (row < 0 || static_cast<size_t>(row) >= m_jobs.size())
        return;
    const PrintJob &job = m_jobs[row];
    if (job.state != JobState::reserved && job.state != JobState::printing)
        return;
    if (wxMessageBox(
            _L("Review this job's filament usage manually? Use this when the print finished while QuackSlicer was disconnected or could not detect the printer state."),
            _L("Review print job"), wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION,
            this) != wxYES)
        return;
    try {
        m_store->mark_needs_review(job.id);
        refresh();
    } catch (const std::exception &error) {
        show_error(error);
    }
}

void FilamentManagerPanel::confirm_job(bool correct_amounts)
{
    if (!initialize_store())
        return;
    const int row = selected_job_row();
    if (row < 0 || static_cast<size_t>(row) >= m_jobs.size())
        return;
    const PrintJob &job = m_jobs[row];
    if (job.state != JobState::needs_review)
        return;
    std::vector<ActualConsumption> actual;

    if (correct_amounts) {
        for (const Allocation &allocation : job.allocations) {
            double grams = 0.0;
            Milligrams milligrams = 0;
            while (true) {
                wxTextEntryDialog dialog(
                    this,
                    wxString::Format(_L("Actual consumption for filament %d in grams."),
                                     allocation.filament_index + 1),
                    _L("Correct filament consumption"),
                    wxString::Format("%.3f", allocation.estimated_weight_mg / 1'000.0));
                if (dialog.ShowModal() != wxID_OK)
                    return;
                if (parse_number(dialog.GetValue(), grams) && grams_to_milligrams(grams, milligrams))
                    break;
                wxMessageBox(_L("Please enter a valid non-negative weight."), _L("Filament Manager"),
                             wxOK | wxICON_WARNING, this);
            }
            actual.push_back({allocation.filament_index, milligrams});
        }
    } else if (wxMessageBox(
                   _L("Confirm the sliced filament estimates and deduct them from the assigned spools?"),
                   _L("Confirm print job"), wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION, this) != wxYES) {
        return;
    }

    try {
        m_store->commit_job(job.id, actual);
        refresh();
    } catch (const std::exception &error) {
        show_error(error);
    }
}

void FilamentManagerPanel::discard_job()
{
    if (!initialize_store())
        return;
    const int row = selected_job_row();
    if (row < 0 || static_cast<size_t>(row) >= m_jobs.size())
        return;
    const PrintJob &job = m_jobs[row];
    if (job.state != JobState::reserved && job.state != JobState::needs_review)
        return;
    if (wxMessageBox(
            _L("Discard this pending print calculation without deducting filament?"),
            _L("Discard print job"), wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION, this) != wxYES)
        return;
    try {
        m_store->discard_job(job.id);
        refresh();
    } catch (const std::exception &error) {
        show_error(error);
    }
}

void FilamentManagerPanel::edit_selected_job(bool history)
{
    if (!initialize_store())
        return;
    const int row =
        history ? selected_job_history_row() : selected_job_row();
    const std::vector<PrintJob> &jobs =
        history ? m_job_history : m_jobs;
    if (row < 0 ||
        static_cast<std::size_t>(row) >= jobs.size())
        return;
    const std::string job_id = jobs[static_cast<std::size_t>(row)].id;

    try {
        const bool authoritative = HaInventoryAuthority::enabled();
        const std::string source = authoritative ? HaInventoryAuthority::endpoint() : std::string();
        const auto refresh_authority = [authoritative, source] {
            if (HaInventoryAuthority::enabled() != authoritative ||
                (authoritative && HaInventoryAuthority::endpoint() != source))
                throw std::runtime_error("The inventory source changed; reopen the print-job editor.");
            HaInventoryAuthority::refresh_current();
        };
        refresh_authority();
        const PrintJob job =
            m_store->get_job(job_id);
        PrintJobEditorDialog dialog(this, *m_store, job);
        while (dialog.ShowModal() == wxID_OK) {
            PrintJobUpdateInput input;
            wxString error;
            if (!dialog.read(input, error)) {
                wxMessageBox(
                    error, _L("Edit print job"),
                    wxOK | wxICON_WARNING, this);
                continue;
            }

            if (input.customer_order_id !=
                job.customer_order_id) {
                wxString warning;
                if (job.state == JobState::completed ||
                    job.state == JobState::discarded)
                    warning =
                        _L("Changing the order of this historical print "
                           "job changes the customer and order history.");
                else if (job.customer_order_id)
                    warning = input.customer_order_id ?
                        _L("This moves the print job to another customer "
                           "order and updates both order totals.") :
                        _L("This removes the customer-order assignment and "
                           "updates the previous order total.");
                if (!warning.empty() &&
                    wxMessageBox(
                        warning + "\n\n" + _L("Continue?"),
                        _L("Change customer order"),
                        wxYES_NO | wxNO_DEFAULT |
                            wxICON_WARNING,
                        this) != wxYES)
                    continue;
            }

            try {
                refresh_authority();
                m_store->update_print_job(job.id, input, &job);
                refresh();
                return;
            } catch (const std::exception &exception) {
                show_error(exception);
                if (authoritative) {
                    refresh();
                    return;
                }
            }
        }
        refresh();
    } catch (const std::exception &error) {
        show_error(error);
    }
}

void FilamentManagerPanel::add_customer()
{
    if (!initialize_store())
        return;
    if (edit_customer_interactively(this, *m_store))
        refresh();
}

void FilamentManagerPanel::edit_customer()
{
    if (!initialize_store())
        return;
    const int row = selected_customer_row();
    if (row < 0 || static_cast<std::size_t>(row) >= m_customers.size())
        return;
    const Customer customer = m_customers[static_cast<std::size_t>(row)];
    if (edit_customer_interactively(this, *m_store, &customer))
        refresh();
}

void FilamentManagerPanel::archive_customer()
{
    if (!initialize_store())
        return;
    const int row = selected_customer_row();
    if (row < 0 || static_cast<std::size_t>(row) >= m_customers.size())
        return;
    const Customer &customer = m_customers[static_cast<std::size_t>(row)];
    if (wxMessageBox(
            wxString::Format(
                _L("Archive customer \"%s\"? Existing orders and costs remain available."),
                from_u8(customer.name)),
            _L("Archive customer"), wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION,
            this) != wxYES)
        return;
    try {
        m_store->archive_customer(customer.id);
        refresh();
    } catch (const std::exception &error) {
        show_error(error);
    }
}

void FilamentManagerPanel::add_customer_order()
{
    if (!initialize_store())
        return;
    std::string preferred_customer_id;
    const int row = selected_customer_row();
    if (row >= 0 && static_cast<std::size_t>(row) < m_customers.size())
        preferred_customer_id = m_customers[static_cast<std::size_t>(row)].id;
    if (const auto order = edit_customer_order_interactively(
            this, *m_store, nullptr, preferred_customer_id)) {
        m_order_filter->SetSelection(0);
        m_order_status_filter->SetSelection(0);
        m_order_search->ChangeValue(wxEmptyString);
        refresh();
        for (std::size_t index = 0; index < m_customer_orders.size(); ++index) {
            if (m_customer_orders[index].id == order->id) {
                m_order_list->SelectRow(static_cast<unsigned int>(index));
                m_order_list->EnsureVisible(m_order_list->RowToItem(static_cast<int>(index)));
                break;
            }
        }
        update_button_state();
    }
}

void FilamentManagerPanel::edit_customer_order()
{
    if (!initialize_store())
        return;
    const int row = selected_order_row();
    if (row < 0 || static_cast<std::size_t>(row) >= m_customer_orders.size())
        return;
    const CustomerOrder order = m_customer_orders[static_cast<std::size_t>(row)];
    if (order.archived) {
        show_invoice();
        return;
    }
    if (edit_customer_order_interactively(this, *m_store, &order))
        refresh();
}

void FilamentManagerPanel::show_material_breakdown()
{
    if (!initialize_store())
        return;
    const int row = selected_order_row();
    if (row < 0 ||
        static_cast<std::size_t>(row) >= m_customer_orders.size())
        return;
    const CustomerOrder &order =
        m_customer_orders[static_cast<std::size_t>(row)];
    try {
        const wxString customer_name =
            from_u8(m_store->get_customer(order.customer_id).name);
        wxString order_label = from_u8(
            order.order_number.empty() ? order.title : order.order_number);
        if (!order.title.empty() && !order.order_number.empty())
            order_label += em_dash_separator() + from_u8(order.title);
        MaterialBreakdownDialog dialog(
            this, *m_store,
            m_store->list_customer_order_jobs(order.id, true),
            customer_name + em_dash_separator() + order_label);
        dialog.ShowModal();
    } catch (const std::exception &error) {
        show_error(error);
    }
}

void FilamentManagerPanel::show_invoice()
{
    if (!initialize_store())
        return;
    const int row = selected_order_row();
    if (row < 0 || static_cast<std::size_t>(row) >= m_customer_orders.size())
        return;
    const std::string order_id = m_customer_orders[static_cast<std::size_t>(row)].id;
    try {
        HaInventoryAuthority::refresh_current();
        const CustomerOrder order = m_store->get_customer_order(order_id);
        show_customer_invoice_dialog(
            this, *m_store, order, m_store->get_customer(order.customer_id));
    } catch (const std::exception &error) {
        show_error(error);
    }
}

void FilamentManagerPanel::show_selected_job_materials(bool history)
{
    if (!initialize_store())
        return;
    const int row =
        history ? selected_job_history_row() : selected_job_row();
    const std::vector<PrintJob> &jobs =
        history ? m_job_history : m_jobs;
    if (row < 0 || static_cast<std::size_t>(row) >= jobs.size())
        return;

    const std::string job_id =
        jobs[static_cast<std::size_t>(row)].id;
    try {
        const PrintJob job = m_store->get_job(job_id);
        const wxString heading = from_u8(
            job.job_name.empty() ? job.id : job.job_name);
        MaterialBreakdownDialog dialog(
            this, *m_store, std::vector<PrintJob> {job}, heading);
        dialog.ShowModal();
    } catch (const std::exception &error) {
        show_error(error);
    }
}

void FilamentManagerPanel::set_customer_order_status(CustomerOrderStatus status)
{
    if (!initialize_store())
        return;
    const int row = selected_order_row();
    if (row < 0 || static_cast<std::size_t>(row) >= m_customer_orders.size())
        return;
    const CustomerOrder &order = m_customer_orders[static_cast<std::size_t>(row)];
    if (wxMessageBox(
            wxString::Format(
                _L("Change order \"%s\" to status \"%s\"?"),
                from_u8(order.order_number.empty() ? order.title : order.order_number),
                from_u8(to_string(status))),
            _L("Customer order"), wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION,
            this) != wxYES)
        return;
    try {
        m_store->set_customer_order_status(order.id, status);
        refresh();
    } catch (const std::exception &error) {
        show_error(error);
    }
}

void FilamentManagerPanel::archive_or_restore_customer_order()
{
    if (!initialize_store())
        return;
    const int row = selected_order_row();
    if (row < 0 || static_cast<std::size_t>(row) >= m_customer_orders.size())
        return;
    const CustomerOrder order = m_customer_orders[static_cast<std::size_t>(row)];
    try {
        if (order.archived)
            m_store->restore_customer_order(order.id);
        else
            m_store->archive_customer_order(order.id);
        refresh();
    } catch (const std::exception &error) {
        show_error(error);
    }
}

void FilamentManagerPanel::delete_customer_order()
{
    if (!initialize_store())
        return;
    const int row = selected_order_row();
    if (row < 0 || static_cast<std::size_t>(row) >= m_customer_orders.size())
        return;
    const CustomerOrder &order = m_customer_orders[static_cast<std::size_t>(row)];
    if (wxMessageBox(
            wxString::Format(
                _L("Delete draft order \"%s\"?"),
                from_u8(order.order_number.empty() ? order.title : order.order_number)),
            _L("Delete customer order"),
            wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, this) != wxYES)
        return;
    try {
        m_store->delete_customer_order(order.id);
        refresh();
    } catch (const std::exception &error) {
        show_error(error);
    }
}

void FilamentManagerPanel::edit_cost_settings()
{
    if (!initialize_store())
        return;
    if (edit_inventory_cost_settings_interactively(this, *m_store))
        refresh();
}

void FilamentManagerPanel::recalculate_costs()
{
    if (!initialize_store())
        return;
    const int selected_row = selected_order_row();
    if (selected_row < 0 ||
        static_cast<std::size_t>(selected_row) >= m_customer_orders.size())
        return;

    wxArrayString choices;
    choices.Add(_L("Selected order"));
    choices.Add(_L("All open orders"));
    choices.Add(_L("All unarchived orders, including completed and cancelled"));
    wxSingleChoiceDialog scope_dialog(
        this,
        _L("Choose which orders should use the current cost settings."),
        _L("Recalculate costs"), choices);
    if (scope_dialog.ShowModal() != wxID_OK)
        return;

    std::vector<std::string> order_ids;
    bool includes_closed_or_invoiced = false;
    const int scope = scope_dialog.GetSelection();
    if (scope == 0) {
        const CustomerOrder &order =
            m_customer_orders[static_cast<std::size_t>(selected_row)];
        order_ids.push_back(order.id);
        includes_closed_or_invoiced =
            order.status == CustomerOrderStatus::completed ||
            order.status == CustomerOrderStatus::cancelled ||
            order.invoice_amount_micros.has_value();
    } else {
        try {
            for (const CustomerOrder &order : m_store->list_customer_orders()) {
                const bool open = order.status == CustomerOrderStatus::draft ||
                                  order.status == CustomerOrderStatus::active;
                if (scope == 2 || open) {
                    order_ids.push_back(order.id);
                    includes_closed_or_invoiced = includes_closed_or_invoiced ||
                        !open || order.invoice_amount_micros.has_value();
                }
            }
        } catch (const std::exception &error) {
            show_error(error);
            return;
        }
    }
    if (order_ids.empty()) {
        wxMessageBox(
            _L("No matching customer orders were found."),
            _L("Recalculate costs"), wxOK | wxICON_INFORMATION, this);
        return;
    }

    wxString confirmation = wxString::Format(
        _L("Recalculate %zu order(s) using the current electricity, printer "
           "power, hourly reserve and design rates?\n\nMaterial quantities and "
           "filament prices are not changed."),
        order_ids.size());
    if (includes_closed_or_invoiced)
        confirmation += _L(
            "\n\nWarning: This selection contains completed, cancelled or "
            "invoiced orders. Existing totals may change.");
    if (wxMessageBox(
            confirmation, _L("Recalculate costs"),
            wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, this) != wxYES)
        return;

    try {
        const std::size_t updated_jobs =
            m_store->recalculate_customer_order_costs(order_ids);
        refresh();
        wxMessageBox(
            wxString::Format(
                _L("Recalculated %zu print job(s) in %zu order(s)."),
                updated_jobs, order_ids.size()),
            _L("Recalculate costs"), wxOK | wxICON_INFORMATION, this);
    } catch (const std::exception &error) {
        show_error(error);
    }
}

void FilamentManagerPanel::show_error(const std::exception &error)
{
    wxMessageBox(from_u8(error.what()), _L("Filament Manager"), wxOK | wxICON_ERROR, this);
}

} // namespace Slic3r::GUI
