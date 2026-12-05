#pragma once

#include <nlohmann/json_fwd.hpp>

#include <chrono>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "contracts/cancellation.h"
#include "platform/file_lock.h"
#include "training/manifest.h"
#include "training/pipeline.h"

/// Reading training state back: the runs under `training/runs/` and the
/// version ledgers under `training/versions/`. The filesystem is the
/// source of truth -- `train status`, `train versions` and the HTTP reads
/// all go through this and nothing is cached -- and the reads are what the
/// control plane serves; the writes (`save_ledger`) are the promote and
/// rollback commands' alone.
namespace apogee::training {

struct VersionEntry {
    int version = 0;
    std::string run_id;
    /// The GGUF a llamacpp backend runs: set for a GGUF version, empty for
    /// an MLX one.
    std::string gguf_path;
    /// The MLX model directory an mlx backend runs (27c): the fused weights
    /// themselves, registered with no conversion. Set for an MLX version,
    /// empty for a GGUF one -- never both.
    std::string mlx_path{};
    std::string promoted_at;
    /// Absent when no eval ran before the promotion (`--force`).
    std::optional<double> eval_score{};
    std::optional<bool> eval_passed{};
    /// Where that eval scored the candidate, when not where its trainer ran
    /// it (53c): `<base> (<precision>)`, the quantized base an adapter
    /// version serves on. Empty for a version gated on its run's own eval.
    std::string eval_scored_on{};
    /// Set when retention removed the file; the entry stays as history, so
    /// a rollback can name what it can no longer reach.
    /// The fine-tuned SafeTensors weights this version was converted from,
    /// when `--keep-fused` kept them -- in the model store beside the base
    /// model. Empty when they were dropped.
    std::string fused_path{};
    std::string pruned_at{};
    /// An adapter version's adapter (53b), registered on its entry's
    /// `adapters:` over the base the entry runs, which it never touches: a
    /// GGUF LoRA file (`<backend>/v<N>.lora.gguf`) for a llamacpp entry, an
    /// mlx-lm adapter directory (`<backend>/v<N>.lora`) for an mlx one, both
    /// under `training/versions/`. Set for an adapter version, with
    /// `gguf_path` and `mlx_path` empty; empty for a merged one.
    std::string adapter_path{};
    /// The sha256 of the base weights the adapter was pinned to when it was
    /// registered (53b) -- the pin its `adapters:` item carries, so a rollback
    /// restores it without reading the base again.
    std::string base_sha256{};

    [[nodiscard]] bool pruned() const noexcept {
        return !pruned_at.empty();
    }

    /// An adapter version (53b): the delta alone, applied over the entry's
    /// base at load, never merged into it.
    [[nodiscard]] bool adapter() const noexcept {
        return !adapter_path.empty();
    }

    /// An MLX version (27c), its backend an `mlx` one: the fused weights, or
    /// (53b) an mlx-lm adapter directory -- an adapter version's file is a
    /// GGUF LoRA exactly when it is named `.gguf`.
    [[nodiscard]] bool mlx() const noexcept {
        return !mlx_path.empty() || (adapter() && !adapter_path.ends_with(".gguf"));
    }

    /// What the version is: its adapter, else its MLX directory, else its
    /// GGUF -- the file or directory retention removes and a rollback names.
    [[nodiscard]] const std::string& weights() const noexcept {
        if (adapter()) {
            return adapter_path;
        }
        return mlx_path.empty() ? gguf_path : mlx_path;
    }
};

/// `training/versions/<backend>.json`.
struct VersionLedger {
    std::string backend;
    /// The version `model_path` points at; 0 with no versions.
    int active_version = 0;
    /// Ascending by version.
    std::vector<VersionEntry> versions{};

