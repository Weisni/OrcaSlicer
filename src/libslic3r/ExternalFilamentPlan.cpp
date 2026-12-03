#include "ExternalFilamentPlan.hpp"

#include <algorithm>
#include <charconv>
#include <utility>

namespace Slic3r {
namespace {

std::string_view trim(std::string_view text)
{
    const auto first = text.find_first_not_of(" \t\r");
    if (first == std::string_view::npos)
        return {};
    return text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}

std::optional<int> tool_arg(std::string_view command, std::string_view prefix, bool selector)
{
    if (command.substr(0, prefix.size()) != prefix)
        return {};
    auto digits = command.substr(prefix.size());
    // The P2S end-of-print unload uses S65535, without the A suffix.
    if (selector && !digits.empty() && digits.back() == 'A')
        digits.remove_suffix(1);
    else if (selector && digits != "65535")
        return {};
    if (digits.empty())
        return {};
    int tool = 0;
    const auto end = digits.data() + digits.size();
    const auto result = std::from_chars(digits.data(), end, tool);
    if (result.ec != std::errc{} || result.ptr != end || tool < 0)
        return {};
    return tool;
}

std::optional<int> progress_arg(std::string_view command)
{
    if (command.substr(0, 3) != "M73" || command.size() < 5 ||
        (command[3] != ' ' && command[3] != '\t'))
        return {};
    auto args = trim(command.substr(4));
    while (!args.empty()) {
        const auto token = args.substr(0, args.find_first_of(" \t"));
        if (token.size() > 1 && token.front() == 'P') {
            int progress = 0;
            const auto end = token.data() + token.size();
            const auto result = std::from_chars(token.data() + 1, end, progress);
            if (result.ec == std::errc{} && result.ptr == end && progress >= 0 && progress <= 100)
                return progress;
            return {};
        }
        args = trim(args.substr(token.size()));
    }
    return {};
}

} // namespace

ExternalFilamentPlan ExternalFilamentPlan::read(std::istream &gcode, Filaments filaments)
{
    ExternalFilamentPlan plan;
    plan.m_filaments = std::move(filaments);
    plan.m_layers.emplace_back(); // Startup, before the first printed layer.
    int active_tool = -1;
    int pending_tool = -1;
    int start_line = 0;
    bool tool_selected = false;
    int progress = -1;
    std::vector<int> switch_progress;
    const auto add_candidate = [&](int tool) {
        auto &candidates = plan.m_layers.back().candidates;
        if (plan.m_filaments.count(tool) && std::find(candidates.begin(), candidates.end(), tool) == candidates.end())
            candidates.push_back(tool);
    };

    std::string line;
    for (int line_number = 1; std::getline(gcode, line); ++line_number) {
        const auto text = trim(line);
        if (text == "; CHANGE_LAYER") {
            if (pending_tool >= 0) {
                plan.m_layers.back().complete = false;
                pending_tool = active_tool = -1;
            }
            plan.m_layers.emplace_back();
            add_candidate(active_tool);
            continue;
        }

        const auto command = trim(text.substr(0, text.find(';')));
        if (const auto marker = progress_arg(command)) {
            progress = *marker;
            if (pending_tool >= 0 && switch_progress.back() != progress)
                switch_progress.push_back(progress);
        } else if (const auto start = tool_arg(command, "M620 S", true)) {
            if (pending_tool >= 0)
                plan.m_layers.back().complete = false;
            pending_tool = *start;
            start_line = line_number;
            tool_selected = false;
            switch_progress.assign(1, progress);
        } else if (const auto tool = tool_arg(command, "T", false)) {
            tool_selected = *tool == pending_tool;
            if (!tool_selected) {
                plan.m_layers.back().complete = false;
                active_tool = -1;
            }
        } else if (const auto end = tool_arg(command, "M621 S", true)) {
            if (pending_tool == *end && tool_selected) {
                active_tool = pending_tool;
                add_candidate(active_tool);
                plan.m_layers.back().changes.push_back({active_tool, start_line, line_number, std::move(switch_progress)});
            } else {
                plan.m_layers.back().complete = false;
                active_tool = -1;
            }
            pending_tool = -1;
        }
    }
    if (pending_tool >= 0)
        plan.m_layers.back().complete = false;
    if (gcode.bad())
        plan.m_layers.clear();
    return plan;
}

const ExternalFilamentPlan::Change *ExternalFilamentPlan::change_at_line(const Layer &layer, int line)
{
    // Stay inside the same bracketed switch whether the current line is zero- or one-based.
    for (const auto &change : layer.changes) {
        if (line > change.first_line && line < change.last_line)
            return &change;
    }
    return nullptr;
}

ExternalFilamentPlan::Hint ExternalFilamentPlan::hint(int layer, int line, int progress) const
{
    if (layer < 0 || static_cast<size_t>(layer) >= m_layers.size())
        return {};
    const auto &entry = m_layers[layer];
    Hint result{std::nullopt, entry.candidates};
    if (const auto *change = change_at_line(entry, line)) {
        if (m_filaments.count(change->tool))
            result.target = change->tool;
        return result;
    }
    // P2S local jobs can report only the layer and M73 progress. All switches
    // at that progress must agree, including switches to AMS filaments.
    if (entry.complete && layer > 0 && line <= 0 && progress > 0) {
        std::optional<int> tool;
        for (const auto &change : entry.changes) {
            if (std::find(change.progress.begin(), change.progress.end(), progress) == change.progress.end())
                continue;
            if (tool && *tool != change.tool)
                return result;
            tool = change.tool;
        }
        if (tool) {
            if (m_filaments.count(*tool))
                result.target = *tool;
            return result;
        }
    }
    if (entry.complete && result.candidates.size() == 1)
        result.target = result.candidates.front();
    return result;
}

std::optional<ExternalFilamentPlan::LoadChange> ExternalFilamentPlan::load_change(int layer, int line, int progress) const
{
    if (layer < 0 || static_cast<size_t>(layer) >= m_layers.size())
        return {};
    const auto &entry = m_layers[layer];
    const auto *selected = change_at_line(entry, line);
    if (line <= 0 && entry.complete) {
        if (layer == 0 && progress <= 0 && entry.changes.size() == 1) {
            selected = &entry.changes.front();
        } else if (progress >= 0) {
            for (const auto &change : entry.changes) {
                if (std::find(change.progress.begin(), change.progress.end(), progress) == change.progress.end())
                    continue;
                if (selected)
                    return {}; // Multiple switches share the marker, even if they use the same tool.
                selected = &change;
            }
        }
    }
    if (!selected || !m_filaments.count(selected->tool))
        return {};
    return LoadChange{selected->tool, selected->first_line};
}

std::optional<ExternalFilamentJob::LoadCheck::Request> ExternalFilamentJob::LoadCheck::next(
    const ExternalFilamentPlan &plan, int error_code, int layer, int line, int progress, bool removing)
{
    if ((error_code != 0x07FFC006 && error_code != 0x07FF8006) || removing || job_uuid.empty())
        return {};
    const auto change = plan.load_change(layer, line, progress);
    if (!change)
        return {};
    const auto roll = manual_rolls.find(change->target);
    if (roll == manual_rolls.end() || roll->second.empty() || !m_reported_lines.insert(change->first_line).second)
        return {};
    return Request{roll->second, layer, "ext-load-" + std::to_string(change->first_line)};
}

bool ExternalFilamentJob::matches(std::string_view reported_id, std::string_view reported_name,
                                  std::string_view file, std::uint64_t session, bool local)
{
    if (!job_id.empty())
        return reported_id == job_id;
    if (reported_name.empty() || (reported_name != project_name && reported_name != preset_name))
        return false;
    if (reported_id.empty() || reported_id == "0") {
        if (!local || !previous_local_session || session != *previous_local_session + 1 ||
            local_gcode_file.empty() || file.size() < local_gcode_file.size())
            return false;
        const auto prefix_size = file.size() - local_gcode_file.size();
        return file.substr(prefix_size) == local_gcode_file && (prefix_size == 0 || file[prefix_size - 1] == '/');
    }
    if (reported_id == previous_job_id)
        return false;
    job_id = reported_id;
    return true;
}

} // namespace Slic3r
