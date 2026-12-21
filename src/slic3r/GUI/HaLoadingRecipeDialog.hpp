#pragma once
#include "HaMaterialProvider.hpp"
#include "Plater.hpp"
#include "PartPlate.hpp"
#include "I18N.hpp"
#include "libslic3r/Format/bbs_3mf.hpp"
#include "libslic3r/HaLoadingRecipe.hpp"
#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/bmpcbox.h>
#include <wx/statbmp.h>
#include "wxExtensions.hpp"
#include <wx/dialog.h>
#include <wx/filename.h>
#include <wx/msgdlg.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/timer.h>
#include <cmath>
#include <set>

namespace Slic3r::GUI {
inline void show_loading_recipe(wxWindow *parent)
{
    using Json = nlohmann::json;
    const auto title = _L("AMS loading recipe");
    try {
        if (!HaMaterialProvider::enabled()) throw std::runtime_error("Enable the Home Assistant material source first");
        const auto source = HaMaterialProvider::endpoint();
        const auto device = HaMaterialProvider::physical_device_id();
        const auto endpoint = HaCredentialPolicy::rest_v1_url(source);
        const std::string suffix = "/materials";
        if (!boost::algorithm::ends_with(endpoint, suffix) || device.empty())
            throw std::runtime_error("Check the paired Home Assistant printer");
        const auto route = endpoint.substr(0, endpoint.size() - suffix.size()) + "/loading-recipes";
        auto check_printer = [&] {
            if (source != HaMaterialProvider::endpoint() || device != HaMaterialProvider::physical_device_id() ||
                !HaMaterialProvider::enabled())
                throw std::runtime_error("The paired Home Assistant printer changed");
        };
        auto request = [&](const Json &body) {
            check_printer();
            return ha_inventory_request_raw(route, &body);
        };
        auto *plater = wxGetApp().plater();
        auto &plates = plater->get_partplate_list();
        auto *plate = plates.get_curr_plate();
        auto &bundle = *wxGetApp().preset_bundle;
        std::map<size_t, int64_t> grams_mg;
        if (plate && plate->is_slice_result_valid() && plate->get_slice_result()) {
            const auto &result = *plate->get_slice_result();
            for (const auto &use : collect_filament_usage(result)) {
                if (use.id < 0 || !std::isfinite(use.used_g) || use.used_g <= 0 || bundle.is_mixed_filament(use.id))
                    throw std::runtime_error("Check the physical filament usage of this plate");
                grams_mg[use.id] = std::max<int64_t>(1, std::llround(double(use.used_g) * 1000));
            }
            for (const auto &item : result.print_statistics.total_volumes_per_extruder)
                if (item.second > EPSILON && !grams_mg.count(item.first))
                    throw std::runtime_error("Missing physical filament data. Slice the plate again.");
            if (grams_mg.empty()) throw std::runtime_error("This plate has no sliced filament usage");
        }
        auto bindings = HaMaterialBinding::read(bundle.project_config, bundle.filament_presets.size());
        for (size_t i = 0; i < bindings.size(); ++i)
            if (bundle.is_mixed_filament(i)) bindings[i] = {};
        const Json rows = HaLoadingRecipe::rows(bindings, source, grams_mg);
        if (rows.empty()) {
            wxMessageBox(_L("Select inventory rolls in Filaments first."), title, wxOK, parent);
            return;
        }
        auto name = wxFileName(plater->get_project_filename()).GetName();
        if (name.empty()) name = _L("Untitled");
        Json plan = {{"action","preview"}, {"printer",device}, {"name",into_u8(name.Left(96))},
                     {"plate",grams_mg.empty() ? 0 : plates.get_curr_plate_index() + 1}, {"rows",rows}};
        const auto preview = request(plan);
        if (!preview.value("ams_loading_recipes_v1", false) || preview.at("printer") != device ||
            preview.at("rows").size() != rows.size())
            throw std::runtime_error("Update Quack Materials in Home Assistant");
        wxDialog dialog(parent, wxID_ANY, title, wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
        auto *layout = new wxBoxSizer(wxVERTICAL);
        const auto &items = preview.at("rows");
        const auto placements = HaLoadingRecipe::placements(items);
        const size_t mounted = std::count_if(placements.begin(), placements.end(),
                                               [](const auto &line) { return line.mounted; });
        const auto sep = wxString::FromUTF8("  ·  ");
        const int pad = dialog.FromDIP(12);
        const int gap = dialog.FromDIP(6);
        auto *heading = new wxStaticText(&dialog, wxID_ANY, wxEmptyString);
        heading->SetLabelText(name + sep + (grams_mg.empty() ? _L("Project selection · weights unknown") :
            wxString::Format(_L("Plate %d"), plates.get_curr_plate_index() + 1)));
        heading->Wrap(dialog.FromDIP(650));
        layout->Add(heading, 0, wxALL, pad);

        auto *scroll = new wxScrolledWindow(&dialog, wxID_ANY);
        scroll->SetScrollRate(8, 8);
        auto *body = new wxBoxSizer(wxVERTICAL);
        auto subtitle = [&](const wxString &text) {
            auto *label = new wxStaticText(scroll, wxID_ANY, text);
            label->SetFont(label->GetFont().Bold());
            body->Add(label, 0, wxBOTTOM, gap);
            return label;
        };
        auto swatch = [&](const std::string &color, int size) {
            const int pixels = dialog.FromDIP(size);
            return *get_extruder_color_icon(color.empty() ? "#949494" : color, "", pixels, pixels);
        };
        struct Line {
            size_t index;
            wxCheckBox *include;
            wxBitmapComboBox *choice;
            std::vector<wxString> removals;
        };
        std::vector<Line> lines;
        wxStaticText *progress_title = nullptr;
        wxFlexGridSizer *pending_grid = nullptr;
        // Pending rolls come first. Matched slots are read-only and never enter the send payload.
        for (bool ready : {false, true}) {
            const auto count = ready ? mounted : placements.size() - mounted;
            if (!count) continue;
            if (ready && !lines.empty()) body->AddSpacer(pad);
            auto *section = subtitle(wxString::Format(ready ? _L("Already loaded (%d)") : _L("To load (%d)"), int(count)));
            auto *grid = new wxFlexGridSizer(ready ? 3 : 4, gap, gap);
            if (!ready) {
                progress_title = section;
                pending_grid = grid;
            }
            grid->AddGrowableCol(2);
            for (size_t i = 0; i < items.size(); ++i) {
                const auto &placement = placements[i];
                if (placement.mounted != ready) continue;
                const auto &row = items.at(i);
                const auto label = row.at("label").get<std::string>();
                const auto roll = HaLoadingRecipe::roll_label(label);
                wxCheckBox *include = nullptr;
                if (ready) {
                    grid->Add(new wxStaticText(scroll, wxID_ANY, from_u8(placement.selected)), 0, wxALIGN_CENTER_VERTICAL);
                } else if (grams_mg.empty()) {
                    include = new wxCheckBox(scroll, wxID_ANY, wxEmptyString);
                    include->SetValue(true);
                    include->SetName(from_u8(roll.name));
                    grid->Add(include, 0, wxALIGN_CENTER_VERTICAL);
                } else {
                    grid->AddSpacer(1);
                }
                grid->Add(new wxStaticBitmap(scroll, wxID_ANY, swatch(roll.color, ready ? 18 : 26)), 0, wxALIGN_CENTER_VERTICAL);
                auto *text = new wxStaticText(scroll, wxID_ANY, wxEmptyString);
                const auto identity = from_u8(roll.name) + sep + from_u8(roll.id);
                // v1 returns localized weight text alongside the roll name.
                wxString mass = from_u8(label).AfterFirst('\n');
                mass.Replace(wxString::FromUTF8("verfügbar"), _L("available"));
                mass.Replace(wxString::FromUTF8("benötigt"), _L("required"));
                mass.Replace(wxString::FromUTF8("Bestand knapp!"), _L("Low stock!"));
                text->SetLabelText(identity + (ready ? sep : wxString("\n")) + mass);
                text->Wrap(dialog.FromDIP(ready ? 615 : 340));
                text->SetToolTip(identity + "\n" + mass);
                grid->Add(text, 0, wxALIGN_CENTER_VERTICAL);
                if (ready) continue;

                auto *choice = new wxBitmapComboBox(scroll, wxID_ANY, wxEmptyString, wxDefaultPosition,
                                                    wxDefaultSize, 0, nullptr, wxCB_READONLY);
                Line line{i, include, choice, {}};
                int selected = wxNOT_FOUND;
                for (auto j : placement.choices) {
                    const auto &option = row.at("choices").at(j);
                    const auto slot = option.at("slot").get<std::string>();
                    wxString caption = from_u8(slot) + sep;
                    wxString removal;
                    wxBitmap icon;
                    if (option.at("replace").get<bool>()) {
                        const auto detail = option.at("label").get<std::string>();
                        const auto prefix = slot + u8" · ersetzen · ";
                        const auto old = HaLoadingRecipe::roll_label(detail.substr(0, prefix.size()) == prefix ?
                            detail.substr(prefix.size()) : std::string());
                        const auto old_name = old.id.empty() ? _L("Unknown roll") : from_u8(old.name) + sep + from_u8(old.id);
                        removal = from_u8(slot) + sep + old_name;
                        caption += old.id.empty() ? _L("Replace unknown roll") : wxString::Format(_L("Replace %s"), from_u8(old.id));
                        icon = swatch(old.color, 16);
                    } else {
                        caption += _L("Load here");
                        icon = swatch(roll.color, 16);
                    }
                    const int pos = choice->Append(caption, icon);
                    line.removals.push_back(removal);
                    if (slot == placement.selected) selected = pos;
                }
                if (placement.choices.empty()) {
                    choice->Append(_L("No compatible slot"), wxNullBitmap);
                    choice->Disable();
                    selected = 0;
                }
                choice->SetSelection(selected);
                choice->SetMinSize(wxSize(std::max(dialog.FromDIP(235), choice->GetBestSize().x), -1));
                grid->Add(choice, 0, wxALIGN_CENTER_VERTICAL);
                lines.push_back(std::move(line));
            }
            body->Add(grid, 0, wxEXPAND);
        }
        scroll->SetSizer(body);
        const auto extent = body->GetMinSize();
        scroll->SetMinSize(wxSize(std::max(dialog.FromDIP(540), extent.x + 2 * pad),
                                  std::min(dialog.FromDIP(410), extent.y + gap)));
        layout->Add(scroll, 1, wxEXPAND | wxLEFT | wxRIGHT, pad);
        auto *status = new wxStaticText(&dialog, wxID_ANY, wxEmptyString);
        layout->Add(status, 0, wxLEFT | wxRIGHT | wxTOP, pad);
        auto *buttons = new wxBoxSizer(wxHORIZONTAL);
        auto *send = new wxButton(&dialog, wxID_ANY, _L("Send recipe to Home Assistant"));
        buttons->AddStretchSpacer();
        buttons->Add(send, 0, wxRIGHT, pad);
        buttons->Add(new wxButton(&dialog, wxID_CANCEL, _L("Close")));
        layout->Add(buttons, 0, wxEXPAND | wxALL, pad);
        auto review = [&] {
            std::set<std::string> slots;
            wxString warning;
            bool valid = true;
            for (const auto &line : lines) {
                if (line.include && !line.include->GetValue()) continue;
                const int pos = line.choice->GetSelection();
                if (pos == wxNOT_FOUND || size_t(pos) >= line.removals.size()) {
                    valid = false;
                    continue;
                }
                const auto &option = items.at(line.index).at("choices").at(placements[line.index].choices[pos]);
                if (!slots.insert(option.at("slot").get<std::string>()).second) valid = false;
                if (!line.removals[pos].empty()) {
                    if (!warning.empty()) warning += "\n";
                    warning += line.removals[pos];
                }
            }
            send->Enable(valid && !slots.empty());
            if (!valid) warning = _L("Select a different AMS slot for each roll.");
            else if (!warning.empty()) warning = _L("Remove before loading") + sep + warning;
            status->SetLabelText(warning);
            status->Show(!warning.empty());
            status->Wrap(dialog.FromDIP(610));
        };
        review();
        dialog.SetSizerAndFit(layout);
        auto update = [&](wxCommandEvent &) {
            review();
            dialog.Layout();
            dialog.Fit();
        };
        for (const auto &line : lines) {
            line.choice->Bind(wxEVT_COMBOBOX, update);
            if (line.include) line.include->Bind(wxEVT_CHECKBOX, update);
        }
        dialog.CentreOnParent();
        Json previous;
        std::string key, id;
        HaMaterialRefresh::AsyncRefresh worker;
        wxTimer timer(&dialog);
        std::map<std::string, wxStaticText *> slot_status;
        // Freeze the sent selection. The preview may include unchecked rolls and old occupants.
        auto show_sent = [&] {
            body->Hide(pending_grid, true);
            auto *grid = new wxFlexGridSizer(4, gap, gap);
            grid->AddGrowableCol(2);
            body->Insert(1, grid, 0, wxEXPAND);
            for (const auto &sent : previous.at("rows")) {
                const auto slot = sent.at("slot").get<std::string>();
                const auto row = std::find_if(rows.begin(), rows.end(), [&](const Json &r) {
                    return r.at("spool_uuid") == sent.at("spool_uuid");
                });
                const auto roll = HaLoadingRecipe::roll_label(items.at(size_t(row - rows.begin())).at("label").get<std::string>());
                grid->Add(new wxStaticText(scroll, wxID_ANY, from_u8(slot)), 0, wxALIGN_CENTER_VERTICAL);
                grid->Add(new wxStaticBitmap(scroll, wxID_ANY, swatch(roll.color, 18)), 0, wxALIGN_CENTER_VERTICAL);
                auto *name = new wxStaticText(scroll, wxID_ANY, wxEmptyString);
                name->SetLabelText(from_u8(roll.name) + sep + from_u8(roll.id));
                name->Wrap(dialog.FromDIP(340));
                grid->Add(name, 0, wxALIGN_CENTER_VERTICAL);
                slot_status[slot] = new wxStaticText(scroll, wxID_ANY, wxEmptyString);
                grid->Add(slot_status[slot], 0, wxALIGN_CENTER_VERTICAL);
            }
            send->SetLabel(_L("Refresh loading progress"));
            status->Show();
            scroll->Scroll(0, 0);
        };
        auto display = [&](const Json &reply) {
            const auto progress = HaLoadingRecipe::progress(previous.at("rows"), id, reply);
            progress_title->SetLabelText(wxString::Format(_L("Confirmed rolls: %d of %d"),
                int(progress.confirmed), int(progress.slots.size())));
            for (const auto &[slot, state] : progress.slots) {
                const auto text = state == "done" ? _L("Confirmed") : state == "remove" ? _L("Remove old roll") :
                    state == "pending" ? _L("Checking assignment") : state == "load" ? _L("To load") : _L("Check in Home Assistant");
                slot_status.at(slot)->SetLabelText(text);
            }
            const bool cancelled = progress.state == "cancelled";
            wxString message;
            if (cancelled) message = _L("Recipe cancelled in Home Assistant.");
            else if (progress.finished()) message = _L("Loading complete.");
            else if (progress.state == "paused") message = _L("Recipe paused in Home Assistant.");
            else if (progress.confirmed == progress.slots.size()) message = _L("All rolls confirmed. Finish the recipe in Home Assistant.");
            else if (progress.state == "saved") message = _L("Open the recipe in Home Assistant");
            else message = _L("Loading progress updates automatically.");
            status->SetLabelText(message);
            scroll->FitInside();
            scroll->Layout();
            dialog.Layout();
            send->Enable(!cancelled && !progress.finished());
            HaMaterialProvider::refresh_if_due();
            if (progress.finished()) dialog.EndModal(wxID_OK);
            else if (!cancelled) timer.StartOnce(3000);
        };
        auto retry = [&] {
            status->SetLabelText(_L("Loading status unavailable. Retrying automatically."));
            dialog.Layout();
            send->Enable();
            timer.StartOnce(6000);
        };
        auto refresh = [&] {
            try {
                check_printer();
                if (!worker.pending()) {
                    const auto token = ha_inventory_token(route);
                    const Json query = {{"action","status"},{"printer",device},{"id",id}};
                    worker.start(source, [route, token, query](const auto &active) {
                        return ha_inventory_request_raw_with_token(route, token, &query, 1024 * 1024, active);
                    });
                    send->Disable();
                }
                if (auto result = worker.take(source)) {
                    if (result->error.empty()) display(result->data);
                    else retry();
                } else timer.StartOnce(150);
            } catch (const std::exception &) { retry(); }
        };
        dialog.Bind(wxEVT_TIMER, [&](wxTimerEvent &) { refresh(); }, timer.GetId());
        send->Bind(wxEVT_BUTTON, [&](wxCommandEvent &) {
            if (!id.empty()) {
                timer.Stop();
                refresh();
                return;
            }
            try {
                auto data = plan;
                data["action"] = "create";
                data["rows"] = Json::array();
                std::set<std::string> slots;
                bool replace = false;
                for (const auto &entry : lines) {
                    if (entry.include && !entry.include->GetValue()) continue;
                    const auto i = entry.index;
                    const int pos = entry.choice->GetSelection();
                    const auto &row = preview.at("rows").at(i);
                    if (pos == wxNOT_FOUND || size_t(pos) >= placements[i].choices.size()) return;
                    const auto &option = row.at("choices").at(placements[i].choices[pos]);
                    if (!slots.insert(option.at("slot").get<std::string>()).second) {
                        wxMessageBox(_L("Select a different AMS slot for each roll."), title, wxOK, &dialog);
                        return;
                    }
                    auto line = rows.at(i);
                    replace |= option.at("replace").get<bool>();
                    line["slot"] = option.at("slot");
                    line["expected"] = option.at("expected");
                    data["rows"].push_back(line);
                }
                if (slots.empty()) return;
                if (replace && wxMessageBox(_L("Include occupied slots? Home Assistant will guide you through removal."),
                        title, wxYES_NO | wxNO_DEFAULT, &dialog) != wxYES) return;
                if (data != previous) {
                    key = boost::uuids::to_string(boost::uuids::random_generator()());
                    previous = data;
                }
                data["key"] = key;
                const auto reply = request(data);
                id = reply.at("id").get<std::string>();
                show_sent();
                display(reply);
                dialog.Fit();
            } catch (const std::exception &e) {
                if (!id.empty()) { retry(); return; }
                wxMessageBox(from_u8(e.what()), title, wxOK | wxICON_WARNING, &dialog);
            }
        });
        dialog.ShowModal();
        timer.Stop();
    } catch (const std::exception &e) {
        wxMessageBox(from_u8(e.what()), title, wxOK | wxICON_WARNING, parent);
    }
}
} // namespace Slic3r::GUI
