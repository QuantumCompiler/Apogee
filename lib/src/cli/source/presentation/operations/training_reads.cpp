#include "operations/training_reads.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "contracts/layout.h"
#include "training/cycle.h"
#include "training/manifest.h"
#include "training/store.h"

namespace apogee::operations {

namespace {

/// How many of the newest runs the status names, as `train status` lists them.
constexpr std::size_t kRecentRuns = 5;

/// The lock a dead pass left (57g): its path, or null when there is none.
[[nodiscard]] nlohmann::json stale_lock_json(const training::CycleLockState& lock) {
    return lock.stale() ? nlohmann::json(lock.path.string()) : nlohmann::json(nullptr);
}

}  // namespace

nlohmann::json training_status_document() {
    const training::TrainingStore reads{harness::training_dir()};
    nlohmann::json running = nlohmann::json::array();
    nlohmann::json recent = nlohmann::json::array();
    const std::vector<training::RunSummary> runs = reads.list_runs();
    for (const training::RunSummary& run : runs) {
        if (run.status == training::kStatusRunning) {
            running.push_back(run.id);
        }
        if (recent.size() < kRecentRuns) {
            recent.push_back(training::run_summary_json(run));
        }
    }
    nlohmann::json versions = nlohmann::json::array();
    for (const training::VersionLedger& ledger : reads.all_versions()) {
        versions.push_back({{"backend", ledger.backend},
                            {"active_version", ledger.active_version},
                            {"kept", ledger.kept()},
                            {"total", ledger.versions.size()}});
    }
    const std::vector<training::PipelineSummary> pipelines = reads.list_pipelines();
    // A pipeline a live process runs (57g): a crashed run's manifest still
    // says `running`, and is not one.
    nlohmann::json active_pipeline = nullptr;
    for (const training::PipelineSummary& pipeline : pipelines) {
        if (pipeline.status == training::kPipelineRunning &&
            training::pipeline_holder(reads.pipeline_dir(pipeline.id)).has_value()) {
            active_pipeline = pipeline.id;
            break;
        }
    }
    const std::filesystem::path cycle_dir = harness::training_cycle_dir();
    const training::CycleLockState lock = training::cycle_lock_state(cycle_dir);
    nlohmann::json cycle = nullptr;
    // An unreadable history is said, never drawn as none (57h): `cycle`
    // stays null -- an object with an error inside would read as not halted
    // -- and `cycle_error` is why.
    nlohmann::json cycle_error = nullptr;
    if (training::history_exists(cycle_dir)) {
        std::string error;
        const training::CycleHistory history = training::load_history(cycle_dir, {}, error);
        if (error.empty()) {
            cycle = nlohmann::json{{"backend", history.backend},
                                   {"halted", history.halted},
                                   {"halt_reason", history.halt_reason},
                                   {"consecutive_fails", history.consecutive_fails},
                                   {"anchor_version", history.anchor_version},
                                   {"anchor_score", history.anchor_score},
                                   {"total_runs", history.total_runs}};
        } else {
            cycle_error = error;
        }
    }
    return nlohmann::json{
        {"runs", runs.size()},
        {"running", std::move(running)},
        {"recent_runs", std::move(recent)},
        {"versions", std::move(versions)},
        {"pipelines", pipelines.size()},
        {"active_pipeline", std::move(active_pipeline)},
        {"latest_pipeline", pipelines.empty() ? nlohmann::json(nullptr)
                                              : training::pipeline_summary_json(pipelines.front())},
        {"cycle_active", lock.running()},
        {"stale_lock", stale_lock_json(lock)},
        {"cycle", std::move(cycle)},
        {"cycle_error", std::move(cycle_error)}};
}

std::optional<nlohmann::json> training_versions_document(const std::string& backend) {
    const training::TrainingStore reads{harness::training_dir()};
    if (!backend.empty()) {
        const std::optional<training::VersionLedger> ledger = reads.list_versions(backend);
        if (!ledger.has_value()) {
            return std::nullopt;
        }
        return training::ledger_to_json(*ledger);
    }
    nlohmann::json data = nlohmann::json::array();
    for (const training::VersionLedger& ledger : reads.all_versions()) {
        data.push_back(training::ledger_to_json(ledger));
    }
    return nlohmann::json{{"object", "list"}, {"data", std::move(data)}};
}

nlohmann::json training_runs_document(std::string_view kind) {
    // Both kinds, newest first by start time, each row tagged with its
    // kind; the filter keeps one.
    std::vector<std::pair<std::string, nlohmann::json>> rows;
    const training::TrainingStore reads{harness::training_dir()};
    if (kind != "pipeline") {
        for (const training::RunSummary& run : reads.list_runs()) {
            rows.emplace_back(run.started_at + "\n" + run.id, training::run_summary_json(run));
        }
    }
    if (kind != "run") {
        for (const training::PipelineSummary& pipeline : reads.list_pipelines()) {
            rows.emplace_back(pipeline.started_at + "\n" + pipeline.id,
                              training::pipeline_summary_json(pipeline));
        }
    }
    std::stable_sort(rows.begin(), rows.end(),
                     [](const auto& a, const auto& b) { return a.first > b.first; });
    nlohmann::json data = nlohmann::json::array();
    for (auto& [unused, row] : rows) {
        data.push_back(std::move(row));
    }
    return nlohmann::json{{"object", "list"}, {"data", std::move(data)}};
}

std::optional<nlohmann::json> training_run_document(std::string_view id,
                                                    const harness::Config& config,
                                                    std::string& error) {
    error.clear();
    const training::TrainingStore reads{harness::training_dir()};
    if (const std::optional<training::RunManifest> manifest = reads.get_run(id);
        manifest.has_value()) {
        return nlohmann::json{{"kind", "run"}, {"run", training::manifest_to_json(*manifest)}};
    }
    return training_pipeline_document(id, config, error);
}

std::string resume_stage_text(const training::PipelineRunManifest& manifest) {
    const std::size_t from = manifest.resume_from();
    if (manifest.complete() || training::is_cycle_pass(manifest.pipeline_run_id) ||
        from >= manifest.stages.size()) {
        return {};
    }
    return "stage " + std::to_string(from + 1) + ", " + manifest.stages[from].name;
}

std::string kept_failed_text(const training::PipelineRunManifest& manifest) {
    std::string out;
    const std::vector<std::size_t> kept = manifest.kept_failed();
    for (std::size_t i = 0; i < kept.size(); ++i) {
        out += (i == 0 ? "" : (i + 1 == kept.size() ? " and " : ", ")) + std::string{"stage "} +
               std::to_string(kept[i] + 1) + ", " + manifest.stages[kept[i]].name;
    }
    if (out.empty()) {
        return out;
    }
    return out + (kept.size() == 1 ? ", failed its gate and stays as it is"
                                   : ", failed their gates and stay as they are");
}

std::optional<nlohmann::json> training_pipeline_document(std::string_view id,
                                                         const harness::Config& config,
                                                         std::string& error) {
    const training::TrainingStore reads{harness::training_dir()};
    const std::optional<training::PipelineRunManifest> pipeline = reads.get_pipeline(id, error);
    if (!pipeline.has_value()) {
        return std::nullopt;
    }
    // Who runs it now (57g): a live holder's process, else null -- a resume
    // is refused while there is one.
    nlohmann::json holder = nullptr;
    if (const std::optional<platform::PidLock::Holder> live =
            training::pipeline_holder(reads.pipeline_dir(id));
        live.has_value()) {
        holder = nlohmann::json{{"pid", live->pid}};
    }
    // Where a resume starts, and the spec to name (57h): the point the
    // runner takes, never the first stage that has not passed.
    nlohmann::json resume = nullptr;
    if (!resume_stage_text(*pipeline).empty()) {
        const std::size_t from = pipeline->resume_from();
        const training::ResumeSpec spec =
            training::find_resume_spec(*pipeline, config.training.pipelines);
        const std::string note = kept_failed_text(*pipeline);
        resume = nlohmann::json{
            {"stage", from + 1},
            {"index", pipeline->stages[from].index},
            {"name", pipeline->stages[from].name},
            {"pipeline", spec.ref.empty() ? nlohmann::json(nullptr) : nlohmann::json(spec.ref)},
            {"note", note.empty() ? nlohmann::json(nullptr) : nlohmann::json(note)}};
    }
    return nlohmann::json{
        {"kind", "pipeline"},
        {"pipeline", training::pipeline_manifest_to_json(*pipeline)},
        {"holder", std::move(holder)},
        {"spec_ref",
         pipeline->spec_ref.empty() ? nlohmann::json(nullptr) : nlohmann::json(pipeline->spec_ref)},
        {"resume", std::move(resume)}};
}

nlohmann::json training_pipeline_spec_document(const harness::PipelineSpec& spec,
                                               const std::filesystem::path& path) {
    nlohmann::json stages = nlohmann::json::array();
    nlohmann::json gate = nlohmann::json::array();
    for (const harness::PipelineStageSpec& stage : spec.stages) {
        gate.push_back(stage.eval_suite);
        stages.push_back({{"name", stage.name},
                          {"dataset", stage.dataset},
                          {"eval_suite", stage.eval_suite},
                          {"gate", gate},
                          {"method", stage.method},
                          {"iters", stage.iters},
                          {"batch_size", stage.batch_size},
                          {"num_layers", stage.num_layers},
                          {"grad_checkpoint", stage.grad_checkpoint},
                          {"mask_prompt", stage.mask_prompt},
                          {"rehearsal_fraction", stage.rehearsal_fraction}});
    }
    return nlohmann::json{
        {"object", "training.pipeline"},
        {"name", spec.name},
        {"path", path.empty() ? nlohmann::json(nullptr) : nlohmann::json(path.string())},
        {"student", spec.student},
        {"stages", std::move(stages)}};
}

nlohmann::json training_pipeline_specs_document(const harness::Config& config) {
    nlohmann::json data = nlohmann::json::array();
    for (const auto& [name, spec] : config.training.pipelines) {
        // By the name a run's --pipeline takes: its entry's.
        nlohmann::json row = training_pipeline_spec_document(spec);
        row["name"] = name;
        row.erase("object");
        data.push_back(std::move(row));
    }
    return nlohmann::json{{"object", "list"}, {"data", std::move(data)}};
}

harness::Config config_for_reads(const std::filesystem::path& path) {
    std::error_code code;
    if (path.empty() || !std::filesystem::exists(path, code)) {
        return harness::Config{};
    }
    try {
        return harness::load_config(path);
    } catch (const harness::ConfigError&) {
        return harness::Config{};
    }
}

nlohmann::json training_cycle_document(const harness::Config& config, std::string& error) {
    error.clear();
    const std::filesystem::path cycle_dir = harness::training_cycle_dir();
    const bool recorded = training::history_exists(cycle_dir);
    training::CycleHistory history;
    if (recorded) {
        history = training::load_history(cycle_dir, {}, error);
        if (!error.empty()) {
            return nullptr;
        }
    } else {
        // Never run (65a): the same document, empty -- nothing is read or
        // written, and `recorded` says which, never the zeros.
        history.backend = config.training.cycle.backend;
    }
    nlohmann::json out = training::history_to_json(history);
    const training::CycleLockState lock = training::cycle_lock_state(cycle_dir);
    out["active"] = lock.running();
    out["stale_lock"] = stale_lock_json(lock);
    out["recorded"] = recorded;
    return out;
}

}  // namespace apogee::operations
