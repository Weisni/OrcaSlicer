#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace Slic3r {

using RainbowFilamentColor = std::array<std::uint8_t, 3>;

inline double rainbow_filament_interval_mm(double amount, bool in_grams, double diameter, double density)
{
    if (!std::isfinite(amount) || amount <= 0)
        return 0;
    if (!in_grams)
        return amount;
    if (!std::isfinite(diameter) || !std::isfinite(density) || diameter <= 0 || density <= 0)
        return 0;
    constexpr double pi = 3.14159265358979323846;
    const double interval = 1000. * amount / (density * pi * diameter * diameter / 4.);
    return std::isfinite(interval) && interval > 0 ? interval : 0;
}

inline std::optional<RainbowFilamentColor> rainbow_filament_color(const std::vector<RainbowFilamentColor>& colors,
    double interval, double consumed)
{
    const double period = interval * static_cast<double>(colors.size());
    if (colors.size() < 2 || !std::isfinite(period) || period <= 0 || !std::isfinite(consumed) || consumed < 0)
        return std::nullopt;
    const double stop = std::fmod(consumed, period) / interval;
    const size_t index = std::min(static_cast<size_t>(stop), colors.size() - 1);
    const double t = stop - static_cast<double>(index);
    const auto& from = colors[index];
    const auto& to = colors[(index + 1) % colors.size()];
    RainbowFilamentColor result{};
    for (size_t channel = 0; channel < result.size(); ++channel)
        result[channel] = static_cast<std::uint8_t>(std::lround((1. - t) * from[channel] + t * to[channel]));
    return result;
}

class RainbowFilamentFeed
{
public:
    double advance(double delta)
    {
        if (!std::isfinite(delta))
            return 0;
        if (delta < 0) {
            m_retracted -= delta;
            return 0;
        }
        const double restored = std::min(delta, m_retracted);
        m_retracted -= restored;
        const double consumed = delta - restored;
        m_consumed += consumed;
        return consumed;
    }

    double consumed() const { return m_consumed; }

private:
    double m_retracted = 0;
    double m_consumed = 0;
};

} // namespace Slic3r
