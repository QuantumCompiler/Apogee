#include "cli/train.h"

#include <CLI/CLI.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <exception>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "agentloop/loop.h"
#include "agentloop/reporter.h"
#include "backends/adapters.h"
#include "backends/factory.h"
#include "backends/mlx_local.h"
#include "cli/datasets.h"
#include "cli/helpers.h"
#include "cli/interrupt.h"
#include "cli/job_stream.h"
#include "cli/models_pull.h"
#include "cli/people_cmd.h"
#include "cli/train_stream.h"
#include "contracts/assets.h"
#include "contracts/backend_door.h"
#include "contracts/behavior.h"
#include "contracts/config_edit.h"
#include "contracts/errors.h"
#include "contracts/layout.h"
#include "contracts/paths.h"
#include "contracts/suggested_command.h"
#include "machine/json_reporter.h"
#include "models/quantize.h"
#include "modelstore/base_model.h"
#include "modelstore/gguf_inspect.h"
#include "modelstore/mlx_info.h"
#include "modelstore/sidecar.h"
#include "modelstore/snapshot.h"
#include "modelstore/store.h"
#include "operations/backend_fields.h"
#include "operations/pipeline_events.h"
#include "operations/training_reads.h"
#include "platform/child_process.h"
#include "platform/platform.h"
#include "training/convert.h"
#include "training/cycle.h"
#include "training/kit.h"
#include "training/manifest.h"
#include "training/mlx_trainer.h"
#include "training/mock_trainer.h"
#include "training/peft_trainer.h"
#include "training/pipeline.h"
#include "training/promote.h"
#include "training/protocol_eval.h"
#include "training/protocol_suite.h"
#include "training/regime.h"
#include "training/regime_specs.h"
#include "training/script_runner.h"
#include "training/script_trainer.h"
#include "training/store.h"
#include "views/status_line.h"
#include "views/terminal.h"

namespace apogee::commands {
namespace {

/// The train commands this file prints, each by the one renderer (CLI-M61):
/// a run id or a backend's name is one word, with its `--` when it starts
/// with a dash.
[[nodiscard]] std::string chat_with(const std::string& backend) {
    return harness::render({.verbs = {"chat"}, .parts = {harness::option("-m", backend)}});
}

[[nodiscard]] std::string rollback_command(const std::string& backend) {
    return harness::render({.verbs = {"train", "rollback"}, .parts = {harness::operand(backend)}});
}

/// `train promote <run> --as <backend>`: the person names the backend.
[[nodiscard]] std::string promote_as_backend(const std::string& run) {
    return harness::render(
        {.verbs = {"train", "promote"},
         .parts = {harness::operand(run), harness::option_placeholder("--as", "<backend>")}});
}

[[noreturn]] void fail_user(const std::string& message) {
    std::cerr << "apogee train: " << message << "\n";
    // A run streaming (55h) says it as its error too.
    if (JobStream* job = JobStream::current(); job != nullptr) {
        job->failed(message);
    }
    throw CLI::RuntimeError(kUserError);
}

/// What a training job's stream ends on, as its help says it (55h).
constexpr std::string_view kPipelineStreamLast = "its 'train pipeline status' document last";
constexpr std::string_view kCycleStreamLast = "its 'train cycle status' document last";

/// A training job's body, under `stream-json` with its stream open before
/// anything can be refused (55h): every refusal is then the stream's
/// `error`, and a failure nothing has said yet is said for it. A job that
/// runs a pipeline holds its lines for the pipeline's event log (65c),
/// which its run opens once it holds the pipeline's lock.
void run_as_job(JobFormat format, std::string_view verb, const std::function<void()>& body,
                bool logs_pipeline = false) {
    if (format != JobFormat::StreamJson) {
        body();
        return;
    }
    // Open while the body runs: what it tells, it tells this stream.
    JobStream job{verb, logs_pipeline};
    run_job_body(body);
}

/// A job that runs a pipeline (65c): its stream's lines held for the
/// pipeline's event log.
void run_as_pipeline_job(JobFormat format, std::string_view verb,
                         const std::function<void()>& body) {
    run_as_job(format, verb, body, true);
}

[[nodiscard]] harness::Config load_config_or_default(const RootContext& context) {
    try {
        const std::filesystem::path path = harness::resolve_config_path(context.config_path);
        std::error_code code;
        if (!std::filesystem::exists(path, code)) {
            return harness::Config{};
        }
        return harness::load_config(path);
    } catch (const harness::ConfigError& e) {
        fail_user(e.what());
    }
}

[[nodiscard]] harness::Config load_config_strict(const RootContext& context,
                                                 std::filesystem::path& config_path) {
    try {
        config_path = harness::resolve_config_path(context.config_path);
        return harness::load_config(config_path);
    } catch (const harness::ConfigError& e) {
        fail_user(e.what());
    }
}

std::string describe_status(const training::PythonEnvStatus& status) {
    if (!status.exists) {
        return "not created";
    }
    std::string sets;
    for (const std::string& set : status.sets) {
        sets += sets.empty() ? set : ", " + set;
    }
    return "at " + status.interpreter.parent_path().parent_path().string() +
           (status.base_version.known() ? " (Python " + status.base_version.str() + ")"
                                        : std::string{}) +
           (sets.empty() ? std::string{"; no requirement sets installed"} : "; sets: " + sets);
}

// --- the composition ----------------------------------------------------------------

/// Every configured provider, built so the judge and the teacher are real
/// objects; the build's report kept, so a refusal can say why one is not.
struct Providers {
    harness::Harness harness;
    backends::BuildResult built;

