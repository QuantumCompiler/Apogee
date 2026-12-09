#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

#include "contracts/config.h"

/// A pipeline's event log, read (65c): `training/pipelines/<id>/events.jsonl`,
/// which every pipeline's run writes beside its manifest under its lock
/// (`cli/train_stream`'s `PipelineEventLog`), served the way a task's log is
/// (59e) -- `train pipeline attach` replays it from a cursor and follows it
/// while the run holds the lock; `GET
/// /v1/admin/training/pipelines/{id}/events` answers the replay alone. Here
/// rather than in either surface, so both serve the same bytes.
///
/// An id is a pipeline run's id, checked as `train pipeline status` checks
/// it (`training::valid_run_id`), before any path is joined.
namespace apogee::operations {

/// Which pipeline `train pipeline attach` follows: `id` when given (refused
/// when it is no plain run id, or names no pipeline), else the one a live
/// process runs now, else the newest. Empty when found, `id` set; else the
/// refusal.
[[nodiscard]] std::string resolve_attach_pipeline(std::string& id);

/// The replay of a pipeline's log after a cursor.
struct PipelineEventsReplay {
    /// Why nothing is served, or empty: an id that is no plain run id, an
    /// unknown pipeline, or a cursor past the log's end, naming its last seq.
    std::string refusal{};
    /// Set when the id names no pipeline: the route's `404`.
    bool unknown = false;
    /// Whether the pipeline has a log; one run before 65c has none.
    bool logged = false;
    std::int64_t last_seq = 0;
    /// The complete lines after the cursor, each with `"seq":N` added last
    /// and a newline after it.
    std::string body{};
};

/// The complete lines of pipeline `id`'s log after `after`: what `attach`
/// replays after its first line, and the events route's body.
[[nodiscard]] PipelineEventsReplay pipeline_events_replay(std::string_view id, std::int64_t after);

/// How `attach` serves its lines: one at a time, false to stop; `stop`
/// polled between reads.
struct PipelineAttach {
    std::string id{};
    std::int64_t after = 0;
    std::function<bool(std::string_view)> emit{};
    std::function<bool()> stop{};
    std::chrono::milliseconds poll{100};
};

/// `train pipeline attach`'s stream (65c): `pipeline_attached` first --
/// `train pipeline status <id>`'s document in it, from `config` -- then
/// every logged line after the cursor with its seq, then, while a process
/// holds the pipeline's lock, each new line as it is written, ending once
/// the run no longer holds it and its last line was sent. A torn last line
/// is never sent. Empty when served, else the refusal, said before any
/// line.
[[nodiscard]] std::string attach_pipeline_stream(const PipelineAttach& request,
                                                 const harness::Config& config);

}  // namespace apogee::operations
