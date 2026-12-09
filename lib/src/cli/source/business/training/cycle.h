#pragma once

#include <nlohmann/json_fwd.hpp>

#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "contracts/cancellation.h"
#include "contracts/config.h"
#include "platform/pid_lock.h"
#include "training/datasets.h"
#include "training/pipeline.h"
#include "training/trainer.h"

/// The continuous cycle: unattended, scheduler-invoked training. One
/// invocation is one gated pass -- collect, merge, run the named pipeline,
/// gate, promote or discard -- meant for launchd or cron; there is no
/// daemon and no `--watch`, by rule. The state is two files under
/// `training/cycle/`: `cycle.lock` (a PID, created exclusively) and
/// `history.json` (written atomically, under `history.lock` for the moment
/// it is read and written again), and the filesystem is the source of
/// truth.
///
/// **The dual gate and the circuit breaker are the safety.** A candidate
/// must clear both the last passing cycle's score and the pinned anchor's
/// within `regression_threshold`, because per-cycle no-regression alone
/// lets tiny regressions accumulate into drift; `k` consecutive failures
/// halt the loop until `cycle resume`; and a failing candidate never
/// reaches inference -- promotion happens only after the gate, through the
/// promote path, whose own gate runs again.
///
/// **Sessions are consumed once, and only with consent.** A `sessions`
/// source refuses without `log_consent: true`, naming the two risks, and
/// the history keeps a watermark so a conversation is never trained on
/// twice.
namespace apogee::training {

// `kCycleIdPrefix`, the prefix a pass's pipeline id carries, is
// `pipeline.h`'s (57h): the resume rule there refuses a pass by it.
inline constexpr std::string_view kCycleDirName = "cycle";
inline constexpr std::string_view kHistoryFileName = "history.json";
inline constexpr std::string_view kLockFileName = "cycle.lock";
/// Held only while the history is read and written again (M30), never across
/// a pass: `update_history`'s.
inline constexpr std::string_view kHistoryLockFileName = "history.lock";
inline constexpr std::string_view kQueueDirName = "queue";
inline constexpr std::string_view kConsumedDirName = "consumed";
inline constexpr std::string_view kWorkDirName = "work";

inline constexpr std::string_view kGatePass = "pass";
inline constexpr std::string_view kGateFail = "fail";
inline constexpr std::string_view kGateSkipped = "skipped";

/// Where a pass is, as each line of its narration says it (55h): the
/// sources read, merged, the pipeline run, the dual gate, the promotion --
/// then how the pass ended, and the breaker tripping on it.
inline constexpr std::string_view kPassCollecting = "collecting";
inline constexpr std::string_view kPassMerging = "merging";
inline constexpr std::string_view kPassTraining = "training";
inline constexpr std::string_view kPassGating = "gating";
inline constexpr std::string_view kPassPromoting = "promoting";
inline constexpr std::string_view kPassSkipped = "skipped";
inline constexpr std::string_view kPassFailed = "failed";
inline constexpr std::string_view kPassHalted = "halted";
inline constexpr std::string_view kPassPassed = "passed";

/// One `cycle run`.
struct CycleRunRecord {
    std::string run_at{};
    /// `directory`, `sessions`, or `directory+sessions`.
    std::string source{};
    int dataset_rows = 0;
    std::string pipeline_id{};
    /// `pass`, `fail` or `skipped`.
    std::string gate;
    std::string gate_reason{};
    double cycle_score = 0.0;
    double prev_score = 0.0;
    double anchor_score = 0.0;
    int promoted_version = 0;
    std::string note{};
};

/// `training/cycle/history.json`.
struct CycleHistory {
    std::string backend;
    /// 0 until the first passing cycle.
    int anchor_version = 0;
    double anchor_score = 0.0;
    int consecutive_fails = 0;
    int total_runs = 0;
    bool halted = false;
    std::string halt_reason;
    /// The `started_at` of the newest session consumed; only newer ones are
    /// collected next time.
    std::string sessions_until;
    /// The same, per member a `person:` source reads (63g), keyed by their
    /// `p_` id: each person's chats are consumed once, on their own mark.
    std::map<std::string, std::string> sessions_until_of;
    /// Oldest first.
    std::vector<CycleRunRecord> runs;
};

[[nodiscard]] nlohmann::json history_to_json(const CycleHistory& history);
/// Throws std::runtime_error on a wrong shape.
[[nodiscard]] CycleHistory history_from_json(const nlohmann::json& json);

[[nodiscard]] std::filesystem::path history_path(const std::filesystem::path& cycle_dir);
/// The history, or an empty one for `backend` when there is none yet;
/// `error` set when the file exists and cannot be read.
[[nodiscard]] CycleHistory load_history(const std::filesystem::path& cycle_dir,
                                        std::string_view backend, std::string& error);
[[nodiscard]] bool history_exists(const std::filesystem::path& cycle_dir);
/// Through a temp file and a rename. The error text, or empty.
[[nodiscard]] std::string save_history(const std::filesystem::path& cycle_dir,
                                       const CycleHistory& history);

/// How long `update_history` waits for another writer's lock: its holder
/// reads and writes one small file.
inline constexpr std::chrono::milliseconds kHistoryLockWait{5000};

/// What `update_history` made of the history.
struct HistoryUpdate {
    /// Why nothing was written: the history unreadable, the lock never
    /// free, the write failed. Empty when the change landed.
    std::string error{};
    /// The history as it now stands on disk.
    CycleHistory history{};
};

/// One change to the history, made to the file as it stands now and saved
/// under `history.lock` (M30) -- the way a pass records its outcome and
/// `cycle halt` and `cycle resume` write. A pass holds the cycle's lock for
/// as long as it runs, so neither verb could wait on that one; this lock is
/// held for a read and a write alone. So a halt or a resume taken while a
/// pass runs is in the history the pass's outcome is added to, and never
/// written over by a copy the pass read before it. `change` answers whether
/// there is anything to write; a lock whose holder died is taken over.
[[nodiscard]] HistoryUpdate update_history(const std::filesystem::path& cycle_dir,
                                           std::string_view backend,
                                           const std::function<bool(CycleHistory&)>& change,
                                           std::chrono::milliseconds wait = kHistoryLockWait);

/// The PID lock: created exclusively, removed on release -- the platform
/// seam's `PidLock`, which the task runner shares (27h). A lock left by a
/// crashed cycle is named in the refusal with the way out, never taken over;
/// the reads tell it from a running pass (`cycle_lock_state`, 57g). A pass
/// also holds its pipeline's lock, which `run_pipeline` takes.
class CycleLock {
public:
    /// nullopt with `error` set when the lock is held or cannot be made.
    [[nodiscard]] static std::optional<CycleLock> acquire(const std::filesystem::path& cycle_dir,
                                                          std::string& error);

