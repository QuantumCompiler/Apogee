#pragma once

#include <nlohmann/json_fwd.hpp>

#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "contracts/cancellation.h"
#include "contracts/config.h"
#include "platform/pid_lock.h"
#include "training/eval.h"
#include "training/manifest.h"
#include "training/trainer.h"

/// Multi-stage pipelines: several skills taught in sequence without
/// forgetting. Each stage is a fresh LoRA on top of the previous stage's
/// **fused** weights -- stage 0 from the snapshot, every passing intermediate
/// stage fused into a concrete SafeTensors checkpoint the next stage trains
/// from, never a stack of raw adapters -- and the final stage is left
/// unfused for `train promote`.
///
/// **The cumulative gate is the contract.** Stage N is gated on the union of
/// suites 0..N at 100%, so a stage that improves its own task but regresses
/// an earlier one fails. The manifest under `training/pipelines/<id>/` is
/// rewritten on every transition, and each stage is an ordinary run
/// `<id>-s<N>` under `training/runs/` carrying `parent_run` and
/// `pipeline_run_id`, so `train eval` and `train promote` can target one
/// directly. A run that stopped -- a failed gate, a crash, Ctrl-C -- resumes
/// after its last passed stage, from that stage's fused checkpoint (57h):
/// under the hard gate that is the first stage that has not passed, and an
/// earlier stage that failed its gate under `--continue-on-fail` or
/// `gate_mode: soft` stays as it is. A cycle pass's pipeline is the cycle's
/// alone and is never resumed.
///
/// **One process owns a run** (57g). `run_pipeline` and `resume_pipeline`
/// hold the pipeline's PID lock, `pipelines/<id>/pipeline.lock`, for the
/// whole run -- a cycle pass's pipeline included -- so a resume while
/// another process runs it is refused naming that process, and a lock its
/// dead holder left is taken over: a crashed run resumes with nothing to
/// delete by hand.
///
/// Thin orchestration: this composes the trainer, `run_eval` and the
/// trainer's fuse; nothing here is a second copy of any of them, and nothing
/// here names a backend or a surface.
namespace apogee::training {

inline constexpr std::string_view kPipelineIdPrefix = "pipe-";
/// Every cycle pass's pipeline id carries it (`run_cycle` mints it): its
/// candidate is the cycle's alone (57h). Declared here, where the resume rule
/// reads it, rather than in `cycle.h`, which includes this.
inline constexpr std::string_view kCycleIdPrefix = "cycle-";
inline constexpr std::string_view kPipelinesDirName = "pipelines";
/// The pipeline's PID lock, beside its manifest (57g).
inline constexpr std::string_view kPipelineLockFileName = "pipeline.lock";

inline constexpr std::string_view kStagePending = "pending";
inline constexpr std::string_view kStageTraining = "training";
inline constexpr std::string_view kStageEvaluating = "evaluating";
inline constexpr std::string_view kStageFusing = "fusing";
inline constexpr std::string_view kStagePassed = "passed";
inline constexpr std::string_view kStageFailed = "failed";

inline constexpr std::string_view kPipelineRunning = "running";
inline constexpr std::string_view kPipelineComplete = "complete";
/// A gate failed under a hard gate, or the run was cancelled.
inline constexpr std::string_view kPipelineAborted = "aborted";
/// Something other than the gate broke: training, eval, fuse, the disk.
inline constexpr std::string_view kPipelineFailed = "failed";

/// One stage's execution record.
struct PipelineStageRecord {
    int index = 0;
    std::string name;
    /// `<pipeline id>-s<index>`.
    std::string run_id;
    /// The snapshot for stage 0; the previous stage's fused checkpoint after.
    std::string base_model;
    /// What actually trained -- the rehearsal mix when one was made.
    std::string dataset;
    std::string adapter_dir;
    /// Intermediate stages only; the last stage is fused by `promote`.
    std::string fused_dir;
    std::string status = std::string{kStagePending};
    std::optional<EvalResults> eval;
    double cumulative_score = 0.0;
    bool cumulative_passed = false;
};

/// `training/pipelines/<id>/manifest.json`.
struct PipelineRunManifest {
    std::string pipeline_run_id;
    std::string spec_name;
    /// The `--pipeline` value the run took (57h): a `training.pipelines` key,
    /// or a spec file's absolute path -- what a resume without `--pipeline`
    /// tries first. Empty for a run written before it, and for a cycle pass.
    std::string spec_ref;
    /// The student as named.
    std::string student;
    /// The resolved snapshot.
    std::string base_model;
    std::vector<PipelineStageRecord> stages;
    std::string status = std::string{kPipelineRunning};
    std::string started_at;
    std::string completed_at;

    [[nodiscard]] bool complete() const noexcept {
        return status == kPipelineComplete;
    }

