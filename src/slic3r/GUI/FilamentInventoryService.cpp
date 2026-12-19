#include "FilamentInventoryService.hpp"

#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <utility>

#include <boost/filesystem.hpp>
#include <boost/log/trivial.hpp>

#include "libslic3r/Utils.hpp"

namespace Slic3r::GUI {

namespace {

std::string trim_copy(std::string value)
{
    const auto first = std::find_if_not(value.begin(), value.end(), [](unsigned char character) {
        return std::isspace(character) != 0;
    });
    const auto last = std::find_if_not(value.rbegin(), value.rend(), [](unsigned char character) {
        return std::isspace(character) != 0;
    }).base();
    return first < last ? std::string(first, last) : std::string();
}

bool usable_external_id(const std::string &value)
{
    const std::string normalized = trim_copy(value);
    return !normalized.empty() &&
           std::any_of(normalized.begin(), normalized.end(), [](unsigned char character) {
               return character != '0' && std::isspace(character) == 0;
           });
}

bool active_bambu_status(const std::string &status)
{
    return status == "RUNNING" || status == "PAUSE" ||
           status == "SLICING" || status == "PREPARE";
}

bool active_status_transition(
    const FilamentInventoryService::BambuStatusSnapshot &baseline,
    const FilamentInventoryService::BambuStatusSnapshot &current)
{
    return !active_bambu_status(baseline.status) &&
           active_bambu_status(current.status);
}

bool non_live_job_state(FilamentInventory::JobState state)
{
    return state == FilamentInventory::JobState::completed ||
           state == FilamentInventory::JobState::discarded ||
           state == FilamentInventory::JobState::needs_review;
}

bool active_evidence(
    const FilamentInventoryService::BambuStatusSnapshot &baseline,
    const FilamentInventoryService::BambuStatusSnapshot &current)
{
    if (!active_bambu_status(current.status))
        return false;
    if (usable_external_id(baseline.job_id))
        return usable_external_id(current.job_id) &&
               trim_copy(baseline.job_id) != trim_copy(current.job_id);
    return !active_bambu_status(baseline.status);
}

bool new_generation_id(
    const FilamentInventoryService::BambuStatusSnapshot &baseline,
    const FilamentInventoryService::BambuStatusSnapshot &current)
{
    return usable_external_id(current.job_id) &&
           (!usable_external_id(baseline.job_id) ||
            trim_copy(baseline.job_id) != trim_copy(current.job_id));
}

std::string bambu_provider(const std::string &printer_id)
{
    return "bambu:" + trim_copy(printer_id);
}

} // namespace

FilamentInventoryService::FilamentInventoryService()
    : FilamentInventoryService(std::string())
{}

FilamentInventoryService::FilamentInventoryService(std::string database_path)
    : m_database_path(std::move(database_path))
    , m_worker([this] { worker_loop(); })
{}

FilamentInventoryService::~FilamentInventoryService()
{
    {
        std::lock_guard<std::mutex> lock(m_queue_mutex);
        m_stopping = true;
    }
    m_queue_condition.notify_one();
    if (m_worker.joinable())
        m_worker.join();
}

FilamentInventory::Store &FilamentInventoryService::store()
{
    std::lock_guard<std::mutex> lock(m_store_mutex);
    if (!m_store) {
        if (m_database_path.empty()) {
            const boost::filesystem::path directory =
                boost::filesystem::path(Slic3r::data_dir()) / "filament_inventory";
            boost::filesystem::create_directories(directory);
            m_database_path =
                Slic3r::data_dir() + "/filament_inventory/inventory.sqlite3";
        }
        m_store = std::make_unique<FilamentInventory::Store>(m_database_path);
    }
    return *m_store;
}

void FilamentInventoryService::set_authority_refresher(std::function<void()> refresh)
{
    std::lock_guard<std::mutex> lock(m_queue_mutex);
    m_authority_refresher = std::move(refresh);
}

void FilamentInventoryService::mark_bambu_dispatch_accepted(
    const std::string &inventory_job_id, const std::string &printer_id,
    BambuStatusSnapshot baseline, BambuStatusSnapshot current)
{
    if (inventory_job_id.empty() || printer_id.empty())
        return;
    enqueue([this, inventory_job_id, printer_id,
             baseline = std::move(baseline),
             current = std::move(current)](FilamentInventory::Store &store) mutable {
        const FilamentInventory::PrintJob job = store.get_job(inventory_job_id);
        if (job.state != FilamentInventory::JobState::reserved &&
            job.state != FilamentInventory::JobState::printing)
            return;
        baseline.printer_id = printer_id;
        current.printer_id = printer_id;

        const auto previous_pending = m_pending_bambu_jobs.find(printer_id);
        if (previous_pending != m_pending_bambu_jobs.end() &&
            previous_pending->second.inventory_job_id != inventory_job_id) {
            const FilamentInventory::PrintJob previous_job =
                store.get_job(previous_pending->second.inventory_job_id);
            if (previous_job.state != FilamentInventory::JobState::completed &&
                previous_job.state != FilamentInventory::JobState::discarded &&
                previous_job.state != FilamentInventory::JobState::needs_review) {
                store.mark_needs_review(previous_job.id);
                m_revision.fetch_add(1, std::memory_order_release);
            }
            m_pending_bambu_jobs.erase(previous_pending);
        }

        PendingBambuJob pending {
            inventory_job_id, std::move(baseline), false, {}
        };

        const std::string provider = bambu_provider(printer_id);
        const auto exact = usable_external_id(current.job_id) ?
            store.find_job(provider, "job_id", trim_copy(current.job_id)) :
            std::nullopt;
        const bool identity_available =
            !exact || exact->id == inventory_job_id;
        const bool correlated_current_id =
            (exact && exact->id == inventory_job_id) ||
            (identity_available && new_generation_id(pending.baseline, current));
        if (correlated_current_id) {
            pending.external_job_id = trim_copy(current.job_id);
            store.bind_job_identifier(
                inventory_job_id, provider, "job_id", pending.external_job_id);
        }

        const bool terminal_current =
            current.status == "FINISH" || current.status == "FAILED";
        if (terminal_current && correlated_current_id) {
            if (current.status == "FINISH")
                store.commit_job(inventory_job_id);
            else
                store.mark_needs_review(inventory_job_id);
            m_revision.fetch_add(1, std::memory_order_release);
            return;
        }
        const bool stale_cached_id =
            exact && exact->id != inventory_job_id &&
            usable_external_id(pending.baseline.job_id) &&
            trim_copy(pending.baseline.job_id) == trim_copy(current.job_id);
        const bool correlated_active_status =
            active_status_transition(pending.baseline, current) &&
            (!exact || exact->id == inventory_job_id || stale_cached_id);
        if ((identity_available && active_evidence(pending.baseline, current)) ||
            (exact && exact->id == inventory_job_id &&
             active_bambu_status(current.status)) ||
            correlated_active_status) {
            if (correlated_current_id && usable_external_id(current.job_id) &&
                pending.external_job_id.empty()) {
                pending.external_job_id = trim_copy(current.job_id);
                store.bind_job_identifier(
                    inventory_job_id, provider, "job_id", pending.external_job_id);
            }
            if (stale_cached_id && !non_live_job_state(exact->state)) {
                store.mark_needs_review(exact->id);
                m_revision.fetch_add(1, std::memory_order_release);
            }
            if (job.state == FilamentInventory::JobState::reserved) {
                store.mark_printing(inventory_job_id);
                m_revision.fetch_add(1, std::memory_order_release);
            }
            pending.active_seen = true;
        }
        m_pending_bambu_jobs[printer_id] = std::move(pending);
    });
}

void FilamentInventoryService::bind_bambu_job_id(
    const std::string &inventory_job_id, const std::string &printer_id,
    const std::string &external_job_id)
{
    if (inventory_job_id.empty() || printer_id.empty() || !usable_external_id(external_job_id))
        return;
    enqueue([inventory_job_id, printer_id, provider = bambu_provider(printer_id),
             external_job_id = trim_copy(external_job_id)](FilamentInventory::Store &store) {
        store.bind_job_identifier(inventory_job_id, provider, "job_id", external_job_id);
    });
}

void FilamentInventoryService::mark_dispatch_failed(
    const std::string &inventory_job_id, bool ambiguous)
{
    if (inventory_job_id.empty())
        return;
    enqueue([this, inventory_job_id, ambiguous](FilamentInventory::Store &store) {
        const FilamentInventory::PrintJob job = store.get_job(inventory_job_id);
        if (job.state != FilamentInventory::JobState::completed &&
            job.state != FilamentInventory::JobState::discarded) {
            if (ambiguous || job.state != FilamentInventory::JobState::reserved)
                store.mark_needs_review(inventory_job_id);
            else
                store.discard_job(inventory_job_id);
            m_revision.fetch_add(1, std::memory_order_release);
        }
        for (auto iterator = m_pending_bambu_jobs.begin();
             iterator != m_pending_bambu_jobs.end();) {
            if (iterator->second.inventory_job_id == inventory_job_id)
                iterator = m_pending_bambu_jobs.erase(iterator);
            else
                ++iterator;
        }
    });
}

void FilamentInventoryService::observe_bambu_status(BambuStatusSnapshot snapshot)
{
    if (snapshot.printer_id.empty())
        return;
    enqueue([this, snapshot](FilamentInventory::Store &store) {
        const std::string provider = bambu_provider(snapshot.printer_id);
        std::optional<FilamentInventory::PrintJob> job;
        if (usable_external_id(snapshot.job_id))
            job = store.find_job(provider, "job_id", trim_copy(snapshot.job_id));
        bool resolved_by_exact_id = job.has_value();
        bool snapshot_id_correlated = resolved_by_exact_id;

        auto pending = m_pending_bambu_jobs.find(snapshot.printer_id);
        const auto stale_cached_exact_id = [&] {
            return job && pending != m_pending_bambu_jobs.end() &&
                   job->id != pending->second.inventory_job_id &&
                   usable_external_id(pending->second.baseline.job_id) &&
                   usable_external_id(snapshot.job_id) &&
                   trim_copy(pending->second.baseline.job_id) ==
                       trim_copy(snapshot.job_id);
        };
        const auto pending_has_different_generation = [&] {
            return pending != m_pending_bambu_jobs.end() &&
                   pending->second.active_seen &&
                   usable_external_id(pending->second.external_job_id) &&
                   usable_external_id(snapshot.job_id) &&
                   trim_copy(pending->second.external_job_id) !=
                       trim_copy(snapshot.job_id);
        };
        if (pending_has_different_generation()) {
            const FilamentInventory::PrintJob pending_job =
                store.get_job(pending->second.inventory_job_id);
            if (pending_job.state != FilamentInventory::JobState::completed &&
                pending_job.state != FilamentInventory::JobState::discarded &&
                pending_job.state != FilamentInventory::JobState::needs_review) {
                store.mark_needs_review(pending_job.id);
                m_revision.fetch_add(1, std::memory_order_release);
            }
            m_pending_bambu_jobs.erase(pending);
            return;
        }

        if (stale_cached_exact_id() &&
            !pending->second.active_seen &&
            (snapshot.status == "FINISH" ||
             snapshot.status == "FAILED" ||
             snapshot.status == "IDLE")) {
            // A newly dispatched print may initially receive the preceding
            // terminal snapshot with its still-cached job_id. Until a new
            // active lifecycle is observed, do not complete either job and
            // keep the pending correlation intact.
            return;
        }

        if (stale_cached_exact_id() &&
            (active_status_transition(pending->second.baseline, snapshot) ||
             (pending->second.active_seen &&
              (snapshot.status == "FINISH" ||
               snapshot.status == "FAILED" ||
               snapshot.status == "IDLE")))) {
            // Some LAN firmware keeps the preceding job_id cached while the
            // status already belongs to the newly dispatched print. Prefer the
            // single pending job only after observing its new active lifecycle;
            // never rebind the stale identifier to it.
            if (active_bambu_status(snapshot.status))
                pending->second.active_seen = true;
            if (!non_live_job_state(job->state)) {
                store.mark_needs_review(job->id);
                m_revision.fetch_add(1, std::memory_order_release);
            }
            job = store.get_job(pending->second.inventory_job_id);
            resolved_by_exact_id = false;
            snapshot_id_correlated = false;
        }

        if (!job) {
            if (pending != m_pending_bambu_jobs.end()) {
                const bool active_match =
                    active_evidence(pending->second.baseline, snapshot) ||
                    active_status_transition(pending->second.baseline, snapshot);
                bool matched_pending = false;
                if (active_match) {
                    pending->second.active_seen = true;
                    matched_pending = true;
                } else if (pending->second.active_seen &&
                           (snapshot.status == "FINISH" ||
                            snapshot.status == "FAILED" ||
                            snapshot.status == "IDLE")) {
                    matched_pending = true;
                }
                if (matched_pending) {
                    job = store.get_job(pending->second.inventory_job_id);
                    const bool pending_id_matches =
                        usable_external_id(pending->second.external_job_id) &&
                        usable_external_id(snapshot.job_id) &&
                        trim_copy(pending->second.external_job_id) ==
                            trim_copy(snapshot.job_id);
                    snapshot_id_correlated =
                        usable_external_id(snapshot.job_id) &&
                        (pending_id_matches ||
                         new_generation_id(pending->second.baseline, snapshot));
                }
            }
        }
        if (!job)
            return;

        pending = m_pending_bambu_jobs.find(snapshot.printer_id);
        if (pending != m_pending_bambu_jobs.end() &&
            pending->second.inventory_job_id == job->id &&
            snapshot_id_correlated &&
            usable_external_id(snapshot.job_id) &&
            pending->second.external_job_id.empty())
            pending->second.external_job_id = trim_copy(snapshot.job_id);

        if (snapshot_id_correlated && usable_external_id(snapshot.job_id))
            store.bind_job_identifier(
                job->id, provider, "job_id", trim_copy(snapshot.job_id));

        const auto clear_matching_pending = [&] {
            const auto current_pending = m_pending_bambu_jobs.find(snapshot.printer_id);
            if (current_pending != m_pending_bambu_jobs.end() &&
                current_pending->second.inventory_job_id == job->id)
                m_pending_bambu_jobs.erase(current_pending);
        };

        if (job->state == FilamentInventory::JobState::completed ||
            job->state == FilamentInventory::JobState::discarded ||
            job->state == FilamentInventory::JobState::needs_review) {
            clear_matching_pending();
        } else if (active_bambu_status(snapshot.status)) {
            store.mark_printing(job->id);
            if (job->state == FilamentInventory::JobState::reserved) {
                m_revision.fetch_add(1, std::memory_order_release);
                BOOST_LOG_TRIVIAL(info)
                    << "Filament inventory observed print start for job "
                    << job->id << " on printer " << snapshot.printer_id
                    << (snapshot_id_correlated ? " with external id" :
                                                      " without external id");
            }
            if (pending != m_pending_bambu_jobs.end() &&
                pending->second.inventory_job_id == job->id)
                pending->second.active_seen = true;
        } else if (snapshot.status == "FINISH") {
            const bool safe_terminal =
                resolved_by_exact_id ||
                (pending != m_pending_bambu_jobs.end() &&
                 pending->second.inventory_job_id == job->id &&
                 pending->second.active_seen);
            if (safe_terminal) {
                store.commit_job(job->id);
                BOOST_LOG_TRIVIAL(info)
                    << "Filament inventory automatically completed job "
                    << job->id << " on printer " << snapshot.printer_id
                    << (resolved_by_exact_id ? " by external id" :
                                                   " by observed active lifecycle");
            } else {
                store.mark_needs_review(job->id);
                BOOST_LOG_TRIVIAL(warning)
                    << "Filament inventory requires review for FINISH without "
                       "a correlated active print, job "
                    << job->id << " on printer " << snapshot.printer_id;
            }
            m_revision.fetch_add(1, std::memory_order_release);
            clear_matching_pending();
        } else if (snapshot.status == "FAILED") {
            store.mark_needs_review(job->id);
            m_revision.fetch_add(1, std::memory_order_release);
            clear_matching_pending();
        } else if (snapshot.status == "IDLE" &&
                   job->state == FilamentInventory::JobState::printing) {
            store.mark_needs_review(job->id);
            m_revision.fetch_add(1, std::memory_order_release);
            clear_matching_pending();
        }
    }, snapshot);
}

void FilamentInventoryService::wait_for_idle()
{
    if (std::this_thread::get_id() == m_worker.get_id())
        throw std::logic_error(
            "Filament inventory worker cannot wait for its own queue");
    std::unique_lock<std::mutex> lock(m_queue_mutex);
    m_idle_condition.wait(lock, [this] {
        return m_tasks.empty() && !m_task_active;
    });
}

void FilamentInventoryService::enqueue(Task task, std::optional<BambuStatusSnapshot> observation)
{
    {
        std::lock_guard<std::mutex> lock(m_queue_mutex);
        if (m_stopping)
            return;
        // Collapse only consecutive, still-queued duplicates. Retain every
        // transition and a retry behind an in-flight (possibly failing) GET.
        if (m_authority_refresher && observation && m_tail_observation &&
            observation->printer_id == m_tail_observation->printer_id &&
            observation->job_id == m_tail_observation->job_id &&
            observation->status == m_tail_observation->status)
            return;
        m_tasks.emplace_back(std::move(task));
        m_tail_observation = std::move(observation);
    }
    m_queue_condition.notify_one();
}

void FilamentInventoryService::worker_loop()
{
    while (true) {
        Task task;
        std::function<void()> refresh_authority;
        {
            std::unique_lock<std::mutex> lock(m_queue_mutex);
            m_queue_condition.wait(lock, [this] { return m_stopping || !m_tasks.empty(); });
            if (m_stopping && m_tasks.empty()) {
                m_idle_condition.notify_all();
                return;
            }
            task = std::move(m_tasks.front());
            refresh_authority = m_authority_refresher;
            m_tasks.pop_front();
            if (m_tasks.empty()) m_tail_observation.reset();
            m_task_active = true;
        }

        try {
            // Cover the native pre-commit callback too. It may send a delta
            // while holding the Store mutex. Never own the queue mutex here.
            AuthorityLock operation(m_authority_mutex, std::defer_lock);
            if (refresh_authority) {
                operation.lock();
                refresh_authority();
            }
            task(store());
        } catch (const std::exception &error) {
            BOOST_LOG_TRIVIAL(error)
                << "Filament inventory background operation failed: " << error.what();
        } catch (...) {
            BOOST_LOG_TRIVIAL(error)
                << "Filament inventory background operation failed with an unknown exception";
        }
        {
            std::lock_guard<std::mutex> lock(m_queue_mutex);
            m_task_active = false;
            if (m_tasks.empty())
                m_idle_condition.notify_all();
        }
    }
}

} // namespace Slic3r::GUI