    [[nodiscard]] const std::filesystem::path& path() const noexcept {
        return lock_.path();
    }

    /// Removes the file now; safe to call twice.
    void release() noexcept {
        lock_.release();
    }

private:
    explicit CycleLock(platform::PidLock lock) : lock_{std::move(lock)} {}

    platform::PidLock lock_;
};

/// Whether a pass holds the cycle's lock (57g) -- three answers, read from
/// the lock file's holder (`PidLock::holder`): no file, a process that is
/// running, or a file whose process is not running. A file that names no
/// process it can read counts as running, as `PidLock` never takes one over.
struct CycleLockState {
    enum class Kind { Idle, Running, Stale };
    Kind kind = Kind::Idle;
    /// The holder's process id; 0 when idle, or when the file names none.
    long pid = 0;
    /// The lock file, when there is one.
    std::filesystem::path path{};

    [[nodiscard]] bool running() const noexcept {
        return kind == Kind::Running;
    }

    /// Left by a dead pass -- a kill, a crash, a power loss. `cycle run`
    /// still refuses it, never taking it over (27h); every read says so, and
    /// names the file.
    [[nodiscard]] bool stale() const noexcept {
        return kind == Kind::Stale;
    }
};

/// The one liveness answer every read of the cycle asks: `train cycle
/// status`, `train status`, `check`, their JSON, the admin route and `cycle
/// halt`.
[[nodiscard]] CycleLockState cycle_lock_state(const std::filesystem::path& cycle_dir);

/// What a read says of a stale lock: `stopped -- cycle.lock is left by
/// process <pid>, which is not running; remove <path> to run again`. Empty
/// unless the lock is stale.
[[nodiscard]] std::string stale_lock_text(const CycleLockState& state);

/// Why the cycle must not run -- halted, or `k` consecutive failures (0
/// disables that check) -- naming `apogee train cycle resume`. Empty when
/// it may.
[[nodiscard]] std::string check_circuit_breaker(const CycleHistory& history, int k);

void halt_cycle(CycleHistory& history, std::string reason);
/// Clears the halt and the failure count. Whether it was halted.
bool resume_cycle(CycleHistory& history);

/// What a pass says when a halt was taken while it ran (M30): a notice,
/// never a `pass` line of state `halted`, which is the breaker tripping.
[[nodiscard]] std::string halt_kept_notice(const CycleHistory& history);

struct DirectoryCollection {
    /// `*.jsonl` under the directory, sorted by name.
    std::vector<std::filesystem::path> files;
    std::string error;
};

/// Creates the directory when missing; ignores anything not `*.jsonl`.
[[nodiscard]] DirectoryCollection collect_directory(const std::filesystem::path& dir);

/// Moves the files into `<queue_dir>/consumed/`. The error text, or empty.
[[nodiscard]] std::string consume_directory_files(const std::vector<std::filesystem::path>& files,
                                                  const std::filesystem::path& queue_dir);

/// A member's sessions handed to the cycle (63g): their `p_` id, which keys
/// their watermark, and the views.
struct PersonSessions {
    std::string id;
    std::vector<SessionView> views;
};

struct SessionCollection {
    std::vector<std::string> lines;
    int sessions = 0;
    int skipped = 0;
    /// The newest `started_at` considered -- the next watermark.
    std::string newest_started_at;
    std::string error;
};

/// The user's sessions as chat lines through the one miner: refused
/// without `log_consent` naming the key and the two risks; only sessions
/// newer than `watermark` (an RFC3339 `started_at`, or empty), on the
/// source's `backend` and from its `since` date when set. A `/private` chat
/// is never mined, and every line is scrubbed first (61a): `finder` the
/// known secrets, `paths` the home, user and host.
[[nodiscard]] SessionCollection collect_sessions(const std::vector<SessionView>& views,
                                                 const harness::CycleSourceConfig& source,
                                                 std::string_view watermark,
                                                 const FindSecrets& finder = {},
                                                 const ScrubPaths& paths = {});

/// Concatenates the files' non-blank lines into `out`. The rows written;
/// -1 with `error` set.
[[nodiscard]] int merge_datasets(const std::vector<std::filesystem::path>& sources,
                                 const std::filesystem::path& out, std::string& error);

struct AnchorGate {
    bool prev_ok = false;
    bool anchor_ok = false;

