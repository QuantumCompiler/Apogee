#include "cli/train_stream.h"

#include <cstddef>
#include <optional>

#include "cli/job_stream.h"
#include "cli/notes.h"
#include "training/trainer.h"

namespace apogee::commands {

void PipelineRelay::manifest(const training::PipelineRunManifest& manifest) {
    const std::size_t count = manifest.stages.size();
    // A stage's status is never empty, so the first write says every one.
    said_.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        const training::PipelineStageRecord& stage = manifest.stages[i];
        if (said_[i] == stage.status) {
            continue;
        }
        said_[i] = stage.status;
        events_.emit_stage(
            i + 1, count, stage.name, stage.status, manifest.pipeline_run_id, stage.run_id,
            stage.eval.has_value() ? std::optional<double>{stage.cumulative_score} : std::nullopt);
    }
}

void PipelineRelay::progress(const training::PipelineProgress& progress) {
    const std::size_t stage =
        progress.stage_index >= 0 ? static_cast<std::size_t>(progress.stage_index) + 1 : 0;
    if (progress.training != nullptr) {
        const training::ProgressEvent& event = *progress.training;
        switch (event.kind) {
            case training::ProgressEvent::Kind::Iteration:
                events_.emit_iteration(event.iteration, event.total_iters, event.loss, event.lr,
                                       event.throughput, stage);
                return;
            case training::ProgressEvent::Kind::Message:
                events_.on_notice("[train] " + event.text);
                return;
            case training::ProgressEvent::Kind::Error:
                events_.on_notice("[train] error: " + event.text);
                return;
        }
        return;
    }
    if (!progress.message.empty()) {
        events_.on_notice(progress.message);
    }
}

PipelineEventLog::PipelineEventLog(std::string_view verb) : job_{JobStream::current()} {
    if (job_ != nullptr) {
        return;
    }
    tee_ = std::make_unique<LogTeeBuf>(nullptr, nullptr);
    out_ = std::make_unique<std::ostream>(tee_.get());
    reporter_ = std::make_unique<JsonReporter>(*out_);
    reporter_->begin_job(verb);
}

PipelineEventLog::~PipelineEventLog() {
    close();
}

JsonReporter& PipelineEventLog::events() noexcept {
    return job_ != nullptr ? job_->events() : *reporter_;
}

void PipelineEventLog::open(const std::filesystem::path& pipeline_dir) {
    std::string error;
    log_ = tasks::EventLogWriter::open(pipeline_dir, error);
    tasks::EventLogWriter* const log = log_.has_value() ? &*log_ : nullptr;
    if (job_ != nullptr) {
        job_->log_to(log);
    } else {
        out_->flush();
        tee_->log_to(log);
    }
    if (log == nullptr) {
        say_note("train", "the pipeline's event log is not kept: " + error);
    }
}

void PipelineEventLog::close() {
    if (job_ != nullptr) {
        job_->log_to(nullptr);
    } else if (tee_ != nullptr) {
        out_->flush();
        tee_->log_to(nullptr);
    }
    log_.reset();
}

}  // namespace apogee::commands
