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
        if (const auto start = tool_arg(command, "M620 S", true)) {
            if (pending_tool >= 0)
                plan.m_layers.back().complete = false;
            pending_tool = *start;
            start_line = line_number;
            tool_selected = false;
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
                plan.m_layers.back().changes.push_back({active_tool, start_line, line_number});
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

ExternalFilamentPlan::Hint ExternalFilamentPlan::hint(int layer, int line) const
{
    if (layer < 0 || static_cast<size_t>(layer) >= m_layers.size())
        return {};
    const auto &entry = m_layers[layer];
    Hint result{std::nullopt, entry.candidates};
    // Stay inside the same bracketed switch whether the current line is zero- or one-based.
    for (const auto &change : entry.changes) {
        if (line > change.first_line && line < change.last_line) {
            if (m_filaments.count(change.tool))
                result.target = change.tool;
            return result;
        }
    }
    if (entry.complete && result.candidates.size() == 1)
        result.target = result.candidates.front();
    return result;
}

bool ExternalFilamentJob::matches(std::string_view reported_id, std::string_view reported_name)
{
    if (reported_id.empty() || reported_id == "0")
        return false;
    if (!job_id.empty())
        return reported_id == job_id;
    if (reported_id == previous_job_id || reported_name.empty() ||
        (reported_name != project_name && reported_name != preset_name))
        return false;
    job_id = reported_id;
    return true;
}

} // namespace Slic3r