    /// The index of the last passed stage, or -1.
    [[nodiscard]] int last_passed() const noexcept;
    /// Where a resume starts (57h), the one point the runner and every
    /// surface read: one past the last passed stage, trained from that
    /// stage's fused checkpoint -- 0 when none passed, `stages.size()` when
    /// the last one did.
    [[nodiscard]] std::size_t resume_from() const noexcept;
    /// The stages before the resume point that did not pass -- a gate failed
    /// and the run went on (`--continue-on-fail`, `gate_mode: soft`): a
    /// resume leaves them as they are, since retraining one would change the
    /// base the later stages passed on.
    [[nodiscard]] std::vector<std::size_t> kept_failed() const;
    /// The run id `promote` takes: the last passed stage's, or empty.
    [[nodiscard]] std::string promote_run_id() const;
};

[[nodiscard]] nlohmann::json pipeline_manifest_to_json(const PipelineRunManifest& manifest);
/// Throws std::runtime_error on a wrong shape or a missing id.
[[nodiscard]] PipelineRunManifest pipeline_manifest_from_json(const nlohmann::json& json);

[[nodiscard]] std::filesystem::path pipeline_manifest_path(const std::filesystem::path& dir);
/// Writes through a temp file and a rename, creating the directory. The
/// error text, or empty.
[[nodiscard]] std::string write_pipeline_manifest(const std::filesystem::path& dir,
                                                  const PipelineRunManifest& manifest);
[[nodiscard]] std::optional<PipelineRunManifest> read_pipeline_manifest(
    const std::filesystem::path& dir, std::string& error);

/// `<pipeline id>-s<index>`.
[[nodiscard]] std::string stage_run_id(std::string_view pipeline_run_id, int index);

/// Whether `pipeline_run_id` is a cycle pass's (57h), by the prefix every
/// pass's id carries and no other verb mints.
[[nodiscard]] bool is_cycle_pass(std::string_view pipeline_run_id) noexcept;

/// How a resume without `--pipeline` finds a run's spec (57h): the run's
/// `spec_ref` -- a spec file that is still there, or a key still under
/// `training.pipelines` -- then its `spec_name` as a key, then the one entry
/// whose `name:` is `spec_name`. A spec file that has gone is not looked
/// past: another entry of the same name is not the plan the run passed on.
struct ResumeSpec {
    /// The `--pipeline` value that names the spec now, or empty.
    std::string ref{};
    /// Why none does, without a door: the caller names `--pipeline`.
    std::string problem{};
};

[[nodiscard]] ResumeSpec find_resume_spec(
    const PipelineRunManifest& manifest,
    const std::map<std::string, harness::PipelineSpec, std::less<>>& pipelines);

/// A stage's inputs as the caller resolved them from the spec's names: the
/// dataset file and the suite's items. The core never resolves a name.
struct ResolvedStage {
    std::filesystem::path dataset{};
    std::vector<EvalItem> suite;
    /// Where the suite came from, for the record.
    std::string suite_label{};
};

/// One progress event: a stage's phase, a training tick, or a message.
struct PipelineProgress {
    int stage_index = 0;
    std::string stage_name{};
    /// `training`, `evaluating`, `fusing`.
    std::string phase{};
    /// Set for a training tick.
    const ProgressEvent* training = nullptr;
    std::string message{};
};

struct PipelineOutcome;

struct PipelineRequest {
    const harness::PipelineSpec* spec = nullptr;
    /// One per spec stage, in order.
    std::vector<ResolvedStage> stages;
    std::string pipeline_run_id;
    /// The student snapshot.
    std::filesystem::path base_model;
    /// `runs/` and `pipelines/` are beneath it.
    std::filesystem::path training_dir;
    Trainer* trainer = nullptr;
    /// The `--pipeline` value that named the spec (57h), recorded as the
    /// manifest's `spec_ref`; a resume that names one records it in place of
    /// the run's.
    std::string spec_ref{};
    /// Recorded in every eval; empty means judge items skip.
    std::string judge_backend;
    JudgeFn judge;
    GateMode gate_mode = GateMode::Hard;
    /// Go on past a failed gate under a hard gate.
    bool continue_on_fail = false;
    std::function<void(const PipelineProgress&)> on_progress;
    /// A stage's gate in place of the cumulative eval (61b): told the
    /// stage's index, its base and its adapter, it scores the candidate --
    /// the `apogee` regime's protocol gate -- and its results' `passed` is
    /// the stage's verdict, read as the cumulative eval's is. Unset for every
    /// other pipeline.
    std::function<EvalRun(std::size_t stage, const std::filesystem::path& base,
                          const std::filesystem::path& adapter,
                          const harness::CancellationToken& cancellation)>
        stage_gate{};
    /// Told every manifest the run writes, once it is on disk (55h): the
    /// run's transitions, for a surface that relays them. Nothing else is
    /// told it -- a write that failed is not a transition.
    std::function<void(const PipelineRunManifest&)> on_manifest;
    /// Told the pipeline's directory once the run holds its lock, before
    /// its first manifest write (65c): where the lock's holder opens what it
    /// alone writes beside the manifest -- the pipeline's event log. A run
    /// refused before then (the lock held, a resume refused under it) is
    /// never told.
    std::function<void(const std::filesystem::path& pipeline_dir)> on_locked;
    /// Told the outcome of a run `on_locked` was told of, while it still
    /// holds the lock (65c): the event log's last lines are the holder's.
    std::function<void(const PipelineOutcome&)> on_finished;
    harness::CancellationToken cancellation;
};

struct PipelineOutcome {
    /// The run ended `complete`.
    bool ok = false;
    bool cancelled = false;
    /// It stopped at a stage that failed its cumulative gate under the hard
    /// gate (57h): `error` says why and nothing more, and the verb that ran
    /// it adds the way on.
    bool gate_failed = false;
    /// Why it did not, or empty.
    std::string error;
    PipelineRunManifest manifest;
};

/// Runs every stage from the snapshot, under the pipeline's lock. The
/// manifest is written `running` before the first stage and on every
/// transition after.
[[nodiscard]] PipelineOutcome run_pipeline(const PipelineRequest& request);

/// Who runs the pipeline in `pipeline_dir` now (57g): its lock's holder
/// while that process is running -- or while the file names no process it
/// can read, which is never taken over -- else nullopt: no lock, or one a
/// dead process left, which the next run of the pipeline takes.
[[nodiscard]] std::optional<platform::PidLock::Holder> pipeline_holder(
    const std::filesystem::path& pipeline_dir);

/// How a read and a refusal name a live holder: `running now (process
/// <pid>)`.
[[nodiscard]] std::string pipeline_holder_text(const platform::PidLock::Holder& holder);

/// Why `existing` cannot be resumed whatever spec is named, or empty: it is
/// already complete, or it is a cycle pass (57h) -- whose candidate is the
/// cycle's, judged by its dual gate and discarded on a fail, so no other verb
/// trains, overwrites or promotes it.
[[nodiscard]] std::string resume_refusal(const PipelineRunManifest& existing);

/// The same, and first whether a live process runs the pipeline now (57g),
/// and last whether the snapshot the run trains from is still there -- one
/// deleted since, no spec brings back. What `train pipeline resume` refuses
/// before it looks for a spec, and what its completion offers by.
[[nodiscard]] std::string resume_refusal(const PipelineRunManifest& existing,
                                         const std::filesystem::path& training_dir);

/// Whether `existing` may be resumed against `spec`: `resume_refusal`, and
/// the spec's stage count unchanged (a drifted spec would train stage N on a
/// different plan than stages 0..N-1 passed under). Empty when it may.
[[nodiscard]] std::string resume_check(const PipelineRunManifest& existing,
                                       const harness::PipelineSpec& spec);

/// The same, and first whether a live process runs the pipeline now (57g),
/// read from its lock under `training_dir`: a resume under its holder would
/// train the same stage in the same directory and rewrite the record the
/// holder is writing. The refusal names the process. With it, whether the
/// snapshot is still there: `resume_refusal(existing, training_dir)` first.
[[nodiscard]] std::string resume_check(const PipelineRunManifest& existing,
                                       const harness::PipelineSpec& spec,
                                       const std::filesystem::path& training_dir);

/// Continues from `resume_from()` (57h) -- after the last passed stage, from
/// its fused checkpoint, the stages before it untouched -- under the
/// pipeline's lock, refused while a live process holds it, and from the
/// manifest as it reads once the lock is held (a holder that finished while
/// this one waited to begin has rewritten it). A cycle pass is refused.
[[nodiscard]] PipelineOutcome resume_pipeline(const PipelineRequest& request,
                                              PipelineRunManifest existing);

/// The cumulative suite for stage `through`: the items of stages
/// 0..through concatenated, in order.
[[nodiscard]] std::vector<EvalItem> merge_suites(const std::vector<ResolvedStage>& stages,
                                                 std::size_t through);

/// Writes `primary`'s lines plus a deterministic sample of `fraction` of
/// each prior dataset's lines, shuffled, to `out`. Deterministic across
/// runs: the seeds come from the sizes alone. A prior that cannot be read
/// is skipped. The error text, or empty.
[[nodiscard]] std::string mix_datasets(const std::filesystem::path& primary,
                                       const std::vector<std::filesystem::path>& priors,
                                       double fraction, const std::filesystem::path& out);

}  // namespace apogee::training