    [[nodiscard]] bool pass() const noexcept {
        return prev_ok && anchor_ok;
    }
};

/// `current >= prev - threshold` and `current >= anchor - threshold`; a
/// reference of 0 means no data for that half, which passes.
[[nodiscard]] AnchorGate anchor_gate_pass(double current, double prev, double anchor,
                                          double threshold) noexcept;

/// The newest passing run's score, or 0.
[[nodiscard]] double last_passing_cycle_score(const CycleHistory& history) noexcept;

/// Appends the record and keeps the counters: a fail counts, a pass resets,
/// a skip touches neither.
void record_cycle_run(CycleHistory& history, CycleRunRecord record);

/// Halts when `k > 0` and the failures have reached it. Whether it did.
bool trip_breaker(CycleHistory& history, int k);

/// What promotion answered: the version and its weights -- the GGUF, or an
/// MLX version's directory -- or why not.
struct CyclePromotion {
    bool ok = false;
    std::string error{};
    int version = 0;
    std::string weights_path{};
};

/// The promote path, arriving as a closure: it edits the config, which
/// this package never does.
using PromoteFn = std::function<CyclePromotion(std::string_view run_id)>;

struct CycleRequest {
    harness::CycleConfig config;
    std::filesystem::path cycle_dir;
    std::filesystem::path training_dir;
    /// The named pipeline; every stage's dataset is overridden with the
    /// merged one, its suite kept.
    const harness::PipelineSpec* spec = nullptr;
    /// The suites resolved per stage (the datasets are ignored).
    std::vector<ResolvedStage> stages;
    std::filesystem::path base_model;
    /// `--source`: replaces the first directory source's queue for this run.
    std::filesystem::path source_override;
    /// The persisted sessions, for a `sessions` source.
    std::vector<SessionView> sessions;
    /// A member's, for a `sessions` source naming them (`person:`, 63g), by
    /// the word the source names them with: handed by the composition root
    /// only once that member's `datasets consent` is recorded. A source
    /// whose person is not here refuses the pass.
    std::map<std::string, PersonSessions> person_sessions;
    /// The scrub a `sessions` source's lines go through (61a): the known
    /// secrets as a closure, and the paths table.
    FindSecrets scrub_finder;
    ScrubPaths scrub_paths;
    Trainer* trainer = nullptr;
    std::string judge_backend;
    JudgeFn judge;
    GateMode gate_mode = GateMode::Hard;
    PromoteFn promote;
    /// The pass's narration, a line at a time, each with where the pass is
    /// (`kPass*`): the words a person reads, and the state a surface keys on.
    std::function<void(std::string_view state, std::string_view text)> on_message;
    std::function<void(const PipelineProgress&)> on_progress;
    /// The pass's pipeline's manifest writes, as `PipelineRequest` tells them.
    std::function<void(const PipelineRunManifest&)> on_manifest;
    /// The pass's pipeline's lock taken, and its outcome under the lock, as
    /// `PipelineRequest` tells them (65c).
    std::function<void(const std::filesystem::path& pipeline_dir)> on_locked;
    std::function<void(const PipelineOutcome&)> on_finished;
    harness::CancellationToken cancellation;
};

struct CycleOutcome {
    /// The pass ran to a recorded outcome (pass, fail or skipped).
    bool ok = false;
    bool cancelled = false;
    /// Why the pass could not run at all: the lock, the breaker, a source.
    std::string error;
    /// The record appended, when one was.
    std::optional<CycleRunRecord> record;
    CycleHistory history;
    /// The breaker tripped on this pass.
    bool halted_now = false;
    /// A halt was taken while this pass ran -- `cycle halt` from elsewhere --
    /// and its save kept it (M30): the pass finished, and the next refuses.
    bool halt_kept = false;
};

/// One gated pass: the lock, the breaker, the sources, the merge, the
/// pipeline, the dual gate, then promote-and-consume or discard, the
/// outcome added to the history as it stands at every outcome
/// (`update_history`).
[[nodiscard]] CycleOutcome run_cycle(const CycleRequest& request);

}  // namespace apogee::training
