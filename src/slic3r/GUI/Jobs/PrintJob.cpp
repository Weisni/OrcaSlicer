#include "slic3r/GUI/HaMaterialPrint.hpp"
#include "slic3r/GUI/HaJobPreheat.hpp"
#include "PrintJob.hpp"
#include "PrintJobPreheat.hpp"
#include "libslic3r/HaDispatchFailure.hpp"
#include <atomic>
#include "libslic3r/MTUtils.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/LifecycleEvents.hpp"
#include "libslic3r/Model.hpp"
#include "slic3r/GUI/Plater.hpp"
#include "slic3r/GUI/GUI.hpp"
#include "slic3r/GUI/GUI_App.hpp"
#include "slic3r/GUI/MainFrame.hpp"
#include "slic3r/GUI/FilamentInventoryService.hpp"
#include "slic3r/GUI/format.hpp"
#include "bambu_networking.hpp"

#include "slic3r/GUI/DeviceCore/DevManager.h"
#include "slic3r/GUI/DeviceCore/DevBed.h"
#include "slic3r/GUI/DeviceCore/DevConfig.h"
#include "slic3r/GUI/DeviceCore/DevUtil.h"

#include "slic3r/Utils/FileTransferUtils.hpp"
#include "slic3r/Utils/BBLNetworkPlugin.hpp"
#include "NetworkAgent.hpp"
#include <string>
#include "libslic3r/Utils.hpp"
#include <boost/log/trivial.hpp>
#include <boost/nowide/fstream.hpp>
#include <functional>
#include <cstddef>
#include <nlohmann/json.hpp>
#include <wx/string.h>
#include "slic3r/GUI/PartPlate.hpp"
#include "libslic3r/PrintConfig.hpp"
#include <memory>
#include <exception>
#include "libslic3r/Format/bbs_3mf.hpp"
#include "libslic3r/GCode/GCodeProcessor.hpp"
#include <algorithm>
#include <regex>
#include <tuple>
#include <boost/chrono/duration.hpp>
#include "slic3r/GUI/DeviceCore/DevStorage.h"
#include <wx/event.h>
#include "libslic3r/AppConfig.hpp"
#include "slic3r/GUI/DeviceManager.hpp"
#include "slic3r/GUI/I18N.hpp"
#include "slic3r/GUI/Jobs/SendJob.hpp"
#include <boost/filesystem.hpp>

namespace fs = boost::filesystem;
using json = nlohmann::json;

#include <cmath>
#include <utility>

namespace Slic3r {
namespace GUI {

static auto check_gcode_failed_str      = _u8L("Abnormal print file data: please slice again.");
static auto     printjob_cancel_str         = _u8L("Task canceled.");
static auto     timeout_to_upload_str       = _u8L("Upload task timed out. Please check the network status and try again.");
static auto     failed_in_cloud_service_str = _u8L("Cloud service connection failed. Please try again.");
static auto     file_is_not_exists_str      = _u8L("Print file not found; please slice again.");
static auto file_over_size_str = _u8L("The print file exceeds the maximum allowable size (1GB). Please simplify the model and slice again.");
static auto print_canceled_str    = _u8L("Task canceled.");
static auto send_print_failed_str = _u8L("Failed to send the print job. Please try again.");
static auto upload_ftp_failed_str = _u8L("Failed to upload file to ftp. Please try again.");

static auto     desc_network_error          = _u8L("Check the current status of the Bambu Lab server by clicking on the link above.");
static auto     desc_file_too_large         = _u8L("The size of the print file is too large. Please adjust the file size and try again.");
static auto     desc_fail_not_exist         = _u8L("Print file not found; please slice it again and send it for printing.");

static auto desc_upload_ftp_failed      = _u8L("Failed to upload print file via FTP. Please check the network status and try again.");

static auto sending_over_lan_str        = _u8L("Sending print job over LAN");
static auto sending_over_cloud_str      = _u8L("Sending print job through cloud service");

static bool inventory_dispatch_failure_is_ambiguous(int result)
{
    switch (result) {
    case BAMBU_NETWORK_ERR_TIMEOUT:
    case BAMBU_NETWORK_ERR_PRINT_WR_PUT_NOTIFICATION_FAILED:
    case BAMBU_NETWORK_ERR_PRINT_WR_GET_NOTIFICATION_TIMEOUT:
    case BAMBU_NETWORK_ERR_PRINT_WR_GET_NOTIFICATION_FAILED:
    case BAMBU_NETWORK_ERR_PRINT_SP_PUT_NOTIFICATION_FAILED:
    case BAMBU_NETWORK_ERR_PRINT_SP_GET_NOTIFICATION_TIMEOUT:
    case BAMBU_NETWORK_ERR_PRINT_SP_GET_NOTIFICATION_FAILED:
    case BAMBU_NETWORK_ERR_PRINT_SP_WAIT_PRINTER_FAILED:
        return true;
    default:
        return false;
    }
}

static wxString wait_sending_finish         = _L("Print task sending times out.");
//static wxString desc_wait_sending_finish    = _L("The printer timed out while receiving a print job. Please check if the network is functioning properly and send the print again.");
//static wxString desc_wait_sending_finish    = _L("The printer timed out while receiving a print job. Please check if the network is functioning properly.");

struct PassiveChamberPreheatParams
{
    int chamber_target   = 0;
    int start_bed_temp   = 0;
    int timeout          = 2700;
    int poll             = 5;
};

static int percent_between(int value, int start, int end)
{
    if (start == end)
        return 100;

    const double progress = double(value - start) / double(end - start) * 100.0;
    return std::clamp(int(std::round(progress)), 0, 100);
}

static bool wait_for_passive_chamber_preheat(MachineObject* obj, const PassiveChamberPreheatParams& params, OnUpdateStatusFn update_fn, WasCancelledFn cancel_fn,
    const std::shared_ptr<std::atomic<bool>>& skip, const std::function<void(bool)>& set_active)
{
    if (!obj || params.chamber_target <= 0 || params.start_bed_temp <= 0)
        return true;

    DevConfig* config = obj->GetConfig();
    if (!config || !config->HasChamber() || config->SupportChamberEdit())
        return true;

    const int timeout = std::max(0, params.timeout);
    const int poll    = std::max(1, params.poll);
    if (skip->load() || obj->chamber_temp >= params.chamber_target)
        return true;

    const int preheat_bed_temp = obj->get_bed_temperature_limit();
    if (preheat_bed_temp <= 0)
        return true;

    BOOST_LOG_TRIVIAL(info) << "print_job: passive chamber preheat start, chamber=" << obj->chamber_temp
                            << ", target=" << params.chamber_target
                            << ", bed=" << preheat_bed_temp
                            << ", timeout=" << timeout;

    obj->command_set_bed(preheat_bed_temp);
    ScopeGuard restore_bed([&] { obj->command_set_bed(params.start_bed_temp); });
    set_active(true);

    const auto started = std::chrono::steady_clock::now();
    int elapsed = 0;
    PrintJobPreheat::PlateauDetector plateau;
    bool reached_target = false;
    bool stopped_plateau = false;
    bool skipped = false;
    while (elapsed < timeout) {
        if (cancel_fn && cancel_fn()) {
            set_active(false);
            return false;
        }

        if (skip->load()) {
            skipped = true;
            BOOST_LOG_TRIVIAL(info) << "print_job: passive chamber preheat skipped by user, chamber=" << obj->chamber_temp;
            break;
        }
        obj->command_set_bed(preheat_bed_temp);

        if (obj->chamber_temp >= params.chamber_target) {
            BOOST_LOG_TRIVIAL(info) << "print_job: passive chamber preheat reached target, chamber=" << obj->chamber_temp;
            reached_target = true;
            break;
        }

        const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        const bool bed_ready = obj->GetBed() && obj->GetBed()->GetBedTemp() >= preheat_bed_temp - 2;
        const bool needs_door = obj->printer_type == "N7";
        // Reject an open/close transition interleaved with this snapshot.
        const auto openings_before = obj->chamber_door_open_count.load();
        const auto door_status_ms = obj->chamber_door_status_ms.load();
        const auto openings_after = obj->chamber_door_open_count.load();
        const auto door_open_count = needs_door ? openings_after : 0;
        const bool ready = PrintJobPreheat::plateau_ready(now_ms, obj->temperature_push_time_ms.load(),
            bed_ready, needs_door, door_status_ms, openings_before == openings_after);
        if (plateau.update(elapsed, obj->chamber_temp, ready, door_open_count)) {
            BOOST_LOG_TRIVIAL(info) << "print_job: passive chamber preheat plateau, chamber=" << obj->chamber_temp
                                    << ", target=" << params.chamber_target << ", elapsed=" << elapsed;
            stopped_plateau = true;
            break;
        }

        if (update_fn) {
            update_fn(PrintingStageSending, percent_between(int(std::round(obj->chamber_temp)), 0, params.chamber_target),
                      (boost::format("Preheating chamber: %1%/%2% C") % obj->chamber_temp % params.chamber_target).str());
        }

        const int sleep_seconds = std::min(poll, timeout - elapsed);
        boost::this_thread::sleep_for(boost::chrono::seconds(sleep_seconds));
        elapsed = int(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - started).count());
    }