    Providers(const harness::Config& config, const std::filesystem::path& config_path)
        : harness{config} {
        backends::BuildOptions options;
        options.config_path = config_path;
        built = backends::build_providers(harness, options);
    }
};

/// One judge call through the shared loop: a side request, the fixed
/// prompt, the verdict budget, temperature zero.
[[nodiscard]] training::JudgeFn make_judge(const harness::Harness& harness, std::string key) {
    return [&harness, key = std::move(key)](std::string_view prompt, std::string_view candidate,
                                            std::string_view baseline,
                                            const harness::CancellationToken& cancellation) {
        training::JudgeReply reply;
        std::vector<harness::ChatMessage> history{
            harness::ChatMessage::user(training::judge_prompt(prompt, candidate, baseline))};
        agentloop::Options options;
        options.model = key;
        options.temperature = 0.0;
        options.max_tokens = training::kJudgeMaxTokens;
        options.stream_answer = false;
        options.side_request = true;
        options.cancellation = cancellation;
        agentloop::NullReporter reporter;
        try {
            reply.text = agentloop::run(harness, history, options, reporter).answer;
            reply.ok = true;
        } catch (const harness::HarnessError& e) {
            reply.error = e.what();
        }
        return reply;
    };
}

/// The trainer `name` builds: the mock in-process; `mlx` and `peft` need
/// the environment, their requirement set and the seeded driver.
[[nodiscard]] std::unique_ptr<training::Trainer> make_trainer(const harness::Config& config,
                                                              std::string_view name,
                                                              std::string_view purpose) {
    if (name == "mock") {
        return std::make_unique<training::MockTrainer>();
    }
    const training::PythonEnv env = require_python_env(config, purpose);
    const training::RequirementSet set =
        name == "mlx" ? training::RequirementSet::Mlx : training::RequirementSet::Peft;
    if (!env.status().has(set)) {
        fail_user("the '" + std::string{name} +
                  "' requirement set is not installed in the Python environment -- run '" +
                  harness::render({.verbs = {"train", "setup"},
                                   .parts = {harness::option("--trainer", std::string{name})}}) +
                  "'");
    }
    const std::filesystem::path scripts = harness::training_scripts_dir();
    const std::filesystem::path script =
        scripts / (name == "mlx" ? training::kMlxScriptName : training::kPeftScriptName);
    std::error_code code;
    if (!std::filesystem::is_regular_file(script, code)) {
        fail_user("the shipped driver is missing: " + script.string() + " -- run '" +
                  harness::printed_program() + " check --fix' to seed it");
    }
    if (name == "mlx") {
        return training::make_mlx_trainer(env.interpreter(), scripts);
    }
    return training::make_peft_trainer(env.interpreter(), scripts);
}

/// The trainer to use: the flag, else the manifest's (for eval and
/// promote, which must match the run), else the config's, else auto.
[[nodiscard]] std::string choose_trainer(const harness::Config& config, const std::string& flag,
                                         const std::string& recorded) {
    std::string requested = flag;
    if (requested.empty()) {
        requested = recorded;
    }
    if (requested.empty()) {
        requested = config.training.trainer;
    }
    const training::TrainerChoice choice =
        training::select_trainer(requested, training::detect_host());
    if (choice.name.empty()) {
        fail_user(choice.error);
    }
    return choice.name;
}

/// The converter the promote step runs: the mock's for a mock run, else the
/// vendored `convert_hf_to_gguf.py` under the environment's interpreter
/// with the `convert` set installed.
[[nodiscard]] training::Converter make_converter(const harness::Config& config,
                                                 std::string_view trainer_name) {
    if (trainer_name == "mock") {
        return [](const std::filesystem::path& fused, const std::filesystem::path& gguf,
                  const training::MessageSink& on_message, const harness::CancellationToken&) {
            if (on_message) {
                on_message("mock converter: writing a minimal GGUF");
            }
            return training::write_mock_gguf(fused, gguf);
        };
    }
    const training::PythonEnv env = require_python_env(config, "train promote");
    const std::filesystem::path script = training::converter_script();
    if (const std::string why = training::converter_unavailable(env, script); !why.empty()) {
        fail_user(why);
    }
    return training::script_converter(env.interpreter(), script);
}

/// The converter an adapter promote runs for a GGUF target (53b): the mock's
/// for a mock run, else the vendored `convert_lora_to_gguf.py` under the
/// environment's interpreter with the `convert` set -- the full converter's
/// questions, asked of its sibling in the same tree.
[[nodiscard]] training::AdapterConverter make_adapter_converter(const harness::Config& config,
                                                                std::string_view trainer_name) {
    if (trainer_name == "mock") {
        return [](const std::filesystem::path& adapter, const std::filesystem::path& base,
                  const std::filesystem::path& gguf, const training::MessageSink& on_message,
                  const harness::CancellationToken&) {
            if (on_message) {
                on_message("mock converter: writing a minimal GGUF LoRA");
            }
            return training::write_mock_lora_gguf(adapter, base, gguf);
        };
    }
    const training::PythonEnv env = require_python_env(config, "train promote --adapter");
    const std::filesystem::path script = training::lora_converter_script();
    if (const std::string why = training::converter_unavailable(env, script); !why.empty()) {
        fail_user(why);
    }
    return training::script_lora_converter(env.interpreter(), script);
}

[[nodiscard]] training::Verifier header_verifier() {
    return [](const std::filesystem::path& gguf) {
        const models::GgufInfo info = models::inspect_gguf(gguf);
        return info.parsed ? std::string{} : info.parse_error;
    };
}

/// An MLX promotion's check (27c): the fused directory read whole -- the
/// store's MLX rung, what every pull and conversion is held to before it is
/// committed.
[[nodiscard]] training::Verifier mlx_verifier() {
    return [](const std::filesystem::path& dir) {
        const models::MlxInfo info = models::read_mlx_info(dir);
        return info.complete ? std::string{} : info.problem;
    };
}

/// An MLX adapter version's check (53b): the directory mlx-lm loads an
/// adapter from -- its `adapter_config.json` and `adapters.safetensors`, the
/// one list a load's gate asks too (55e).
[[nodiscard]] training::Verifier mlx_adapter_verifier() {
    return [](const std::filesystem::path& dir) {
        std::error_code code;
        for (const std::string_view file : backends::kMlxAdapterFiles) {
            if (!std::filesystem::is_regular_file(dir / file, code)) {
                return "it holds no " + std::string{file};
            }
        }
        return std::string{};
    };
}

[[nodiscard]] training::Quantizer in_process_quantizer() {
    return [](const std::filesystem::path& input, const std::filesystem::path& output,
              std::string_view type) {
        const models::QuantizeResult result = models::quantize(input, output, type);
        return result.ok ? std::string{} : result.error;
    };
}

[[nodiscard]] training::RunManifest require_manifest(const training::TrainingStore& store,
                                                     const std::string& run_id) {
    if (!training::valid_run_id(run_id)) {
        fail_user("'" + run_id + "' is not a run id");
    }
    std::string error;
    const std::optional<training::RunManifest> manifest =
        training::read_manifest(store.run_dir(run_id), error);
    if (!manifest.has_value()) {
        fail_user("no run '" + run_id + "': " + error + " ('" + harness::printed_program() +
                  " train status' lists the runs)");
    }
    return *manifest;
}

std::string percent(double score) {
    return std::to_string(std::lround(score * 100.0)) + "%";
}

std::string pad(std::string value, std::size_t width) {
    if (value.size() < width) {
        value.append(width - value.size(), ' ');
    }
    return value;
}

/// The judge `name` (the flag, else `training.judge_backend`) resolves to;
/// an empty key means none. A refusal fails the command.
[[nodiscard]] TeacherResolution resolve_judge(const harness::Config& config,
                                              const std::string& flag) {
    const std::string name = flag.empty() ? config.training.judge_backend : flag;
    TeacherResolution judge;
    if (name.empty()) {
        return judge;
    }
    judge = resolve_teacher(config, name);
    if (judge.key.empty()) {
        fail_user("judge: " + judge.error);
    }
    return judge;
}

// --- promotion, shared by promote, the regime and the cycle -------------------------
//
// One body: the gate, the name, the quantize type, the build, the config
// edit only after the GGUF parses, the ledger only after the config. The
// promote command calls it; the regime and the cycle hand it to the cores as
// the promote closure, so "a failing candidate never reaches inference" is
// one rule in one place.

struct PromoteRequest {
    std::string backend;
    bool force = false;
    std::string quantize;
    bool keep_fused = false;
    /// What to make runnable (27c): asked for, else what an existing entry
    /// runs, else a GGUF.
    std::optional<training::PromoteTarget> target;
    /// `--adapter` (53b): the adapter itself as the version, registered on
    /// the entry's `adapters:` over the base it runs -- the fuse skipped.
    /// Off, the default: the merged promote, byte for byte as before.
    bool adapter = false;
    /// `--suite` and `--judge` (53c): what the gate on a quantized base
    /// scores the candidate with -- `train eval`'s own two, for the promote
    /// that runs its eval where the version will serve.
    std::string suite{};
    std::string judge{};
};

struct PromoteChecks {
    std::string error;
    std::string warning;
    /// The configured entry's key when `backend` names one.
    std::string existing_key;
    /// The target, resolved.
    training::PromoteTarget target = training::PromoteTarget::Gguf;
    /// An adapter promote onto an entry whose base is quantized (53c): its
    /// gate scores the candidate on that base, after the adapter is built --
    /// the run's recorded eval, scored where its trainer ran, is not it.
    bool on_serving_base = false;
    training::ServingGateRequest serving{};
    /// The judge that gate asks, resolved; empty for none.
    std::string judge_key{};
};

/// The backend type a promotion's target registers: llamacpp runs a GGUF,
/// mlx an MLX model directory -- the store's own map (`backend_type_for_format`).
[[nodiscard]] harness::BackendType backend_type_for(training::PromoteTarget target) {
    return target == training::PromoteTarget::Mlx ? harness::BackendType::Mlx
                                                  : harness::BackendType::LlamaCpp;
}

/// The suite and the judge the gate on a serving base scores with (53c),
/// found as `train eval` finds them: the flag, else what the run's recorded
/// eval was judged by, else the config's. A name that cannot be read is
/// refused by name, before anything is built; no suite at all is the plan's
/// to say. Nothing is read for a gate `--force` skips.
[[nodiscard]] std::string serving_gate_inputs(const harness::Config& config,
                                              const training::RunManifest& manifest,
                                              const PromoteRequest& request,
                                              PromoteChecks& checks) {
    checks.serving.mode = training::gate_mode_from_string(config.training.effective_gate_mode());
    checks.serving.force = request.force;
    if (request.force) {
        return {};
    }
    const std::optional<training::EvalResults>& recorded = manifest.eval;
    std::string suite = request.suite;
    std::string from = "--suite";
    if (suite.empty() && recorded.has_value() && !recorded->suite.empty()) {
        // A kit is recorded as `kit:<name>`, the name `--suite` takes.
        suite = recorded->suite.starts_with("kit:") ? recorded->suite.substr(4) : recorded->suite;
        from = "the suite run " + manifest.run_id + " was evaluated on";
    }
    if (suite.empty()) {
        suite = config.training.eval_suite_path;
        from = "training.eval_suite_path";
    }
    if (!suite.empty()) {
        SuiteResolution compound;
        compound.protocol = true;
        const SuiteResolution resolved = suite.find(" + ") != std::string::npos
                                             ? compound
                                             : resolve_suite(harness::training_dir(), suite);
        if (!resolved.error.empty()) {
            return from + ": " + resolved.error;
        }
        if (resolved.protocol) {
            // 61b: a protocol gate scored the candidate where it serves
            // already; the text gate on a quantized base has no step form.
            return from + ": '" + suite +
                   "' is a protocol suite, which the gate on a quantized base does not score -- "
                   "name a text suite with --suite";
        }
        checks.serving.items = resolved.items;
        checks.serving.suite = resolved.label;
    }
    std::string judge = request.judge;
    if (judge.empty() && recorded.has_value()) {
        judge = recorded->judge_backend;
    }
    if (judge.empty()) {
        judge = config.training.judge_backend;
    }
    if (!judge.empty()) {
        const TeacherResolution resolved = resolve_teacher(config, judge);
        if (resolved.key.empty()) {
            return "judge: " + resolved.error;
        }
        checks.judge_key = resolved.key;
    }
    return {};
}

/// Every refusal before the expensive part.
[[nodiscard]] PromoteChecks precheck_promotion(const harness::Config& config,
                                               const training::RunManifest& manifest,
                                               const PromoteRequest& request) {
    PromoteChecks checks;
    // 53c: an adapter onto an entry whose base is quantized is gated where it
    // will serve, once it is built; every other promote on its run's eval.
    if (request.adapter) {
        const std::string key = configured_backend_key(config, request.backend);
        const harness::BackendConfig* entry = key.empty() ? nullptr : config.find_backend(key);
        if (entry != nullptr && !entry->model_path.empty() &&
            harness::takes_adapters(entry->type)) {
            checks.serving.base = serving_base(key, *entry);
            checks.on_serving_base = checks.serving.base.quantized;
        }
    }
    if (checks.on_serving_base) {
        if (std::string refused = serving_gate_inputs(config, manifest, request, checks);
            !refused.empty()) {
            checks.error = std::move(refused);
            return checks;
        }
        const training::ServingPlan plan = training::plan_serving_gate(manifest, checks.serving);
        if (!plan.verdict.ok) {
            checks.error = plan.verdict.error;
            return checks;
        }
        checks.warning = plan.verdict.warning;
    } else {
        const training::GateVerdict gate = training::eval_gate(
            manifest, training::gate_mode_from_string(config.training.effective_gate_mode()),
            request.force);
        if (!gate.ok) {
            checks.error = gate.error;
            return checks;
        }
        checks.warning = gate.warning;
        if (!request.suite.empty() || !request.judge.empty()) {
            checks.error =
                std::string{request.suite.empty() ? "--judge" : "--suite"} +
                " has nothing to act on: this promote is gated on run " + manifest.run_id +
                "'s recorded eval -- only an adapter promote onto an entry whose base is "
                "quantized scores its candidate where it will serve. Drop it, or score the "
                "run with '" +
                harness::render(
                    {.verbs = {"train", "eval"},
                     .parts = {harness::operand(manifest.run_id),
                               request.suite.empty()
                                   ? harness::option_placeholder("--judge", "<backend>")
                                   : harness::option_placeholder("--suite", "<path|name>")}}) +
                "'";
            return checks;
        }
    }
    if (request.backend.empty() || request.backend.find_first_of("/\\ \t") != std::string::npos) {
        checks.error = "--as must be a plain backend name (got '" + request.backend + "')";
        return checks;
    }
    checks.existing_key = configured_backend_key(config, request.backend);
    const harness::BackendConfig* existing =
        checks.existing_key.empty() ? nullptr : config.find_backend(checks.existing_key);
    checks.target = request.target.value_or(training::PromoteTarget::Gguf);
    if (existing != nullptr) {
        // An existing entry says what it runs (27c), and an asked-for target
        // must agree: a version never changes a backend's type.
        std::optional<training::PromoteTarget> runs;
        if (existing->type == harness::BackendType::LlamaCpp) {
            runs = training::PromoteTarget::Gguf;
        } else if (existing->type == harness::BackendType::Mlx) {
            runs = training::PromoteTarget::Mlx;
        }
        const std::string type{harness::to_string(existing->type)};
        if (!runs.has_value()) {
            checks.error = "'" + checks.existing_key + "' is a " + type +
                           " backend -- promote into an existing llamacpp or mlx entry, or a new "
                           "name";
            return checks;
        }
        if (request.target.has_value() && *request.target != *runs) {
            checks.error =
                "'" + checks.existing_key + "' is a " + type + " backend, and --target " +
                std::string{training::to_string(*request.target)} +
                " makes something else -- promote --target " +
                std::string{training::to_string(*runs)} + " into it, or name a new backend";
            return checks;
        }
        checks.target = *runs;
    }
    if (request.adapter) {
        // 53b: the adapter goes on an entry that already runs its base.
        if (existing == nullptr) {
            checks.error =
                "an adapter promote registers the adapter on an entry that runs the base it "
                "was trained over, and '" +
                request.backend + "' is not configured -- add it first ('" +
                harness::render(
                    {.verbs = {"config", "add-backend"},
                     .parts = {harness::operand(request.backend),
                               harness::option("--type", "llamacpp"),
                               harness::option_placeholder("--model-path", "<base.gguf>")}}) +
                "', or --type mlx with the base's MLX directory), then promote --adapter into it";
            return checks;
        }
        if (existing->model_path.empty()) {
            // Renamed first where the editors refuse the name (CLI-M50).
            const std::vector<harness::SuggestedCommand> door = harness::set_backend_door(
                checks.existing_key, {harness::option_placeholder("--model-path", "<base>")});
            checks.error = "adapters apply over the entry's model_path, and '" +
                           checks.existing_key + "' names none -- " +
                           harness::backend_door_with("set it", door) +
                           (harness::renames_first(door)
                                ? ", then promote into " + std::string{harness::kNewBackendName}
                                : std::string{});
            return checks;
        }
        if (!request.quantize.empty() || request.keep_fused) {
            checks.error = std::string{request.quantize.empty() ? "--keep-fused" : "--quantize"} +
                           " has nothing to act on: an adapter promote fuses and quantizes "
                           "nothing, the version is the adapter alone over the entry's base -- "
                           "drop it, or promote without --adapter";
            return checks;
        }
        checks.error = training::adapter_promotion_conflict(manifest, checks.target);
        return checks;
    }
    if (!request.quantize.empty() && checks.target == training::PromoteTarget::Mlx) {
        checks.error =
            "--quantize makes a quantized GGUF, and an MLX promotion registers the "
            "fused weights as they are -- drop --quantize, or promote --target gguf "
            "under another name";
        return checks;
    }
    if (!request.quantize.empty()) {
        bool known = false;
        std::string names;
        for (const models::QuantType& type : models::quant_types()) {
            known = known || type.name == request.quantize;
            names += (names.empty() ? "" : ", ") + type.name;
        }
        if (!known) {
            checks.error =
                "unknown quantization type '" + request.quantize + "' (want one of: " + names + ")";
            return checks;
        }
        if (!models::quantize_supported()) {
            checks.error =
                "--quantize needs a build with llama.cpp compiled in (-DAPOGEE_ENABLE_LLAMA=ON). "
                "Promote without it and run '" +
                harness::printed_program() + " models quantize' on the F16 GGUF";
            return checks;
        }
    }
    return checks;
}

/// The gate on the serving base (53c), scoring the candidate with
/// `adapters` -- every adapter the entry will apply once the version is
/// registered.
using ServingScorer =
    std::function<training::ServingGate(const std::vector<harness::AdapterConfig>& adapters)>;

struct PromoteOutcome {
    bool ok = false;
    bool cancelled = false;
    /// A refusal: nothing was attempted.
    bool refused = false;
    std::string error;
    int version = 0;
    training::PromoteTarget target = training::PromoteTarget::Gguf;
    /// What the backend now points at: the stored GGUF, or the stored MLX
    /// model directory.
    std::string weights_path;
    std::string backend_key;
    /// An existing entry repointed rather than a new one appended.
    bool updated = false;
    /// The ledger's active version before this one (65d): none for a
    /// backend with no ledger yet.
    std::optional<int> previous{};
    training::PruneResult pruned;
    /// An adapter version (53b): the base it applies over, untouched, and
    /// the sha256 it was pinned to.
    std::string base_path{};
    std::string base_sha256{};
    /// The version's size on disk.
    std::int64_t bytes = 0;
    /// The gate on the serving base (53c): its eval, when it scored the
    /// candidate, and what a soft gate let through.
    std::optional<training::EvalResults> scored{};
    std::string warning{};
};

/// The model store's roots as a promotion sees them: `paths.hf_dir` for
/// SafeTensors when the config sets it.
[[nodiscard]] models::StoreRoots promotion_roots(const harness::Config& config) {
    models::StoreRoots roots = models::StoreRoots::at(harness::models_dir());
    if (!config.paths.hf_dir.empty()) {
        roots.safetensors =
            std::filesystem::path{harness::expand_env_and_home(config.paths.hf_dir)};
    }
    return roots;
}

/// A kept fused checkpoint, committed into the store as a SafeTensors set of
/// the base model -- with the record every stored set has -- and its new
/// path. Empty when it could not be (it then stays in the run directory).
[[nodiscard]] std::string keep_fused_weights(const models::StoreRoots& roots,
                                             const std::string& model,
                                             const std::filesystem::path& fused,
                                             const std::string& run_id) {
    std::error_code code;
    if (!std::filesystem::is_directory(fused, code)) {
        return {};
    }
    models::Snapshot record;
    record.ref = "run " + run_id;
    record.source = "train";
    record.pulled_at = models::now_rfc3339();
    for (const auto& entry : std::filesystem::recursive_directory_iterator(fused, code)) {
        if (entry.is_regular_file(code)) {
            record.files.push_back({entry.path().lexically_relative(fused).generic_string(),
                                    static_cast<std::int64_t>(entry.file_size(code)),
                                    models::file_sha256(entry.path())});
        }
    }
    std::string id = models::snapshot_weight_id(record.files);
    if (id.empty()) {
        id = models::random_weight_id();
    }
    if (!models::write_snapshot(fused, record)) {
        return {};
    }
    const models::Commit commit = models::commit_weights(
        fused, models::weights_dir(roots, models::kSafetensorsFormat, model, id));
    return commit.error.empty() ? commit.dir.string() : std::string{};
}

/// What retention removes for a pruned version: its whole stored GGUF
/// directory (file, record) and its kept fine-tune, if any. A GGUF outside the
/// store -- a version promoted before the store existed -- goes alone. An
/// MLX version is its stored directory, whole (27c).
[[nodiscard]] std::string remove_promoted(const training::VersionEntry& entry) {
    if (entry.adapter()) {
        // An adapter version's file or directory under training/versions/
        // (53b): the version alone -- its base is the entry's, never Apogee's
        // to remove.
        std::error_code code;
        std::filesystem::remove_all(entry.adapter_path, code);
        return code ? code.message() : std::string{};
    }
    if (entry.mlx()) {
        return models::remove_weights(entry.mlx_path);
    }
    const std::filesystem::path file{entry.gguf_path};
    const std::filesystem::path dir = file.parent_path();
    std::string error;
    if (models::is_weight_id(dir.filename().string()) &&
        dir.parent_path().filename() == models::kGgufFormat) {
        error = models::remove_weights(dir);
    } else {
        std::error_code code;
        std::filesystem::remove(file, code);
        if (code) {
            error = code.message();
        }
    }
    if (error.empty() && !entry.fused_path.empty()) {
        error = models::remove_weights(entry.fused_path);
    }
    return error;
}

/// What a promotion holds while it runs (57g): its backend's promotion lock,
/// and the config and the checks as they stand under it.
struct PromotionHold {
    training::PromotionLock lock;
    harness::Config config;
    PromoteChecks checks;
};

/// One promotion per backend (57g), for `promote_run` and
/// `promote_adapter_run` alike: the backend's lock taken before its ledger is
/// read -- waiting, with a notice, for a promotion already running into it --
/// and then, under it, the config read again and the checks made again, since
/// the promotion waited for may have created the entry or repointed it.
/// nullopt with `outcome` refused or cancelled when it cannot be held.
[[nodiscard]] std::optional<PromotionHold> hold_promotion(
    const harness::Config& given, const std::filesystem::path& config_path,
    const training::TrainingStore& store, const training::RunManifest& manifest,
    const PromoteRequest& request, const training::MessageSink& on_message,
    const harness::CancellationToken& cancellation, PromoteOutcome& outcome) {
    const PromoteChecks first = precheck_promotion(given, manifest, request);
    if (!first.error.empty()) {
        outcome.refused = true;
        outcome.error = first.error;
        return std::nullopt;
    }
    const std::string backend = first.existing_key.empty() ? request.backend : first.existing_key;
    PromotionHold hold{.lock = training::lock_promotion(
                           store.versions_dir(), backend,
                           [&on_message, &backend]() {
                               if (on_message) {
                                   on_message("waiting for another promotion into " + backend);
                               }
                           },
                           cancellation),
                       .config = given,
                       .checks = first};
    if (hold.lock.cancelled) {
        outcome.cancelled = true;
        outcome.error = "cancelled";
        return std::nullopt;
    }
    if (!hold.lock.held()) {
        outcome.refused = true;
        outcome.error = hold.lock.error;
        return std::nullopt;
    }
    std::error_code code;
    if (config_path.empty() || !std::filesystem::exists(config_path, code)) {
        return hold;
    }
    try {
        hold.config = harness::load_config(config_path);
    } catch (const harness::ConfigError& e) {
        outcome.refused = true;
        outcome.error = std::string{"the config cannot be read: "} + e.what();
        return std::nullopt;
    }
    hold.checks = precheck_promotion(hold.config, manifest, request);
    if (!hold.checks.error.empty()) {
        outcome.refused = true;
        outcome.error = hold.checks.error;
        return std::nullopt;
    }
    return hold;
}

[[nodiscard]] PromoteOutcome promote_run(
    const harness::Config& given_config, const std::filesystem::path& config_path,
    const training::TrainingStore& store, const training::RunManifest& manifest,
    training::Trainer& trainer, const training::Converter& convert, const PromoteRequest& request,
    const training::MessageSink& on_message, const harness::CancellationToken& cancellation) {
    PromoteOutcome outcome;
    const std::optional<PromotionHold> hold = hold_promotion(
        given_config, config_path, store, manifest, request, on_message, cancellation, outcome);
    if (!hold.has_value()) {
        return outcome;
    }
    const harness::Config& config = hold->config;
    const PromoteChecks& checks = hold->checks;
    std::string ledger_error;
    training::VersionLedger ledger =
        training::load_ledger(store.versions_dir(), request.backend, ledger_error)
            .value_or(training::VersionLedger{.backend = request.backend});
    if (!ledger_error.empty()) {
        outcome.refused = true;
        outcome.error = "the version ledger is unreadable: " + ledger_error;
        return outcome;
    }
    ledger.backend = checks.existing_key.empty() ? request.backend : checks.existing_key;
    if (const std::string conflict = training::target_conflict(ledger, checks.target);
        !conflict.empty()) {
        outcome.refused = true;
        outcome.error = conflict;
        return outcome;
    }
    // 57i: a merged version replaces the base under every adapter the entry
    // applies -- those added by hand with `config set-backend --adapters`
    // too, beyond the ledger `target_conflict` reads -- each pinned to the
    // weights it replaces. Refused here, under the lock and before anything
    // is fused or stored, as 55e refuses a moved model_path; no re-pin fits a
    // fine-tune merged over their base. A ledger holding adapter versions
    // has already been refused above in its own words.
    if (const harness::BackendConfig* entry =
            checks.existing_key.empty() ? nullptr : config.find_backend(checks.existing_key);
        entry != nullptr) {
        if (std::string refused = base_replaced_under_adapters(
                checks.existing_key, *entry, "a merged version would replace that base under them",
                "promote under a new name");
            !refused.empty()) {
            outcome.refused = true;
            outcome.error = std::move(refused);
            return outcome;
        }
    }
    const bool mlx = checks.target == training::PromoteTarget::Mlx;
    outcome.target = checks.target;
    if (ledger.active_version > 0) {
        outcome.previous = ledger.active_version;
    }
    outcome.backend_key = ledger.backend;
    outcome.updated = !checks.existing_key.empty();
    // Built in a staging directory beside the base model's GGUFs -- or, for
    // an MLX target, fused straight into one beside its MLX models (27c) --
    // and committed into the model store under the weights' own id once
    // verified: a later promotion can never overwrite an earlier one's.
    const models::StoreRoots roots = promotion_roots(config);
    const std::string model = base_model_name(roots, store, manifest);
    const std::filesystem::path staging =
        mlx ? models::incoming_path(roots, models::kMlxFormat, model)
            : models::make_incoming_dir(roots, models::kGgufFormat, model);
    const training::PromotePlan plan =
        training::plan_promotion(ledger, store.run_dir(manifest.run_id), staging, ledger.backend,
                                 request.quantize, request.keep_fused, checks.target);
    outcome.version = plan.version;
    if (on_message) {
        on_message("run " + manifest.run_id + " -> " + ledger.backend + " v" +
                   std::to_string(plan.version) + (mlx ? " (mlx)" : ""));
    }
    const training::ArtifactsResult built = training::build_promotion_artifacts(
        manifest, plan, trainer, convert, mlx ? mlx_verifier() : header_verifier(),
        in_process_quantizer(), on_message, cancellation);
    std::error_code code;
    if (built.cancelled) {
        (void)models::remove_weights(staging);
        outcome.cancelled = true;
        outcome.error = "cancelled";
        return outcome;
    }
    if (!built.ok) {
        (void)models::remove_weights(staging);
        outcome.error = built.error + " -- the config and the version ledger are unchanged";
        return outcome;
    }

    // Into the store under the weights' own id, with the record every stored
    // set has; `stored_dir` is what to remove should the config refuse it.
    std::filesystem::path stored_dir;
    bool already_stored = false;
    if (mlx) {
        models::Snapshot record;
        record.ref = ledger.backend + " v" + std::to_string(plan.version);
        record.source = "train";
        record.transform = "promote run " + manifest.run_id;
        const models::StoredDirectory stored = models::commit_mlx(roots, model, staging, record);
        if (!stored.error.empty()) {
            (void)models::remove_weights(staging);
            outcome.error = stored.error + " -- the config and the version ledger are unchanged";
            return outcome;
        }
        outcome.weights_path = stored.dir.string();
        stored_dir = stored.dir;
        already_stored = stored.existed;
    } else {
        models::Sidecar record;
        record.ref = ledger.backend + " v" + std::to_string(plan.version);
        record.source = "train";
        record.transform = "promote";
        record.transform_note = "run " + manifest.run_id +
                                (plan.quantize_type.empty() ? "" : ", " + plan.quantize_type);
        record.verification.header_checked = true;
        record.verification.header_parsed = true;
        const models::StoredFile stored =
            models::commit_gguf(roots, model, staging, plan.gguf_path, record);
        if (!stored.error.empty()) {
            (void)models::remove_weights(staging);
            outcome.error = stored.error + " -- the config and the version ledger are unchanged";
            return outcome;
        }
        outcome.weights_path = stored.file.string();
        stored_dir = stored.file.parent_path();
        already_stored = stored.existed;
    }
    // Removes what this promotion stored, should the config refuse it.
    const auto unstore = [&stored_dir, already_stored] {
        if (!already_stored) {
            (void)models::remove_weights(stored_dir);
        }
    };
    const std::string what = mlx ? "the MLX model" : "the GGUF";

    // The artifact exists and reads whole: now, and only now, the config --
    // through the one editor, the entry's type the target's (27c).
    try {
        if (outcome.updated) {
            harness::edit_config_file(config_path, [&](std::string_view content) {
                return harness::set_backend_model_path(content, ledger.backend,
                                                       outcome.weights_path);
            });
        } else {
            harness::BackendConfig entry;
            entry.type = backend_type_for(checks.target);
            entry.model_path = outcome.weights_path;
            harness::edit_config_file(config_path, [&](std::string_view content) {
                return harness::append_backend(content, ledger.backend, entry, false);
            });
        }
    } catch (const harness::ConfigEditError& e) {
        unstore();
        outcome.error = std::string{"registering the backend: "} + e.what() + " -- " + what +
                        " was removed and the ledger is unchanged";
        return outcome;
    } catch (const harness::ConfigError& e) {
        unstore();
        outcome.error = std::string{"registering the backend: "} + e.what() + " -- " + what +
                        " was removed and the ledger is unchanged";
        return outcome;
    }

    training::VersionEntry entry =
        training::promotion_entry(manifest, plan, training::rfc3339_now());
    if (mlx) {
        entry.mlx_path = outcome.weights_path;
    } else {
        entry.gguf_path = outcome.weights_path;
    }
    if (plan.keep_fused && !mlx) {
        // The fine-tuned weights themselves, kept: into the store beside the
        // base model's own SafeTensors, under their own id.
        entry.fused_path = keep_fused_weights(roots, model, plan.fused_dir, manifest.run_id);
    }
    outcome.pruned =
        training::record_promotion(ledger, std::move(entry), config.training.retain_versions,
                                   training::rfc3339_now(), remove_promoted);
    if (const std::string failure = training::save_ledger(store.versions_dir(), ledger);
        !failure.empty()) {
        outcome.error = "the backend is registered, but the ledger could not be saved: " + failure;
        return outcome;
    }
    outcome.ok = true;
    return outcome;
}

/// Two spellings of one path: an adapter's as the config holds it (`~` and
/// `${VAR}` expanded on read) and a version's as the ledger records it.
[[nodiscard]] bool same_path(const std::string& a, const std::string& b) {
    return std::filesystem::path{a}.lexically_normal() ==
           std::filesystem::path{b}.lexically_normal();
}

/// The entry's adapters with `adapter` in place of `replaced` (53b): the
/// version a promote or a rollback moves from, at its scale and in its place
/// -- or, when the entry lists no such adapter, `adapter` after the rest.
/// Every adapter the ledger did not put there stays as it is.
[[nodiscard]] std::vector<harness::AdapterConfig> with_version_adapter(
    std::vector<harness::AdapterConfig> adapters, const std::string& replaced,
    harness::AdapterConfig adapter) {
    const auto held = std::ranges::find_if(adapters, [&](const harness::AdapterConfig& item) {
        return !replaced.empty() && same_path(item.path, replaced);
    });
    if (held != adapters.end()) {
        adapter.scale = held->scale;
        *held = std::move(adapter);
    } else {
        adapters.push_back(std::move(adapter));
    }
    return adapters;
}

/// Why rolling `key` back to adapter version `target` would leave its pin
/// stale (55e), or empty when it would not: the version's adapter asked its
/// file facts, then the pin its ledger recorded against the weights the entry
/// runs now -- the check promote makes as it pins (53a), read once per change
/// of those weights and remembered. A re-pull, a requantize or a model_path
/// move since the version was registered is refused here, by name, never left
/// for the next load to find. The door, where the version's run is still
/// there to promote from, promotes it again over today's weights.
[[nodiscard]] std::string rollback_pin_refusal(const std::string& key,
                                               const harness::BackendConfig& entry,
                                               const training::VersionEntry& target,
                                               const training::TrainingStore& store) {
    const std::string version = "v" + std::to_string(target.version);
    const bool mlx = entry.type == harness::BackendType::Mlx;
    if (entry.model_path.empty()) {
        return "backend '" + key + "' names no model_path, the weights " + version +
               "'s adapter applies over -- nothing was repointed";
    }
    const std::filesystem::path base{harness::expand_env_and_home(entry.model_path)};
    const backends::AdapterCheck check{.backend = key,
                                       .base = base,
                                       .directories = mlx,
                                       .hashing = {.memo = harness::weight_hash_cache_path()}};
    const harness::AdapterConfig adapter{.path = target.adapter_path,
                                         .base_sha256 = target.base_sha256};
    if (backends::adapter_files(adapter, check) == backends::AdapterFiles::WrongKind) {
        return version + "'s adapter " + target.adapter_path + " is not what '" + key +
               "' applies (" + backends::adapter_kind_gap(adapter, check) +
               ") -- nothing was repointed";
    }
    std::string again;
    std::string error;
    if (training::valid_run_id(target.run_id) &&
        training::read_manifest(store.run_dir(target.run_id), error).has_value()) {
        again = "; promote its run again over these weights: " +
                harness::render(
                    {.verbs = {"train", "promote"},
                     .parts = {harness::operand(target.run_id), harness::option("--as", key),
                               harness::option("--adapter")}});
    }
    if (target.base_sha256.empty()) {
        return version + "'s adapter " + target.adapter_path +
               " was recorded with no pin to the weights it applies over, so it cannot be "
               "checked against " +
               base.string() + " -- nothing was repointed" + again;
    }
    const std::string now = backends::weights_sha256(base, check.hashing);
    if (now.empty()) {
        return "the base weights at " + base.string() + " could not be read to check " + version +
               "'s pin against -- nothing was repointed";
    }
    if (now != target.base_sha256) {
        return version + "'s adapter " + target.adapter_path +
               " was pinned to other base weights (sha256 " + target.base_sha256.substr(0, 12) +
               ") than " + base.string() + " holds now (" + now.substr(0, 12) +
               ") -- an adapter applies only over the weights it was trained on, so nothing was "
               "repointed: point model_path back at the weights it was pinned to" +
               again;
    }
    return {};
}

/// Why an mlx entry cannot take `adapters` (53b): mlx-lm loads one adapter
/// directory, so another already there is said, with the way to take it off.
[[nodiscard]] std::string one_mlx_adapter(const std::string& key,
                                          const harness::BackendConfig& entry,
                                          const std::vector<harness::AdapterConfig>& adapters,
                                          const std::string& version_path) {
    if (entry.type != harness::BackendType::Mlx || adapters.size() <= 1) {
        return {};
    }
    for (const harness::AdapterConfig& adapter : adapters) {
        if (!same_path(adapter.path, version_path)) {
            // Renamed first where the editors refuse the name (CLI-M50).
            const std::vector<harness::SuggestedCommand> door =
                harness::set_backend_door(key, {harness::option("--adapters", "")});
            return "'" + key + "' is an mlx entry, which applies one adapter, and it already " +
                   "applies " + adapter.path + " -- " +
                   harness::backend_door_with("take it off", door) + ", then promote again" +
                   (harness::renames_first(door) ? " into " + std::string{harness::kNewBackendName}
                                                 : std::string{});
        }
    }
    return {};
}

/// The adapter promote (53b), beside `promote_run`: the same gate, refusals
/// and ledger, the fuse skipped. The run's adapter becomes a small version
/// under `training/versions/` -- a GGUF LoRA converted by the vendored
/// script, or the mlx-lm directory copied as it is -- pinned to the base the
/// entry runs, and registered on its `adapters:` through the one editor in
/// place of the active version's. The entry's `model_path`, and the base it
/// names, are never touched. A failure at any step leaves the config and the
/// ledger as they were. Onto a quantized base (53c) the gate runs between
/// the pin and the config, `score` scoring the candidate there with every
/// adapter the entry will apply: a candidate under the gate's floor is
/// removed, never registered.
[[nodiscard]] PromoteOutcome promote_adapter_run(
    const harness::Config& given_config, const std::filesystem::path& config_path,
    const training::TrainingStore& store, const training::RunManifest& manifest,
    const training::AdapterConverter& convert, const PromoteRequest& request,
    const ServingScorer& score, const training::MessageSink& on_message,
    const harness::CancellationToken& cancellation) {
    PromoteOutcome outcome;
    const auto refuse = [&outcome](std::string error) {
        outcome.refused = true;
        outcome.error = std::move(error);
        return outcome;
    };
    const std::optional<PromotionHold> hold = hold_promotion(
        given_config, config_path, store, manifest, request, on_message, cancellation, outcome);
    if (!hold.has_value()) {
        return outcome;
    }
    const harness::Config& config = hold->config;
    const PromoteChecks& checks = hold->checks;
    std::string ledger_error;
    training::VersionLedger ledger =
        training::load_ledger(store.versions_dir(), request.backend, ledger_error)
            .value_or(training::VersionLedger{.backend = request.backend});
    if (!ledger_error.empty()) {
        return refuse("the version ledger is unreadable: " + ledger_error);
    }
    ledger.backend = checks.existing_key;
    if (const std::string conflict =
            training::target_conflict(ledger, checks.target, training::PromoteMode::Adapter);
        !conflict.empty()) {
        return refuse(conflict);
    }
    const harness::BackendConfig& entry = *config.find_backend(checks.existing_key);
    const training::VersionEntry* active = ledger.active();
    const std::string replaced = active != nullptr ? active->adapter_path : std::string{};
    const training::PromotePlan plan = training::plan_adapter_promotion(
        ledger, store.versions_dir(), ledger.backend, checks.target);
    if (const std::string refusal = one_mlx_adapter(
            ledger.backend, entry,
            with_version_adapter(entry.adapters, replaced,
                                 harness::AdapterConfig{.path = plan.adapter_path.string()}),
            plan.adapter_path.string());
        !refusal.empty()) {
        return refuse(refusal);
    }
    const bool mlx = checks.target == training::PromoteTarget::Mlx;
    outcome.target = checks.target;
    if (ledger.active_version > 0) {
        outcome.previous = ledger.active_version;
    }
    outcome.backend_key = ledger.backend;
    outcome.updated = true;
    outcome.version = plan.version;
    outcome.base_path = harness::expand_env_and_home(entry.model_path);
    if (on_message) {
        on_message("run " + manifest.run_id + " -> " + ledger.backend + " v" +
                   std::to_string(plan.version) + " (adapter" + (mlx ? ", mlx)" : ")"));
    }
    const training::ArtifactsResult built = training::build_adapter_artifacts(
        manifest, plan, convert, mlx ? mlx_adapter_verifier() : header_verifier(), on_message,
        cancellation);
    if (built.cancelled) {
        outcome.cancelled = true;
        outcome.error = "cancelled";
        return outcome;
    }
    if (!built.ok) {
        outcome.error = built.error + " -- the config and the version ledger are unchanged";
        return outcome;
    }
    outcome.bytes = built.bytes;
    outcome.weights_path = plan.adapter_path.string();
    std::error_code code;
    const auto unstore = [&plan, &code] { std::filesystem::remove_all(plan.adapter_path, code); };

    // Pinned to the weights the entry runs now (53a's unit), the hash read
    // once per change of them and remembered.
    if (on_message) {
        on_message("pinning the adapter to the base it applies over: " + outcome.base_path);
    }
    std::vector<harness::AdapterConfig> fresh{harness::AdapterConfig{.path = outcome.weights_path}};
    if (const std::string refused =
            backends::pin_adapters(fresh, {.backend = ledger.backend,
                                           .base = std::filesystem::path{outcome.base_path},
                                           .directories = mlx,
                                           .hashing = {.memo = harness::weight_hash_cache_path()}});
        !refused.empty()) {
        unstore();
        outcome.error = refused +
                        " -- the adapter was removed, and the config and the version "
                        "ledger are unchanged";
        return outcome;
    }
    outcome.base_sha256 = fresh.front().base_sha256;
    const std::vector<harness::AdapterConfig> adapters =
        with_version_adapter(entry.adapters, replaced, fresh.front());

    // 53c: on a quantized base the gate scores the candidate where it will
    // serve -- built and pinned, the config not yet touched -- and a
    // candidate under its floor goes no further.
    std::optional<training::ServingGate> gated;
    if (checks.on_serving_base && score) {
        training::ServingGate gate = score(adapters);
        if (gate.cancelled) {
            unstore();
            outcome.cancelled = true;
            outcome.error = "cancelled";
            return outcome;
        }
        if (!gate.verdict.ok) {
            unstore();
            outcome.refused = true;
            outcome.error = gate.verdict.error +
                            " -- the adapter was removed, and the config and the version ledger "
                            "are unchanged";
            return outcome;
        }
        if (gate.results.has_value()) {
            // A gate that let it through unscored said so at the precheck.
            outcome.warning = gate.verdict.warning;
            outcome.scored = gate.results;
        }
        gated = std::move(gate);
    }

    // The adapter exists, reads whole and is pinned: now, and only now, the
    // config -- the entry's `adapters:` through the one editor.
    try {
        harness::edit_config_file(config_path, [&](std::string_view content) {
            return harness::set_backend_adapters(content, ledger.backend, adapters);
        });
    } catch (const harness::ConfigEditError& e) {
        unstore();
        outcome.error = std::string{"registering the adapter: "} + e.what() +
                        " -- the adapter was removed and the ledger is unchanged";
        return outcome;
    } catch (const harness::ConfigError& e) {
        unstore();
        outcome.error = std::string{"registering the adapter: "} + e.what() +
                        " -- the adapter was removed and the ledger is unchanged";
        return outcome;
    }

    training::VersionEntry version =
        training::promotion_entry(manifest, plan, training::rfc3339_now());
    version.base_sha256 = outcome.base_sha256;
    if (gated.has_value()) {
        training::record_serving_gate(version, *gated, checks.serving.base);
    }
    outcome.pruned =
        training::record_promotion(ledger, std::move(version), config.training.retain_versions,
                                   training::rfc3339_now(), remove_promoted);
    if (const std::string failure = training::save_ledger(store.versions_dir(), ledger);
        !failure.empty()) {
        outcome.error = "the adapter is registered, but the ledger could not be saved: " + failure;
        return outcome;
    }
    outcome.ok = true;
    return outcome;
}

/// One prompt answered by an entry's own runtime (53c) -- llama.cpp or
/// mlx-lm, with the adapters it will serve with -- greedy and at the
/// trainer's own answer budget, as the candidate is asked where its trainer
/// ran it, and a side request no conversation's cache keeps.
class ServedCandidate final : public training::CandidateRunner {
public:
    explicit ServedCandidate(std::shared_ptr<harness::LLMProvider> provider)
        : provider_{std::move(provider)} {}

    [[nodiscard]] training::CandidateReply run(
        std::string_view prompt, const harness::CancellationToken& cancellation) override {
        training::CandidateReply reply;
        harness::ChatRequest request;
        request.messages.push_back(harness::ChatMessage::user(std::string{prompt}));
        request.temperature = 0.0;
        request.max_tokens = training::kCandidateMaxTokens;
        request.transient.side_request = true;
        try {
            reply.text = provider_->chat(request, cancellation).message.content.plain_text();
            reply.ok = true;
        } catch (const std::exception& e) {
            reply.error = e.what();
        }
        return reply;
    }

private:
    std::shared_ptr<harness::LLMProvider> provider_;
};

/// The gate's inference on the serving base (53c), handed to `training/`
/// whole: the mock's for a mock run, as its converter is -- its candidate
/// over the base's path, scripted by the run's adapter, so the chain runs on
/// the real binary with nothing installed -- else the entry itself, built as
/// it runs with `adapters` on it (none for the judge's baseline): the
/// quantized weights, the runtime and the adapters that will answer once the
/// version is registered.
[[nodiscard]] training::ServingRunnerFactory serving_runners(
    const harness::Config& config, const std::filesystem::path& config_path,
    const training::ServingBase& base, const training::RunManifest& manifest,
    std::string_view trainer_name, std::vector<harness::AdapterConfig> adapters) {
    if (trainer_name == "mock") {
        return [weights = base.weights, adapter = std::filesystem::path{manifest.adapter_dir}](
                   bool tuned, std::string&) -> std::unique_ptr<training::CandidateRunner> {
            training::MockTrainer mock;
            return mock.candidate_runner(weights, tuned ? adapter : std::filesystem::path{});
        };
    }
    return [&config, config_path, key = base.backend, adapters = std::move(adapters)](
               bool tuned, std::string& error) -> std::unique_ptr<training::CandidateRunner> {
        harness::BackendConfig served = harness::backend_as_run(config, key);
        served.adapters = tuned ? adapters : std::vector<harness::AdapterConfig>{};
        backends::BuildOptions options;
        options.config_path = config_path;
        std::shared_ptr<harness::LLMProvider> provider =
            backends::make_provider(key, served, error, options);
        if (provider == nullptr) {
            return nullptr;
        }
        return std::make_unique<ServedCandidate>(std::move(provider));
    };
}

/// One protocol step answered by an entry's own provider (61b): the step's
/// messages and offered definitions sent as the loop sends them, greedy, at
/// the trainer's answer budget, a side request -- and the reply as the
/// provider parsed it, calls and all, so the checks read the call the
/// provider actually parsed. No tool is run.
///
/// A base model (APG-42) is offered no tool, as a session offers it none: it
/// has no format to call one in, and nothing is put in its way to score.
class ServedStepRunner final : public training::ProtocolRunner {
public:
    explicit ServedStepRunner(std::shared_ptr<harness::LLMProvider> provider,
                              bool offer_tools = true)
        : provider_{std::move(provider)}, offer_tools_{offer_tools} {}

