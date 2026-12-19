#pragma once

#include <nlohmann/json.hpp>

namespace Slic3r::HaDispatchFailure {
// Only errors from a single print transport before its start message qualify.
// A cancellation or loss of the acknowledgement alone is never evidence.
inline nlohmann::json report(int result, bool attempted, bool supported, bool start_possible)
{
    nlohmann::json data = {{"outcome", result >= 0 ? "accepted" : attempted ? "uncertain" : "rejected"}};
    if (!supported || !attempted || start_possible)
        return data;
    switch (result) {
    case -4020: // Local FTP
    case -2130: // Local FTP with record
    case -4010: // Local size limit
    case -2040: // Recorded file size limit
    case -3090: // Cloud size limit
    case -2100: // Recorded file missing
    case -3070: // Cloud file missing
        data["failure"] = {{"phase", "before_start"}, {"code", result}};
        break;
    }
    return data;
}
} // namespace Slic3r::HaDispatchFailure