    set_active(false);
    if (!reached_target && !stopped_plateau && !skipped) {
        BOOST_LOG_TRIVIAL(info) << "print_job: passive chamber preheat timed out, chamber=" << obj->chamber_temp
                                << ", target=" << params.chamber_target;
    }

    if (params.start_bed_temp > 0) {
        BOOST_LOG_TRIVIAL(info) << "print_job: passive chamber preheat restore bed target=" << params.start_bed_temp;
        obj->command_set_bed(params.start_bed_temp);
        restore_bed.reset();

        const int cooldown_start_temp = obj->GetBed() ? obj->GetBed()->GetBedTemp() : params.start_bed_temp;
        while (obj->GetBed() && obj->GetBed()->GetBedTemp() > params.start_bed_temp) {
            if (cancel_fn && cancel_fn())
                return false;

            if (update_fn) {
                update_fn(PrintingStageSending, percent_between(obj->GetBed()->GetBedTemp(), cooldown_start_temp, params.start_bed_temp),
                          (boost::format("Cooling bed: %1%/%2% C") % obj->GetBed()->GetBedTemp() % params.start_bed_temp).str());
            }

            boost::this_thread::sleep_for(boost::chrono::seconds(poll));
        }
    }

    return true;
}

PrintJob::PrintJob(std::string dev_id)
: m_plater{wxGetApp().plater()},
    m_dev_id(dev_id),
    m_is_calibration_task(false)
{
    m_print_job_completed_id = m_plater->get_print_finished_event();
}

void PrintJob::prepare()
{
    if (job_data.is_from_plater)
        m_plater->get_print_job_data(&job_data);
    std::string temp_file = Slic3r::resources_dir() + "/check_access_code.txt";
    auto check_access_code_path = temp_file.c_str();
    BOOST_LOG_TRIVIAL(trace) << "sned_job: check_access_code_path = " << check_access_code_path;
    job_data._temp_path = fs::path(check_access_code_path);
}

void PrintJob::on_success(std::function<void()> success)
{
    m_success_fun = success;
}

std::string PrintJob::truncate_string(const std::string& str, size_t maxLength)
{
    if (str.length() <= maxLength)
    {
        return str;
    }

    wxString local_str = wxString::FromUTF8(str);
    wxString truncatedStr;

    for (auto i = 1; i < local_str.Length(); i++) {
        wxString tagStr = local_str.Mid(0, i);
        if (tagStr.ToUTF8().length() >= maxLength) {
            truncatedStr = local_str.Mid(0, i - 1);
            break;
        }
    }
    return truncatedStr.utf8_string();
}


wxString PrintJob::get_http_error_msg(unsigned int status, std::string body)
{
    try {
        int code = 0;
        std::string error;
        std::string message;
        wxString result;
        if (status >= 400 && status < 500)
            try {
            json j = json::parse(body);
            if (j.contains("code")) {
                if (!j["code"].is_null())
                    code = j["code"].get<int>();
            }
            if (j.contains("error")) {
                if (!j["error"].is_null())
                    error = j["error"].get<std::string>();
            }
            if (j.contains("message")) {
                if (!j["message"].is_null())
                    message = j["message"].get<std::string>();
            }
        }
        catch (...) {
            ;
        }
        else if (status == 503) {
            return _L("Service Unavailable");
        }
        else {
            wxString unkown_text = _L("Unknown Error.");
            unkown_text += wxString::Format("status=%u, body=%s", status, body);
            BOOST_LOG_TRIVIAL(error) << "http_error: status=" << status << ", code=" << code << ", error=" << error;
            return unkown_text;
        }

        BOOST_LOG_TRIVIAL(error) << "http_error: status=" << status << ", code=" << code << ", error=" << error;

        result = wxString::Format("code=%u, error=%s", code, from_u8(error));
        return result;
    } catch(...) {
        ;
    }
    return wxEmptyString;
}

void PrintJob::process(Ctl &ctl)
{
    // The worker owns cancellation HTTP. An uncertain claim must first be
    // reconciled through its saved authority receipt, never cancelled/retried.
    ScopeGuard cancel_preheat([&] {
        if (ctl.was_canceled() && m_ha_preheat && !m_ha_prepared && !m_ha_dispatch_guard.uncertain()) {
            try { m_ha_preheat_cancelled = m_ha_preheat->cancel(); }
            catch (const std::exception& error) { BOOST_LOG_TRIVIAL(error) << "HA preheat cancellation awaits review: " << error.what(); }
        }
    });
    if (wxGetApp().app_config->get_bool("ha_material_demo_enabled"))
        throw std::runtime_error("Printer dispatch is disabled in HA material demo mode");
    if (HaMaterialProvider::enabled()) {
        if (!m_ha_ticket) throw std::runtime_error("Reopen the print dialog to prepare HA material bindings");
        ctl.call_on_main_thread([this] {
            if (m_ha_ticket->printer_id != m_dev_id)
                throw std::runtime_error("The selected printer changed after HA material confirmation");
            if (m_ha_ticket->without_stock_tracking()) {
                if (!m_inventory_job_id.empty())
                    throw std::runtime_error("An existing HA attempt cannot be started a second time");
                HaMaterialPrint::verify_mapping(*m_ha_ticket,{},true);
            } else {
                HaMaterialPrint::verify_mapping(*m_ha_ticket,m_inventory_job_id);
            }
        }).get();
    } else if (m_ha_ticket) throw std::runtime_error("The HA material source was disabled during print preparation");
    /* display info */
    std::string msg;
    int curr_percent = 10;
    NetworkAgent* m_agent = wxGetApp().getAgent();
    AppConfig* config = wxGetApp().app_config;

    if (this->connection_type == "lan") {
        msg = _u8L("Sending print job over LAN");
    }
    else {
        msg = _u8L("Sending print job through cloud service");
    }

    ctl.update_status(0, msg);
    ctl.call_on_main_thread([this] { prepare(); }).get();

    int result = -1;
    std::string http_body;

    const auto mark_lifecycle_started = [this, &ctl]() {
        if (m_lifecycle_started)
            return;

        if (m_external_filament_job) {
            ctl.call_on_main_thread([this] {
                auto *dev = wxGetApp().getDeviceManager();
                if (!dev)
                    return;
                auto *machine = dev->get_selected_machine();
                if (!machine || machine->get_dev_id() != m_dev_id)
                    machine = connection_type == "lan" ? dev->get_local_machine(m_dev_id) : dev->get_my_machine(m_dev_id);
                if (machine && !machine->is_in_printing())
                    m_external_filament_job->previous_local_session = machine->print_session;
            }).get();
        }

        LifecycleEventContext start_ctx;
        start_ctx.name = m_project_name;
        start_ctx.device_id = m_dev_id;
        start_ctx.source = "print_job";
        fire_lifecycle_event(LifecycleEvent::PrintJobStarted, start_ctx);
        m_lifecycle_started = true;
    };

    int total_plate_num = plate_data.plate_count;
    if (!plate_data.is_valid) {
        total_plate_num =  m_plater->get_partplate_list().get_plate_count();
        PartPlate *plate = m_plater->get_partplate_list().get_plate(job_data.plate_idx);
        if (plate == nullptr) {
            plate = m_plater->get_partplate_list().get_curr_plate();
            if (plate == nullptr) return;
        }

        /* check gcode is valid */
        if (!plate->is_valid_gcode_file() && m_print_type == "from_normal") {
            ctl.update_status(curr_percent, check_gcode_failed_str);
            return;
        }

        if (ctl.was_canceled()) {
            ctl.update_status(curr_percent, printjob_cancel_str);
            return;
        }
    }

    const std::string transport_project_name = truncate_string(m_project_name, 100);
    int curr_plate_idx = 0;

    if (m_print_type == "from_normal") {
        if (plate_data.is_valid)
            curr_plate_idx = plate_data.cur_plate_index;
        if (job_data.plate_idx >= 0)
            curr_plate_idx = job_data.plate_idx + 1;
        else if (job_data.plate_idx == PLATE_CURRENT_IDX)
            curr_plate_idx = m_plater->get_partplate_list().get_curr_plate_index() + 1;
        else if (job_data.plate_idx == PLATE_ALL_IDX)
            curr_plate_idx = m_plater->get_partplate_list().get_curr_plate_index() + 1;
        else
            curr_plate_idx = m_plater->get_partplate_list().get_curr_plate_index() + 1;
    }
    else if(m_print_type == "from_sdcard_view") {
        curr_plate_idx = m_print_from_sdc_plate_idx;
    }

    PartPlate* curr_plate = m_plater->get_partplate_list().get_curr_plate();
    if (curr_plate) {
        this->task_bed_type = bed_type_to_bambu_task_string(plate_data.is_valid ? plate_data.bed_type : curr_plate->get_bed_type(true));
    }

    PrintParams params;

    // local print access
    params.dev_ip = m_dev_ip;
    params.use_ssl_for_ftp  = m_local_use_ssl_for_ftp;
    params.use_ssl_for_mqtt  = m_local_use_ssl;
    params.username = m_agent->default_lan_username();
    params.password = m_access_code;

    // check access code and ip address. Agents that upload over HTTP validate the
    // credentials on the real transfer, so the dummy "verify_job" upload would only
    // leave a stray file on the printer.
    if (this->connection_type == "lan" && m_print_type == "from_normal" && m_agent->requires_upload_check()) {
        bool emmc_ok = false;
        bool ftp_ok = false;
        if (could_emmc_print) {
            std::string devIP = m_dev_ip;
            std::string accessCode = m_access_code;
            std::string url = "bambu:///local/" + devIP + "?port=6000&user=" + "bblp" + "&passwd=" + accessCode;
            try {
                std::unique_ptr<FileTransferTunnel> tunnel = std::make_unique<FileTransferTunnel>(module(), url);
                emmc_ok = tunnel->sync_start_connect();
            } catch (const std::exception &e) {
                BOOST_LOG_TRIVIAL(warning) << "eMMC tunnel unavailable, falling back to FTP: " << e.what();
                emmc_ok = false;
            }
        }
        {
            params.dev_id = m_dev_id;
            params.project_name = "verify_job";
            params.filename = job_data._temp_path.string();
            params.connection_type = this->connection_type;

            result = m_agent->start_send_gcode_to_sdcard(params, nullptr, nullptr, nullptr);

            ftp_ok = result == 0;
        }
        if (!emmc_ok && !ftp_ok) {
            bool legacy_mode = BBLNetworkPlugin::instance().use_legacy_network();
            BOOST_LOG_TRIVIAL(error) << "LAN connection verification failed:"
                << " emmc_ok=" << emmc_ok
                << ", ftp_ok=" << ftp_ok
                << ", ftp_result=" << result
                << ", dev_ip=" << m_dev_ip
                << ", dev_id=" << m_dev_id
                << ", password_length=" << m_access_code.size()
                << ", legacy_mode=" << (legacy_mode ? "true" : "false");
            m_enter_ip_address_fun_fail();
            m_job_finished = true;
            return;
        }

        params.project_name = "";
        params.filename = "";
    }

    params.dev_id               = m_dev_id;
    params.ftp_folder           = m_ftp_folder;
    params.filename             = job_data._3mf_path.string();
    params.config_filename      = job_data._3mf_config_path.string();
    params.plate_index          = curr_plate_idx;
    params.task_bed_leveling    = this->task_bed_leveling;
    params.task_flow_cali       = this->task_flow_cali;
    params.task_vibration_cali  = this->task_vibration_cali;
    params.task_layer_inspect   = this->task_layer_inspect;
    params.task_record_timelapse= this->task_record_timelapse;
    params.task_timelapse_use_internal = this->task_timelapse_use_internal;
    params.nozzle_mapping       = this->task_nozzle_mapping;
    params.ams_mapping          = this->task_ams_mapping;
    params.ams_mapping2         = this->task_ams_mapping2;
    params.ams_mapping_info     = this->task_ams_mapping_info;
    params.nozzles_info         = this->task_nozzles_info;
    params.connection_type      = this->connection_type;
    params.task_use_ams         = this->task_use_ams;
    params.task_bed_type        = this->task_bed_type;
    params.print_type           = this->m_print_type;
    params.auto_bed_leveling    = this->auto_bed_leveling;
    params.auto_flow_cali       = this->auto_flow_cali;
    params.auto_offset_cali     = this->auto_offset_cali;
    params.extruder_cali_manual_mode = this->extruder_cali_manual_mode;
    params.task_ext_change_assist = this->task_ext_change_assist;
    PassiveChamberPreheatParams passive_chamber_preheat;
    if (m_print_type == "from_normal") {
        ctl.call_on_main_thread([this, curr_plate_idx, &passive_chamber_preheat] {
            // The UI may display another plate; use the plate selected for this job.
            PartPlate* plate = m_plater->get_partplate_list().get_plate(curr_plate_idx - 1);
            if (!plate)
                return;
            const auto used_filaments = plate->get_extruders(true);
            const DynamicPrintConfig config = wxGetApp().preset_bundle->full_config();
            const auto temperature_for_plate = [&](const std::string& key) {
                const auto* values = config.option<ConfigOptionInts>(key);
                return values ? PrintJobPreheat::max_temperature(values->values, used_filaments) : 0;
            };
            passive_chamber_preheat.chamber_target = temperature_for_plate("chamber_temperature");

            const BedType bed_type = plate_data.is_valid ? plate_data.bed_type : plate->get_bed_type(true);
            const std::string bed_temp_key = get_bed_temp_1st_layer_key(bed_type);
            if (!bed_temp_key.empty())
                passive_chamber_preheat.start_bed_temp = temperature_for_plate(bed_temp_key);
        }).get();
    }
    // Allow disabling the eMMC print path via AppConfig. Plugin 02.03.00.62's
    // eMMC tunnel code hangs indefinitely at the upload phase with some
    // printers (e.g., Bambu H2D), so we default to disabled. Users with
    // working eMMC support can opt-in by setting disable_emmc_print = 0.
    bool disable_emmc = true;
    if (wxGetApp().app_config) {
        auto v = wxGetApp().app_config->get("disable_emmc_print");
        if (v == "0" || v == "false")
            disable_emmc = false;
    }
    params.try_emmc_print         = this->could_emmc_print && !disable_emmc;

    if (m_print_type == "from_sdcard_view") {
        params.dst_file = m_dst_path;
    }

    if (wxGetApp().model().model_info && wxGetApp().model().model_info.get()) {
        ModelInfo* model_info = wxGetApp().model().model_info.get();
        auto origin_profile_id = model_info->metadata_items.find(BBL_DESIGNER_PROFILE_ID_TAG);
        if (origin_profile_id != model_info->metadata_items.end()) {
            try {
                params.origin_profile_id    = std::stoi(origin_profile_id->second.c_str());
            }
            catch(...) {}
        }
        auto origin_model_id = model_info->metadata_items.find(BBL_DESIGNER_MODEL_ID_TAG);
        if (origin_model_id != model_info->metadata_items.end()) {
            try {
                params.origin_model_id = origin_model_id->second;
            }
            catch(...) {}
        }

        auto profile_name = model_info->metadata_items.find(BBL_DESIGNER_PROFILE_TITLE_TAG);
        if (profile_name != model_info->metadata_items.end()) {
            try {
                params.preset_name = profile_name->second;
            }
            catch (...) {}
        }

         if (m_print_type != "from_sdcard_view") {
            auto model_name = model_info->metadata_items.find(BBL_DESIGNER_MODEL_TITLE_TAG);
            if (model_name != model_info->metadata_items.end()) {
                try {
                    std::string mall_model_name = model_name->second;
                    std::replace(mall_model_name.begin(), mall_model_name.end(), ' ', '_');
                    const char *unusable_symbols = "<>[]:/\\|?*\" ";
                    for (const char *symbol = unusable_symbols; *symbol != '\0'; ++symbol) { std::replace(mall_model_name.begin(), mall_model_name.end(), *symbol, '_'); }

                    std::regex pattern("_+");
                    params.project_name = std::regex_replace(mall_model_name, pattern, "_");
                    params.project_name = truncate_string(params.project_name, 100);
                } catch (...) {}
            }
        }
    }

    params.stl_design_id = 0;
    if (!wxGetApp().model().stl_design_id.empty()) {

        auto country_code = wxGetApp().app_config->get_country_code();
        bool match_code = false;

        if (wxGetApp().model().stl_design_country == "DEV" && (country_code == "ENV_CN_DEV" || country_code == "NEW_ENV_DEV_HOST")) {
            match_code = true;
        }

        if (wxGetApp().model().stl_design_country == "QA" && (country_code == "ENV_CN_QA" || country_code == "NEW_ENV_QAT_HOST")) {
            match_code = true;
        }

        if (wxGetApp().model().stl_design_country == "CN_PRE" && (country_code == "ENV_CN_PRE" || country_code == "NEW_ENV_PRE_HOST")) {
            match_code = true;
        }

        if (wxGetApp().model().stl_design_country == "US_PRE" && country_code == "ENV_US_PRE") {
            match_code = true;
        }

        if (country_code == wxGetApp().model().stl_design_country) {
            match_code = true;
        }

        if (match_code) {
            int stl_design_id = 0;
            try {
                stl_design_id = std::stoi(wxGetApp().model().stl_design_id);
            }
            catch (const std::exception&) {
                stl_design_id = 0;
            }
            params.stl_design_id = stl_design_id;
        }
    }

    if (params.preset_name.empty() && m_print_type == "from_normal") { params.preset_name = wxString::Format("%s_plate_%d", transport_project_name, curr_plate_idx).ToStdString(); }
    if (params.project_name.empty()) {params.project_name = transport_project_name;}

    if (m_is_calibration_task) {
        params.project_name = transport_project_name;
        params.origin_model_id = "";
    }

    if (params.task_ext_change_assist && !external_filaments.empty() && curr_plate_idx > 0) {
        std::string gcode_path;
        ctl.call_on_main_thread([this, curr_plate_idx, &gcode_path] {
            if (auto *plate = m_plater->get_partplate_list().get_plate(curr_plate_idx - 1)) {
                if (const auto *slice = plate->get_slice_result())
                    gcode_path = slice->filename;
            }
        }).get();
        if (!gcode_path.empty()) {
            boost::nowide::ifstream gcode(gcode_path, std::ios::binary);
            if (gcode) {
                m_external_filament_job = std::make_shared<ExternalFilamentJob>();
                m_external_filament_job->plan = ExternalFilamentPlan::read(gcode, std::move(external_filaments));
                m_external_filament_job->project_name = params.project_name;
                m_external_filament_job->preset_name = params.preset_name;
                m_external_filament_job->previous_job_id = m_inventory_bambu_baseline.job_id;
                m_external_filament_job->local_gcode_file = "Metadata/plate_" + std::to_string(curr_plate_idx) + ".gcode";
                if (m_ha_ticket && !m_ha_ticket->manual_external.empty() && !m_inventory_job_id.empty()) {
                    auto &load_check = m_external_filament_job->load_check.emplace();
                    load_check.source = m_ha_ticket->source;
                    load_check.job_uuid = m_inventory_job_id;
                    for (const auto &row : m_ha_ticket->expected) {
                        if (row.manual_external)
                            load_check.manual_rolls.emplace(static_cast<int>(row.project_index), row.spool_uuid);
                    }
                }
            }
        }
    }

    wxString error_text;
    std::string msg_text;


    const int StagePercentPoint[(int)PrintingStageFinished + 1] = {
        20,     // PrintingStageCreate
        30,     // PrintingStageUpload
        70,     // PrintingStageWaiting
        75,     // PrintingStageRecord
        97,     // PrintingStageSending
        100,    // PrintingStageFinished
        100     // PrintingStageFinished
    };

    bool is_try_lan_mode = false;
    bool is_try_lan_mode_failed = false;

    std::atomic<bool> start_possible{false};
    auto update_fn = [this, &ctl, &start_possible,
        &is_try_lan_mode,
        &is_try_lan_mode_failed,
        &msg,
        &curr_percent,
        StagePercentPoint
    ](int stage, int code, std::string info) {
                        if (stage == PrintingStageSending || stage == PrintingStageWaitPrinter ||
                            stage == PrintingStageFinished || stage == PrintingStageWaiting)
                            start_possible = true;

                        if (stage == SendingPrintJobStage::PrintingStageCreate && !is_try_lan_mode_failed) {
                            if (this->connection_type == "lan") {
                                msg = _u8L("Sending print job over LAN");
                            } else {
                                msg = _u8L("Sending print job through cloud service");
                            }
                        }
                        else if (stage == SendingPrintJobStage::PrintingStageUpload && !is_try_lan_mode_failed) {
                            if (code >= 0 && code <= 100 && !info.empty()) {
                                if (this->connection_type == "lan") {
                                    msg = _u8L("Sending print job over LAN");
                                } else {
                                    msg = _u8L("Sending print job through cloud service");
                                }
                                msg += format("(%s)", info);
                            }
                        }
                        else if (stage == SendingPrintJobStage::PrintingStageWaiting) {
                            if (this->connection_type == "lan") {
                                msg = _u8L("Sending print job over LAN");
                            } else {
                                msg = _u8L("Sending print job through cloud service");
                            }
                        }
                        else  if (stage == SendingPrintJobStage::PrintingStageRecord && !is_try_lan_mode) {
                            msg = _u8L("Sending print configuration");
                        }
                        else if (stage == SendingPrintJobStage::PrintingStageSending && !is_try_lan_mode) {
                            if (!info.empty()) {
                                msg = info;
                            }
                            else if (this->connection_type == "lan") {
                                msg = _u8L("Sending print job over LAN");
                            } else {
                                msg = _u8L("Sending print job through cloud service");
                            }
                        }
                        else if (stage == SendingPrintJobStage::PrintingStageFinished) {
                            msg = format(_u8L("Successfully sent. Will automatically jump to the device page in %ss"), info);
                            if (m_print_job_completed_id == wxGetApp().plater()->get_send_calibration_finished_event()) {
                                msg = format(_u8L("Successfully sent. Will automatically jump to the next page in %ss"), info);
                            }
                            ctl.clear_percent();
                        } else {
                            if (this->connection_type == "lan") {
                                msg = _u8L("Sending print job over LAN");
                            } else {
                                msg = _u8L("Sending print job through cloud service");
                            }
                        }

                        // update current percnet
                        if (stage >= 0 && stage <= (int) PrintingStageFinished) {
                            curr_percent = StagePercentPoint[stage];
                            if ((stage == SendingPrintJobStage::PrintingStageUpload
                                || stage == SendingPrintJobStage::PrintingStageRecord)
                                && (code > 0 && code <= 100)) {
                                curr_percent = (StagePercentPoint[stage + 1] - StagePercentPoint[stage]) * code / 100 + StagePercentPoint[stage];
                            }
                            else if (stage == SendingPrintJobStage::PrintingStageSending
                                && !info.empty()
                                && code >= 0 && code <= 100) {
                                curr_percent = code;
                            }
                        }

                        //get errors
                        if (code > 100 || code < 0 || stage == SendingPrintJobStage::PrintingStageERROR) {
                            if (code == BAMBU_NETWORK_ERR_PRINT_WR_FILE_OVER_SIZE || code == BAMBU_NETWORK_ERR_PRINT_SP_FILE_OVER_SIZE) {
                                m_plater->update_print_error_info(code, desc_file_too_large, info);
                            }else if (code == BAMBU_NETWORK_ERR_PRINT_WR_FILE_NOT_EXIST || code == BAMBU_NETWORK_ERR_PRINT_SP_FILE_NOT_EXIST){
                                m_plater->update_print_error_info(code, desc_fail_not_exist, info);
                            }else if (code == BAMBU_NETWORK_ERR_PRINT_LP_UPLOAD_FTP_FAILED || code == BAMBU_NETWORK_ERR_PRINT_SG_UPLOAD_FTP_FAILED) {
                                m_plater->update_print_error_info(code, desc_upload_ftp_failed, info);
                            }else {
                                m_plater->update_print_error_info(code, desc_network_error, info);
                            }
                        }
                        else {
                             ctl.update_status(curr_percent, msg);
                        }
                    };

    auto cancel_fn = [&ctl]() {
            return ctl.was_canceled();
        };


    DeviceManager* dev = wxGetApp().getDeviceManager();
    MachineObject* obj = dev->get_selected_machine();
    if (m_ha_ticket) ctl.call_on_main_thread([this,&obj] {
        obj = HaMaterialPrint::paired_machine(m_dev_id);
    }).get();

    auto wait_fn = [this, &ctl, &obj](int state, std::string job_info) {
            BOOST_LOG_TRIVIAL(info) << "print_job: get_job_info = " << job_info;

            std::string curr_job_id;
            json job_info_j;
            try {
                job_info_j = json::parse(job_info);
                if (job_info_j.contains("job_id")) {
                    curr_job_id = DevJsonValParser::get_longlong_val(job_info_j["job_id"]);
                }
                BOOST_LOG_TRIVIAL(trace) << "print_job: curr_obj_id=" << curr_job_id;

            } catch(...) {
                ;
            }

            if (m_external_filament_job && !curr_job_id.empty() && curr_job_id != "0")
                m_external_filament_job->job_id = curr_job_id;

            if (!m_inventory_job_id.empty() && !curr_job_id.empty()) {
                if (m_ha_ticket)
                    m_ha_external_job_id = curr_job_id;
                else
                    wxGetApp().filament_inventory().bind_bambu_job_id(
                        m_inventory_job_id, m_dev_id, curr_job_id);
            }

            if (obj == nullptr || !obj->is_support_wait_sending_finish) {
                return true;
            }

            if (obj) {
                int time_out = 0;
                while (time_out < PRINT_JOB_SENDING_TIMEOUT) {
                    BOOST_LOG_TRIVIAL(trace) << "print_job: obj job_id = " << obj->job_id_;
                    if (!obj->job_id_.empty() && obj->job_id_.compare(curr_job_id) == 0) {
                        BOOST_LOG_TRIVIAL(info) << "print_job: got job_id = " << obj->job_id_ << ", time_out=" << time_out;
                        return true;
                    }
                    if (obj->is_in_printing_status(obj->print_status)) {
                        BOOST_LOG_TRIVIAL(info) << "print_job: printer has enter printing status, s = " << obj->print_status;
                        return true;
                    }
                    // Break the wait-for-print-start loop on user cancel.
                    if (ctl.was_canceled()) {
                        BOOST_LOG_TRIVIAL(info) << "print_job: user cancel the job " << obj->job_id_;
                        return true;
                    }
                    time_out++;
                    boost::this_thread::sleep_for(boost::chrono::milliseconds(1000));
                }
                //this->update_status(curr_percent, _L("Print task sending times out."));
                //m_plater->update_print_error_info(BAMBU_NETWORK_ERR_TIMEOUT, wait_sending_finish.ToStdString(), desc_wait_sending_finish.ToStdString());
                BOOST_LOG_TRIVIAL(info) << "print_job: timeout, cancel the job" << obj->job_id_;
                /* handle tiemout */
                //obj->command_task_cancel(curr_job_id);
                //return false;
                return true;
            }
            BOOST_LOG_TRIVIAL(info) << "print_job: obj is null";
            return true;
    };

    if (cancel_fn()) return;
    ctl.call_on_main_thread([&] {
        if (m_ha_ticket && m_ha_ticket->without_stock_tracking()) {
            if (params.project_name.empty())
                throw std::runtime_error("The stockless print attempt requires a transport print name");
            try {
                HaMaterialPrint::reserve_without_stock(*m_ha_ticket,params.project_name,m_inventory_job_id);
            } catch (const HaInventoryRequestError &error) {
                // A definite refusal has no reservation to compensate. Keep
                // the existing reconciliation path on transport uncertainty.
                m_ha_reservation_rejected = error.status == 400 || error.status == 409;
                throw;
            }
        }
        if (Slic3r::HaJobPreheat::use_server(bool(m_ha_ticket),HaMaterialProvider::snapshot())) {
            const bool enabled = wxGetApp().app_config->get_bool("passive_chamber_preheat") &&
                m_print_type == "from_normal" && passive_chamber_preheat.chamber_target > 0 && passive_chamber_preheat.start_bed_temp > 0;
            const auto source = m_ha_ticket->source;
            m_ha_preheat = std::make_shared<HaJobPreheat::Client>(source,ha_inventory_token(source),m_inventory_job_id,m_dev_id,
                nlohmann::json{{"enabled",enabled},{"chamber_target",passive_chamber_preheat.chamber_target},
                    {"print_bed_target",passive_chamber_preheat.start_bed_temp},
                    {"preheat_bed_target",obj ? obj->get_bed_temperature_limit() : 0}});
        }
    }).get();
    const auto set_preheat_active = [this,&ctl](bool active) {
        if (m_preheat_state_callback)
            ctl.call_on_main_thread([this,active] { m_preheat_state_callback(active); }).get();
    };
    bool server_preheat_ready = false;
    const auto server_preheat = [&]() {
        if (server_preheat_ready) return true;
        set_preheat_active(true);
        ScopeGuard inactive([&] { set_preheat_active(false); });
        bool ready = m_ha_preheat->start();
        while (true) {
            if (cancel_fn()) return false;
            if (m_skip_preheat->exchange(false)) ready = m_ha_preheat->skip();
            if (ready) { server_preheat_ready = true; return true; }
            update_fn(PrintingStageSending,0,"Home Assistant preheat: " + m_ha_preheat->phase() + " (" + m_ha_preheat->reason() + ")");
            for (int i=0; i<8 && !cancel_fn() && !m_skip_preheat->load(); ++i)
                boost::this_thread::sleep_for(boost::chrono::milliseconds(250));
            if (!cancel_fn()) ready = m_ha_preheat->read();
        }
    };
    const auto verify_dispatch_mapping = [&]() {
        if (m_ha_ticket) {
            if (cancel_fn()) throw std::runtime_error("Print dispatch was cancelled");
            const auto preheat = m_ha_preheat ? m_ha_preheat->claim() : nlohmann::json();
            try {
                ctl.call_on_main_thread([this,&params,&preheat] {
                    HaMaterialPrint::before_dispatch(*m_ha_ticket,m_inventory_job_id,params.project_name,preheat,
                        [this] { m_ha_dispatch_guard.begin_claim(); });
                    m_ha_prepared = true;
                    m_ha_upload_review = HaMaterialProvider::snapshot()
                        .value("capabilities", nlohmann::json::object()).value("upload_review_v1", false);
                    m_ha_dispatch_guard.confirm_claim();
                }).get();
            } catch (const HaInventoryRequestError& error) {
                // These responses definitively reject this request. Transport
                // failures and malformed success replies retain uncertainty.
                if (error.status == 400 || error.status == 409) m_ha_dispatch_guard.reject_claim();
                throw;
            }
            m_ha_dispatch_guard.begin_dispatch();
        }
    };
    auto passive_preheat_fn = [&]() {
        if (m_ha_ticket) ctl.call_on_main_thread([this] {
            HaMaterialPrint::verify_mapping(*m_ha_ticket,m_inventory_job_id);
        }).get();
        if (m_ha_preheat) return server_preheat();
        if (wxGetApp().app_config && !wxGetApp().app_config->get_bool("passive_chamber_preheat"))
            return true;
        return wait_for_passive_chamber_preheat(obj, passive_chamber_preheat, update_fn, cancel_fn, m_skip_preheat,set_preheat_active);
    };

    if (m_print_type == "from_sdcard_view") {
        BOOST_LOG_TRIVIAL(info) << "print_job: try to send with cloud, model is sdcard view";
        ctl.update_status(curr_percent, _u8L("Sending print job through cloud service"));
        if (m_ha_preheat && !server_preheat()) return;
        verify_dispatch_mapping();
        m_inventory_dispatch_attempted = true;
        mark_lifecycle_started();
        result = m_agent->start_sdcard_print(params, update_fn, cancel_fn);
    } else if (params.connection_type != "lan") {
        if (params.dev_ip.empty())
            params.comments = "no_ip";
        else if (this->cloud_print_only)
            params.comments = "low_version";
        else if (!this->has_sdcard)
            params.comments = "no_sdcard";
        else if (params.password.empty())
            params.comments = "no_password";


        //use ftp only
        if (!wxGetApp().app_config->get("lan_mode_only").empty() && wxGetApp().app_config->get("lan_mode_only") == "1") {

            if (params.password.empty() || params.dev_ip.empty()) {
                error_text = wxString::Format(_L("Access code:%s IP address:%s"), params.password, params.dev_ip);
                result = BAMBU_NETWORK_ERR_FTP_UPLOAD_FAILED;
            }
            else {
                BOOST_LOG_TRIVIAL(info) << "print_job: use ftp send print only";
                if (!passive_preheat_fn()) {
                    ctl.update_status(curr_percent, printjob_cancel_str);
                    return;
                }
                ctl.update_status(curr_percent, _u8L("Sending print job over LAN"));
                is_try_lan_mode = true;
                verify_dispatch_mapping();
        m_inventory_dispatch_attempted = true;
                mark_lifecycle_started();
                result = m_agent->start_local_print_with_record(params, update_fn, cancel_fn, wait_fn);
                if (result < 0) {
                    error_text = wxString::Format(_L("Access code:%s IP address:%s"), params.password, params.dev_ip);
                    // try to send with cloud
                    BOOST_LOG_TRIVIAL(warning) << "print_job: use ftp send print failed";
                }
            }
        }
        else {
            if (!this->cloud_print_only
                && !params.password.empty()
                && !params.dev_ip.empty()
                && this->has_sdcard) {
                // try to send local with record
                BOOST_LOG_TRIVIAL(info) << "print_job: try to start local print with record";
                if (!passive_preheat_fn()) {
                    ctl.update_status(curr_percent, printjob_cancel_str);
                    return;
                }
                ctl.update_status(curr_percent, _u8L("Sending print job over LAN"));
                verify_dispatch_mapping();
        m_inventory_dispatch_attempted = true;
                mark_lifecycle_started();
                result = m_agent->start_local_print_with_record(params, update_fn, cancel_fn, wait_fn);
                if (result == 0) {
                    params.comments = "";
                }
                else if (result == BAMBU_NETWORK_ERR_PRINT_WR_UPLOAD_FTP_FAILED) {
                    params.comments = "upload_failed";
                }
                else {
                    params.comments = (boost::format("failed(%1%)") % result).str();
                }
                if (result < 0 && !m_ha_ticket) {
                    is_try_lan_mode_failed = true;
                    // try to send with cloud
                    BOOST_LOG_TRIVIAL(warning) << "print_job: try to send with cloud";
                    ctl.update_status(curr_percent, _u8L("Sending print job through cloud service"));
                    verify_dispatch_mapping();
        m_inventory_dispatch_attempted = true;
                    // Started was already emitted before the local attempt.
                    result = m_agent->start_print(params, update_fn, cancel_fn, wait_fn);
                }
            }
            else {
                BOOST_LOG_TRIVIAL(info) << "print_job: send with cloud";
                if (!passive_preheat_fn()) {
                    ctl.update_status(curr_percent, printjob_cancel_str);
                    return;
                }
                ctl.update_status(curr_percent, _u8L("Sending print job through cloud service"));
                verify_dispatch_mapping();
        m_inventory_dispatch_attempted = true;
                mark_lifecycle_started();
                result = m_agent->start_print(params, update_fn, cancel_fn, wait_fn);
            }
        }
    } else {
        if (this->could_emmc_print) {
            if (!passive_preheat_fn()) {
                ctl.update_status(curr_percent, printjob_cancel_str);
                return;
            }
            ctl.update_status(curr_percent, _u8L("Sending print job over LAN"));
            verify_dispatch_mapping();
        m_inventory_dispatch_attempted = true;
            mark_lifecycle_started();
            result = m_agent->start_local_print(params, update_fn, cancel_fn);
        } else {
            switch(this->sdcard_state) {
                case DevStorage::SdcardState::NO_SDCARD:
                    ctl.update_status(curr_percent, _u8L("A Storage needs to be inserted before printing via LAN."));
                    return;
                case DevStorage::SdcardState::HAS_SDCARD_ABNORMAL:
                    if(this->has_sdcard) {
                        // means the storage is abnormal but can be used option is enabled
                        if (!passive_preheat_fn()) {
                            ctl.update_status(curr_percent, printjob_cancel_str);
                            return;
                        }
                        ctl.update_status(curr_percent, _u8L("Sending print job over LAN, but the Storage in the printer is abnormal and print-issues may be caused by this."));
                        verify_dispatch_mapping();
        m_inventory_dispatch_attempted = true;
                        mark_lifecycle_started();
                        result = m_agent->start_local_print(params, update_fn, cancel_fn);
                        break;
                    }
                    ctl.update_status(curr_percent, _u8L("The Storage in the printer is abnormal. Please replace it with a normal Storage before sending print job to printer."));
                    return;
                case DevStorage::SdcardState::HAS_SDCARD_READONLY:
                    ctl.update_status(curr_percent, _u8L("The Storage in the printer is read-only. Please replace it with a normal Storage before sending print job to printer."));
                    return;
                case DevStorage::SdcardState::HAS_SDCARD_NORMAL:
                    if (!passive_preheat_fn()) {
                        ctl.update_status(curr_percent, printjob_cancel_str);
                        return;
                    }
                    ctl.update_status(curr_percent, _u8L("Sending print job over LAN"));
                    verify_dispatch_mapping();
        m_inventory_dispatch_attempted = true;
                    mark_lifecycle_started();
                    result = m_agent->start_local_print(params, update_fn, cancel_fn);
                    break;
                default:
                    ctl.update_status(curr_percent, _u8L("Encountered an unknown error with the Storage status. Please try again."));
                    return;
            }
        }
    }

    if (m_ha_ticket && m_ha_prepared) {
        const auto report = HaDispatchFailure::report(result, m_inventory_dispatch_attempted,
            m_ha_upload_review, start_possible.load() || !m_ha_external_job_id.empty() ||
            m_print_type == "from_sdcard_view");
        const auto outcome = report.at("outcome").get<std::string>();
        try {
            HaInventoryAuthority::provider_job("dispatch_result", m_inventory_job_id, report);
            m_ha_outcome_recorded = true;
        } catch (const std::exception &error) {
            // The authority helper keeps a durable bookkeeping receipt; never resend a print.
            BOOST_LOG_TRIVIAL(error) << "HA dispatch outcome awaits reconciliation: " << error.what();
            m_ha_outcome_recorded = true;
        }
        if (outcome != "rejected" && !m_ha_external_job_id.empty()) {
            try {
                HaInventoryAuthority::provider_job("bind_external_id",m_inventory_job_id,
                    {{"provider","bambu:" + m_dev_id},{"kind","job_id"},{"value",m_ha_external_job_id}});
            } catch (const std::exception &error) {
                BOOST_LOG_TRIVIAL(error) << "HA external job identifier awaits reconciliation: " << error.what();
            }
        }
    }
    if (result < 0) {
        if (!m_inventory_job_id.empty() && !m_ha_ticket) {
            wxGetApp().filament_inventory().mark_dispatch_failed(
                m_inventory_job_id,
                m_inventory_dispatch_attempted &&
                    inventory_dispatch_failure_is_ambiguous(result));
            m_inventory_handoff_complete = true;
        }
        curr_percent = -1;

        // The printer is still fetching its encryption flag (a transient state), so ask the
        // user to retry rather than showing a generic error.
        if (result == BAMBU_NETOWRK_ERR_PRINT_SP_ENC_FLAG_NOT_READY) {
            msg_text = _u8L("Retrieving printer information, please try again later.");
        } else if (result == BAMBU_NETWORK_ERR_PRINT_WR_FILE_NOT_EXIST || result == BAMBU_NETWORK_ERR_PRINT_SP_FILE_NOT_EXIST) {
            msg_text = file_is_not_exists_str;
        } else if (result == BAMBU_NETWORK_ERR_PRINT_SP_FILE_OVER_SIZE || result == BAMBU_NETWORK_ERR_PRINT_WR_FILE_OVER_SIZE) {
            msg_text = file_over_size_str;
        } else if (result == BAMBU_NETWORK_ERR_PRINT_WR_CHECK_MD5_FAILED || result == BAMBU_NETWORK_ERR_PRINT_SP_CHECK_MD5_FAILED) {
            msg_text = failed_in_cloud_service_str;
        } else if (result == BAMBU_NETWORK_ERR_PRINT_WR_GET_NOTIFICATION_TIMEOUT || result == BAMBU_NETWORK_ERR_PRINT_SP_GET_NOTIFICATION_TIMEOUT) {
            msg_text = timeout_to_upload_str;
        } else if (result == BAMBU_NETWORK_ERR_PRINT_LP_UPLOAD_FTP_FAILED || result == BAMBU_NETWORK_ERR_PRINT_SG_UPLOAD_FTP_FAILED) {
            msg_text = upload_ftp_failed_str;
        } else if (result == BAMBU_NETWORK_ERR_CANCELED) {
            msg_text = print_canceled_str;
            ctl.update_status(0, msg_text);
        } else {
            msg_text = send_print_failed_str;
        }

        if (result != BAMBU_NETWORK_ERR_CANCELED) {
            ctl.show_error_info(msg_text, 0, "", "");
        }

        BOOST_LOG_TRIVIAL(error) << "print_job: failed, result = " << result;
    } else {
        if (!m_inventory_job_id.empty() && !m_ha_ticket) {
            FilamentInventoryService::BambuStatusSnapshot current;
            current.printer_id = m_dev_id;
            if (obj != nullptr && obj->get_dev_id() == m_dev_id) {
                current.status = obj->print_status;
                current.job_id = obj->job_id_;
            }
            wxGetApp().filament_inventory().mark_bambu_dispatch_accepted(
                m_inventory_job_id, m_dev_id,
                {
                    m_dev_id,
                    m_inventory_bambu_baseline.status,
                    m_inventory_bambu_baseline.job_id
                },
                std::move(current));
            m_inventory_handoff_complete = true;
        }
        // wait for printer mqtt ready the same job id

        BOOST_LOG_TRIVIAL(error) << "print_job: send ok.";
        wxCommandEvent* evt = new wxCommandEvent(m_print_job_completed_id);
        if (!m_completed_evt_data.empty())
            evt->SetString(m_completed_evt_data);
        else
            evt->SetString(m_dev_id);
        if (m_print_job_completed_id == wxGetApp().plater()->get_send_calibration_finished_event()) {
            int sel = wxGetApp().mainframe->get_calibration_curr_tab();
            if (sel >= 0) {
                evt->SetInt(sel);
            }
        }
        wxQueueEvent(m_plater, evt);
        m_job_finished = true;
        m_lifecycle_success = true;
    }
}

void PrintJob::finalize(bool canceled, std::exception_ptr &eptr) {
    if (m_preheat_state_callback)
        m_preheat_state_callback(false);
    try {
        if (eptr)
            std::rethrow_exception(eptr);
        eptr = nullptr;
    } catch (...) {
        eptr = std::current_exception();
    }

    if (m_lifecycle_success && m_print_type == "from_normal") {
        if (auto *dev = wxGetApp().getDeviceManager()) {
            auto *machine = dev->get_selected_machine();
            if (!machine || machine->get_dev_id() != m_dev_id)
                machine = connection_type == "lan" ? dev->get_local_machine(m_dev_id) : dev->get_my_machine(m_dev_id);
            if (machine)
                machine->external_filament_job = std::move(m_external_filament_job);
        }
    }

    if (m_ha_ticket && !m_inventory_job_id.empty()) {
        if (m_ha_prepared && !m_ha_outcome_recorded) {
            try { HaMaterialPrint::dispatch_result(m_inventory_job_id,m_inventory_dispatch_attempted ? "uncertain" : "rejected"); }
            catch (const std::exception &error) { BOOST_LOG_TRIVIAL(error) << "HA dispatch reconciliation pending: " << error.what(); }
        } else if (m_ha_dispatch_guard.uncertain()) {
            // No dispatch_result is queued for an unconfirmed prepare: it may
            // never have committed. Keep the prepare journal and reservation;
            // recovery can replay only bookkeeping, never a physical print.
            try { wxGetApp().filament_inventory().store().mark_needs_review(m_inventory_job_id); }
            catch (const std::exception &error) { BOOST_LOG_TRIVIAL(error) << "HA claim requires review; reservation retained: " << error.what(); }
        } else if (!m_ha_prepared && m_ha_preheat && !m_ha_preheat_cancelled) {
            // Interrupted warm-up remains a reserved attempt for explicit HA
            // review/retry. Marking its inventory state here would revoke it.
            BOOST_LOG_TRIVIAL(warning) << "HA preheat requires review; reservation retained";
        } else if (!m_ha_prepared && !m_ha_reservation_rejected) {
            try {
                HaMaterialPrint::release_before_dispatch(*m_ha_ticket,m_inventory_job_id);
            } catch (const std::exception &error) {
                BOOST_LOG_TRIVIAL(error) << "HA reservation release pending: " << error.what();
            }
        }
        m_inventory_handoff_complete = true;
    }
    if (!m_inventory_job_id.empty() && !m_inventory_handoff_complete) {
        wxGetApp().filament_inventory().mark_dispatch_failed(
            m_inventory_job_id, m_inventory_dispatch_attempted);
        m_inventory_handoff_complete = true;
    }
    if (m_lifecycle_started && !m_lifecycle_finished) {
        LifecycleEventContext finish_ctx;
        finish_ctx.name = m_project_name;
        finish_ctx.device_id = m_dev_id;
        finish_ctx.source = "print_job";
        finish_ctx.code = canceled ? LifecycleEvtCode::Warn :
            (eptr || !m_lifecycle_success ? LifecycleEvtCode::Error : LifecycleEvtCode::Ok);
        finish_ctx.msg = canceled ? "cancelled" : (eptr ? "exception" :
            (m_lifecycle_success ? "" : "failed"));
        fire_lifecycle_event(LifecycleEvent::PrintJobFinished, finish_ctx);
        m_lifecycle_finished = true;
    }

    if (canceled || eptr)
        return;
}

void PrintJob::set_project_name(std::string name)
{
    m_project_name = name;
}

void PrintJob::set_dst_name(std::string path)
{
    m_dst_path = path;
}


void PrintJob::on_check_ip_address_fail(std::function<void()> func)
{
    m_enter_ip_address_fun_fail = func;
}

void PrintJob::on_check_ip_address_success(std::function<void()> func)
{
    m_enter_ip_address_fun_success = func;
}

// void PrintJob::connect_to_local_mqtt()
// {
//     this->update_status(0, wxEmptyString);
// }

void PrintJob::set_calibration_task(bool is_calibration)
{
    m_is_calibration_task = is_calibration;
}

}} // namespace Slic3r::GUI
