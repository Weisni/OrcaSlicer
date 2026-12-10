#pragma once
#include <cstdint>
#include <stdexcept>
#include <string>

namespace Slic3r::HaStockOverride {
struct Shortage : std::runtime_error {
    std::string spool, slot;
    int64_t required_mg, available_mg;

    Shortage(const std::string &spool, const std::string &slot, int64_t required, int64_t available)
        : std::runtime_error("The HA roll has insufficient available stock for this plate"),
          spool(spool), slot(slot), required_mg(required), available_mg(available) {}
};

inline void validate(const std::string &spool, const std::string &slot, int64_t required, int64_t remaining,
    int64_t available, const std::string &approved_spool, bool eligible)
{
    if (required <= available) return;
    if (!eligible || available <= 0 || available != remaining)
        throw std::runtime_error("The HA roll has insufficient available stock for this plate");
    if (approved_spool != spool)
        throw Shortage(spool, slot, required, available);
}
}
