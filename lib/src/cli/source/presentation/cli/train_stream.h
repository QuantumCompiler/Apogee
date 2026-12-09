#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

#include "cli/event_log_tee.h"
#include "machine/json_reporter.h"
#include "tasks/event_log.h"
#include "training/pipeline.h"

/// `train pipeline run|resume` and `train cycle run` under `--output-format
/// stream-json` (55h): the training track's long jobs, relayed by the
/// producers that narrate them and never narrated a second time -- 52b's law.
///
/// **A pipeline's stages are its manifest's.** Every manifest the run writes
/// is handed here once it is on disk, and each stage whose status that write
/// moved is a `stage` event carrying the manifest's own word -- on the first
/// write every stage, so a driver joining at a resume knows which already
/// passed. The trainer's ticks are `iteration` events, the facts the status
/// line shows; every other line the console prints is a `notice`, in the
/// console's words. A cycle pass's narration is its `pass` events, said
/// where `run_cycle` says each line (`train.cpp`); its pipeline is relayed
/// here like any other.
namespace apogee::commands {

class PipelineRelay {
public:
    explicit PipelineRelay(JsonReporter& events) : events_{events} {}

    /// One manifest the run wrote: a `stage` for each stage it moved.
    void manifest(const training::PipelineRunManifest& manifest);

    /// One progress event: a trainer's tick as `iteration`, a line as a
    /// `notice` -- a trainer's own `[train] `-prefixed, as the console says it.
    void progress(const training::PipelineProgress& progress);

private:
    JsonReporter& events_;
    /// Each stage's status as last said; empty before the first write.
    std::vector<std::string> said_{};
};

class JobStream;

/// A pipeline's event log (65c): `training/pipelines/<id>/events.jsonl`,
/// its machine-mode stream kept beside its manifest however the run was
/// started, for `train pipeline attach` to follow.
///
/// **The stream it keeps.** With a job stream open (`--output-format
/// stream-json`, opened holding its lines) the log is that stream, teed byte
/// for byte from its `job` line on. Without one, a log-only reporter writes
/// the stream that run would have printed -- its `job` line, then what the
/// caller relays to `events()` beside the console -- forwarding nothing, as
/// a text-mode task's log is written (59e).
///
/// **The lock's holder writes it.** Lines are held until `open`, which the
/// run's `on_locked` calls with the pipeline's directory, and `close` -- the
/// run's `on_finished`, once its last lines are said -- ends it, so no line
/// is written by a process that does not hold the pipeline's lock. A run
/// refused before its lock logs nothing. A log that cannot be opened is said
/// once, in the house voice, and the run goes on without it.
class PipelineEventLog {
public:
    /// `verb` is the job's, the text run's `job` line.
    explicit PipelineEventLog(std::string_view verb);
    ~PipelineEventLog();

    PipelineEventLog(const PipelineEventLog&) = delete;
    PipelineEventLog& operator=(const PipelineEventLog&) = delete;
    PipelineEventLog(PipelineEventLog&&) = delete;
    PipelineEventLog& operator=(PipelineEventLog&&) = delete;

    /// The writer of the log's stream: the job's own while one is open,
    /// else the log-only reporter's.
    [[nodiscard]] JsonReporter& events() noexcept;

    /// Whether a job stream is open: its events are already the log's, so a
    /// caller relays nothing twice.
    [[nodiscard]] bool streaming() const noexcept {
        return job_ != nullptr;
    }

    /// The log in `pipeline_dir` from now on, the held lines written first.
    void open(const std::filesystem::path& pipeline_dir);

    /// Nothing more is logged; what is held is dropped.
    void close();

private:
    JobStream* job_;
    std::unique_ptr<LogTeeBuf> tee_;
    std::unique_ptr<std::ostream> out_;
    std::unique_ptr<JsonReporter> reporter_;
    std::optional<tasks::EventLogWriter> log_;
};

}  // namespace apogee::commands