    [[nodiscard]] training::ProtocolReply run(
        const training::ProtocolStep& step,
        const harness::CancellationToken& cancellation) override {
        training::ProtocolReply reply;
        training::StepRequest built = training::step_request(step);
        harness::ChatRequest request;
        request.messages = std::move(built.messages);
        if (offer_tools_) {
            request.tools = std::move(built.tools);
        }
        request.temperature = 0.0;
        request.max_tokens = training::kCandidateMaxTokens;
        request.transient.side_request = true;
        try {
            reply.message = provider_->chat(request, cancellation).message;
            reply.ok = true;
        } catch (const std::exception& e) {
            reply.error = e.what();
        }
        return reply;
    }

private:
    std::shared_ptr<harness::LLMProvider> provider_;
    bool offer_tools_ = true;
};

/// The one line `train eval --backend` says before a base model's first step
/// (APG-42): what it is, in APG-28's one wording -- its instruction-tuned
/// release's candidates named from the store's layout -- and how it is
/// scored. It runs, never refused: its score is a reference line. Said when
/// `ModelBehavior::base_model` is, a fact read from the files, so a
/// llama.cpp file and an MLX directory say the same.
[[nodiscard]] std::string base_model_eval_line(std::string_view key,
                                               const harness::BackendConfig& entry) {
    const std::filesystem::path model{harness::expand_env_and_home(entry.model_path)};
    return "[eval] '" + std::string{key} + "' is " +
           harness::base_model_words(models::stored_repo(model)) +
           "; it is scored all the same, as a reference line, with no tools offered";
}

/// Whether an entry may score the person's held-out sessions (61b): a local
/// backend -- llamacpp, mlx, mock. A cloud backend scores the bundled suite
/// alone; a vendor CLI scores nothing.
[[nodiscard]] bool scores_held_out(harness::BackendType type) noexcept {
    return type == harness::BackendType::LlamaCpp || type == harness::BackendType::Mlx ||
           type == harness::BackendType::Mock;
}

/// Where a run's candidate is scored on a protocol suite (61b), and the
/// runners built there.
struct StepRunners {
    training::ProtocolRunnerFactory protocol{};
    training::GuardRunnerFactory guards{};
    /// Where, as a sentence names it.
    std::string where{};
    /// Why it cannot be scored, or empty.
    std::string error{};
};

/// The candidate where it will serve (61b, 53c's rule): the mock's runners
/// for a mock run; else an `mlx` target entry's own runtime, or with no such
/// target an `mlx` runtime over the student snapshot on Apple silicon, the
/// run's adapter pinned and applied -- the untuned base the same runtime with
/// none. Elsewhere refused, naming `--as <entry>`.
[[nodiscard]] StepRunners step_runners(const harness::Config& config,
                                       const std::filesystem::path& config_path,
                                       const std::filesystem::path& base,
                                       const std::filesystem::path& adapter,
                                       std::string_view trainer_name, const std::string& target) {
    StepRunners runners;
    if (trainer_name == "mock") {
        runners.where = "the mock trainer";
        runners.protocol = [base, adapter](bool tuned, std::string&) {
            const training::MockTrainer mock;
            return mock.protocol_runner(base, tuned ? adapter : std::filesystem::path{});
        };
        runners.guards = [base, adapter](
                             bool tuned,
                             std::string&) -> std::unique_ptr<training::CandidateRunner> {
            training::MockTrainer mock;
            return mock.candidate_runner(base, tuned ? adapter : std::filesystem::path{});
        };
        return runners;
    }
    harness::BackendConfig served;
    std::string key = target.empty() ? std::string{} : configured_backend_key(config, target);
    const harness::BackendConfig* entry = key.empty() ? nullptr : config.find_backend(key);
    if (entry != nullptr && entry->type == harness::BackendType::Mlx) {
        served = harness::backend_as_run(config, key);
        runners.where = "'" + key + "' (mlx)";
    } else if (training::detect_host().apple_silicon) {
        key = "protocol-eval";
        served.type = harness::BackendType::Mlx;
        served.model_path = base.string();
        runners.where = "an mlx runtime over " + base.filename().string();
    } else {
        runners.error =
            "the protocol eval scores a run where it will serve -- an mlx entry's runtime, or an "
            "mlx runtime over the student on Apple silicon; name one with --as <entry>";
        return runners;
    }
    auto build = [&config, config_path, key, served, adapter](
                     bool tuned, std::string& error) -> std::shared_ptr<harness::LLMProvider> {
        (void)config;
        harness::BackendConfig run = served;
        run.adapters.clear();
        if (tuned) {
            std::vector<harness::AdapterConfig> adapters{
                harness::AdapterConfig{.path = adapter.string()}};
            if (const std::string refused = backends::pin_adapters(
                    adapters,
                    {.backend = key,
                     .base = std::filesystem::path{harness::expand_env_and_home(run.model_path)},
                     .directories = true,
                     .hashing = {.memo = harness::weight_hash_cache_path()}});
                !refused.empty()) {
                error = refused;
                return nullptr;
            }
            run.adapters = std::move(adapters);
        }
        backends::BuildOptions options;
        options.config_path = config_path;
        return backends::make_provider(key, run, error, options);
    };
    runners.protocol = [build](bool tuned,
                               std::string& error) -> std::unique_ptr<training::ProtocolRunner> {
        std::shared_ptr<harness::LLMProvider> provider = build(tuned, error);
        if (provider == nullptr) {
            return nullptr;
        }
        return std::make_unique<ServedStepRunner>(std::move(provider));
    };
    runners.guards = [build](bool tuned,
                             std::string& error) -> std::unique_ptr<training::CandidateRunner> {
        std::shared_ptr<harness::LLMProvider> provider = build(tuned, error);
        if (provider == nullptr) {
            return nullptr;
        }
        return std::make_unique<ServedCandidate>(std::move(provider));
    };
    return runners;
}

/// The version `target` serves now, as its run's recorded protocol block
/// scored it on the same suites (61b's anchor), or nothing.
[[nodiscard]] std::optional<training::ProtocolAnchor> protocol_anchor(
    const training::TrainingStore& store, const harness::Config& config, const std::string& target,
    const std::vector<training::ProtocolSuiteInput>& suites) {
    if (target.empty()) {
        return std::nullopt;
    }
    const std::string key = configured_backend_key(config, target);
    const std::optional<training::VersionLedger> ledger =
        store.list_versions(key.empty() ? target : key);
    if (!ledger.has_value() || ledger->active() == nullptr) {
        return std::nullopt;
    }
    const training::VersionEntry& active = *ledger->active();
    std::string error;
    const std::optional<training::RunManifest> run =
        training::read_manifest(store.run_dir(active.run_id), error);
    if (!run.has_value() || !run->eval.has_value() || !run->eval->protocol.has_value()) {
        return std::nullopt;
    }
    const training::ProtocolBlock& block = *run->eval->protocol;
    std::vector<std::string> theirs;
    for (const training::ProtocolScore& score : block.suites) {
        theirs.push_back(score.suite);
    }
    std::vector<std::string> ours;
    for (const training::ProtocolSuiteInput& suite : suites) {
        ours.push_back(suite.label);
    }
    std::ranges::sort(theirs);
    std::ranges::sort(ours);
    if (theirs != ours) {
        return std::nullopt;
    }
    return training::ProtocolAnchor{
        .label = ledger->backend + " v" + std::to_string(active.version),
        .share = training::combined(block.suites).share(),
        .guards = block.guards};
}

/// `train eval --backend <entry>` (61b): a registered model scored with no
/// run -- a protocol suite through the entry's own provider, or a text
/// suite's items through it -- measured and printed, never gated, recorded
/// nowhere. A vendor CLI is refused: it runs its own loop, not Apogee's. A
/// cloud backend scores the bundled suite alone, as the frontier reference
/// line; the person's held-out sessions are never sent to it. A base model
/// runs too, offered no tool, with one line before its first step saying
/// what it is and that its score is a reference line (APG-42).
void eval_registered_backend(const harness::Config& config,
                             const std::filesystem::path& config_path, const std::string& name,
                             const std::string& suite_name) {
    const std::string key = configured_backend_key(config, name);
    const harness::BackendConfig* entry = key.empty() ? nullptr : config.find_backend(key);
    if (entry == nullptr) {
        fail_user("no backend named '" + name + "' -- '" + harness::printed_program() +
                  " models list' shows them");
    }
    const std::string type{harness::to_string(entry->type)};
    if (harness::is_vendor_cli(entry->type)) {
        fail_user("'" + key + "' is a " + type +
                  " backend -- a vendor CLI runs its own loop, not Apogee's, so nothing here "
                  "can score it");
    }
    const SuiteResolution suite = resolve_suite(harness::training_dir(), suite_name);
    if (!suite.error.empty()) {
        fail_user(suite.error);
    }
    const bool local = scores_held_out(entry->type);
    if (suite.protocol && !suite.bundled && !local) {
        fail_user("'" + key + "' is a " + type + " backend: a cloud backend scores " +
                  std::string{training::kBundledProtocolSuite} +
                  " alone, and the held-out suite '" + suite.label +
                  "' was not sent -- held-out sessions are scored on local backends "
                  "only (llamacpp, mlx, mock)");
    }
    std::string error;
    backends::BuildOptions options;
    options.config_path = config_path;
    const std::shared_ptr<harness::LLMProvider> provider =
        backends::make_provider(key, harness::backend_as_run(config, key), error, options);
    if (provider == nullptr) {
        fail_user("'" + key + "' could not be built: " + error);
    }
    const InterruptScope interrupt;
    const bool tty = platform::is_terminal(platform::StandardStream::Err);
    // Asked the way every surface asks (the capability probe, through a
    // harness holding this one provider): a fact from the model's files.
    harness::Harness probe{config};
    probe.register_provider(key, provider);
    probe.use_default_router();
    const bool base = is_base_model(probe, key);
    const std::string base_line = base ? base_model_eval_line(key, *entry) + "\n" : "";
    if (!suite.protocol) {
        ServedCandidate candidate{provider};
        training::EvalOptions eval_options;
        eval_options.cancellation = InterruptScope::token();
        std::cerr << "[eval] " << key << " (" << type << "), suite " << suite.label << " ("
                  << suite.items.size() << " item(s)); no judge: unmatched items skip\n"
                  << base_line;
        const training::EvalRun result = training::run_eval(suite.items, candidate, eval_options);
        if (result.cancelled) {
            throw CLI::RuntimeError(kCancelled);
        }
        if (!result.ok) {
            std::cerr << "apogee train: eval failed: " << result.error << "\n";
            throw CLI::RuntimeError(kBackendError);
        }
        std::cout << "eval of " << key << " on " << suite.label << ": "
                  << percent(result.results.score) << " (" << result.results.num_passed << "/"
                  << result.results.total << ")";
        if (result.results.num_skipped > 0) {
            std::cout << "; " << result.results.num_skipped
                      << " item(s) with no `expected` skipped and auto-passed";
        }
        std::cout << " -- measured, not gated: no run is recorded\n";
        return;
    }
    ServedStepRunner runner{provider, !base};
    training::ProtocolEvalOptions eval_options;
    eval_options.cancellation = InterruptScope::token();
    eval_options.on_progress = [tty](int done, int total) {
        if (tty) {
            std::cerr << "\r[eval] " << done << "/" << total << " step(s)" << std::flush;
        }
    };
    std::cerr << "[eval] " << key << " (" << type << "), protocol suite " << suite.label << " ("
              << suite.steps.size() << " step(s)), greedy, one answer per step\n"
              << base_line;
    const training::ProtocolRun result = training::run_protocol_eval(
        {training::ProtocolSuiteInput{
            .label = suite.label, .bundled = suite.bundled, .steps = suite.steps}},
        runner, eval_options);
    if (tty) {
        std::cerr << "\n";
    }
    if (result.cancelled) {
        throw CLI::RuntimeError(kCancelled);
    }
    if (!result.ok) {
        std::cerr << "apogee train: eval failed: " << result.error << "\n";
        throw CLI::RuntimeError(kBackendError);
    }
    training::ProtocolBlock block;
    block.suites = result.scores;
    std::cout << "protocol eval of " << key << " on " << suite.label << "\n";
    for (const std::string& line : training::protocol_report(block)) {
        std::cout << line << "\n";
    }
    if (!local) {
        std::cout << "  a cloud backend: scored as the frontier reference line; no held-out "
                     "suite is sent to it\n";
    }
    std::cout << "measured, not gated: no run is recorded\n";
}

/// `train eval <run> --suite <protocol suite>` (61b): the candidate and the
/// untuned base scored where the candidate will serve, the protocol gate
/// over the scores, and the verdict recorded as the run's eval -- the
/// `passed` promotion reads.
void eval_run_protocol(const harness::Config& config, const std::filesystem::path& config_path,
                       const training::TrainingStore& store, training::RunManifest& manifest,
                       const SuiteResolution& suite, const std::string& trainer_name,
                       const std::string& target, const std::string& suite_name) {
    const StepRunners runners = step_runners(config, config_path, manifest.base_model,
                                             manifest.adapter_dir, trainer_name, target);
    if (!runners.error.empty()) {
        fail_user(runners.error);
    }
    training::ProtocolGateRequest request;
    request.suites.push_back(training::ProtocolSuiteInput{
        .label = suite.label, .bundled = suite.bundled, .steps = suite.steps});
    request.runners = runners.protocol;
    request.guard_runners = runners.guards;
    request.anchor = protocol_anchor(store, config, target, request.suites);
    request.on_message = [](std::string_view text) { std::cerr << text << "\n"; };
    const InterruptScope interrupt;
    request.cancellation = InterruptScope::token();
    std::cerr << "[eval] run " << manifest.run_id << ", protocol suite " << suite.label << " ("
              << suite.steps.size() << " step(s)), scored on " << runners.where
              << " against the untuned base\n";
    training::ProtocolGateRun gated = training::run_protocol_gate(request);
    if (gated.cancelled) {
        throw CLI::RuntimeError(kCancelled);
    }
    if (!gated.ok) {
        std::cerr << "apogee train: eval failed: " << gated.error << "\n";
        throw CLI::RuntimeError(kBackendError);
    }
    for (const std::string& line : training::protocol_report(gated.block)) {
        std::cout << line << "\n";
    }
    std::cout << "\n" << (gated.block.passed ? "protocol gate PASSED" : "protocol gate FAILED");
    std::cout << "\n";
    for (const std::string& reason : gated.block.reasons) {
        std::cout << "  " << reason << "\n";
    }
    manifest.eval = training::protocol_eval_results(std::move(gated.block), suite.label);
    if (const std::string failure =
            training::write_manifest(store.run_dir(manifest.run_id), manifest);
        !failure.empty()) {
        fail_user(failure);
    }
    std::cout << "  recorded in "
              << training::manifest_path(store.run_dir(manifest.run_id)).string() << "\n";
    if (manifest.eval->passed) {
        std::cout << "\nReady to promote:\n  " << promote_as_backend(manifest.run_id) << "\n";
    } else {
        std::cout << "\nRe-train or adjust the suite, then re-run:\n  "
                  << harness::render({.verbs = {"train", "eval"},
                                      .parts = {harness::operand(manifest.run_id),
                                                harness::option("--suite", suite_name),
                                                harness::option("--force")}})
                  << "\n";
    }
}

/// `items` joined with `separator`.
[[nodiscard]] std::string join(const std::vector<std::string>& items, std::string_view separator) {
    std::string out;
    for (const std::string& item : items) {
        out += (out.empty() ? std::string{} : std::string{separator}) + item;
    }
    return out;
}

/// Every split `datasets holdout` left (61b): a `<name>.protocol` suite under
/// `training/suites/` beside its `<name>-train` dataset, by name.
[[nodiscard]] std::vector<std::string> holdout_splits() {
    std::vector<std::string> out;
    std::error_code code;
    const training::DatasetStore datasets{harness::training_datasets_dir()};
    for (const auto& file :
         std::filesystem::directory_iterator(harness::training_suites_dir(), code)) {
        const std::string name = file.path().filename().string();
        const std::string tail = std::string{training::kProtocolSuiteSuffix} + ".jsonl";
        if (name.size() <= tail.size() || !name.ends_with(tail)) {
            continue;
        }
        const std::string source = name.substr(0, name.size() - tail.size());
        if (datasets.exists(source + std::string{training::kTrainPartSuffix})) {
            out.push_back(source);
        }
    }
    std::ranges::sort(out);
    return out;
}

/// What a regime that trains a dataset is gated with (61b), resolved before
/// anything is trained.
struct DatasetRegimeInputs {
    std::filesystem::path dataset{};
    std::vector<training::ProtocolSuiteInput> suites{};
    std::vector<std::string> suite_labels{};
    std::vector<training::ProtocolGuard> guards{};
    std::vector<std::string> guard_labels{};
    std::optional<training::ProtocolAnchor> anchor{};
};

[[nodiscard]] DatasetRegimeInputs dataset_regime_inputs(const harness::Config& config,
                                                        const std::filesystem::path& config_path,
                                                        const harness::RegimeSpec& spec,
                                                        const std::string& trainer_name) {
    DatasetRegimeInputs inputs;
    std::string error;
    inputs.dataset = resolve_dataset(harness::training_datasets_dir(), spec.dataset, error);
    if (inputs.dataset.empty()) {
        fail_user("dataset: " + error);
    }
    int lines = 0;
    if (const std::string shape = training::dataset_shape(inputs.dataset, lines);
        shape == "preference") {
        fail_user("dataset " + spec.dataset +
                  " is in 61a's preference shape (prompt, chosen, rejected) -- an SFT stage "
                  "trains step records; a preference trainer is a later item");
    }
    if (spec.protocol_suite.empty()) {
        fail_user("regime " + spec.name + " names no held-out suite -- pass --dataset <name>");
    }
    for (const std::string& name :
         {std::string{training::kBundledProtocolSuite}, spec.protocol_suite}) {
        const SuiteResolution suite = resolve_suite(harness::training_dir(), name);
        if (!suite.error.empty()) {
            fail_user("protocol suite " + name + ": " + suite.error);
        }
        if (!suite.protocol) {
            fail_user("'" + name + "' is not a protocol suite -- its lines are not steps");
        }
        inputs.suites.push_back(training::ProtocolSuiteInput{
            .label = suite.label, .bundled = suite.bundled, .steps = suite.steps});
        inputs.suite_labels.push_back(suite.label);
    }
    for (const std::string& name : spec.guard_suites) {
        const SuiteResolution suite = resolve_suite(harness::training_dir(), name);
        if (!suite.error.empty()) {
            fail_user("guard suite " + name + ": " + suite.error);
        }
        if (suite.protocol) {
            fail_user("guard suite '" + name +
                      "' is a protocol suite -- a guard is a text suite the tuning must not cost");
        }
        inputs.guards.push_back(
            training::ProtocolGuard{.label = suite.label, .items = suite.items});
        inputs.guard_labels.push_back(suite.label);
    }
    // Where the candidate will be scored, refused now rather than after the
    // training it would gate.
    if (const StepRunners runners =
            step_runners(config, config_path, {}, {}, trainer_name, spec.promote_as);
        !runners.error.empty()) {
        fail_user(runners.error);
    }
    return inputs;
}

/// The `apogee` regime's stage gate (61b): the candidate and the untuned
/// base on the bundled and held-out suites and the guards, the protocol
/// gate's report said, and its verdict as the stage's eval.
[[nodiscard]] training::EvalRun regime_protocol_gate(
    const harness::Config& config, const std::filesystem::path& config_path,
    const harness::RegimeSpec& spec, const DatasetRegimeInputs& inputs,
    const std::string& trainer_name, const std::filesystem::path& base,
    const std::filesystem::path& adapter, const harness::CancellationToken& cancellation) {
    training::EvalRun out;
    const StepRunners runners =
        step_runners(config, config_path, base, adapter, trainer_name, spec.promote_as);
    if (!runners.error.empty()) {
        out.error = runners.error;
        return out;
    }
    training::ProtocolGateRequest request;
    request.suites = inputs.suites;
    request.guards = inputs.guards;
    request.runners = runners.protocol;
    request.guard_runners = runners.guards;
    request.anchor = inputs.anchor;
    request.regression_threshold = spec.regression_threshold;
    request.on_message = [](std::string_view text) { std::cerr << text << "\n"; };
    request.cancellation = cancellation;
    std::cerr << "[eval] the protocol gate, scored on " << runners.where
              << " against the untuned base\n";
    training::ProtocolGateRun gated = training::run_protocol_gate(request);
    if (gated.cancelled) {
        out.cancelled = true;
        out.error = "cancelled";
        return out;
    }
    if (!gated.ok) {
        out.error = gated.error;
        return out;
    }
    std::cerr << "[gate] the protocol gate against the base:\n";
    for (const std::string& line : training::protocol_report(gated.block)) {
        std::cerr << line << "\n";
    }
    for (const std::string& reason : gated.block.reasons) {
        std::cerr << "  refused: " << reason << "\n";
    }
    out.ok = true;
    out.results =
        training::protocol_eval_results(std::move(gated.block), join(inputs.suite_labels, " + "));
    return out;
}

/// What a version is, in a document's `target` (65d): `adapter` for an
/// adapter version, else the target its weights were made for.
[[nodiscard]] std::string version_target_word(bool adapter, training::PromoteTarget target) {
    return adapter ? std::string{"adapter"} : std::string{training::to_string(target)};
}

/// `train promote --output-format json`'s document (65d): what the backend
/// runs now, the version before it, and the new version's ledger row, read
/// back from the ledger as `train versions` prints it. The adapter's
/// fields are added by `run_adapter_promote`.
[[nodiscard]] nlohmann::json promote_document(const PromoteOutcome& result, bool adapter,
                                              const std::filesystem::path& config_path,
                                              const training::TrainingStore& store) {
    const std::string target = version_target_word(adapter, result.target);
    nlohmann::json entry;  // null, should the ledger not read back
    if (const std::optional<training::VersionLedger> ledger =
            store.list_versions(result.backend_key);
        ledger.has_value() && ledger->find(result.version) != nullptr) {
        entry = training::version_entry_to_json(*ledger->find(result.version));
    }
    return nlohmann::json{
        {"object", "train.promote"},
        {"backend", result.backend_key},
        {"version", result.version},
        {"previous",
         result.previous.has_value() ? nlohmann::json(*result.previous) : nlohmann::json()},
        {"created", !result.updated},
        {"target", target},
        {"gguf_path", target == "gguf" ? nlohmann::json(result.weights_path) : nlohmann::json()},
        {"weights", result.weights_path},
        {"config", config_path.string()},
        {"entry", std::move(entry)},
        {"pruned", result.pruned.removed}};
}

/// `train promote --adapter` (53b), after the shared refusals: the converter
/// composed here -- the GGUF target's alone; an MLX one converts nothing, so
/// none need be installed -- and, onto a quantized base (53c), the gate's
/// inference there and its judge, then the adapter promote run, and its
/// report.
void run_adapter_promote(const harness::Config& config, const std::filesystem::path& config_path,
                         const training::TrainingStore& store,
                         const training::RunManifest& manifest, const PromoteRequest& request,
                         const PromoteChecks& checks, std::string_view trainer_name,
                         ReadFormat format) {
    const bool mlx = checks.target == training::PromoteTarget::Mlx;
    const training::AdapterConverter convert =
        mlx ? training::AdapterConverter{} : make_adapter_converter(config, trainer_name);
    const InterruptScope interrupt;
    const training::ServingBase& base = checks.serving.base;
    const std::string where = training::describe(base);
    std::optional<Providers> providers;
    if (checks.on_serving_base && !checks.judge_key.empty()) {
        providers.emplace(config, config_path);
    }
    const ServingScorer score = [&](const std::vector<harness::AdapterConfig>& adapters) {
        if (!training::plan_serving_gate(manifest, checks.serving).score) {
            return training::gate_on_serving_base(manifest, checks.serving, {}, {});
        }
        training::EvalOptions options;
        if (!checks.judge_key.empty()) {
            options.judge = make_judge(providers->harness, checks.judge_key);
            options.judge_backend = checks.judge_key;
        }
        const bool tty = platform::is_terminal(platform::StandardStream::Err);
        options.on_progress = [tty](int done, int total) {
            if (tty) {
                std::cerr << "\r[promote] scoring: " << done << "/" << total << " item(s)"
                          << std::flush;
            }
        };
        options.cancellation = InterruptScope::token();
        std::cerr << "[promote] scoring the candidate where it will serve: " << where
                  << ", the base '" << base.backend << "' serves -- suite " << checks.serving.suite
                  << " (" << checks.serving.items.size() << " item(s))"
                  << (checks.judge_key.empty() ? std::string{"; no judge: unmatched items skip"}
                                               : ", judge " + checks.judge_key)
                  << "\n";
        training::ServingGate gate = training::gate_on_serving_base(
            manifest, checks.serving,
            serving_runners(config, config_path, base, manifest, trainer_name, adapters),
            std::move(options));
        if (tty) {
            std::cerr << "\n";
        }
        if (gate.results.has_value()) {
            std::cerr << "[promote] scored on " << where << ": " << percent(gate.results->score)
                      << " (" << gate.results->num_passed << "/" << gate.results->total << ")"
                      << (gate.results->num_skipped > 0
                              ? "; " + std::to_string(gate.results->num_skipped) +
                                    " item(s) with no `expected` skipped and auto-passed"
                              : std::string{})
                      << "\n";
        }
        return gate;
    };
    const PromoteOutcome result = promote_adapter_run(
        config, config_path, store, manifest, convert, request, score,
        [](std::string_view text) { std::cerr << "[promote] " << text << "\n"; },
        InterruptScope::token());
    if (result.cancelled) {
        throw CLI::RuntimeError(kCancelled);
    }
    if (result.refused) {
        fail_user(result.error);
    }
    if (!result.ok) {
        std::cerr << "apogee train: promote failed: " << result.error << "\n";
        throw CLI::RuntimeError(kBackendError);
    }
    if (!result.warning.empty()) {
        std::cerr << "apogee train: warning: " << result.warning << "\n";
    }
    for (const std::string& failed : result.pruned.failed) {
        std::cerr << "apogee train: warning: could not prune " << failed << "\n";
    }
    if (format == ReadFormat::Json) {
        nlohmann::json document = promote_document(result, true, config_path, store);
        document["base"] = result.base_path;
        document["bytes"] = result.bytes;
        if (result.scored.has_value()) {
            document["scored_on"] = where;
        }
        write_document(std::cout, document);
        return;
    }
    std::cout << "updated backend " << result.backend_key << " -> v" << result.version
              << " (adapter)\n"
              << "  adapter: " << result.weights_path << " (" << human_size(result.bytes)
              << (mlx ? ", the mlx-lm directory as it is" : ", a GGUF LoRA") << ")\n"
              << "  base:    " << result.base_path << " (untouched; pinned by sha256 "
              << result.base_sha256.substr(0, 12) << ")\n"
              << "  config:  " << config_path.string() << "\n";
    if (result.scored.has_value()) {
        std::cout << "  eval:    " << percent(result.scored->score) << " ("
                  << result.scored->num_passed << "/" << result.scored->total << "), scored on "
                  << where << "\n";
    } else if (!checks.on_serving_base && manifest.eval.has_value()) {
        std::cout << "  eval:    " << percent(manifest.eval->score) << " ("
                  << manifest.eval->num_passed << "/" << manifest.eval->total << ")\n";
    }
    for (const std::string& removed : result.pruned.removed) {
        std::cout << "  pruned:  " << removed << " (retain_versions "
                  << config.training.retain_versions << ")\n";
    }
    std::cout << "\nChat with it:\n  " << chat_with(result.backend_key) << "\n";
    const std::optional<training::VersionLedger> ledger = store.list_versions(result.backend_key);
    if (ledger.has_value() && ledger->kept() > 1) {
        std::cout << "Roll back if needed:\n  " << rollback_command(result.backend_key) << "\n";
    }
}

// --- the pipeline console ---------------------------------------------------------

/// Renders a pipeline's progress: a header per stage, the training ticks as
/// the status line (a line every tenth on a pipe), every message on its
/// own line.
class PipelineConsole {
public:
    explicit PipelineConsole(std::size_t total_stages)
        : total_{total_stages},
          tty_{platform::is_terminal(platform::StandardStream::Err)},
          status_{writer_, options_for(tty_)} {}

