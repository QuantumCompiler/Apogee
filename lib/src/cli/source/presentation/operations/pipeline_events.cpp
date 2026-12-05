#include "operations/pipeline_events.h"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <optional>
#include <sstream>
#include <vector>

#include "contracts/layout.h"
#include "machine/json_reporter.h"
#include "operations/training_reads.h"
#include "platform/pid_lock.h"
#include "tasks/event_log.h"
#include "training/manifest.h"
#include "training/pipeline.h"
#include "training/store.h"

namespace apogee::operations {

namespace {

/// Whether a live process holds the pipeline's lock now: a lock naming no
/// process it can read is held, but nothing will ever let it go, so a
/// follow never waits on one.
[[nodiscard]] bool held_live(const std::filesystem::path& dir) {
    const std::optional<platform::PidLock::Holder> holder = training::pipeline_holder(dir);
    return holder.has_value() && holder->running;
}

/// `'<id>' is not a pipeline run id`, or the unknown pipeline's words, or
/// empty when `id` names one -- its manifest, readable or not, is there.
[[nodiscard]] std::string known_pipeline(std::string_view id, bool& unknown) {
    unknown = false;
    if (!training::valid_run_id(id)) {
        return "'" + std::string{id} + "' is not a pipeline run id";
    }
    std::error_code code;
    if (!std::filesystem::exists(
            harness::training_pipelines_dir() / std::string{id} / training::kManifestFileName,
            code)) {
        unknown = true;
        return "no pipeline run '" + std::string{id} + "'";
    }
    return {};
}

[[nodiscard]] std::string past_the_end(std::string_view id, std::int64_t after,
                                       std::int64_t last_seq) {
    return "--after " + std::to_string(after) + " is past the end of pipeline " + std::string{id} +
           "'s event log: its last seq is " + std::to_string(last_seq);
}

}  // namespace

std::string resolve_attach_pipeline(std::string& id) {
    if (!id.empty()) {
        bool unknown = false;
        return known_pipeline(id, unknown);
    }
    const training::TrainingStore store{harness::training_dir()};
    if (const std::optional<training::PipelineSummary> active = store.active_pipeline();
        active.has_value()) {
        id = active->id;
        return {};
    }
    const std::vector<training::PipelineSummary> pipelines = store.list_pipelines();
    if (pipelines.empty()) {
        return "no pipeline runs yet";
    }
    id = pipelines.front().id;
    return {};
}

PipelineEventsReplay pipeline_events_replay(std::string_view id, std::int64_t after) {
    PipelineEventsReplay replay;
    if (after < 0) {
        replay.refusal = "--after is a seq, 0 or more";
        return replay;
    }
    if (std::string refusal = known_pipeline(id, replay.unknown); !refusal.empty()) {
        replay.refusal = std::move(refusal);
        return replay;
    }
    const tasks::LogRead log =
        tasks::read_after(harness::training_pipelines_dir() / std::string{id}, after);
    replay.logged = log.exists;
    replay.last_seq = log.last_seq;
    if (after > log.last_seq) {
        replay.refusal = past_the_end(id, after, log.last_seq);
        return replay;
    }
    for (const tasks::LoggedLine& line : log.lines) {
        replay.body += tasks::with_seq(line.line, line.seq);
        replay.body += '\n';
    }
    return replay;
}

std::string attach_pipeline_stream(const PipelineAttach& request, const harness::Config& config) {
    std::string id = request.id;
    if (std::string refusal = resolve_attach_pipeline(id); !refusal.empty()) {
        return refusal;
    }
    if (request.after < 0) {
        return "--after is a seq, 0 or more";
    }
    const std::filesystem::path dir = harness::training_pipelines_dir() / id;
    // Asked before the log is read: a run that ends after this answer left
    // its lines for the follow below.
    const bool live = held_live(dir);
    const tasks::LogRead log = tasks::read_after(dir, request.after);
    if (request.after > log.last_seq) {
        return past_the_end(id, request.after, log.last_seq);
    }
    std::string unread;
    const std::optional<nlohmann::json> document = training_pipeline_document(id, config, unread);
    if (!unread.empty()) {
        return "the pipeline run is unreadable: " + unread;
    }
    if (!document.has_value()) {
        return "no pipeline run '" + id + "'";
    }
    const nlohmann::json& pipeline = document->at("pipeline");
    std::ostringstream first;
    {
        commands::JsonReporter writer{first};
        writer.emit_pipeline_attached(id, request.after, pipeline.value("status", std::string{}),
                                      live, log.exists, log.last_seq, *document);
    }
    std::string opening = first.str();
    if (!opening.empty() && opening.back() == '\n') {
        opening.pop_back();
    }
    if (!request.emit(opening) || !log.exists) {
        return {};
    }
    // The lines after the cursor, each with its seq, then the live ones; a
    // pipeline's stream has no last event of its own to stop on, so the
    // follow ends when the lock's holder is gone and its lines are sent.
    (void)tasks::follow_log(tasks::FollowRequest{
        .root = {},
        .id = id,
        .path = tasks::event_log_path(dir),
        .after = request.after,
        .emit =
            [&request](const tasks::LoggedLine& line) {
                return request.emit(tasks::with_seq(line.line, line.seq));
            },
        .running = live ? std::function<bool()>{[dir]() { return held_live(dir); }}
                        : std::function<bool()>{[] { return false; }},
        .finished = [](std::string_view) { return false; },
        .stop = request.stop,
        .poll = request.poll});
    return {};
}

}  // namespace apogee::operations
