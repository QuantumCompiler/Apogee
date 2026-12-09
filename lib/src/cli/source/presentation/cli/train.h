#pragma once

#include <nlohmann/json_fwd.hpp>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "cli/command.h"
#include "contracts/config.h"
#include "modelstore/store.h"
#include "training/eval.h"
#include "training/promote.h"
#include "training/protocol_suite.h"
#include "training/python_env.h"
#include "training/store.h"
#include "training/trainer.h"

/// `apogee train` -- fine-tuning local models, end to end on the CLI:
///
///   setup     the Python environment Apogee owns (never the system Python)
///   run       a LoRA/QLoRA fine-tune of a SafeTensors snapshot through the
///             selected driver, live progress, a manifest
///   eval      the gate: substring and pairwise-judge items at 100%
///   promote   fuse -> convert -> verify -> register through the one config
///             editor -> the version ledger, with retention; with --adapter
///             (53b) no fuse: the adapter alone, a GGUF LoRA or an mlx-lm
///             directory, registered on the entry's adapters over its base --
///             over a quantized base, gated there (53c)
///   rollback  repoint a backend at its previous version; delete nothing
///   versions  a backend's ledger
///   status    the cycle, the active pipeline, the runs, the active versions
///   pipeline  run|resume|status -- ordered stages from fused checkpoints
///             under a cumulative 100% gate, the last stage left for promote
///   regime    run -- a teacher distils a dataset per kit, the kits become
///             one gated pipeline, the last passing stage is promoted
///   cycle     run|status|halt|resume -- one scheduler-invoked gated pass:
///             sources, the pipeline, the anchor dual gate, promote or discard
///
/// **Training control is CLI-only over HTTP, forever.** An expensive GPU
/// job with live progress is not a control surface a remote client should
/// be able to start; the reads (`status`, `runs`, `versions`) are served
/// under `/v1/admin/training/*`, and every control action is a documented
/// parity carve-out. This file is the composition root: it resolves the
/// trainer, the student, the teacher, the judge and the config edit, and
/// hands the promote body to the regime and the cycle as a closure;
/// `training/` holds the model-free cores it composes.
namespace apogee::commands {

class TrainCommand final : public Command {
public:
    [[nodiscard]] std::string_view name() const noexcept override;
    [[nodiscard]] std::string_view summary() const noexcept override;
    void bind(CLI::App& root, const RootContext& context) override;
};

/// Which trainer stack `--trainer auto` picks on this host: `mlx` on
/// macOS/arm64, `peft` where `nvidia-smi` is on PATH, else empty with the
/// reason.
[[nodiscard]] std::string detect_trainer(std::string& reason);

/// The environment a command needs, created after a yes on a terminal when
/// absent. On a pipe, or on a no, throws the CLI's user error naming
/// `apogee train setup`. `purpose` names the command asking.
[[nodiscard]] training::PythonEnv require_python_env(const harness::Config& config,
                                                     std::string_view purpose);

/// What `train setup` does, shared with the prompt above.
struct SetupRequest {
    /// `auto`, `mlx`, `peft`, or empty for no trainer stack.
    std::string trainer;
    std::vector<training::RequirementSet> with;
    /// `--python` (M19): the interpreter a new or rebuilt environment is made
    /// from, for this run; `training.python` keeps one.
    std::string python;
    /// `--rebuild`: the environment replaced on a Python every set runs on,
    /// each recorded set reinstalled -- asked first.
    bool rebuild = false;
    /// `--yes`: the rebuild's answer, where nobody can be asked.
    bool yes = false;
    /// What runs Python and pip; a test scripts it.
    training::CommandRunner runner = training::default_command_runner();
    /// The host's facts, detected when not given.
    std::optional<training::HostShape> host;
};

/// Runs a setup, printing each step. Throws the CLI's user error on failure.
void run_train_setup(const harness::Config& config, const SetupRequest& request);

/// `train setup --with`'s help (M23): every requirement set, in the table's
/// order, with what it is for and whether only this installs it -- built
/// from the one set list, so it cannot go stale beside it.
[[nodiscard]] std::string setup_with_help();

/// The snapshot `name` resolves to: a directory path as given, else a
/// snapshot of that name under `paths.hf_dir` or `models/`. A backend
/// entry's name, a GGUF, or anything that is not a snapshot is refused
/// naming `apogee models pull <owner>/<repo> --safetensors`. Empty `path`
/// with `error` set on a refusal.
/// The model a run's weights belong to in the store: the model directory its
/// base model came from -- for a pipeline stage, the pipeline's original
/// student, not the stage before it. Where the promoted GGUF and a kept
/// fine-tune land, beside the weights they were trained from.
[[nodiscard]] std::string base_model_name(const models::StoreRoots& roots,
                                          const training::TrainingStore& store,
                                          const training::RunManifest& manifest);

struct StudentResolution {
    std::filesystem::path path;
    std::string error;
};

[[nodiscard]] StudentResolution resolve_student(const harness::Config& config,
                                                const std::filesystem::path& models_dir,
                                                const std::filesystem::path& snapshot_root,
                                                std::string_view name);

/// The dataset `name_or_path` resolves to: a file path as given, else
/// `training/datasets/<name>.jsonl` for a name the read rule takes
/// (`training::dataset_read_error`, CLI-M55). Empty with `error` set
/// otherwise.
[[nodiscard]] std::filesystem::path resolve_dataset(const std::filesystem::path& datasets_dir,
                                                    std::string_view name_or_path,
                                                    std::string& error);

/// The base the entry `name` serves an adapter on (53c), read with no weights
/// loaded: a GGUF's precision from its header's `general.file_type`, an MLX
/// directory's from its `config.json`. What `train promote --adapter` gates
/// on when it is quantized, and what the doctor's re-promote door asks.
[[nodiscard]] training::ServingBase serving_base(const std::string& name,
                                                 const harness::BackendConfig& backend);

/// The eval suite `--suite` (or `training.eval_suite_path`) names: a file
/// path; else, for a name the read rule takes (CLI-M55),
/// `training/suites/<name>.jsonl`, then `training/datasets/
/// <name>.eval.jsonl` (what `datasets prepare --as-eval` writes), then a
/// kit's inline eval. `label` records what was found.
///
/// A file whose lines are protocol steps (61b) is a protocol suite: `steps`
/// holds them and `protocol` is set. `apogee-protocol` with no file under
/// `training/suites/` is the compiled-in text; it is `bundled` -- product
/// text, whose steps keep what a candidate said -- only while its bytes are
/// exactly the shipped ones.
struct SuiteResolution {
    std::vector<training::EvalItem> items;
    std::string label;
    std::string error;
    std::vector<training::ProtocolStep> steps{};
    bool protocol = false;
    bool bundled = false;
};

[[nodiscard]] SuiteResolution resolve_suite(const std::filesystem::path& training_dir,
                                            std::string_view name_or_path);

/// A run's or a version's eval as `train status` and `train versions` word
/// it: `pass 92%`, `FAIL 40%`, or `-` when it was never evaluated.
[[nodiscard]] std::string eval_glyph(const std::optional<bool>& passed,
                                     const std::optional<double>& score);

/// `train status` as a person reads it (37f): the cycle, the pipeline, the
/// newest runs and the active versions -- the Train view's heading.
[[nodiscard]] std::string train_status_text(const RootContext& context);

/// `train versions [backend] --output-format json`'s document (54a): every
/// ledger, or `backend`'s alone -- or none, with `refusal` saying why: that
/// ledger cannot be read, or the backend has no history. What the command
/// prints and `mcp serve`'s `train_versions` answers, one function, so the
/// two cannot differ by a byte.
[[nodiscard]] std::optional<nlohmann::json> train_versions_document(const std::string& backend,
                                                                    std::string& refusal);

/// One status-line rendering of an iteration: `iter n/N · loss L · lr R ·
/// T it/s`.
[[nodiscard]] std::string render_iteration(const training::ProgressEvent& event);

/// One line of `train pipeline attach`'s stream in its text face (65c): an
/// event as the run's console says it -- a notice's or a pass's words, a
/// stage's move, a tick as `[train] iter …`, a failure -- or nothing for the
/// `job` line and the closing `document`, which are a driver's.
[[nodiscard]] std::optional<std::string> attach_line_text(std::string_view line);

}  // namespace apogee::commands