    void operator()(const training::PipelineProgress& progress) {
        if (progress.stage_index != current_) {
            status_.clear();
            current_ = progress.stage_index;
            last_percent_ = -1;
            status_.print_line("-- stage " + std::to_string(progress.stage_index + 1) + "/" +
                               std::to_string(total_) + ": " + progress.stage_name);
        }
        if (progress.training != nullptr) {
            const training::ProgressEvent& event = *progress.training;
            switch (event.kind) {
                case training::ProgressEvent::Kind::Iteration: {
                    const std::string line = render_iteration(event);
                    if (tty_) {
                        status_.set(line);
                        break;
                    }
                    const int pct =
                        event.total_iters > 0 ? event.iteration * 100 / event.total_iters : 0;
                    if (pct / 10 != last_percent_ / 10 || event.iteration == event.total_iters) {
                        std::cerr << "[train] " << line << "\n";
                    }
                    last_percent_ = pct;
                    break;
                }
                case training::ProgressEvent::Kind::Message:
                    status_.print_line("[train] " + event.text);
                    break;
                case training::ProgressEvent::Kind::Error:
                    status_.print_line("[train] error: " + event.text);
                    break;
            }
            return;
        }
        if (!progress.message.empty()) {
            status_.print_line(progress.message);
        }
    }

    void finish() {
        status_.clear();
    }

private:
    [[nodiscard]] static StatusLine::Options options_for(bool tty) {
        StatusLine::Options options;
        options.active = tty;
        return options;
    }

