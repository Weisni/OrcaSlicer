#pragma once

#include <cstdint>
#include <istream>
#include <map>
#include <optional>
#include <set>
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

    struct LoadChange {
        int target;
        int first_line;
    };

    static ExternalFilamentPlan read(std::istream &gcode, Filaments filaments);
    Hint hint(int layer, int line, int progress = -1) const;
    std::optional<LoadChange> load_change(int layer, int line, int progress) const;
    const Filament &filament(int id) const { return m_filaments.at(id); }

private:
    struct Change {
        int tool, first_line, last_line;
        std::vector<int> progress;
    };
    struct Layer {
        std::vector<int> candidates;
        std::vector<Change> changes;
        bool complete = true;
    };

    static const Change *change_at_line(const Layer &layer, int line);

    Filaments m_filaments;
    std::vector<Layer> m_layers;
};

struct ExternalFilamentJob {
    struct LoadCheck {
        struct Request {
            std::string spool_uuid;
            int layer;
            std::string step;
        };

        std::string source, job_uuid;
        std::map<int, std::string> manual_rolls;

        std::optional<Request> next(const ExternalFilamentPlan &plan, int error_code, int layer,
                                    int line, int progress, bool removing);

    private:
        std::set<int> m_reported_lines;
    };

    ExternalFilamentPlan plan;
    std::string project_name, preset_name, previous_job_id, job_id;
    std::string local_gcode_file;
    std::optional<std::uint64_t> previous_local_session;
    std::optional<LoadCheck> load_check;

    bool matches(std::string_view reported_id, std::string_view reported_name,
                 std::string_view file = {}, std::uint64_t session = 0, bool local = false);
};

} // namespace Slic3r
