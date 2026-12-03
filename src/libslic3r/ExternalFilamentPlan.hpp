#pragma once

#include <istream>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Slic3r {

class ExternalFilamentPlan
{
public:
    struct Filament {
        std::string name;
        std::string rgb;
    };
    using Filaments = std::map<int, Filament>;

    struct Hint {
        std::optional<int> target;
        std::vector<int> candidates;
    };

    static ExternalFilamentPlan read(std::istream &gcode, Filaments filaments);
    Hint hint(int layer, int line) const;
    const Filament &filament(int id) const { return m_filaments.at(id); }

private:
    struct Change { int tool, first_line, last_line; };
    struct Layer {
        std::vector<int> candidates;
        std::vector<Change> changes;
        bool complete = true;
    };

    Filaments m_filaments;
    std::vector<Layer> m_layers;
};

struct ExternalFilamentJob {
    ExternalFilamentPlan plan;
    std::string project_name, preset_name, previous_job_id, job_id;

    bool matches(std::string_view reported_id, std::string_view reported_name);
};

} // namespace Slic3r