    [[nodiscard]] const VersionEntry* find(int version) const noexcept;
    [[nodiscard]] const VersionEntry* active() const noexcept;
    /// Entries retention has not removed.
    [[nodiscard]] int kept() const noexcept;
};

/// One version's row, as the ledger file and `train versions` write it --
/// and as `train promote` and `train rollback` say it (65d).
[[nodiscard]] nlohmann::json version_entry_to_json(const VersionEntry& entry);
[[nodiscard]] nlohmann::json ledger_to_json(const VersionLedger& ledger);
/// Throws std::runtime_error on a wrong shape.
[[nodiscard]] VersionLedger ledger_from_json(const nlohmann::json& json);

[[nodiscard]] std::filesystem::path ledger_path(const std::filesystem::path& versions_dir,
                                                std::string_view backend);

/// nullopt when there is no ledger; `error` set when there is one that
/// cannot be read.
[[nodiscard]] std::optional<VersionLedger> load_ledger(const std::filesystem::path& versions_dir,
                                                       std::string_view backend,
                                                       std::string& error);

/// Writes through a temp file and a rename. The error text, or empty.
[[nodiscard]] std::string save_ledger(const std::filesystem::path& versions_dir,
                                      const VersionLedger& ledger);

/// How long a promotion waits for another into the same backend before it
/// refuses (57g). A fuse, a GGUF conversion and a quantization of a large
/// model can run an hour, and the one that waits may be a cycle pass whose
/// failed promotion would count toward its circuit breaker: so, generously.
inline constexpr std::chrono::minutes kPromotionWait{120};

/// One promotion into a backend at a time (57g): what a promotion holds from
/// reading the backend's ledger to saving it again, so two of them never
/// both plan the same next version and the second's save never drops the
/// first's. `versions/<backend>.promote.lock`, a `FileLock` (55f) -- the
/// system lets go of it when its holder dies, so a killed promotion strands
/// nothing.
struct PromotionLock {
    /// Held while set; let go on destruction.
    std::optional<platform::FileLock> lock{};
    /// Another promotion held it first: the ledger and the config it was
    /// writing are to be read again, under this one.
    bool waited = false;
    /// The wait was stopped by the cancellation token.
    bool cancelled = false;
    /// Why it was not taken: the wait ran out, or the file could not be
    /// locked. Names the backend and the file.
    std::string error{};

    [[nodiscard]] bool held() const noexcept {
        return lock.has_value();
    }
};

[[nodiscard]] std::filesystem::path promotion_lock_path(const std::filesystem::path& versions_dir,
                                                        std::string_view backend);

/// Takes `backend`'s promotion lock: at once when it is free; otherwise
/// `on_wait` is told once -- the notice a person or a stream reads -- and it
/// waits, up to `wait` or until `cancellation` stops it.
[[nodiscard]] PromotionLock lock_promotion(const std::filesystem::path& versions_dir,
                                           std::string_view backend,
                                           const std::function<void()>& on_wait,
                                           const harness::CancellationToken& cancellation,
                                           std::chrono::milliseconds wait = kPromotionWait);

/// A run as a listing shows it.
struct RunSummary {
    std::string id;
    std::string trainer;
    std::string status;
    std::string base_model;
    std::string dataset;
    std::string method;
    double final_loss = 0.0;
    int iterations = 0;
    std::string started_at;
    std::string finished_at;
    std::optional<bool> eval_passed;
    std::optional<double> eval_score;
};

[[nodiscard]] RunSummary summarize(const RunManifest& manifest);
[[nodiscard]] nlohmann::json run_summary_json(const RunSummary& summary);

/// A pipeline run as a listing shows it.
struct PipelineSummary {
    std::string id;
    std::string spec_name;
    std::string status;
    int stages = 0;
    int passed = 0;
    std::string started_at;
    std::string completed_at;
};

[[nodiscard]] PipelineSummary summarize(const PipelineRunManifest& manifest);
[[nodiscard]] nlohmann::json pipeline_summary_json(const PipelineSummary& summary);

class TrainingStore {
public:
    /// `root` is the `training` directory.
    explicit TrainingStore(std::filesystem::path root);

    [[nodiscard]] std::filesystem::path runs_dir() const;
    [[nodiscard]] std::filesystem::path versions_dir() const;
    [[nodiscard]] std::filesystem::path pipelines_dir() const;
    [[nodiscard]] std::filesystem::path run_dir(std::string_view id) const;
    [[nodiscard]] std::filesystem::path pipeline_dir(std::string_view id) const;

    /// Every run with a readable manifest, newest first (ids are
    /// timestamp-prefixed, so descending order is reverse-chronological).
    [[nodiscard]] std::vector<RunSummary> list_runs() const;

    /// nullopt for an unknown id, an invalid one, or an unreadable
    /// manifest.
    [[nodiscard]] std::optional<RunManifest> get_run(std::string_view id) const;

    /// Every pipeline run with a readable manifest, newest first.
    [[nodiscard]] std::vector<PipelineSummary> list_pipelines() const;

    /// nullopt for an unknown, invalid or unreadable one.
    [[nodiscard]] std::optional<PipelineRunManifest> get_pipeline(std::string_view id) const;

    /// The same, with `error` saying why one that is there cannot be read
    /// (57h) -- `<path>: <reason>` -- and empty for an unknown or invalid id.
    [[nodiscard]] std::optional<PipelineRunManifest> get_pipeline(std::string_view id,
                                                                  std::string& error) const;

    /// The newest pipeline whose manifest says `running` and whose lock a
    /// live process holds (57g), if any: a crashed run's `running` manifest
    /// is not one.
    [[nodiscard]] std::optional<PipelineSummary> active_pipeline() const;

    [[nodiscard]] std::optional<VersionLedger> list_versions(std::string_view backend) const;

    /// Every readable ledger, by backend name.
    [[nodiscard]] std::vector<VersionLedger> all_versions() const;

private:
    std::filesystem::path root_;
};

}  // namespace apogee::training