    std::size_t total_;
    bool tty_;
    TerminalWriter writer_{std::cerr};
    StatusLine status_;
    int current_ = -1;
    int last_percent_ = -1;
};

/// A pipeline run's closing `document`: what `train pipeline status <id>
/// --output-format json` prints once the run has written its manifest (55h).
/// Said while the run still holds the pipeline's lock (65c), so the log's
/// last lines are the holder's -- and with `holder` null, as the read says it
/// the moment the run lets the lock go: the run is over.
void events_document(JsonReporter& events, const std::string& id, const harness::Config& config) {
    std::string unread;
    std::optional<nlohmann::json> document =
        operations::training_pipeline_document(id, config, unread);
    if (!document.has_value()) {
        return;
    }
    if (document->contains("holder")) {
        (*document)["holder"] = nullptr;
    }
    events.emit_document(*document);
}

/// The command that resumes a run (57h): bare when a resume without
/// `--pipeline` finds its spec, else with `--pipeline <spec>` and why not.
struct ResumeCommand {
    std::string command;
    std::string problem;
};

[[nodiscard]] ResumeCommand resume_command(const training::PipelineRunManifest& manifest,
                                           const harness::Config& config) {
    const training::ResumeSpec spec =
        training::find_resume_spec(manifest, config.training.pipelines);
    ResumeCommand out;
    harness::SuggestedCommand command{.verbs = {"train", "pipeline", "resume"},
                                      .parts = {harness::operand(manifest.pipeline_run_id)}};
    if (spec.ref.empty()) {
        command.parts.push_back(harness::option_placeholder("--pipeline", "<spec>"));
        out.problem = spec.problem;
    }
    out.command = harness::render(command);
    return out;
}

/// Where a resume starts, what it leaves, and the command (57h) -- the
/// status's and the summary's one block. Nothing for a complete run, a cycle
/// pass or one with no stage left.
void print_resume_hint(const training::PipelineRunManifest& manifest,
                       const harness::Config& config) {
    const std::string from = operations::resume_stage_text(manifest);
    if (from.empty()) {
        return;
    }
    const std::string kept = operations::kept_failed_text(manifest);
    const ResumeCommand resume = resume_command(manifest, config);
    std::cout << "Resume from " << from << (kept.empty() ? "" : "; " + kept) << ":\n  "
              << resume.command << "\n";
    if (!resume.problem.empty()) {
        std::cout << "  (" << resume.problem << ")\n";
    }
}

/// A cycle pass's own line in place of a resume (57h): its candidate is the
/// cycle's alone.
void print_cycle_pass_line(const training::PipelineRunManifest& manifest) {
    if (!training::is_cycle_pass(manifest.pipeline_run_id) || manifest.complete()) {
        return;
    }
    std::cout << "A cycle pass: its candidate was discarded, and no other verb resumes it -- "
                 "'" +
                     harness::printed_program() + " train cycle run' runs the next pass\n";
}

/// A run's outcome as its verb prints it -- with `config`, where its resume
/// starts (57h); a regime's pipeline, which `pipeline resume` cannot
/// continue on its own data, is printed without.
void print_pipeline_summary(const training::PipelineRunManifest& manifest,
                            const harness::Config* config) {
    std::cout << (manifest.complete() ? "pipeline complete -- "
                                      : "pipeline " + manifest.status + " -- ")
              << manifest.pipeline_run_id << "\n";
    for (const training::PipelineStageRecord& stage : manifest.stages) {
        std::string score = "-";
        if (stage.eval.has_value()) {
            score = percent(stage.cumulative_score) + " (" +
                    std::to_string(stage.eval->num_passed) + "/" +
                    std::to_string(stage.eval->total) + ")";
        }
        std::cout << "  " << pad(std::to_string(stage.index + 1) + ".", 4) << pad(stage.name, 22)
                  << pad(stage.status, 12) << score << "\n";
    }
    const std::string promotable = manifest.promote_run_id();
    if (!promotable.empty() && manifest.complete()) {
        std::cout << "\nPromote the last passing stage:\n  " << promote_as_backend(promotable)
                  << "\n";
    }
    // Where its resume starts (57h), unless another process runs it now.
    if (config != nullptr && !operations::resume_stage_text(manifest).empty() &&
        !training::pipeline_holder(harness::training_pipelines_dir() / manifest.pipeline_run_id)
             .has_value()) {
        std::cout << "\n";
        print_resume_hint(manifest, *config);
    }
}

void print_pipeline_table(const training::PipelineRunManifest& manifest,
                          const std::optional<platform::PidLock::Holder>& holder,
                          const harness::Config& config) {
    // A `running` manifest no live process holds is a run that stopped
    // without saying so (57g): a crash, a kill.
    const bool stopped = manifest.status == training::kPipelineRunning && !holder.has_value();
    std::cout << "pipeline " << manifest.pipeline_run_id << "\n"
              << "  status:  " << manifest.status
              << (stopped ? " -- stopped: no process holds it" : "") << "\n";
    if (!manifest.spec_name.empty()) {
        std::cout << "  spec:    " << manifest.spec_name << "\n";
    }
    std::cout << "  student: " << manifest.student << "\n"
              << "  base:    " << manifest.base_model << "\n"
              << "  started: " << manifest.started_at << "\n";
    if (!manifest.completed_at.empty()) {
        std::cout << "  completed: " << manifest.completed_at << "\n";
    }
    std::cout << "\n  " << pad("#", 4) << pad("STAGE", 22) << pad("STATUS", 12)
              << pad("CUMULATIVE", 16) << "RUN\n";
    for (const training::PipelineStageRecord& stage : manifest.stages) {
        std::string score = "-";
        if (stage.eval.has_value()) {
            score = percent(stage.cumulative_score) + " (" +
                    std::to_string(stage.eval->num_passed) + "/" +
                    std::to_string(stage.eval->total) + ")";
        }
        std::cout << "  " << pad(std::to_string(stage.index + 1), 4) << pad(stage.name, 22)
                  << pad(stage.status, 12) << pad(score, 16) << stage.run_id << "\n";
    }
    // A cycle pass's stages are the cycle's to judge and promote (57h): no
    // other verb is offered them.
    const bool cycle_pass = training::is_cycle_pass(manifest.pipeline_run_id);
    const std::string promotable = manifest.promote_run_id();
    if (!promotable.empty() && !cycle_pass) {
        std::cout << "\nPromote the last passing stage:\n  " << promote_as_backend(promotable)
                  << "\n";
    }
    // A live holder's run is its to finish: no resume is offered while it
    // runs (57g).
    if (holder.has_value()) {
        std::cout << "This pipeline is " << training::pipeline_holder_text(*holder)
                  << "; a resume is refused while it runs\n";
        return;
    }
    print_cycle_pass_line(manifest);
    print_resume_hint(manifest, config);
}

// --- the spec resolvers -------------------------------------------------------------

/// A pipeline by file path, else a `training.pipelines:` entry -- and, with
/// `ref`, the value a run records to find it again (57h): the file's
/// absolute path, or the entry's key.
[[nodiscard]] harness::PipelineSpec resolve_pipeline_spec(const harness::Config& config,
                                                          const std::string& value,
                                                          std::string* ref = nullptr) {
    std::error_code code;
    const std::filesystem::path path{value};
    if (std::filesystem::is_regular_file(path, code)) {
        std::ifstream in{path, std::ios::binary};
        std::ostringstream text;
        text << in.rdbuf();
        try {
            harness::PipelineSpec spec =
                harness::parse_pipeline_spec(text.str(), path.string(), path.stem().string());
            if (ref != nullptr) {
                const std::filesystem::path absolute = std::filesystem::absolute(path, code);
                *ref = (code ? path : absolute.lexically_normal()).string();
            }
            return spec;
        } catch (const harness::ConfigError& e) {
            fail_user(e.what());
        }
    }
    if (const auto named = config.training.pipelines.find(value);
        named != config.training.pipelines.end()) {
        if (ref != nullptr) {
            *ref = value;
        }
        return named->second;
    }
    if (value.find('/') != std::string::npos || value.ends_with(".yaml") ||
        value.ends_with(".yml")) {
        fail_user("no pipeline spec file at " + value);
    }
    fail_user("no pipeline '" + value +
              "': not a spec file, and not an entry under training.pipelines");
}

/// A pipeline's inputs: the student snapshot and, per stage, the dataset
/// (unless the caller overrides them) and the suite.
struct PipelineInputs {
    std::filesystem::path base_model;
    std::vector<training::ResolvedStage> stages;
};

[[nodiscard]] PipelineInputs resolve_pipeline_inputs(const harness::Config& config,
                                                     const RootContext& context,
                                                     const harness::PipelineSpec& spec,
                                                     bool datasets_needed) {
    PipelineInputs inputs;
    if (spec.student.empty()) {
        fail_user("pipeline '" + spec.name + "' names no student snapshot");
    }
    const StudentResolution student =
        resolve_student(config, harness::models_dir(),
                        snapshot_root(harness::models_dir(), context.config_path), spec.student);
    if (!student.error.empty()) {
        fail_user("pipeline '" + spec.name + "': " + student.error);
    }
    inputs.base_model = student.path;
    for (const harness::PipelineStageSpec& stage : spec.stages) {
        training::ResolvedStage resolved;
        if (datasets_needed) {
            std::string error;
            resolved.dataset =
                resolve_dataset(harness::training_datasets_dir(), stage.dataset, error);
            if (resolved.dataset.empty()) {
                fail_user("stage '" + stage.name + "': " + error);
            }
        }
        const SuiteResolution suite = resolve_suite(harness::training_dir(), stage.eval_suite);
        if (!suite.error.empty()) {
            fail_user("stage '" + stage.name + "': " + suite.error);
        }
        if (suite.protocol) {
            fail_user("stage '" + stage.name + "': '" + stage.eval_suite +
                      "' is a protocol suite -- a pipeline's cumulative gate scores text suites; "
                      "a regime over a held-out split holds its stage to the protocol gate");
        }
        resolved.suite = suite.items;
        resolved.suite_label = suite.label;
        inputs.stages.push_back(std::move(resolved));
    }
    return inputs;
}

/// A regime from `--regime <file>`, a named entry, a bare positional that
/// is a file, or nothing (ad hoc from flags).
[[nodiscard]] harness::RegimeSpec resolve_regime_spec(const harness::Config& config,
                                                      const std::string& file,
                                                      const std::string& named) {
    auto from_file = [](const std::filesystem::path& path) {
        std::ifstream in{path, std::ios::binary};
        std::ostringstream text;
        text << in.rdbuf();
        try {
            return harness::parse_regime_spec(text.str(), path.string(), path.stem().string());
        } catch (const harness::ConfigError& e) {
            fail_user(e.what());
        }
    };
    std::error_code code;
    if (!file.empty()) {
        if (!std::filesystem::is_regular_file(file, code)) {
            fail_user("no regime spec file at " + file);
        }
        return from_file(file);
    }
    if (!named.empty()) {
        // By name, nearest first (42a): a training.regimes entry, a file
        // under training/regimes/, a shipped spec.
        const training::RegimeBook book =
            training::regime_book(config, harness::training_regimes_dir());
        if (const training::RegimeEntry* entry = book.find(named); entry != nullptr) {
            return entry->spec;
        }
        if (std::filesystem::is_regular_file(named, code)) {
            return from_file(named);
        }
        // A spec of that name the book left out is the likelier story: say why.
        for (const std::string& problem : book.problems) {
            const std::string spec = (harness::training_regimes_dir() / named).string();
            if (problem.starts_with(spec + ".yaml") || problem.starts_with(spec + ".yml")) {
                fail_user("regime '" + named + "': " + problem);
            }
        }
        fail_user("no regime '" + named + "': not an entry under training.regimes, a spec under " +
                  harness::training_regimes_dir().string() + ", a shipped regime or a spec file" +
                  (book.regimes.empty() ? std::string{} : " (there are: " + book.names() + ")"));
    }
    return harness::RegimeSpec{};
}

void print_cycle_history(const training::CycleHistory& history,
                         const training::CycleLockState& lock) {
    std::cout << "cycle for backend " << (history.backend.empty() ? "-" : history.backend) << "\n"
              << "  state:             "
              << (history.halted   ? "HALTED -- " + history.halt_reason
                  : lock.running() ? std::string{"running now"}
                  : lock.stale()   ? training::stale_lock_text(lock)
                                   : std::string{"idle"})
              << "\n";
    // Halted with a dead pass's lock left: both are in the way of the next
    // run, so both are said (57g).
    if (history.halted && lock.stale()) {
        std::cout << "  lock:              " << training::stale_lock_text(lock) << "\n";
    }
    std::cout << "  runs:              " << history.total_runs << " (" << history.consecutive_fails
              << " consecutive failure(s))\n"
              << "  anchor:            "
              << (history.anchor_version > 0
                      ? "v" + std::to_string(history.anchor_version) + " (" +
                            percent(history.anchor_score) + ")"
                      : std::string{"not set -- the first passing cycle sets it"})
              << "\n";
    if (!history.sessions_until.empty()) {
        std::cout << "  sessions consumed: through " << history.sessions_until << "\n";
    }
    if (history.runs.empty()) {
        std::cout << "  no cycle runs recorded yet\n";
        return;
    }
    std::cout << "\n  " << pad("RUN AT", 21) << pad("SOURCE", 20) << pad("GATE", 9)
              << pad("SCORE", 7) << pad("PREV", 7) << pad("ANCHOR", 8) << "PROMOTED\n";
    for (const training::CycleRunRecord& run : history.runs) {
        auto score = [](double value) { return value == 0.0 ? std::string{"-"} : percent(value); };
        std::string at = run.run_at;
        if (at.size() > 19) {
            at = at.substr(0, 19);
        }
        std::cout << "  " << pad(at, 21) << pad(run.source.empty() ? "-" : run.source, 20)
                  << pad(run.gate, 9) << pad(score(run.cycle_score), 7)
                  << pad(score(run.prev_score), 7) << pad(score(run.anchor_score), 8)
                  << (run.promoted_version > 0 ? "v" + std::to_string(run.promoted_version) : "-")
                  << "\n";
        if (!run.gate_reason.empty()) {
            std::cout << "      " << run.gate_reason << "\n";
        }
        if (!run.note.empty()) {
            std::cout << "      " << run.note << "\n";
        }
    }
}

/// The trainers `train setup --trainer` installs a stack for: every name but
/// the mock, which needs none.
[[nodiscard]] std::vector<std::string_view> installable_trainers() {
    std::vector<std::string_view> out;
    for (const std::string_view name : training::trainer_names()) {
        if (name != "mock") {
            out.push_back(name);
        }
    }
    return out;
}

}  // namespace

std::string setup_with_help() {
    std::string sets;
    const std::span<const std::string_view> names = training::requirement_set_names();
    for (std::size_t i = 0; i < names.size(); ++i) {
        const training::RequirementSet set = *training::requirement_set_from_string(names[i]);
        sets += (i == 0 ? "" : (i + 1 == names.size() ? " and " : ", ")) + std::string{names[i]} +
                " (" + std::string{training::set_purpose(set)} +
                (training::set_opt_in(set) ? "; opt-in" : "") + ")";
    }
    return "Install a requirement set: " + sets +
           " -- an opt-in set is installed only by this, never by the install's bootstrap";
}

// --- the resolvers ------------------------------------------------------------------

std::string detect_trainer(std::string& reason) {
    reason.clear();
    const training::TrainerChoice choice =
        training::select_trainer("auto", training::detect_host());
    if (choice.name.empty()) {
        reason =
            "not Apple Silicon, and nvidia-smi is not on PATH -- no trainer stack fits this host";
    }
    return choice.name;
}

std::string base_model_name(const models::StoreRoots& roots, const training::TrainingStore& store,
                            const training::RunManifest& manifest) {
    std::filesystem::path base{manifest.base_model};
    if (!manifest.pipeline_run_id.empty()) {
        if (const std::optional<training::PipelineRunManifest> pipeline =
                store.get_pipeline(manifest.pipeline_run_id);
            pipeline.has_value() && !pipeline->base_model.empty()) {
            base = pipeline->base_model;
        }
    }
    const std::filesystem::path normal = base.lexically_normal();
    for (const std::filesystem::path& root : {roots.safetensors, roots.models}) {
        const std::filesystem::path relative = normal.lexically_relative(root.lexically_normal());
        if (!relative.empty() && *relative.begin() != ".." && *relative.begin() != ".") {
            return relative.begin()->string();
        }
    }
    return models::safe_model_name(normal.filename().string());
}

StudentResolution resolve_student(const harness::Config& config,
                                  const std::filesystem::path& models_dir,
                                  const std::filesystem::path& snapshot_root,
                                  std::string_view name) {
    StudentResolution resolution;
    if (const std::string key = configured_backend_key(config, name); !key.empty()) {
        std::error_code code;
        if (!std::filesystem::is_directory(std::filesystem::path{std::string{name}}, code)) {
            const harness::BackendConfig* backend = config.find_backend(key);
            resolution.error =
                "'" + std::string{name} + "' is a backend entry (" +
                std::string{backend != nullptr ? harness::to_string(backend->type) : "?"} +
                "), not a snapshot: a backend runs a GGUF, and only full-precision SafeTensors "
                "snapshots are trainable. Pull one with '" +
                harness::printed_program() +
                " models pull <owner>/<repo> --safetensors' and name it";
            return resolution;
        }
    }
    // The one way a SafeTensors set is named anywhere: a model (its newest
    // set), `<model>/safetensors/<id>`, an id, or a directory. The old flat
    // layout is refused by name, with the migration that fixes it.
    const models::StoreRoots roots{models_dir, snapshot_root};
    const SnapshotChoice choice = choose_snapshot(roots, name);
    if (!choice.error.empty()) {
        const std::filesystem::path given{std::string{name}};
        if (given.extension() == ".gguf") {
            resolution.error = training::validate_student(given);
        } else if (choice.error.find("models migrate") != std::string::npos) {
            resolution.error = choice.error;
        } else {
            resolution.error = choice.error +
                               " -- only full-precision SafeTensors weights are trainable; pull "
                               "them with '" +
                               harness::printed_program() +
                               " models pull <owner>/<repo> --safetensors'";
        }
        return resolution;
    }
    // The shape check, then the one a shape check cannot see: a snapshot
    // whose config.json an older `models pull --safetensors` replaced with a
    // download record would fail somewhere deep in the Python run instead.
    resolution.error = training::validate_student(choice.path);
    if (resolution.error.empty()) {
        resolution.error = models::damaged_snapshot_error(choice.path);
    }
    if (resolution.error.empty()) {
        std::error_code code;
        resolution.path = std::filesystem::absolute(choice.path, code);
    }
    return resolution;
}

std::filesystem::path resolve_dataset(const std::filesystem::path& datasets_dir,
                                      std::string_view name_or_path, std::string& error) {
    error.clear();
    std::error_code code;
    const std::filesystem::path given{std::string{name_or_path}};
    if (std::filesystem::is_regular_file(given, code)) {
        return std::filesystem::absolute(given, code);
    }
    // A name by the read rule (CLI-M55), so every listed dataset resolves.
    if (training::dataset_read_error(name_or_path).empty()) {
        const training::DatasetStore store{datasets_dir};
        if (store.exists(name_or_path)) {
            return store.path_for(name_or_path);
        }
    }
    error = "no dataset named '" + std::string{name_or_path} + "' and no such file -- '" +
            harness::printed_program() + " datasets list' shows the datasets";
    return {};
}

training::ServingBase serving_base(const std::string& name, const harness::BackendConfig& backend) {
    training::ServingBase base;
    base.backend = name;
    base.weights = std::filesystem::path{harness::expand_env_and_home(backend.model_path)};
    base.label = models::weights_label(base.weights);
    if (backend.model_path.empty()) {
        return base;
    }
    if (backend.type == harness::BackendType::Mlx) {
        // `config.json` alone: mlx-lm's quantization, a publisher's, or a
        // floating-point type -- "4-bit (affine, group 64)" said as "4-bit".
        const models::MlxQuantization quantization =
            models::read_mlx_config(base.weights).quantization;
        base.quantized = quantization.quantized() || !quantization.method.empty();
        if (base.quantized || !quantization.dtype.empty()) {
            base.precision = quantization.describe();
            base.precision.resize(std::min(base.precision.size(), base.precision.find(" (")));
        }
        return base;
    }
    const models::GgufInfo info = models::inspect_gguf(base.weights);
    if (info.parsed) {
        base.precision = models::file_type_name(info.file_type);
        base.quantized = info.is_quantized();
    }
    return base;
}

SuiteResolution resolve_suite(const std::filesystem::path& training_dir,
                              std::string_view name_or_path) {
    SuiteResolution resolution;
    std::error_code code;
    auto load = [&resolution](const std::filesystem::path& path, std::string label) {
        resolution.label = std::move(label);
        // 61b: a suite whose lines are steps is a protocol suite.
        if (training::looks_like_protocol_suite(path)) {
            resolution.protocol = true;
            resolution.steps = training::read_protocol_suite(path, resolution.error);
            std::ifstream in{path, std::ios::binary};
            std::ostringstream bytes;
            bytes << in.rdbuf();
            const harness::BundledSuite* shipped =
                harness::find_bundled_protocol_suite(path.stem().string());
            resolution.bundled = shipped != nullptr && shipped->text == bytes.str();
            return;
        }
        resolution.items = training::load_eval_suite(path, resolution.error);
    };
    const std::filesystem::path given{std::string{name_or_path}};
    if (std::filesystem::is_regular_file(given, code)) {
        const std::filesystem::path absolute = std::filesystem::absolute(given, code);
        load(absolute, absolute.string());
        return resolution;
    }
    const std::string name{name_or_path};
    if (training::dataset_read_error(name).empty()) {
        for (const std::filesystem::path& candidate :
             {training_dir / "suites" / (name + ".jsonl"),
              training_dir / "datasets" / (name + ".eval.jsonl")}) {
            if (std::filesystem::is_regular_file(candidate, code)) {
                load(candidate, candidate.string());
                if (resolution.protocol) {
                    // A protocol suite is named by its name: a report and a
                    // served block carry no path of the person's home.
                    resolution.label = name;
                }
                return resolution;
            }
        }
        if (const harness::BundledSuite* shipped = harness::find_bundled_protocol_suite(name);
            shipped != nullptr) {
            resolution.protocol = true;
            resolution.bundled = true;
            resolution.label = name;
            resolution.steps =
                training::parse_protocol_suite(shipped->text, name, resolution.error);
            return resolution;
        }
        if (const std::optional<std::filesystem::path> kit_path =
                training::find_kit(training_dir / "kits", name);
            kit_path.has_value()) {
            try {
                const training::Kit kit = training::load_kit(*kit_path);
                if (const std::string problem = training::validate_kit(kit); !problem.empty()) {
                    resolution.error = problem;
                    return resolution;
                }
                resolution.items = kit.eval;
                resolution.label = "kit:" + kit.name;
            } catch (const std::exception& e) {
                resolution.error = e.what();
            }
            return resolution;
        }
    }
    resolution.error = "no eval suite '" + name +
                       "': not a file, not under training/suites/, not a prepared "
                       "<name>.eval.jsonl, not a kit";
    return resolution;
}

std::string eval_glyph(const std::optional<bool>& passed, const std::optional<double>& score) {
    if (!passed.has_value()) {
        return "-";
    }
    return std::string{*passed ? "pass " : "FAIL "} + percent(score.value_or(0.0));
}

std::optional<nlohmann::json> train_versions_document(const std::string& backend,
                                                      std::string& refusal) {
    const training::TrainingStore store{harness::training_dir()};
    std::string error;
    (void)training::load_ledger(store.versions_dir(), backend, error);
    if (!backend.empty() && !error.empty()) {
        refusal = "the version ledger is unreadable: " + error;
        return std::nullopt;
    }
    std::optional<nlohmann::json> document = operations::training_versions_document(backend);
    if (!document.has_value()) {
        refusal = "no version history for backend '" + backend + "'";
    }
    return document;
}

std::string train_status_text(const RootContext& context) {
    std::ostringstream out;
    const harness::Config config = load_config_or_default(context);
    const training::TrainingStore store{harness::training_dir()};
    const std::filesystem::path cycle_dir = harness::training_cycle_dir();
    // A lock a dead pass left (57g) is said once: as the cycle's state, or
    // on its own line when the state is something else.
    const training::CycleLockState lock = training::cycle_lock_state(cycle_dir);
    bool lock_said = false;
    if (training::history_exists(cycle_dir)) {
        std::string error;
        const training::CycleHistory history =
            training::load_history(cycle_dir, config.training.cycle.backend, error);
        if (!error.empty()) {
            out << "Cycle: history unreadable -- " << error << "\n";
        } else {
            lock_said = !history.halted;
            out << "Cycle: "
                << (history.halted   ? "HALTED -- " + history.halt_reason
                    : lock.running() ? std::string{"running now"}
                    : lock.stale()   ? training::stale_lock_text(lock)
                                     : std::string{"idle"})
                << "; backend " << history.backend << "; " << history.total_runs << " run(s), "
                << history.consecutive_fails << " consecutive failure(s)"
                << (history.anchor_version > 0
                        ? "; anchor v" + std::to_string(history.anchor_version) + " (" +
                              percent(history.anchor_score) + ")"
                        : std::string{})
                << "\n";
        }
    } else if (lock.stale()) {
        // A first pass killed before it wrote any history.
        out << "Cycle: " << training::stale_lock_text(lock) << "\n";
        lock_said = true;
    } else if (config.training.cycle.configured()) {
        out << "Cycle: configured (pipeline '" << config.training.cycle.pipeline << "' -> "
            << config.training.cycle.backend
            << "), no runs yet ('" + harness::printed_program() + " train cycle run')\n";
    } else {
        out << "Cycle: not configured (training.cycle)\n";
    }
    if (lock.stale() && !lock_said) {
        out << "Cycle lock: " << training::stale_lock_text(lock) << "\n";
    }
    const std::vector<training::PipelineSummary> pipelines = store.list_pipelines();
    const std::optional<training::PipelineSummary> active = store.active_pipeline();
    if (active.has_value()) {
        out << "Pipeline: " << active->id << " RUNNING (" << active->passed << "/" << active->stages
            << " stage(s) passed)\n";
    } else if (pipelines.empty()) {
        out << "Pipeline: none yet ('" + harness::printed_program() +
                   " train pipeline run --pipeline <spec>')\n";
    } else {
        // Not the active one, so a `running` latest is a run no live process
        // holds (57g): stopped without saying so.
        const training::PipelineSummary& latest = pipelines.front();
        out << "Pipeline: none in progress; " << pipelines.size() << " run(s), latest " << latest.id
            << " "
            << (latest.status == training::kPipelineRunning ? std::string{"stopped mid-run"}
                                                            : latest.status)
            << " (" << latest.passed << "/" << latest.stages << " passed)\n";
    }
    const std::vector<training::RunSummary> runs = store.list_runs();
    int running = 0;
    for (const training::RunSummary& run : runs) {
        if (run.status == training::kStatusRunning) {
            ++running;
        }
    }
    if (runs.empty()) {
        out << "Runs: none yet ('" + harness::printed_program() +
                   " train run <snapshot> --dataset <name>')\n";
    } else {
        const std::size_t shown = std::min<std::size_t>(runs.size(), 5);
        out << "Runs: " << runs.size() << " (" << running << " running); recent " << shown << ":\n";
        for (std::size_t i = 0; i < shown; ++i) {
            const training::RunSummary& run = runs[i];
            std::ostringstream loss;
            loss << std::fixed << std::setprecision(4) << run.final_loss;
            out << "  " << pad(run.id, 20) << pad(run.trainer, 6) << pad(run.status, 11) << "loss "
                << pad(loss.str(), 9) << "eval " << eval_glyph(run.eval_passed, run.eval_score)
                << "\n";
        }
    }
    const std::vector<training::VersionLedger> ledgers = store.all_versions();
    if (ledgers.empty()) {
        out << "Versions: none promoted yet\n";
    } else {
        out << "Versions:\n";
        for (const training::VersionLedger& ledger : ledgers) {
            out << "  " << pad(ledger.backend, 20) << "active v" << ledger.active_version << "  ("
                << ledger.kept() << " kept of " << ledger.versions.size() << ")\n";
        }
    }
    return out.str();
}

std::string render_iteration(const training::ProgressEvent& event) {
    std::ostringstream out;
    out << "iter " << event.iteration;
    if (event.total_iters > 0) {
        out << "/" << event.total_iters;
    }
    out << " · loss " << std::fixed << std::setprecision(4) << event.loss;
    out << " · lr " << std::scientific << std::setprecision(2) << event.lr;
    out << " · " << std::fixed << std::setprecision(1) << event.throughput << " it/s";
    return out.str();
}

std::optional<std::string> attach_line_text(std::string_view line) {
    const nlohmann::json event = nlohmann::json::parse(line, nullptr, false);
    if (!event.is_object()) {
        return std::string{line};
    }
    const std::string type = event.value("type", std::string{});
    const auto text_of = [&event](const char* key) { return event.value(key, std::string{}); };
    if (type == "pipeline_attached") {
        const std::int64_t last = event.value("last_seq", std::int64_t{0});
        return "pipeline " + text_of("pipeline_id") + ": " + text_of("status") +
               (event.value("live", false) ? ", running now" : "") + " -- " +
               (event.value("logged", false)
                    ? std::to_string(last) + " event(s) logged"
                    : std::string{"no event log (run before its events were kept)"});
    }
    if (type == "notice" || type == "pass") {
        return text_of("text");
    }
    if (type == "stage") {
        return "-- stage " + std::to_string(event.value("index", 0)) + "/" +
               std::to_string(event.value("count", 0)) + ": " + text_of("label") + " " +
               text_of("state");
    }
    if (type == "iteration") {
        training::ProgressEvent tick;
        tick.kind = training::ProgressEvent::Kind::Iteration;
        tick.iteration = event.value("iteration", 0);
        tick.total_iters = event.value("iterations", 0);
        tick.loss = event.value("loss", 0.0);
        tick.lr = event.value("lr", 0.0);
        tick.throughput = event.value("throughput", 0.0);
        return "[train] " + render_iteration(tick);
    }
    if (type == "error") {
        return "error: " + text_of("message");
    }
    // The `job` line and the closing `document` are a driver's.
    return std::nullopt;
}

// --- setup (the datasets item) ------------------------------------------------------

namespace {

/// The sets this host can install -- the bootstrap's own table (51) -- which
/// one environment serves, so its Python is chosen against them all (M19).
[[nodiscard]] std::vector<training::RequirementSet> host_sets(const training::HostShape& host) {
    std::vector<training::RequirementSet> sets;
    for (const std::string_view name : training::requirement_set_names()) {
        const std::optional<training::RequirementSet> set =
            training::requirement_set_from_string(name);
        if (set.has_value() &&
            training::set_unfit_reason(*set, host.apple_silicon, host.nvidia_smi).empty()) {
            sets.push_back(*set);
        }
    }
    return sets;
}

/// " (Python 3.12.13)", or nothing for a version not said.
[[nodiscard]] std::string python_note(const training::PythonVersion& version) {
    return version.known() ? " (Python " + version.str() + ")" : std::string{};
}

}  // namespace

training::PythonEnv require_python_env(const harness::Config& config, std::string_view purpose) {
    training::PythonEnv env{harness::training_venv_dir()};
    if (env.exists()) {
        return env;
    }
    const bool interactive =
        platform::is_terminal(platform::StandardStream::In) && !stdin_is_piped();
    if (!interactive) {
        // Said on stderr and, when the run streams, as its `error` (M29).
        const std::string refused = "the Python environment has not been created yet. Run '" +
                                    harness::printed_program() +
                                    " train setup' first (it creates " + env.dir().string() +
                                    ", never touching the system Python)";
        std::cerr << "apogee " << purpose << ": " << refused << "\n";
        tell_job_failure(refused);
        throw CLI::RuntimeError(kUserError);
    }
    std::cerr << purpose << " needs a Python environment, which Apogee keeps under\n  "
              << env.dir().string() << "\n(never the system Python). Create it now? [y/N] "
              << std::flush;
    std::string answer;
    std::getline(std::cin, answer);
    if (answer != "y" && answer != "Y" && answer != "yes") {
        fail_user("not created. Run '" + harness::printed_program() + " train setup' when ready");
    }
    const training::PythonChoice choice =
        training::choose_base_python(config.training.python, host_sets(training::detect_host()), {},
                                     training::default_command_runner());
    if (choice.path.empty()) {
        fail_user(choice.error);
    }
    std::cerr << "creating the Python environment from " << choice.path.string()
              << python_note(choice.version) << " -- " << choice.reason << " ...\n";
    if (const std::string failure = env.create(choice.path, {}, choice.version); !failure.empty()) {
        fail_user(failure);
    }
    return env;
}

void run_train_setup(const harness::Config& config, const SetupRequest& request) {
    training::PythonEnv env{harness::training_venv_dir(), request.runner};
    std::vector<training::RequirementSet> sets = request.with;
    if (!request.trainer.empty()) {
        std::string trainer = request.trainer;
        if (trainer == "auto") {
            std::string reason;
            trainer = detect_trainer(reason);
            if (trainer.empty()) {
                std::cout << "no trainer stack selected: " << reason << "\n";
            } else {
                std::cout << "trainer stack for this host: " << trainer << "\n";
            }
        }
        if (trainer == "mlx") {
            sets.push_back(training::RequirementSet::Mlx);
        } else if (trainer == "peft") {
            sets.push_back(training::RequirementSet::Peft);
        } else if (!trainer.empty()) {
            fail_user("--trainer must be auto, mlx or peft (got '" + trainer + "')");
        }
    }

    // The Python is chosen against every set this host can install (M19):
    // one environment serves them all, and the bootstrap makes it at its
    // first set, so a choice that fit only that set would doom a later one.
    const std::vector<training::RequirementSet> host =
        host_sets(request.host.value_or(training::detect_host()));
    const auto choose = [&]() {
        const bool flag = !request.python.empty();
        training::PythonChoice choice =
            training::choose_base_python(flag ? request.python : config.training.python, host, sets,
                                         request.runner, flag ? "--python" : "training.python");
        if (choice.path.empty()) {
            fail_user(choice.error);
        }
        return choice;
    };
    if (!env.exists()) {
        const training::PythonChoice choice = choose();
        std::cout << "creating " << env.dir().string() << " from " << choice.path.string()
                  << python_note(choice.version) << " -- " << choice.reason << " ...\n";
        if (const std::string failure = env.create(choice.path, {}, choice.version);
            !failure.empty()) {
            fail_user(failure);
        }
        std::cout << "created\n";
    } else if (request.rebuild) {
        const training::PythonEnvStatus before = env.status();
        const training::PythonChoice choice = choose();
        std::string recorded;
        for (const std::string& set : before.sets) {
            recorded += (recorded.empty() ? "" : ", ") + set;
        }
        // Gigabytes of packages are replaced only on the person's word: asked
        // at a terminal, `--yes` where nobody can be -- a pipe, the bootstrap.
        if (!request.yes) {
            const bool interactive =
                platform::is_terminal(platform::StandardStream::In) && !stdin_is_piped();
            if (!interactive) {
                fail_user("the environment at " + env.dir().string() +
                          " is replaced only on your word -- rerun with --yes: " +
                          harness::printed_program() + " train setup --rebuild --yes");
            }
            std::cerr << "Rebuild " << env.dir().string() << python_note(before.base_version)
                      << " on " << choice.path.string() << python_note(choice.version)
                      << ", reinstalling " << (recorded.empty() ? "no sets" : recorded)
                      << "? What pip installed there is downloaded again. [y/N] " << std::flush;
            std::string answer;
            std::getline(std::cin, answer);
            if (answer != "y" && answer != "Y" && answer != "yes") {
                fail_user("not rebuilt");
            }
        }
        std::cout << "rebuilding " << env.dir().string() << " from " << choice.path.string()
                  << python_note(choice.version) << " -- " << choice.reason
                  << (recorded.empty() ? std::string{} : "; reinstalling " + recorded) << " ...\n"
                  << std::flush;
        if (const std::string failure = env.rebuild(choice.path, choice.version);
            !failure.empty()) {
            fail_user(failure);
        }
        std::cout << "rebuilt\n";
    } else {
        if (!request.python.empty()) {
            fail_user(
                "--python chooses the Python a new environment is made from, and one "
                "exists at " +
                env.dir().string() + python_note(env.status().base_version) +
                " -- add --rebuild to replace it");
        }
        std::cout << "environment already exists at " << env.dir().string()
                  << python_note(env.status().base_version) << "\n";
    }

    for (const training::RequirementSet set : sets) {
        std::cout << "installing the '" << training::to_string(set) << "' set:";
        for (const std::string_view package : training::packages_for(set)) {
            std::cout << " " << package;
        }
        std::cout << " ...\n";
        // A package built from a reviewed commit rather than PyPI, said as
        // such (53k).
        if (const std::optional<training::PinnedSource> source = training::pinned_source(set)) {
            std::cout << "  " << source->describe() << "\n";
        }
        std::cout << std::flush;
        if (const std::string failure = env.install(set); !failure.empty()) {
            fail_user(failure);
        }
        std::cout << "installed\n";
    }

    std::cout << "\npython env: " << describe_status(env.status()) << "\n";
    if (sets.empty()) {
        std::cout << "\nNothing installed yet. Add a requirement set when a command needs it:\n"
                  << "  " + harness::printed_program() +
                         " train setup --with prepare     # Parquet in 'datasets prepare'\n"
                  << "  " + harness::printed_program() +
                         " train setup --trainer auto     # the trainer stack for this host\n"
                  << "  " + harness::printed_program() +
                         " train setup --with convert     # the GGUF converter, for promote\n"
                  << "  " + harness::printed_program() +
                         " train setup --with mlx-vlm     # images, for an mlx vision model\n"
                  << "  " + harness::printed_program() +
                         " train setup --with video       # torch and diffusers, for video\n";
    }
}

// --- the command -----------------------------------------------------------------

std::string_view TrainCommand::name() const noexcept {
    return "train";
}

std::string_view TrainCommand::summary() const noexcept {
    return "Fine-tune local models: setup, run, eval, promote, rollback, versions, status, "
           "pipeline, regime, cycle";
}

void TrainCommand::bind(CLI::App& root, const RootContext& context) {
    CLI::App* cmd = root.add_subcommand(std::string{name()}, std::string{summary()});
    cmd->require_subcommand(1);

    // ---- setup -------------------------------------------------------------
    auto setup_trainer = std::make_shared<std::string>();
    auto setup_with = std::make_shared<std::vector<std::string>>();
    auto setup_python = std::make_shared<std::string>();
    auto setup_rebuild = std::make_shared<bool>(false);
    auto setup_yes = std::make_shared<bool>(false);
    CLI::App* setup = cmd->add_subcommand(
        "setup", "Create the Python environment under training/venv and install requirement sets");
    setup
        ->add_option("--trainer", *setup_trainer,
                     "Install a trainer's stack: auto (detect this host), mlx, or peft")
        ->type_name(words_value(installable_trainers()));
    setup->add_option("--with", *setup_with, setup_with_help())
        ->type_name(words_value(training::requirement_set_names()));
    setup
        ->add_option("--python", *setup_python,
                     "The Python a new or rebuilt environment is made from, for this run "
                     "(training.python keeps one); by default the newest every set here runs on")
        ->type_name(kPathValue);
    setup->add_flag("--rebuild", *setup_rebuild,
                    "Replace the environment on a Python every set runs on, reinstalling each "
                    "set it holds (asked first)");
    setup->add_flag("-y,--yes", *setup_yes, "Rebuild without asking (a pipe, a script)");
    setup->callback([&context, setup_trainer, setup_with, setup_python, setup_rebuild,
                     setup_yes]() {
        const harness::Config config = load_config_or_default(context);
        SetupRequest request;
        request.trainer = *setup_trainer;
        request.python = *setup_python;
        request.rebuild = *setup_rebuild;
        request.yes = *setup_yes;
        for (const std::string& name : *setup_with) {
            const std::optional<training::RequirementSet> set =
                training::requirement_set_from_string(name);
            if (!set.has_value()) {
                std::string names;
                for (const std::string_view known : training::requirement_set_names()) {
                    if (!names.empty()) {
                        names += ", ";
                    }
                    names += known;
                }
                fail_user("unknown requirement set '" + name + "' (want one of: " + names + ")");
            }
            request.with.push_back(*set);
        }
        run_train_setup(config, request);
    });

    // ---- run ---------------------------------------------------------------
    auto run_student = std::make_shared<std::string>();
    auto run_dataset = std::make_shared<std::string>();
    auto run_method = std::make_shared<std::string>("lora");
    auto run_iters = std::make_shared<int>(0);
    auto run_batch = std::make_shared<int>(0);
    auto run_layers = std::make_shared<int>(0);
    auto run_grad = std::make_shared<bool>(false);
    auto run_mask = std::make_shared<bool>(false);
    auto run_trainer = std::make_shared<std::string>();
    CLI::App* run = cmd->add_subcommand(
        "run", "Fine-tune a SafeTensors snapshot on a dataset, recording a run");
    run->add_option("student", *run_student,
                    "A snapshot: a directory, or a name under paths.hf_dir or models/")
        ->type_name(kSnapshotValue)
        ->required();
    run->add_option("--dataset", *run_dataset, "A dataset name ('datasets list') or a .jsonl path")
        ->type_name(kDatasetValue)
        ->required();
    run->add_option("--method", *run_method, "lora (default) or qlora")
        ->type_name(words_value(harness::lora_methods()));
    run->add_option("--iters", *run_iters, "Training iterations (default: the driver's)");
    run->add_option("--batch-size", *run_batch, "Batch size per step");
    run->add_option("--num-layers", *run_layers, "Transformer layers LoRA is applied to");
    run->add_flag("--grad-checkpoint", *run_grad, "Gradient checkpointing: slower, less memory");
    run->add_flag("--mask-prompt", *run_mask, "Completion-only loss: the prompt is not trained on");
    run->add_option("--trainer", *run_trainer, "auto (default), mlx, peft, or mock")
        ->type_name(words_value(training::trainer_names()));
    run->callback([&context, run_student, run_dataset, run_method, run_iters, run_batch, run_layers,
                   run_grad, run_mask, run_trainer]() {
        std::filesystem::path config_path;
        const harness::Config config = load_config_strict(context, config_path);
        if (std::ranges::find(harness::lora_methods(), std::string_view{*run_method}) ==
            harness::lora_methods().end()) {
            fail_user("--method must be lora or qlora (got '" + *run_method + "')");
        }
        const StudentResolution student = resolve_student(
            config, harness::models_dir(),
            snapshot_root(harness::models_dir(), context.config_path), *run_student);
        if (!student.error.empty()) {
            fail_user(student.error);
        }
        std::string error;
        const std::filesystem::path dataset =
            resolve_dataset(harness::training_datasets_dir(), *run_dataset, error);
        if (dataset.empty()) {
            fail_user(error);
        }
        const std::string trainer_name = choose_trainer(config, *run_trainer, {});
        const std::unique_ptr<training::Trainer> trainer =
            make_trainer(config, trainer_name, "train run");
        const training::TrainerCapabilities capabilities = trainer->capabilities();
        if (std::ranges::find(capabilities.methods, *run_method) == capabilities.methods.end()) {
            fail_user("the " + trainer_name + " trainer does not support --method " + *run_method);
        }

        const std::filesystem::path runs_dir = harness::training_runs_dir();
        training::TrainRequest request;
        request.model_dir = student.path;
        request.dataset = dataset;
        request.method = *run_method;
        request.iters = *run_iters;
        request.batch_size = *run_batch;
        request.num_layers = *run_layers;
        request.grad_checkpoint = *run_grad;
        request.mask_prompt = *run_mask;
        std::string reserve_error;
        request.run_id =
            training::new_run_id(runs_dir, std::chrono::system_clock::now(), {}, reserve_error);
        if (request.run_id.empty()) {
            fail_user(reserve_error);
        }
        request.output_dir = runs_dir / request.run_id;

        training::RunManifest manifest;
        manifest.run_id = request.run_id;
        manifest.trainer = trainer_name;
        manifest.base_model = student.path.string();
        manifest.dataset = dataset.string();
        manifest.dataset_hash = training::dataset_digest(dataset);
        manifest.method = request.method;
        manifest.iters = request.iters;
        manifest.batch_size = request.batch_size;
        manifest.num_layers = request.num_layers;
        manifest.grad_checkpoint = request.grad_checkpoint;
        manifest.mask_prompt = request.mask_prompt;
        manifest.adapter_dir = (request.output_dir / training::kAdapterDirName).string();
        manifest.status = std::string{training::kStatusRunning};
        manifest.started_at = training::rfc3339_now();
        if (const std::string failure = training::write_manifest(request.output_dir, manifest);
            !failure.empty()) {
            fail_user(failure);
        }

        const bool tty = platform::is_terminal(platform::StandardStream::Err);
        TerminalWriter writer{std::cerr};
        StatusLine::Options status_options;
        status_options.active = tty;
        StatusLine status{writer, status_options};
        status.print_line("[train] run " + request.run_id + ": " + trainer_name + " " +
                          request.method + " on " + student.path.filename().string() +
                          ", dataset " + dataset.filename().string());
        int last_percent = -1;
        std::string last_line;
        const InterruptScope interrupt;
        const training::TrainOutcome outcome = trainer->train(
            request,
            [&](const training::ProgressEvent& event) {
                switch (event.kind) {
                    case training::ProgressEvent::Kind::Iteration: {
                        last_line = render_iteration(event);
                        if (tty) {
                            status.set(last_line);
                            break;
                        }
                        // On a pipe: a line at every tenth, and the last.
                        const int percent =
                            event.total_iters > 0 ? event.iteration * 100 / event.total_iters : 0;
                        if (percent / 10 != last_percent / 10 ||
                            event.iteration == event.total_iters) {
                            std::cerr << "[train] " << last_line << "\n";
                        }
                        last_percent = percent;
                        break;
                    }
                    case training::ProgressEvent::Kind::Message:
                        status.print_line("[train] " + event.text);
                        break;
                    case training::ProgressEvent::Kind::Error:
                        status.print_line("[train] error: " + event.text);
                        break;
                }
            },
            InterruptScope::token());
        status.clear();

        manifest.final_loss = outcome.final_loss;
        manifest.iterations = outcome.iterations;
        manifest.finished_at = training::rfc3339_now();
        if (outcome.ok) {
            manifest.status = std::string{training::kStatusComplete};
        } else if (outcome.cancelled) {
            manifest.status = std::string{training::kStatusCancelled};
        } else {
            manifest.status = std::string{training::kStatusFailed};
        }
        manifest.error = outcome.ok ? std::string{} : outcome.error;
        if (const std::string failure = training::write_manifest(request.output_dir, manifest);
            !failure.empty()) {
            std::cerr << "apogee train: warning: " << failure << "\n";
        }
        if (outcome.cancelled) {
            std::cerr << "[train] cancelled at iteration " << outcome.iterations
                      << "; recorded as cancelled in " << request.output_dir.string() << "\n";
            throw CLI::RuntimeError(kCancelled);
        }
        if (!outcome.ok) {
            std::cerr << "apogee train: run " << request.run_id << " failed: " << outcome.error
                      << "\n  recorded as failed in "
                      << training::manifest_path(request.output_dir).string() << "\n";
            throw CLI::RuntimeError(kBackendError);
        }
        std::cout << "run " << request.run_id << " complete\n"
                  << "  " << (last_line.empty() ? std::string{"no iterations reported"} : last_line)
                  << "\n"
                  << "  adapter:  " << manifest.adapter_dir << "\n"
                  << "  manifest: " << training::manifest_path(request.output_dir).string()
                  << "\n\nGate it, then promote it:\n"
                  << "  "
                  << harness::render(
                         {.verbs = {"train", "eval"},
                          .parts = {harness::operand(request.run_id),
                                    harness::option_placeholder("--suite", "<path|name>")}})
                  << "\n"
                  << "  " << promote_as_backend(request.run_id) << "\n";
    });

    // ---- eval --------------------------------------------------------------
    auto eval_run = std::make_shared<std::string>();
    auto eval_suite = std::make_shared<std::string>();
    auto eval_judge = std::make_shared<std::string>();
    auto eval_force = std::make_shared<bool>(false);
    auto eval_trainer = std::make_shared<std::string>();
    auto eval_backend = std::make_shared<std::string>();
    auto eval_as = std::make_shared<std::string>();
    CLI::App* eval = cmd->add_subcommand(
        "eval", "Gate a run: substring and pairwise-judge items, or a protocol suite's steps");
    eval->add_option("run", *eval_run, "The run id (or --backend to score a registered model)")
        ->type_name(kRunValue);
    eval->add_option("--backend", *eval_backend,
                     "Score a registered model with no run: measured, never gated or recorded")
        ->type_name(kBackendValue);
    eval->add_option("--as", *eval_as,
                     "A protocol suite scores a run where it will serve: the mlx entry it will "
                     "serve on (default: an mlx runtime over the student on Apple silicon)")
        ->type_name(kBackendValue);
    eval->add_option("--suite", *eval_suite,
                     "A .jsonl path, a suite under training/suites, a prepared <name>.eval, or "
                     "a kit (default: training.eval_suite_path)")
        ->type_name(kSuiteValue);
    eval->add_option("--judge", *eval_judge,
                     "The backend that judges items without `expected` (default: "
                     "training.judge_backend; none skips them)")
        ->type_name(kBackendValue);
    eval->add_flag("-f,--force", *eval_force, "Re-run when results already exist");
    eval->add_option("--trainer", *eval_trainer, "Override the run's recorded trainer")
        ->type_name(words_value(training::trainer_names()));
    eval->callback([&context, eval_run, eval_suite, eval_judge, eval_force, eval_trainer,
                    eval_backend, eval_as]() {
        std::filesystem::path config_path;
        const harness::Config config = load_config_strict(context, config_path);
        if (eval_run->empty() == eval_backend->empty()) {
            fail_user(eval_run->empty()
                          ? "name a run to gate, or --backend <entry> to score a registered model"
                          : "name a run or --backend <entry>, not both");
        }
        if (!eval_backend->empty()) {
            const std::string suite_name =
                eval_suite->empty() ? config.training.eval_suite_path : *eval_suite;
            if (suite_name.empty()) {
                fail_user(
                    "no eval suite: pass --suite <path|name> or set training.eval_suite_path");
            }
            eval_registered_backend(config, config_path, *eval_backend, suite_name);
            return;
        }
        const training::TrainingStore store{harness::training_dir()};
        training::RunManifest manifest = require_manifest(store, *eval_run);
        if (!manifest.complete()) {
            fail_user("run " + manifest.run_id + " is " + manifest.status +
                      " -- only a complete run can be evaluated");
        }
        if (manifest.eval.has_value() && !*eval_force) {
            std::cout << "eval already ran for " << manifest.run_id << " on "
                      << manifest.eval->run_at << ": "
                      << (manifest.eval->passed ? "passed" : "FAILED") << " ("
                      << percent(manifest.eval->score) << ", " << manifest.eval->num_passed << "/"
                      << manifest.eval->total << ")\n  pass --force to re-run\n";
            return;
        }
        const std::string suite_name =
            eval_suite->empty() ? config.training.eval_suite_path : *eval_suite;
        if (suite_name.empty()) {
            fail_user("no eval suite: pass --suite <path|name> or set training.eval_suite_path");
        }
        const SuiteResolution suite = resolve_suite(harness::training_dir(), suite_name);
        if (!suite.error.empty()) {
            fail_user(suite.error);
        }
        if (suite.protocol) {
            eval_run_protocol(config, config_path, store, manifest, suite,
                              choose_trainer(config, *eval_trainer, manifest.trainer), *eval_as,
                              suite_name);
            return;
        }
        const std::string judge_name =
            eval_judge->empty() ? config.training.judge_backend : *eval_judge;
        TeacherResolution judge;
        if (!judge_name.empty()) {
            judge = resolve_teacher(config, judge_name);
            if (judge.key.empty()) {
                fail_user("judge: " + judge.error);
            }
        }
        const std::string trainer_name = choose_trainer(config, *eval_trainer, manifest.trainer);
        const std::unique_ptr<training::Trainer> trainer =
            make_trainer(config, trainer_name, "train eval");
        std::optional<Providers> providers;
        if (!judge.key.empty()) {
            providers.emplace(config, config_path);
        }

        const std::unique_ptr<training::CandidateRunner> candidate =
            trainer->candidate_runner(manifest.base_model, manifest.adapter_dir);
        std::unique_ptr<training::CandidateRunner> baseline;
        training::EvalOptions options;
        if (!judge.key.empty()) {
            baseline = trainer->candidate_runner(manifest.base_model, {});
            options.baseline = baseline.get();
            options.judge = make_judge(providers->harness, judge.key);
            options.judge_backend = judge.key;
        }
        const bool tty = platform::is_terminal(platform::StandardStream::Err);
        options.on_progress = [tty](int done, int total) {
            if (tty) {
                std::cerr << "\r[eval] " << done << "/" << total << " item(s)" << std::flush;
            }
        };
        const InterruptScope interrupt;
        options.cancellation = InterruptScope::token();
        std::cerr << "[eval] run " << manifest.run_id << ", suite " << suite.label << " ("
                  << suite.items.size() << " item(s))"
                  << (judge.key.empty() ? std::string{"; no judge: unmatched items skip"}
                                        : ", judge " + judge.key)
                  << "\n";
        training::EvalRun result = training::run_eval(suite.items, *candidate, options);
        if (tty) {
            std::cerr << "\n";
        }
        if (result.cancelled) {
            throw CLI::RuntimeError(kCancelled);
        }
        if (!result.ok) {
            std::cerr << "apogee train: eval failed: " << result.error << "\n";
            throw CLI::RuntimeError(kBackendError);
        }
        result.results.suite = suite.label;
        int index = 0;
        for (const training::EvalItemResult& item : result.results.items) {
            ++index;
            std::cout << "  [" << (item.passed ? "pass" : "FAIL") << "] " << index << " ("
                      << item.check_type;
            if (item.check_type == "judge") {
                std::cout << ": " << item.judge_winner;
            }
            std::cout << ")";
            if (!item.expected.empty()) {
                std::cout << " expected \"" << item.expected << "\"";
            }
            std::cout << "\n";
            if (!item.passed) {
                std::string got = item.got;
                if (got.size() > 80) {
                    got = got.substr(0, 80) + "...";
                }
                std::cout << "        got: \"" << got << "\"\n";
            }
        }
        std::cout << "\n"
                  << (result.results.passed ? "eval PASSED" : "eval FAILED") << " -- "
                  << percent(result.results.score) << " (" << result.results.num_passed << "/"
                  << result.results.total << ")";
        if (result.results.num_skipped > 0) {
            std::cout << "; " << result.results.num_skipped
                      << " item(s) with no `expected` skipped and auto-passed -- name a --judge "
                         "to score them";
        }
        std::cout << "\n";
        manifest.eval = result.results;
        if (const std::string failure =
                training::write_manifest(store.run_dir(manifest.run_id), manifest);
            !failure.empty()) {
            fail_user(failure);
        }
        std::cout << "  recorded in "
                  << training::manifest_path(store.run_dir(manifest.run_id)).string() << "\n";
        if (result.results.passed) {
            std::cout << "\nReady to promote:\n  " << promote_as_backend(manifest.run_id) << "\n";
        } else {
            std::cout << "\nRe-train or adjust the suite, then re-run:\n  "
                      << harness::render({.verbs = {"train", "eval"},
                                          .parts = {harness::operand(manifest.run_id),
                                                    harness::option("--suite", suite_name),
                                                    harness::option("--force")}})
                      << "\n";
        }
    });

    // ---- promote -----------------------------------------------------------
    auto promote_id = std::make_shared<std::string>();
    auto promote_as = std::make_shared<std::string>();
    auto promote_force = std::make_shared<bool>(false);
    auto promote_quantize = std::make_shared<std::string>();
    auto promote_keep = std::make_shared<bool>(false);
    auto promote_trainer = std::make_shared<std::string>();
    auto promote_target = std::make_shared<std::string>();
    auto promote_adapter = std::make_shared<bool>(false);
    auto promote_suite = std::make_shared<std::string>();
    auto promote_judge = std::make_shared<std::string>();
    auto promote_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* promote = cmd->add_subcommand(
        "promote",
        "Fuse, verify, and register the run: a GGUF on a llamacpp backend, or with --target mlx "
        "the fused model itself on an mlx backend; with --adapter, the adapter alone on the "
        "entry's adapters, over the base it runs");
    promote->add_option("run", *promote_id, "The run id")->type_name(kRunValue)->required();
    promote
        ->add_option("--as", *promote_as,
                     "The backend name: new, or an existing llamacpp or mlx entry")
        ->type_name(kBackendValue)
        ->required();
    promote
        ->add_option("--target", *promote_target,
                     "gguf: convert for a llamacpp backend; mlx: register the fused weights as "
                     "they are, for an mlx backend -- no conversion (default: what --as already "
                     "runs, else gguf)")
        ->type_name(words_value(training::promote_target_names()));
    promote->add_flag("-f,--force", *promote_force, "Skip the eval gate");
    promote
        ->add_option("--quantize", *promote_quantize,
                     "Quantize the F16 GGUF to this type (needs a build with llama.cpp)")
        ->type_name(words_value(models::quant_type_names()));
    promote->add_flag("--keep-fused", *promote_keep,
                      "Keep the fused SafeTensors checkpoint under the run directory");
    promote->add_option("--trainer", *promote_trainer, "Override the run's recorded trainer")
        ->type_name(words_value(training::trainer_names()));
    promote->add_flag(
        "--adapter", *promote_adapter,
        "No fuse: register the adapter itself on an existing entry's adapters, over the base it "
        "runs -- a GGUF LoRA converted from a peft run for a llamacpp entry, an mlx run's "
        "adapter directory as it is for an mlx entry (default: merge)");
    promote
        ->add_option("--suite", *promote_suite,
                     "With --adapter onto an entry whose base is quantized: the suite the gate "
                     "scores the candidate on, there -- as train eval takes it (default: the "
                     "run's recorded eval's, else training.eval_suite_path)")
        ->type_name(kSuiteValue);
    promote
        ->add_option("--judge", *promote_judge,
                     "With --adapter onto an entry whose base is quantized: the backend that "
                     "judges items without `expected` (default: the run's recorded eval's, else "
                     "training.judge_backend; none skips them)")
        ->type_name(kBackendValue);
    // One document at the end, the progress staying on stderr (65d).
    add_read_format(promote, promote_format);
    promote->callback([&context, promote_id, promote_as, promote_force, promote_quantize,
                       promote_keep, promote_trainer, promote_target, promote_adapter,
                       promote_suite, promote_judge, promote_format]() {
        std::filesystem::path config_path;
        const harness::Config config = load_config_strict(context, config_path);
        const training::TrainingStore store{harness::training_dir()};
        const training::RunManifest manifest = require_manifest(store, *promote_id);
        PromoteRequest request;
        request.backend = *promote_as;
        request.force = *promote_force;
        request.quantize = *promote_quantize;
        request.keep_fused = *promote_keep;
        request.adapter = *promote_adapter;
        request.suite = *promote_suite;
        request.judge = *promote_judge;
        if (!promote_target->empty()) {
            request.target = training::promote_target_from_string(*promote_target);
            if (!request.target.has_value()) {
                fail_user("--target must be gguf or mlx (got '" + *promote_target + "')");
            }
        }

        // Everything that can refuse does so BEFORE the expensive part.
        const PromoteChecks checks = precheck_promotion(config, manifest, request);
        if (!checks.error.empty()) {
            fail_user(checks.error);
        }
        if (!checks.warning.empty()) {
            std::cerr << "apogee train: warning: " << checks.warning << "\n";
        }
        const std::string trainer_name = choose_trainer(config, *promote_trainer, manifest.trainer);
        if (request.adapter) {
            // No fuse, so no trainer is built (53b).
            run_adapter_promote(config, config_path, store, manifest, request, checks, trainer_name,
                                *promote_format);
            return;
        }
        const std::unique_ptr<training::Trainer> trainer =
            make_trainer(config, trainer_name, "train promote");
        const bool mlx = checks.target == training::PromoteTarget::Mlx;
        // An MLX version runs as it is fused: no converter is asked for, so
        // none need be installed (27c).
        const training::Converter convert =
            mlx ? training::Converter{} : make_converter(config, trainer_name);
        if (mlx && request.keep_fused) {
            std::cerr << "apogee train: note: --keep-fused has nothing more to keep -- the fused "
                         "weights are the MLX version itself\n";
        }

        const InterruptScope interrupt;
        const PromoteOutcome result = promote_run(
            config, config_path, store, manifest, *trainer, convert, request,
            [](std::string_view text) { std::cerr << "[promote] " << text << "\n"; },
            InterruptScope::token());
        if (result.cancelled) {
            throw CLI::RuntimeError(kCancelled);
        }
        if (result.refused) {
            fail_user(result.error);
        }
        if (!result.ok) {
            std::cerr << "apogee train: promote failed: " << result.error << "\n";
            throw CLI::RuntimeError(kBackendError);
        }
        // Registered either way; said when this machine cannot run it.
        const auto mlx_note = [&] {
            if (const harness::Config after = load_config_strict(context, config_path);
                const harness::BackendConfig* entry = after.find_backend(result.backend_key)) {
                const backends::MlxReadiness readiness = backends::probe_mlx_backend(
                    result.backend_key, *entry, backends::MlxHost::current());
                if (!readiness.ready()) {
                    std::cerr << "apogee train: note: " << result.backend_key
                              << " cannot run here yet: " << readiness.message() << "\n";
                }
            }
        };
        const auto prune_warnings = [&result] {
            for (const std::string& failed : result.pruned.failed) {
                std::cerr << "apogee train: warning: could not prune " << failed << "\n";
            }
        };
        if (*promote_format == ReadFormat::Json) {
            if (mlx) {
                mlx_note();
            }
            prune_warnings();
            write_document(std::cout, promote_document(result, false, config_path, store));
            return;
        }
        std::cout << (result.updated ? "updated backend " : "promoted to new backend ")
                  << result.backend_key << " -> v" << result.version << "\n"
                  << (mlx ? "  mlx:    " : "  gguf:   ") << result.weights_path << "\n"
                  << "  config: " << config_path.string() << "\n";
        if (mlx) {
            std::cout << "  type:   mlx -- the fused model as it is; no GGUF conversion ran\n";
            mlx_note();
        }
        if (manifest.eval.has_value()) {
            std::cout << "  eval:   " << percent(manifest.eval->score) << " ("
                      << manifest.eval->num_passed << "/" << manifest.eval->total << ")\n";
        }
        for (const std::string& removed : result.pruned.removed) {
            std::cout << "  pruned: " << removed << " (retain_versions "
                      << config.training.retain_versions << ")\n";
        }
        prune_warnings();
        std::cout << "\nChat with it:\n  " << chat_with(result.backend_key) << "\n";
        const std::optional<training::VersionLedger> ledger =
            store.list_versions(result.backend_key);
        if (ledger.has_value() && ledger->kept() > 1) {
            std::cout << "Roll back if needed:\n  " << rollback_command(result.backend_key) << "\n";
        }
    });

    // ---- rollback ----------------------------------------------------------
    auto rollback_backend = std::make_shared<std::string>();
    auto rollback_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* rollback =
        cmd->add_subcommand("rollback", "Repoint a backend at its previous promoted version");
    rollback->add_option("backend", *rollback_backend, "The backend name")
        ->type_name(kBackendValue)
        ->required();
    add_read_format(rollback, rollback_format);
    rollback->callback([&context, rollback_backend, rollback_format]() {
        std::filesystem::path config_path;
        const harness::Config config = load_config_strict(context, config_path);
        const training::TrainingStore store{harness::training_dir()};
        std::string error;
        std::optional<training::VersionLedger> ledger =
            training::load_ledger(store.versions_dir(), *rollback_backend, error);
        if (!error.empty()) {
            fail_user("the version ledger is unreadable: " + error);
        }
        if (!ledger.has_value()) {
            fail_user("no version history for backend '" + *rollback_backend + "' -- '" +
                      harness::render({.verbs = {"train", "promote"},
                                       .parts = {harness::placeholder("<run>"),
                                                 harness::option("--as", *rollback_backend)}}) +
                      "' creates the first version");
        }
        const training::RollbackTarget target = training::rollback_target(*ledger);
        if (target.entry == nullptr) {
            fail_user(target.error);
        }
        const std::string key = configured_backend_key(config, *rollback_backend);
        if (key.empty()) {
            fail_user("backend '" + *rollback_backend +
                      "' is not in the config, so there is nothing to repoint");
        }
        // A version never changes a backend's type (27c): an entry edited to
        // another type since is refused rather than pointed at weights it
        // cannot run.
        const harness::BackendType runs = backend_type_for(training::target_of(*target.entry));
        if (const harness::BackendConfig* entry = config.find_backend(key);
            entry != nullptr && entry->type != runs) {
            fail_user("backend '" + key + "' is a " + std::string{harness::to_string(entry->type)} +
                      " backend, and v" + std::to_string(target.entry->version) + " runs on a " +
                      std::string{harness::to_string(runs)} + " one -- nothing was repointed");
        }
        const int from = ledger->active_version;
        const int to = target.entry->version;
        const std::string weights = target.entry->weights();
        // An adapter version (53b) repoints the entry's adapters, in the
        // active version's place, with the pin it was registered under; the
        // base is not touched.
        std::vector<harness::AdapterConfig> adapters;
        if (target.entry->adapter()) {
            const training::VersionEntry* active = ledger->active();
            const harness::BackendConfig& entry = *config.find_backend(key);
            adapters = with_version_adapter(
                entry.adapters, active != nullptr ? active->adapter_path : std::string{},
                harness::AdapterConfig{.path = weights, .base_sha256 = target.entry->base_sha256});
            if (const std::string refusal = one_mlx_adapter(key, entry, adapters, weights);
                !refusal.empty()) {
                fail_user(refusal);
            }
            // The pin it was registered under, checked against the weights
            // the entry runs now before anything is written (55e).
            if (const std::string refusal = rollback_pin_refusal(key, entry, *target.entry, store);
                !refusal.empty()) {
                fail_user(refusal);
            }
        }
        try {
            harness::edit_config_file(config_path, [&](std::string_view content) {
                return target.entry->adapter()
                           ? harness::set_backend_adapters(content, key, adapters)
                           : harness::set_backend_model_path(content, key, weights);
            });
        } catch (const harness::ConfigEditError& e) {
            fail_user(e.what());
        } catch (const harness::ConfigError& e) {
            fail_user(e.what());
        }
        ledger->active_version = to;
        if (const std::string failure = training::save_ledger(store.versions_dir(), *ledger);
            !failure.empty()) {
            fail_user("the config is repointed, but the ledger could not be saved: " + failure);
        }
        if (*rollback_format == ReadFormat::Json) {
            // 65d: what the backend runs now, the version it ran, and the
            // row `train versions` prints; nothing is deleted, as the text
            // says.
            const std::string runs_now =
                version_target_word(target.entry->adapter(), training::target_of(*target.entry));
            write_document(std::cout,
                           nlohmann::json{{"object", "train.rollback"},
                                          {"backend", key},
                                          {"version", to},
                                          {"previous", from},
                                          {"target", runs_now},
                                          {"gguf_path", runs_now == "gguf" ? nlohmann::json(weights)
                                                                           : nlohmann::json()},
                                          {"weights", weights},
                                          {"entry", training::version_entry_to_json(*target.entry)},
                                          {"deleted", false}});
            return;
        }
        std::cout << "rolled back " << key << ": v" << from << " -> v" << to << "\n"
                  << (target.entry->adapter() ? "  adapter: "
                      : target.entry->mlx()   ? "  mlx:  "
                                              : "  gguf: ")
                  << weights << "\n  nothing was deleted; v" << from << " stays on disk\n";
    });

    // ---- versions ----------------------------------------------------------
    auto versions_backend = std::make_shared<std::string>();
    auto versions_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* versions = cmd->add_subcommand("versions", "List a backend's promoted versions");
    versions->add_option("backend", *versions_backend, "The backend name (default: every ledger)")
        ->type_name(kBackendValue);
    add_read_format(versions, versions_format);
    versions->callback([versions_backend, versions_format]() {
        const training::TrainingStore store{harness::training_dir()};
        if (*versions_format == ReadFormat::Json) {
            // The body `GET /v1/admin/training/versions` serves (37f), and
            // what `mcp serve`'s `train_versions` answers (54a).
            std::string refusal;
            const std::optional<nlohmann::json> document =
                train_versions_document(*versions_backend, refusal);
            if (!document.has_value()) {
                fail_user(refusal);
            }
            write_document(std::cout, *document);
            return;
        }
        std::vector<training::VersionLedger> ledgers;
        if (versions_backend->empty()) {
            ledgers = store.all_versions();
            if (ledgers.empty()) {
                std::cout << "no promoted versions yet\n";
                return;
            }
        } else {
            std::string error;
            const std::optional<training::VersionLedger> ledger =
                training::load_ledger(store.versions_dir(), *versions_backend, error);
            if (!error.empty()) {
                fail_user("the version ledger is unreadable: " + error);
            }
            if (!ledger.has_value()) {
                fail_user("no version history for backend '" + *versions_backend + "'");
            }
            ledgers.push_back(*ledger);
        }
        for (const training::VersionLedger& ledger : ledgers) {
            std::cout << "versions of " << ledger.backend << " (active v" << ledger.active_version
                      << ")\n"
                      << "  " << pad("VERSION", 9) << pad("PROMOTED AT", 22) << pad("RUN", 20)
                      << pad("EVAL", 11) << "WEIGHTS\n";
            for (const training::VersionEntry& entry : ledger.versions) {
                std::string promoted = entry.promoted_at;
                if (promoted.size() > 19) {
                    promoted = promoted.substr(0, 19);
                }
                std::cout << "  " << pad("v" + std::to_string(entry.version), 9)
                          << pad(promoted, 22) << pad(entry.run_id, 20)
                          << pad(eval_glyph(entry.eval_passed, entry.eval_score), 11)
                          // A GGUF by its file's name; an MLX version by its
                          // stored directory, the id its weights hash to (27c);
                          // an adapter version by its own, `v<N>.lora[.gguf]`
                          // (53b).
                          << (entry.mlx() && !entry.adapter() ? "mlx/" : "")
                          << std::filesystem::path{entry.weights()}.filename().string();
                if (entry.pruned()) {
                    std::cout << "  (pruned)";
                }
                if (entry.version == ledger.active_version) {
                    std::cout << "  <- active";
                }
                std::cout << "\n";
            }
        }
    });

    // ---- status ------------------------------------------------------------
    auto status_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* status = cmd->add_subcommand(
        "status", "The cycle, the active pipeline, the runs and the active versions");
    add_read_format(status, status_format);
    status->callback([&context, status_format]() {
        if (*status_format == ReadFormat::Json) {
            // The body `GET /v1/admin/training/status` serves (37f).
            write_document(std::cout, operations::training_status_document());
            return;
        }
        std::cout << train_status_text(context);
    });

    // ---- pipeline ----------------------------------------------------------
    CLI::App* pipeline =
        cmd->add_subcommand("pipeline", "Multi-stage runs: fused chaining under a cumulative gate");
    pipeline->require_subcommand(1);

    auto pipe_spec = std::make_shared<std::string>();
    auto pipe_continue = std::make_shared<bool>(false);
    auto pipe_judge = std::make_shared<std::string>();
    auto pipe_trainer = std::make_shared<std::string>();
    CLI::App* pipe_run = pipeline->add_subcommand(
        "run",
        "Run a pipeline spec: each stage a fresh LoRA on the previous stage's fused "
        "weights, gated cumulatively at 100%");
    pipe_run
        ->add_option("--pipeline", *pipe_spec,
                     "A spec file (YAML), or a name under training.pipelines")
        ->type_name(kPipelineValue)
        ->required();
    pipe_run->add_flag("--continue-on-fail", *pipe_continue,
                       "Go on to the next stage when the cumulative gate fails");
    pipe_run
        ->add_option("--judge", *pipe_judge,
                     "The backend that judges items without `expected` (default: "
                     "training.judge_backend)")
        ->type_name(kBackendValue);
    pipe_run->add_option("--trainer", *pipe_trainer, "auto (default), mlx, peft, or mock")
        ->type_name(words_value(training::trainer_names()));
    // The run's progress as events, its status's document last (55h).
    auto pipe_format = std::make_shared<JobFormat>(JobFormat::Text);
    add_job_format(pipe_run, pipe_format, false, kPipelineStreamLast);

    auto resume_id = std::make_shared<std::string>();
    auto resume_spec = std::make_shared<std::string>();
    auto resume_continue = std::make_shared<bool>(false);
    auto resume_judge = std::make_shared<std::string>();
    auto resume_trainer = std::make_shared<std::string>();
    CLI::App* pipe_resume = pipeline->add_subcommand(
        "resume",
        "Continue a pipeline after its last passed stage, from that stage's fused weights; an "
        "earlier stage that failed its gate stays as it is, and a cycle pass is never resumed");
    pipe_resume->add_option("id", *resume_id, "The pipeline run id")
        ->type_name(kResumablePipelineRunValue)
        ->required();
    pipe_resume
        ->add_option("--pipeline", *resume_spec,
                     "The spec, when the run's own cannot be found: by the spec it recorded, its "
                     "key, or the one entry whose name: it carries")
        ->type_name(kPipelineValue);
    pipe_resume->add_flag("--continue-on-fail", *resume_continue,
                          "Go on to the next stage when the cumulative gate fails");
    pipe_resume->add_option("--judge", *resume_judge, "The judge backend")
        ->type_name(kBackendValue);
    pipe_resume->add_option("--trainer", *resume_trainer, "auto (default), mlx, peft, or mock")
        ->type_name(words_value(training::trainer_names()));
    auto resume_format = std::make_shared<JobFormat>(JobFormat::Text);
    add_job_format(pipe_resume, resume_format, false, kPipelineStreamLast);

    auto pipe_status_id = std::make_shared<std::string>();
    CLI::App* pipe_status =
        pipeline->add_subcommand("status", "A pipeline run's stages, or every pipeline run");
    pipe_status->add_option("id", *pipe_status_id, "The pipeline run id (default: list them)")
        ->type_name(kPipelineRunValue);
    auto pipe_status_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    add_read_format(pipe_status, pipe_status_format);

    // One body for run and resume: resolve, drive, report. `spec_ref` is the
    // `--pipeline` value that names the spec, recorded for the next resume
    // (57h) -- for a bare resume, the one its lookup found.
    auto drive_pipeline = [&context](const harness::Config& config,
                                     const harness::PipelineSpec& spec, const std::string& spec_ref,
                                     std::optional<training::PipelineRunManifest> existing,
                                     bool continue_on_fail, const std::string& judge_flag,
                                     const std::string& trainer_flag) {
        const PipelineInputs inputs = resolve_pipeline_inputs(config, context, spec, true);
        const TeacherResolution judge = resolve_judge(config, judge_flag);
        const std::string trainer_name = choose_trainer(config, trainer_flag, {});
        const std::unique_ptr<training::Trainer> trainer =
            make_trainer(config, trainer_name, "train pipeline run");
        std::optional<Providers> providers;
        if (!judge.key.empty()) {
            providers.emplace(config, std::filesystem::path{});
        }
        training::PipelineRequest request;
        request.spec = &spec;
        request.stages = inputs.stages;
        request.base_model =
            existing.has_value() ? std::filesystem::path{existing->base_model} : inputs.base_model;
        request.training_dir = harness::training_dir();
        request.trainer = trainer.get();
        if (!judge.key.empty()) {
            request.judge_backend = judge.key;
            request.judge = make_judge(providers->harness, judge.key);
        }
        request.gate_mode = training::gate_mode_from_string(config.training.effective_gate_mode());
        request.continue_on_fail = continue_on_fail;
        request.spec_ref = spec_ref;
        if (existing.has_value()) {
            request.pipeline_run_id = existing->pipeline_run_id;
        } else {
            // Reserved by its directory (57g): two runs started in one second
            // get two.
            std::string reserve_error;
            request.pipeline_run_id = training::new_run_id(
                harness::training_pipelines_dir(), std::chrono::system_clock::now(),
                training::kPipelineIdPrefix, reserve_error);
            if (request.pipeline_run_id.empty()) {
                fail_user(reserve_error);
            }
        }
        // A stream's progress is the relay's (55h); a person's, the console's.
        // The run's event log (65c) keeps the stream: the job's own, or the
        // one a log-only reporter writes beside the console.
        JobStream* const job = JobStream::current();
        PipelineEventLog log{existing.has_value() ? "train pipeline resume" : "train pipeline run"};
        PipelineRelay relay{log.events()};
        std::optional<PipelineConsole> console;
        if (job == nullptr) {
            console.emplace(spec.stages.size());
        }
        request.on_progress = [&relay, &console](const training::PipelineProgress& progress) {
            relay.progress(progress);
            if (console.has_value()) {
                (*console)(progress);
            }
        };
        request.on_manifest = [&relay](const training::PipelineRunManifest& manifest) {
            relay.manifest(manifest);
        };
        request.on_locked = [&log](const std::filesystem::path& dir) { log.open(dir); };
        const InterruptScope interrupt;
        request.cancellation = InterruptScope::token();
        // A resume says where it starts and what it leaves (57h): the point
        // the runner takes.
        const std::string from =
            existing.has_value() ? operations::resume_stage_text(*existing) : std::string{};
        const std::string kept =
            existing.has_value() ? operations::kept_failed_text(*existing) : std::string{};
        std::vector<std::string> header{
            "[pipeline] " + std::string{existing.has_value() ? "resuming " : ""} + spec.name +
            " as " + request.pipeline_run_id + (from.empty() ? "" : " from " + from) + ": " +
            std::to_string(spec.stages.size()) + " stage(s), " + trainer_name + " on " +
            request.base_model.filename().string() +
            (judge.key.empty() ? std::string{"; no judge: unmatched items skip"}
                               : ", judge " + judge.key)};
        if (!kept.empty()) {
            header.push_back("[pipeline] " + kept);
        }
        for (const std::string& line : header) {
            log.events().on_notice(line);
            if (job == nullptr) {
                std::cerr << line << "\n";
            }
        }
        // What a run that did not complete says (57h): a command that runs
        // as printed, naming `--pipeline` when a bare resume would not find
        // the spec. Empty for a complete run.
        const auto failure_of = [&config](const training::PipelineOutcome& outcome) {
            const ResumeCommand resume = resume_command(outcome.manifest, config);
            if (outcome.cancelled) {
                return "cancelled; recorded as " + outcome.manifest.status + " -- '" +
                       resume.command + "' continues it";
            }
            if (!outcome.ok) {
                return outcome.gate_failed
                           ? outcome.error + ". Fix the data or the suite and '" + resume.command +
                                 "', or pass --continue-on-fail to go on regardless"
                           : outcome.error;
            }
            return std::string{};
        };
        // The run's own read, whatever became of it: what `train pipeline
        // status <id> --output-format json` prints, once the run has written
        // its manifest.
        const auto say_document = [&config, &request](JsonReporter& events) {
            events_document(events, request.pipeline_run_id, config);
        };
        // The stream's last lines, said while the run still holds its lock
        // (65c), so the log's last line is the holder's: the document, then
        // the failure.
        bool closed = false;
        request.on_finished = [&](const training::PipelineOutcome& outcome) {
            say_document(log.events());
            if (const std::string failure = failure_of(outcome); !failure.empty()) {
                if (job != nullptr) {
                    job->failed(failure);
                    job->say_failure();
                } else {
                    log.events().emit_error(failure);
                }
            }
            log.close();
            closed = true;
        };
        const training::PipelineOutcome outcome =
            existing.has_value() ? training::resume_pipeline(request, std::move(*existing))
                                 : training::run_pipeline(request);
        if (job == nullptr) {
            console->finish();
            print_pipeline_summary(outcome.manifest, &config);
        } else if (!closed) {
            // A run refused under its lock says its read as before.
            say_document(job->events());
        }
        const std::string failure = failure_of(outcome);
        if (outcome.cancelled) {
            std::cerr << "[pipeline] " << failure << "\n";
            if (job != nullptr) {
                job->failed(failure);
            }
            throw CLI::RuntimeError(kCancelled);
        }
        if (!outcome.ok) {
            std::cerr << "apogee train: " << failure << "\n";
            if (job != nullptr) {
                job->failed(failure);
            }
            throw CLI::RuntimeError(kBackendError);
        }
    };

    pipe_run->callback([&context, drive_pipeline, pipe_spec, pipe_continue, pipe_judge,
                        pipe_trainer, pipe_format]() {
        run_as_pipeline_job(*pipe_format, "train pipeline run", [&]() {
            std::filesystem::path config_path;
            const harness::Config config = load_config_strict(context, config_path);
            std::string ref;
            const harness::PipelineSpec spec = resolve_pipeline_spec(config, *pipe_spec, &ref);
            drive_pipeline(config, spec, ref, std::nullopt, *pipe_continue, *pipe_judge,
                           *pipe_trainer);
        });
    });

    pipe_resume->callback([&context, drive_pipeline, resume_id, resume_spec, resume_continue,
                           resume_judge, resume_trainer, resume_format]() {
        run_as_pipeline_job(*resume_format, "train pipeline resume", [&]() {
            std::filesystem::path config_path;
            const harness::Config config = load_config_strict(context, config_path);
            const training::TrainingStore store{harness::training_dir()};
            if (!training::valid_run_id(*resume_id)) {
                fail_user("'" + *resume_id + "' is not a pipeline run id");
            }
            std::string unread;
            std::optional<training::PipelineRunManifest> existing =
                store.get_pipeline(*resume_id, unread);
            if (!unread.empty()) {
                fail_user("the pipeline run is unreadable: " + unread);
            }
            if (!existing.has_value()) {
                fail_user("no pipeline run '" + *resume_id + "' ('" + harness::printed_program() +
                          " train pipeline status' lists them)");
            }
            // What no spec changes, before one is looked for (57h): a live
            // holder, a complete run, a cycle pass -- whose own spec would
            // otherwise be found and trained on the wrong data -- and a
            // snapshot gone since. Completion offers by the same test.
            if (const std::string refusal =
                    training::resume_refusal(*existing, harness::training_dir());
                !refusal.empty()) {
                fail_user(refusal);
            }
            // The run's own spec when none is named (57h): the reference it
            // recorded, its key, or the one entry whose `name:` it carries.
            harness::PipelineSpec spec;
            std::string ref;
            if (!resume_spec->empty()) {
                spec = resolve_pipeline_spec(config, *resume_spec, &ref);
            } else if (const training::ResumeSpec found =
                           training::find_resume_spec(*existing, config.training.pipelines);
                       !found.ref.empty()) {
                // Recorded too, so a run written before `spec_ref` gains it.
                spec = resolve_pipeline_spec(config, found.ref, &ref);
            } else {
                fail_user(found.problem + " -- pass --pipeline <spec> to resume " + *resume_id);
            }
            // Refused while a live process runs it (57g), naming the process,
            // or once its snapshot is gone -- each read again after the spec.
            if (const std::string refusal =
                    training::resume_check(*existing, spec, harness::training_dir());
                !refusal.empty()) {
                fail_user(refusal);
            }
            drive_pipeline(config, spec, ref, std::move(existing), *resume_continue, *resume_judge,
                           *resume_trainer);
        });
    });

    // ---- attach (65c) ---------------------------------------------------------------
    auto attach_id = std::make_shared<std::string>();
    auto attach_after = std::make_shared<std::int64_t>(0);
    auto attach_stream = std::make_shared<bool>(false);
    CLI::App* pipe_attach = pipeline->add_subcommand(
        "attach",
        "Follow a pipeline's events from its log: what came after --after, then the live ones "
        "while it runs, ending when its run lets go of it (default: the running one, else the "
        "newest)");
    pipe_attach->add_option("id", *attach_id, "The pipeline run id")->type_name(kPipelineRunValue);
    pipe_attach
        ->add_option("--after", *attach_after,
                     "The last seq you hold: the lines after it are sent (default 0, all)")
        ->type_name("UINT")
        ->check(CLI::NonNegativeNumber);
    pipe_attach
        ->add_option_function<std::string>(
            "--output-format",
            [attach_stream](const std::string& value) {
                if (value != "text" && value != "stream-json") {
                    throw CLI::ValidationError("--output-format",
                                               "expected 'text' or 'stream-json'");
                }
                *attach_stream = value == "stream-json";
            },
            "Output format: text (default) -- each event as the run's console says it -- or "
            "stream-json: pipeline_attached, then the pipeline's events, each with its seq")
        ->type_name(words_value(std::vector<std::string>{"text", "stream-json"}));
    pipe_attach->callback([&context, attach_id, attach_after, attach_stream]() {
        const harness::Config config =
            operations::config_for_reads(harness::resolve_config_path(context.config_path));
        const InterruptScope interrupt;
        const bool stream = *attach_stream;
        const std::string refused = operations::attach_pipeline_stream(
            operations::PipelineAttach{
                .id = *attach_id,
                .after = *attach_after,
                .emit =
                    [stream](std::string_view line) {
                        if (stream) {
                            std::cout << line << "\n";
                        } else if (const std::optional<std::string> text = attach_line_text(line);
                                   text.has_value()) {
                            std::cout << *text << "\n";
                        }
                        std::cout.flush();
                        return static_cast<bool>(std::cout);
                    },
                .stop = []() { return InterruptScope::token().stop_requested(); },
                .poll = std::chrono::milliseconds{100}},
            config);
        if (!refused.empty()) {
            fail_user(refused);
        }
        if (InterruptScope::token().stop_requested()) {
            throw CLI::RuntimeError(InterruptScope::exit_code(kCancelled));
        }
    });

    pipe_status->callback([&context, pipe_status_id, pipe_status_format]() {
        // The specs a resume would name, from the config as a read finds it
        // (57h): one that is absent or does not read names none.
        const harness::Config config =
            operations::config_for_reads(harness::resolve_config_path(context.config_path));
        if (*pipe_status_format == ReadFormat::Json) {
            // The bodies `GET /v1/admin/training/runs?kind=pipeline` and
            // `GET /v1/admin/training/runs/{id}` serve (55h).
            if (pipe_status_id->empty()) {
                write_document(std::cout, operations::training_runs_document("pipeline"));
                return;
            }
            if (!training::valid_run_id(*pipe_status_id)) {
                fail_user("'" + *pipe_status_id + "' is not a pipeline run id");
            }
            std::string unread;
            const std::optional<nlohmann::json> document =
                operations::training_pipeline_document(*pipe_status_id, config, unread);
            if (!unread.empty()) {
                fail_user("the pipeline run is unreadable: " + unread);
            }
            if (!document.has_value()) {
                fail_user("no pipeline run '" + *pipe_status_id + "'");
            }
            write_document(std::cout, *document);
            return;
        }
        const training::TrainingStore store{harness::training_dir()};
        if (pipe_status_id->empty()) {
            const std::vector<training::PipelineSummary> pipelines = store.list_pipelines();
            if (pipelines.empty()) {
                std::cout << "no pipeline runs yet ('" + harness::printed_program() +
                                 " train pipeline run --pipeline <spec>')\n";
                return;
            }
            std::cout << "  " << pad("PIPELINE", 30) << pad("SPEC", 16) << pad("STATUS", 10)
                      << pad("STAGES", 8) << "STARTED\n";
            for (const training::PipelineSummary& summary : pipelines) {
                std::cout << "  " << pad(summary.id, 30) << pad(summary.spec_name, 16)
                          << pad(summary.status, 10)
                          << pad(std::to_string(summary.passed) + "/" +
                                     std::to_string(summary.stages),
                                 8)
                          << summary.started_at << "\n";
            }
            return;
        }
        if (!training::valid_run_id(*pipe_status_id)) {
            fail_user("'" + *pipe_status_id + "' is not a pipeline run id");
        }
        std::string unread;
        const std::optional<training::PipelineRunManifest> manifest =
            store.get_pipeline(*pipe_status_id, unread);
        if (!unread.empty()) {
            fail_user("the pipeline run is unreadable: " + unread);
        }
        if (!manifest.has_value()) {
            fail_user("no pipeline run '" + *pipe_status_id + "'");
        }
        print_pipeline_table(
            *manifest, training::pipeline_holder(store.pipeline_dir(*pipe_status_id)), config);
    });

    // ---- pipeline list / show (M30) -------------------------------------------
    // The specs a run can name, read as `train regime list|show` reads the
    // regimes: completion alone named them before.
    auto specs_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* pipe_list = pipeline->add_subcommand(
        "list", "The named pipelines a run can take (training.pipelines), with their stages");
    add_read_format(pipe_list, specs_format);
    pipe_list->callback([&context, specs_format]() {
        std::filesystem::path config_path;
        const harness::Config config = load_config_strict(context, config_path);
        if (*specs_format == ReadFormat::Json) {
            write_document(std::cout, operations::training_pipeline_specs_document(config));
            return;
        }
        if (config.training.pipelines.empty()) {
            std::cout << "no named pipelines -- add one under training.pipelines, or run a spec "
                         "file with '" +
                             harness::printed_program() +
                             " train pipeline run --pipeline <file>'\n";
            return;
        }
        std::size_t width = 4;
        for (const auto& [name, spec] : config.training.pipelines) {
            width = std::max(width, name.size());
        }
        std::cout << pad("NAME", width) << "  " << pad("STAGES", 6) << "  STUDENT\n";
        for (const auto& [name, spec] : config.training.pipelines) {
            std::cout << pad(name, width) << "  " << pad(std::to_string(spec.stages.size()), 6)
                      << "  " << spec.student << "\n";
        }
    });
    auto spec_shown = std::make_shared<std::string>();
    auto spec_show_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* pipe_show = pipeline->add_subcommand(
        "show", "One pipeline whole -- a named one or a spec file: its stages, datasets and gates");
    pipe_show->add_option("name", *spec_shown, "A name under training.pipelines, or a spec file")
        ->type_name(kPipelineValue)
        ->required();
    add_read_format(pipe_show, spec_show_format);
    pipe_show->callback([&context, spec_shown, spec_show_format]() {
        std::filesystem::path config_path;
        const harness::Config config = load_config_strict(context, config_path);
        // Read as a run reads it: a spec file first, then an entry.
        std::error_code code;
        const std::filesystem::path file = std::filesystem::is_regular_file(*spec_shown, code)
                                               ? std::filesystem::path{*spec_shown}
                                               : std::filesystem::path{};
        harness::PipelineSpec spec = resolve_pipeline_spec(config, *spec_shown);
        if (file.empty()) {
            spec.name = *spec_shown;  // the entry's name, which a run takes
        }
        if (*spec_show_format == ReadFormat::Json) {
            write_document(std::cout, operations::training_pipeline_spec_document(spec, file));
            return;
        }
        std::cout << spec.name << "  "
                  << (file.empty() ? std::string{"(training.pipelines entry)"} : file.string())
                  << "\nstudent: " << spec.student << "\n\n";
        std::size_t number = 1;
        std::size_t stage_width = 5;
        std::size_t dataset_width = 7;
        for (const harness::PipelineStageSpec& stage : spec.stages) {
            stage_width = std::max(stage_width, stage.name.size());
            dataset_width = std::max(dataset_width, stage.dataset.size());
        }
        const std::size_t index_width = std::to_string(spec.stages.size()).size();
        std::cout << pad("#", index_width) << "  " << pad("STAGE", stage_width) << "  "
                  << pad("DATASET", dataset_width) << "  GATE\n";
        std::string gate;
        for (const harness::PipelineStageSpec& stage : spec.stages) {
            gate += (gate.empty() ? "" : " + ") + stage.eval_suite;
            std::cout << pad(std::to_string(number++), index_width) << "  "
                      << pad(stage.name, stage_width) << "  " << pad(stage.dataset, dataset_width)
                      << "  " << gate << "\n";
        }
        std::cout << "\na stage passes when its GATE -- its own suite and every earlier stage's "
                     "-- scores 100%\n";
    });

    // ---- regime ------------------------------------------------------------
    CLI::App* regime = cmd->add_subcommand(
        "regime", "Distil a teacher into the student across kits: synth, pipeline, promote");
    regime->require_subcommand(1);
    auto regime_named = std::make_shared<std::string>();
    auto regime_file = std::make_shared<std::string>();
    auto regime_teacher = std::make_shared<std::string>();
    auto regime_student = std::make_shared<std::string>();
    auto regime_kits = std::make_shared<std::vector<std::string>>();
    auto regime_all = std::make_shared<bool>(false);
    auto regime_as = std::make_shared<std::string>();
    auto regime_count = std::make_shared<int>(0);
    auto regime_iters = std::make_shared<int>(0);
    auto regime_temperature = std::make_shared<double>(0.0);
    auto regime_max_tokens = std::make_shared<int>(4096);
    auto regime_judge = std::make_shared<std::string>();
    auto regime_no_promote = std::make_shared<bool>(false);
    auto regime_trainer = std::make_shared<std::string>();
    auto regime_dataset = std::make_shared<std::string>();
    // ---- regime list / show (42a) ---------------------------------------------
    auto regimes_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* regime_list = regime->add_subcommand(
        "list", "The regimes a run can name: shipped, seeded and your own, with their kits");
    add_read_format(regime_list, regimes_format);
    regime_list->callback([&context, regimes_format]() {
        std::filesystem::path config_path;
        const harness::Config config = load_config_strict(context, config_path);
        const training::RegimeBook book =
            training::regime_book(config, harness::training_regimes_dir());
        if (*regimes_format == ReadFormat::Json) {
            write_document(std::cout, training::to_json(book));
            return;
        }
        for (const std::string& problem : book.problems) {
            std::cerr << "[regime] skipped: " << problem << "\n";
        }
        if (book.regimes.empty()) {
            std::cout << "no regimes -- '" + harness::printed_program() +
                             " check --fix' seeds the shipped ones\n";
            return;
        }
        std::size_t width = 4;
        for (const training::RegimeEntry& entry : book.regimes) {
            width = std::max(width, entry.spec.name.size());
        }
        std::cout << pad("NAME", width) << "  " << pad("SOURCE", 7) << "  KITS  DESCRIPTION\n";
        for (const training::RegimeEntry& entry : book.regimes) {
            std::cout << pad(entry.spec.name, width) << "  "
                      << pad(std::string{training::to_string(entry.source)}, 7) << "  "
                      << pad(std::to_string(entry.spec.kits.size()), 4) << "  "
                      << entry.spec.description << "\n";
        }
    });
    auto regime_shown = std::make_shared<std::string>();
    auto regime_show_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* regime_show =
        regime->add_subcommand("show", "One regime whole: its kits in order and its tuning");
    regime_show->add_option("name", *regime_shown, "The regime")
        ->type_name(kRegimeValue)
        ->required();
    add_read_format(regime_show, regime_show_format);
    regime_show->callback([&context, regime_shown, regime_show_format]() {
        std::filesystem::path config_path;
        const harness::Config config = load_config_strict(context, config_path);
        const training::RegimeBook book =
            training::regime_book(config, harness::training_regimes_dir());
        const training::RegimeEntry* entry = book.find(*regime_shown);
        if (entry == nullptr) {
            fail_user(
                "no regime named '" + *regime_shown + "'" +
                (book.regimes.empty() ? std::string{} : " (there are: " + book.names() + ")"));
        }
        if (*regime_show_format == ReadFormat::Json) {
            write_document(std::cout, training::to_json(*entry));
            return;
        }
        const harness::RegimeSpec& spec = entry->spec;
        const auto number = [](double value) {
            std::ostringstream out;
            out << value;
            return out.str();
        };
        const auto or_kits = [](int value, const char* what) {
            return value == 0 ? std::string{"each kit's own "} + what : std::to_string(value);
        };
        std::cout << spec.name << "  " << training::to_string(entry->source)
                  << (entry->config ? "  (training.regimes entry)" : "")
                  << (entry->path.empty() ? std::string{} : "  " + entry->path.string()) << "\n";
        if (!spec.description.empty()) {
            std::cout << spec.description << "\n";
        }
        if (spec.kits.empty() &&
            (!spec.guard_suites.empty() || !spec.protocol_suite.empty() || !spec.dataset.empty())) {
            // A regime that trains the person's own split (61b): no kits,
            // no teacher, the protocol gate.
            std::cout << "\ndataset:     "
                      << (spec.dataset.empty()
                              ? std::string{"yours: --dataset <name>, a 'datasets holdout' split"}
                              : spec.dataset)
                      << "\ngate:        the protocol gate over " << training::kBundledProtocolSuite
                      << " and "
                      << (spec.protocol_suite.empty() ? std::string{"the split's held-out suite"}
                                                      : spec.protocol_suite)
                      << ", against the untuned base\n";
            if (!spec.guard_suites.empty()) {
                std::cout << "guards:      " << join(spec.guard_suites, ", ") << "\n";
            }
            std::cout << "loss:        "
                      << (spec.mask_prompt ? "the completions only (the prompt masked)"
                                           : "the whole text")
                      << "\n"
                      << "iters:       "
                      << (spec.iters == 0 ? std::string{"the trainer's default"}
                                          : std::to_string(spec.iters))
                      << "\n"
                      << "student:     "
                      << (spec.student.empty() ? std::string{"yours: --student <snapshot>"}
                                               : spec.student)
                      << "\n";
            return;
        }
        std::cout << "\nkits, in order:\n";
        for (std::size_t i = 0; i < spec.kits.size(); ++i) {
            std::cout << "  " << i + 1 << ". " << spec.kits.at(i) << "\n";
        }
        std::cout
            << "count:       " << or_kits(spec.count, "synth.count") << "\n"
            << "iters:       " << or_kits(spec.iters, "train.iters") << "\n"
            << "temperature: "
            << (spec.temperature == 0.0 ? std::string{"each kit's own"} : number(spec.temperature))
            << "\n"
            << "teacher:     "
            << (spec.teacher.empty() ? std::string{"yours: --teacher <backend>"} : spec.teacher)
            << "\n"
            << "student:     "
            << (spec.student.empty() ? std::string{"yours: --student <snapshot>"} : spec.student)
            << "\n";
    });

    CLI::App* regime_run = regime->add_subcommand(
        "run",
        "Run a regime: a dataset per kit from the teacher, one eval-gated pipeline, "
        "the last passing stage promoted");
    regime_run
        ->add_option("name", *regime_named,
                     "A regime by name -- a training.regimes entry, a spec under "
                     "training/regimes/, a shipped one ('train regime list') -- or a spec file "
                     "path")
        ->type_name(kRegimeValue);
    regime_run->add_option("--regime", *regime_file, "A regime spec file (YAML)")
        ->type_name(kPathValue);
    regime_run->add_option("--teacher", *regime_teacher, "The backend that synthesises the data")
        ->type_name(kBackendValue);
    regime_run
        ->add_option("--student", *regime_student,
                     "The snapshot to fine-tune: a directory, or a name under paths.hf_dir "
                     "or models/")
        ->type_name(kSnapshotValue);
    regime_run->add_option("--kit", *regime_kits, "A kit per stage, in order (repeatable)")
        ->type_name(kKitValue);
    regime_run->add_flag("--all-kits", *regime_all,
                         "Every installed kit, alphabetically (an explicit --kit list wins)");
    regime_run->add_option("--as", *regime_as, "Promote the last passing stage into this backend")
        ->type_name(kBackendValue);
    regime_run->add_option("--count", *regime_count,
                           "Examples per kit (default: each kit's synth.count)");
    regime_run->add_option("--iters", *regime_iters,
                           "Iterations per stage (default: each kit's train.iters)");
    regime_run->add_option("--temperature", *regime_temperature,
                           "The teacher's sampling temperature (default: each kit's)");
    regime_run->add_option("--max-tokens", *regime_max_tokens,
                           "The teacher's per-call token budget (default 4096)");
    regime_run
        ->add_option("--judge", *regime_judge,
                     "The backend that judges items without `expected` (default: "
                     "training.judge_backend)")
        ->type_name(kBackendValue);
    regime_run->add_flag("--no-promote", *regime_no_promote,
                         "Stop after the gated pipeline; promote by hand");
    regime_run->add_option("--trainer", *regime_trainer, "auto (default), mlx, peft, or mock")
        ->type_name(words_value(training::trainer_names()));
    regime_run
        ->add_option("--dataset", *regime_dataset,
                     "Train the split 'datasets holdout <name>' wrote, with no teacher: "
                     "<name>-train, gated on <name>.protocol and apogee-protocol")
        ->type_name(kDatasetNameValue);
    regime_run->callback([&context, regime_named, regime_file, regime_teacher, regime_student,
                          regime_kits, regime_all, regime_as, regime_count, regime_iters,
                          regime_temperature, regime_max_tokens, regime_judge, regime_no_promote,
                          regime_trainer, regime_dataset]() {
        std::filesystem::path config_path;
        const harness::Config config = load_config_strict(context, config_path);
        if (*regime_max_tokens <= 0) {
            fail_user("--max-tokens must be positive");
        }
        training::RegimeFlags flags;
        flags.teacher = *regime_teacher;
        flags.student = *regime_student;
        flags.kits = *regime_kits;
        flags.all_kits = *regime_all;
        flags.count = *regime_count;
        flags.promote_as = *regime_as;
        flags.iters = *regime_iters;
        flags.temperature = *regime_temperature;
        std::vector<std::string> installed;
        for (const training::KitSummary& kit : training::list_kits(harness::training_kits_dir())) {
            if (kit.error.empty()) {
                installed.push_back(kit.name);
            }
        }
        flags.dataset = *regime_dataset;
        harness::RegimeSpec spec = training::apply_regime_flags(
            resolve_regime_spec(config, *regime_file, *regime_named), flags, installed);
        // 61b: a regime with no kits that names a protocol suite or guards
        // trains a dataset -- the split `datasets holdout` wrote, found when
        // there is exactly one and none is named.
        if (spec.kits.empty() && spec.dataset.empty() &&
            (!spec.protocol_suite.empty() || !spec.guard_suites.empty())) {
            const std::vector<std::string> splits = holdout_splits();
            if (splits.size() != 1) {
                fail_user(std::string{splits.empty() ? "no held-out split"
                                                     : "more than one held-out split"} +
                          " -- pass --dataset <name>, the dataset 'datasets holdout' split (" +
                          (splits.empty() ? std::string{"none yet"} : join(splits, ", ")) + ")");
            }
            spec.dataset = splits.front() + std::string{training::kTrainPartSuffix};
            spec.protocol_suite = splits.front() + std::string{training::kProtocolSuiteSuffix};
        }
        const bool dataset_regime = training::trains_dataset(spec);

        // Every refusal before a teacher call: the teacher, the student, the
        // kits, the judge, the trainer, and for a promotion its converter.
        TeacherResolution teacher;
        if (!dataset_regime) {
            if (spec.teacher.empty()) {
                fail_user("no teacher -- pass --teacher <backend>, or set regime.teacher");
            }
            teacher = resolve_teacher(config, spec.teacher);
            if (teacher.key.empty()) {
                fail_user("teacher: " + teacher.error);
            }
        }
        if (spec.student.empty()) {
            fail_user("no student -- pass --student <snapshot>, or set regime.student");
        }
        const StudentResolution student = resolve_student(
            config, harness::models_dir(),
            snapshot_root(harness::models_dir(), context.config_path), spec.student);
        if (!student.error.empty()) {
            fail_user("student: " + student.error);
        }
        if (const std::string problem =
                training::validate_regime_kits(spec, harness::training_kits_dir());
            !problem.empty()) {
            fail_user(problem);
        }
        const TeacherResolution judge = resolve_judge(config, *regime_judge);
        const std::string trainer_name = choose_trainer(config, *regime_trainer, {});
        const std::unique_ptr<training::Trainer> trainer =
            make_trainer(config, trainer_name, "train regime run");
        const bool promoting = !*regime_no_promote && !spec.promote_as.empty();
        std::optional<training::Converter> convert;
        if (promoting) {
            if (spec.promote_as.find_first_of("/\\ \t") != std::string::npos) {
                fail_user("--as must be a plain backend name (got '" + spec.promote_as + "')");
            }
            const std::string key = configured_backend_key(config, spec.promote_as);
            const harness::BackendConfig* existing =
                key.empty() ? nullptr : config.find_backend(key);
            if (existing != nullptr && existing->type != harness::BackendType::LlamaCpp) {
                fail_user("'" + key + "' is a " + std::string{harness::to_string(existing->type)} +
                          " backend -- promote into an existing llamacpp entry, or a new name");
            }
            convert = make_converter(config, trainer_name);
        }
        const Providers providers{config, config_path};
        const std::vector<std::string> built = providers.harness.provider_names();
        if (!dataset_regime && std::ranges::find(built, teacher.key) == built.end()) {
            fail_user("teacher '" + teacher.key +
                      "' could not be built: " + providers.built.skipped_summary());
        }

        training::RegimeRequest request;
        // 61b: the dataset, the suites, the guards and where the candidate
        // is scored, each refused before anything is trained.
        DatasetRegimeInputs inputs;
        if (dataset_regime) {
            inputs = dataset_regime_inputs(config, config_path, spec, trainer_name);
            request.dataset = inputs.dataset;
            const training::TrainingStore anchor_store{harness::training_dir()};
            inputs.anchor = protocol_anchor(anchor_store, config, spec.promote_as, inputs.suites);
            request.protocol_gate = [&config, config_path, &spec, &inputs, trainer_name](
                                        const std::filesystem::path& base,
                                        const std::filesystem::path& adapter,
                                        const harness::CancellationToken& cancellation) {
                return regime_protocol_gate(config, config_path, spec, inputs, trainer_name, base,
                                            adapter, cancellation);
            };
        }
        request.spec = spec;
        request.kits_dir = harness::training_kits_dir();
        request.training_dir = harness::training_dir();
        std::string reserve_error;
        request.regime_run_id =
            training::new_run_id(harness::training_regime_dir(), std::chrono::system_clock::now(),
                                 training::kRegimeIdPrefix, reserve_error);
        if (request.regime_run_id.empty()) {
            fail_user(reserve_error);
        }
        request.work_dir = harness::training_regime_dir() / request.regime_run_id;
        request.base_model = student.path;
        if (!dataset_regime) {
            request.generate = make_teacher(providers.harness, teacher.key);
        }
        request.max_tokens = *regime_max_tokens;
        request.parallel = effective_parallel(teacher, 4);
        request.trainer = trainer.get();
        if (!judge.key.empty()) {
            request.judge_backend = judge.key;
            request.judge = make_judge(providers.harness, judge.key);
        }
        request.gate_mode = training::gate_mode_from_string(config.training.effective_gate_mode());
        PipelineConsole console{dataset_regime ? std::size_t{1} : spec.kits.size()};
        // The regime's pipeline's event log (65c): the stream a log-only
        // reporter writes beside the console, as a text pipeline run's is.
        PipelineEventLog log{"train regime run"};
        PipelineRelay relay{log.events()};
        request.on_message = [&console, &log](std::string_view text) {
            console(training::PipelineProgress{.stage_index = -1, .message = std::string{text}});
            log.events().on_notice(text);
        };
        request.on_progress = [&console, &relay](const training::PipelineProgress& progress) {
            console(progress);
            relay.progress(progress);
        };
        request.on_manifest = [&relay](const training::PipelineRunManifest& manifest) {
            relay.manifest(manifest);
        };
        request.on_locked = [&log](const std::filesystem::path& dir) { log.open(dir); };
        request.on_finished = [&log, &config](const training::PipelineOutcome& outcome) {
            events_document(log.events(), outcome.manifest.pipeline_run_id, config);
            if (outcome.cancelled || !outcome.ok) {
                log.events().emit_error(outcome.cancelled ? std::string{"cancelled"}
                                                          : outcome.error);
            }
            log.close();
        };
        const InterruptScope interrupt;
        request.cancellation = InterruptScope::token();
        std::string kits;
        for (const std::string& kit : spec.kits) {
            kits += (kits.empty() ? "" : " -> ") + kit;
        }
        const std::string header =
            dataset_regime
                ? "[regime] " + spec.name + " as " + request.regime_run_id + ": dataset " +
                      spec.dataset + " -> student " + student.path.filename().string() + " (" +
                      trainer_name + "); gate: the protocol gate over " +
                      join(inputs.suite_labels, " + ") +
                      (inputs.guards.empty() ? std::string{}
                                             : ", guards " + join(inputs.guard_labels, ", ")) +
                      (promoting ? "; promote as " + spec.promote_as : std::string{})
                : "[regime] " + spec.name + " as " + request.regime_run_id + ": teacher " +
                      teacher.key + " -> student " + student.path.filename().string() + " (" +
                      trainer_name + "); kits " + kits +
                      (promoting ? "; promote as " + spec.promote_as : std::string{});
        std::cerr << header << "\n";
        log.events().on_notice(header);
        const training::RegimeOutcome outcome = training::run_regime(request);
        console.finish();
        if (outcome.cancelled) {
            std::cerr << "[regime] cancelled; the work directory is kept at "
                      << request.work_dir.string() << "\n";
            throw CLI::RuntimeError(kCancelled);
        }
        for (const training::RegimeKitResult& kit : outcome.kits) {
            std::cout << "kit " << kit.kit << ": " << kit.examples << " example(s) in " << kit.calls
                      << " call(s) -> " << kit.dataset.string() << "\n";
        }
        if (outcome.pipeline.has_value()) {
            print_pipeline_summary(outcome.pipeline->manifest, nullptr);
        }
        if (!outcome.ok) {
            std::cerr << "apogee train: regime " << spec.name << ": " << outcome.error << "\n";
            if (!dataset_regime) {
                std::cerr << "  the synthesised data and suites are kept at "
                          << request.work_dir.string() << "\n";
            }
            throw CLI::RuntimeError(kBackendError);
        }
        if (!promoting) {
            if (!outcome.promote_run_id.empty()) {
                std::cout << "\nRegime complete. Promote when ready:\n  "
                          << promote_as_backend(outcome.promote_run_id) << "\n";
            }
            return;
        }
        if (outcome.promote_run_id.empty()) {
            fail_user("the pipeline completed but no stage passed -- nothing to promote");
        }
        const training::TrainingStore store{harness::training_dir()};
        const training::RunManifest final_stage = require_manifest(store, outcome.promote_run_id);
        PromoteRequest promote_request;
        promote_request.backend = spec.promote_as;
        std::cerr << "[regime] promoting " << outcome.promote_run_id << " as " << spec.promote_as
                  << "\n";
        const PromoteOutcome result = promote_run(
            config, config_path, store, final_stage, *trainer, *convert, promote_request,
            [](std::string_view text) { std::cerr << "[promote] " << text << "\n"; },
            InterruptScope::token());
        if (result.cancelled) {
            throw CLI::RuntimeError(kCancelled);
        }
        if (!result.ok) {
            std::cerr << "apogee train: regime " << spec.name << ": promote: " << result.error
                      << "\n  promote by hand: "
                      << harness::render({.verbs = {"train", "promote"},
                                          .parts = {harness::operand(outcome.promote_run_id),
                                                    harness::option("--as", spec.promote_as)}})
                      << "\n";
            throw CLI::RuntimeError(result.refused ? kUserError : kBackendError);
        }
        std::cout << "\nregime " << spec.name << " complete -- " << result.backend_key
                  << " is now v" << result.version
                  << (result.target == training::PromoteTarget::Mlx ? "\n  mlx: " : "\n  gguf: ")
                  << result.weights_path << "\n\nChat with it:\n  " << chat_with(result.backend_key)
                  << "\n";
    });

    // ---- cycle -------------------------------------------------------------
    CLI::App* cycle = cmd->add_subcommand(
        "cycle", "The unattended, scheduler-invoked loop: one gated pass per run");
    cycle->require_subcommand(1);
    auto cycle_source = std::make_shared<std::string>();
    CLI::App* cycle_run = cycle->add_subcommand(
        "run",
        "One gated pass: collect, merge, run the cycle's pipeline, gate against the "
        "last pass and the anchor, promote or discard");
    cycle_run
        ->add_option("--source", *cycle_source,
                     "A queue directory for this run, replacing the first directory source")
        ->type_name(kPathValue);
    // The pass's narration as events, the cycle's status document last (55h).
    auto cycle_format = std::make_shared<JobFormat>(JobFormat::Text);
    add_job_format(cycle_run, cycle_format, false, kCycleStreamLast);
    cycle_run->callback([&context, cycle_source, cycle_format]() {
        run_as_pipeline_job(*cycle_format, "train cycle run", [&]() {
            std::filesystem::path config_path;
            const harness::Config config = load_config_strict(context, config_path);
            const harness::CycleConfig& settings = config.training.cycle;
            if (!settings.configured()) {
                fail_user(
                    "training.cycle is not configured: it needs 'pipeline' (a "
                    "training.pipelines "
                    "entry or a spec file), 'backend' (where a passing cycle promotes) and at "
                    "least one entry under 'sources' -- see the training block in the starter "
                    "config (" +
                    harness::printed_program() + " config init)");
            }
            const harness::PipelineSpec spec = resolve_pipeline_spec(config, settings.pipeline);
            // The datasets are the merged sources; only the suites are resolved.
            const PipelineInputs inputs = resolve_pipeline_inputs(config, context, spec, false);
            const TeacherResolution judge = resolve_judge(config, settings.judge_backend);
            const std::string trainer_name = choose_trainer(config, {}, {});
            const std::unique_ptr<training::Trainer> trainer =
                make_trainer(config, trainer_name, "train cycle run");
            const training::Converter convert = make_converter(config, trainer_name);
            {
                PromoteRequest probe;
                probe.backend = settings.backend;
                if (probe.backend.find_first_of("/\\ \t") != std::string::npos) {
                    fail_user("training.cycle.backend must be a plain backend name");
                }
                const std::string key = configured_backend_key(config, settings.backend);
                const harness::BackendConfig* existing =
                    key.empty() ? nullptr : config.find_backend(key);
                if (existing != nullptr && existing->type != harness::BackendType::LlamaCpp) {
                    fail_user("training.cycle.backend '" + key + "' is a " +
                              std::string{harness::to_string(existing->type)} +
                              " backend, not a llamacpp one");
                }
            }
            std::optional<Providers> providers;
            if (!judge.key.empty()) {
                providers.emplace(config, config_path);
            }
            std::optional<LoadedSessions> sessions;
            // A member a source names (63g): their chats, only with their
            // own recorded consent -- refused by name before anything runs.
            std::map<std::string, LoadedSessions> members;
            std::map<std::string, std::string> member_ids;
            for (const harness::CycleSourceConfig& source : settings.sources) {
                if (source.type != "sessions") {
                    continue;
                }
                if (source.person.empty()) {
                    if (!sessions.has_value()) {
                        sessions = load_session_views();
                    }
                    continue;
                }
                if (members.contains(source.person)) {
                    continue;
                }
                std::string error;
                const std::optional<std::string> id = person_for(config_path, source.person, error);
                if (!id.has_value()) {
                    fail_user("training.cycle.sources: " + error);
                }
                try {
                    members.emplace(source.person, id->empty()
                                                       ? load_session_views()
                                                       : load_session_views(*id, source.person));
                } catch (const std::runtime_error& e) {
                    fail_user(std::string{"training.cycle.sources: "} + e.what());
                }
                member_ids.emplace(source.person, *id);
            }

            training::CycleRequest request;
            request.config = settings;
            request.cycle_dir = harness::training_cycle_dir();
            request.training_dir = harness::training_dir();
            request.spec = &spec;
            request.stages = inputs.stages;
            request.base_model = inputs.base_model;
            request.source_override = *cycle_source;
            if (sessions.has_value()) {
                request.sessions = sessions->views;
            }
            if (sessions.has_value() || !members.empty()) {
                // Mined lines are scrubbed first (61a), the admin token too.
                const SessionScrub scrub = cli_session_scrub(config_path);
                request.scrub_finder = scrub.find();
                request.scrub_paths = scrub.paths;
            }
            for (const auto& [word, loaded] : members) {
                request.person_sessions[word] =
                    training::PersonSessions{.id = member_ids[word], .views = loaded.views};
            }
            request.trainer = trainer.get();
            if (!judge.key.empty()) {
                request.judge_backend = judge.key;
                request.judge = make_judge(providers->harness, judge.key);
            }
            request.gate_mode =
                training::gate_mode_from_string(config.training.effective_gate_mode());
            const training::TrainingStore store{harness::training_dir()};
            const InterruptScope interrupt;
            request.cancellation = InterruptScope::token();
            JobStream* const job = JobStream::current();
            request.promote = [&](std::string_view run_id) {
                training::CyclePromotion promotion;
                std::string error;
                const std::optional<training::RunManifest> manifest =
                    training::read_manifest(store.run_dir(run_id), error);
                if (!manifest.has_value()) {
                    promotion.error = error;
                    return promotion;
                }
                PromoteRequest promote_request;
                promote_request.backend = settings.backend;
                const PromoteOutcome result = promote_run(
                    config, config_path, store, *manifest, *trainer, convert, promote_request,
                    [job](std::string_view text) {
                        if (job != nullptr) {
                            job->events().on_notice("[promote] " + std::string{text});
                            return;
                        }
                        std::cerr << "[promote] " << text << "\n";
                    },
                    InterruptScope::token());
                promotion.ok = result.ok;
                promotion.error = result.error;
                promotion.version = result.version;
                promotion.weights_path = result.weights_path;
                return promotion;
            };
            // A stream's narration is `pass` events and the relay's (55h); a
            // person's, the console's. The pass's pipeline's event log (65c)
            // keeps the stream -- the job's, or a log-only reporter's beside
            // the console -- from its `job` line to its pipeline's end: the
            // lines after it are the cycle's, said once the pipeline's lock
            // is let go, and read with `train cycle status`.
            PipelineEventLog log{"train cycle run"};
            PipelineRelay relay{log.events()};
            std::optional<PipelineConsole> console;
            if (job == nullptr) {
                console.emplace(spec.stages.size());
            }
            request.on_message = [&log, &console](std::string_view state, std::string_view text) {
                log.events().emit_pass(state, text);
                if (console.has_value()) {
                    (*console)(training::PipelineProgress{.stage_index = -1,
                                                          .message = std::string{text}});
                }
            };
            request.on_progress = [&relay, &console](const training::PipelineProgress& progress) {
                relay.progress(progress);
                if (console.has_value()) {
                    (*console)(progress);
                }
            };
            request.on_manifest = [&relay](const training::PipelineRunManifest& manifest) {
                relay.manifest(manifest);
            };
            request.on_locked = [&log](const std::filesystem::path& dir) { log.open(dir); };
            request.on_finished = [&log](const training::PipelineOutcome& /*outcome*/) {
                log.close();
            };
            const training::CycleOutcome outcome = training::run_cycle(request);
            if (console.has_value()) {
                console->finish();
            }
            if (outcome.halt_kept) {
                // A halt taken while the pass ran (M30): said where the pass's
                // narration goes, never as a `pass` of state `halted`, which is
                // the breaker's.
                const std::string kept = training::halt_kept_notice(outcome.history);
                if (job != nullptr) {
                    job->events().on_notice(kept);
                } else {
                    std::cerr << kept << "\n";
                }
            }
            if (job != nullptr && (outcome.ok || outcome.cancelled)) {
                // The cycle's own read, once the pass got under way: what `train
                // cycle status --output-format json` prints. A pass refused before
                // it began sends none.
                std::string unreadable;
                if (const nlohmann::json document =
                        operations::training_cycle_document(config, unreadable);
                    unreadable.empty() && !document.is_null()) {
                    job->events().emit_document(document);
                }
            }
            if (outcome.cancelled) {
                std::cerr << "[cycle] cancelled before an outcome was recorded\n";
                if (job != nullptr) {
                    job->failed("cancelled before an outcome was recorded");
                }
                throw CLI::RuntimeError(kCancelled);
            }
            if (!outcome.ok) {
                fail_user(outcome.error);
            }
            const training::CycleRunRecord& record = *outcome.record;
            // A stream's outcome is its `pass` events and its document.
            if (record.gate == training::kGateSkipped) {
                if (job == nullptr) {
                    std::cout << "cycle skipped -- " << record.gate_reason << "\n";
                }
                return;
            }
            if (record.gate == training::kGateFail) {
                if (job != nullptr) {
                    // Said on stderr too, as a pipeline's failure is (M30).
                    const std::string failed = "cycle FAILED -- " + record.gate_reason;
                    std::cerr << "apogee train: " << failed << "\n";
                    job->failed(failed);
                    throw CLI::RuntimeError(kBackendError);
                }
                std::cout << "cycle FAILED -- " << record.gate_reason
                          << "\n  the candidate was discarded; nothing reached inference\n";
                if (outcome.halted_now) {
                    std::cout << "  " << outcome.history.halt_reason
                              << "\n  the loop is halted: fix the data or the suite, then '" +
                                     harness::printed_program() + " train cycle resume'\n";
                }
                throw CLI::RuntimeError(kBackendError);
            }
            if (job != nullptr) {
                return;
            }
            std::cout << "cycle PASSED -- " << settings.backend << " promoted to v"
                      << record.promoted_version << " (" << percent(record.cycle_score) << ")\n"
                      << "  history: " << training::history_path(request.cycle_dir).string()
                      << "\n";
        });
    });

    CLI::App* cycle_status = cycle->add_subcommand("status", "The cycle's history and anchor");
    auto cycle_status_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    add_read_format(cycle_status, cycle_status_format);
    cycle_status->callback([&context, cycle_status_format]() {
        if (*cycle_status_format == ReadFormat::Json) {
            // The body `GET /v1/admin/training/cycle` serves (55h): before the
            // first pass, the empty history with `recorded` false (65a).
            std::string error;
            const nlohmann::json document = operations::training_cycle_document(
                operations::config_for_reads(harness::resolve_config_path(context.config_path)),
                error);
            if (!error.empty()) {
                fail_user("the cycle history is unreadable: " + error);
            }
            write_document(std::cout, document);
            return;
        }
        const harness::Config config = load_config_or_default(context);
        const std::filesystem::path cycle_dir = harness::training_cycle_dir();
        std::string error;
        const training::CycleHistory history =
            training::load_history(cycle_dir, config.training.cycle.backend, error);
        if (!error.empty()) {
            fail_user("the cycle history is unreadable: " + error);
        }
        if (!training::history_exists(cycle_dir)) {
            std::cout << "no cycle runs yet"
                      << (config.training.cycle.configured()
                              ? " -- '" + harness::printed_program() +
                                    " train cycle run' performs one gated pass"
                              : " -- configure training.cycle first")
                      << "\n";
            // A first pass killed before it wrote any history (57g).
            if (const std::string stale =
                    training::stale_lock_text(training::cycle_lock_state(cycle_dir));
                !stale.empty()) {
                std::cout << "  " << stale << "\n";
            }
            return;
        }
        print_cycle_history(history, training::cycle_lock_state(cycle_dir));
    });

    CLI::App* cycle_halt = cycle->add_subcommand(
        "halt", "Halt the loop: every 'cycle run' refuses until 'cycle resume'");
    cycle_halt->callback([&context]() {
        const harness::Config config = load_config_or_default(context);
        const std::filesystem::path cycle_dir = harness::training_cycle_dir();
        // Written under the history's own lock, never the one a pass holds
        // for as long as it runs: a pass running now keeps the halt (M30).
        bool already = false;
        std::string reason;
        const training::HistoryUpdate update = training::update_history(
            cycle_dir, config.training.cycle.backend, [&](training::CycleHistory& history) {
                already = history.halted;
                reason = history.halt_reason;
                if (!already) {
                    training::halt_cycle(history, "halted by 'apogee train cycle halt'");
                }
                return !already;
            });
        if (!update.error.empty()) {
            fail_user(update.error);
        }
        if (already) {
            std::cout << "already halted: " << reason
                      << "\n  '" + harness::printed_program() + " train cycle resume' clears it\n";
            return;
        }
        std::cout << "cycle halted -- '" + harness::printed_program() +
                         " train cycle run' refuses until '" + harness::printed_program() +
                         " train cycle resume'\n";
        // A pass is said only when one is running (57g); a dead one's lock
        // is said as what it is.
        if (const training::CycleLockState lock = training::cycle_lock_state(cycle_dir);
            lock.running()) {
            std::cout << "  the pass running now finishes, and keeps the halt\n";
        } else if (lock.stale()) {
            std::cout << "  " << training::stale_lock_text(lock) << "\n";
        }
    });

    CLI::App* cycle_resume = cycle->add_subcommand(
        "resume", "Clear a halt (manual or the circuit breaker) and the failure count");
    cycle_resume->callback([&context]() {
        const harness::Config config = load_config_or_default(context);
        const std::filesystem::path cycle_dir = harness::training_cycle_dir();
        if (!training::history_exists(cycle_dir)) {
            std::cout << "no cycle history yet -- nothing to resume\n";
            return;
        }
        // Under the history's own lock, as `halt` writes (M30): a pass
        // running now keeps the reset count.
        std::string reason;
        bool was_halted = false;
        const training::HistoryUpdate update = training::update_history(
            cycle_dir, config.training.cycle.backend, [&](training::CycleHistory& history) {
                reason = history.halt_reason;
                was_halted = training::resume_cycle(history);
                return true;
            });
        if (!update.error.empty()) {
            fail_user(update.error);
        }
        if (was_halted) {
            std::cout << "cycle resumed (was halted: " << reason
                      << "); the failure count is reset\n";
        } else {
            std::cout << "the cycle was not halted; the failure count is reset\n";
        }
    });
}

}  // namespace apogee::commands
