#include "cli/train.h"

#include <CLI/CLI.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "cli/registry.h"
#include "cli/root.h"
#include "contracts/behavior.h"
#include "contracts/config_edit.h"
#include "modelstore/mlx_info.h"
#include "modelstore/sidecar.h"
#include "modelstore/snapshot.h"
#include "support/env_guard.h"
#include "support/gguf_builder.h"
#include "training/python_env.h"

/// `apogee train setup` refusals -- an interpreter named in the config that
/// does not exist, an unknown requirement set, a bad trainer name -- each
/// before anything is created. The real creation runs in the shell
/// lifecycle test against the host's python3.
namespace {

struct Fixture {
    apogee::testing::TempDir home{"train-cli-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::path config_path = home.path() / "config" / "config.yaml";

    explicit Fixture(std::string_view config = "backends:\n  local:\n    type: mock\n") {
        std::filesystem::create_directories(config_path.parent_path());
        std::ofstream{config_path, std::ios::binary} << config;
    }

    int run(const std::vector<std::string>& args, std::string* err) const {
        std::ostringstream captured_out;
        std::ostringstream captured_err;
        std::streambuf* old_out = std::cout.rdbuf(captured_out.rdbuf());
        std::streambuf* old_err = std::cerr.rdbuf(captured_err.rdbuf());
        int code = -1;
        try {
            apogee::commands::RootCommand root{apogee::commands::default_registry()};
            std::vector<std::string> full{"--config", config_path.string()};
            full.insert(full.end(), args.begin(), args.end());
            std::vector<const char*> argv{"apogee"};
            for (const std::string& arg : full) {
                argv.push_back(arg.c_str());
            }
            code = root.run(static_cast<int>(argv.size()), argv.data());
        } catch (...) {
            std::cout.rdbuf(old_out);
            std::cerr.rdbuf(old_err);
            throw;
        }
        std::cout.rdbuf(old_out);
        std::cerr.rdbuf(old_err);
        *err = captured_err.str();
        return code;
    }
};

}  // namespace

TEST_CASE(
    "train setup refuses a configured interpreter that does not exist, before creating "
    "anything",
    "[commands][train][setup]") {
    const Fixture fixture{
        "training:\n  python: /no/such/python3\nbackends:\n  local:\n    type: mock\n"};
    std::string err;
    CHECK(fixture.run({"train", "setup"}, &err) == 1);
    CHECK(err.find("/no/such/python3") != std::string::npos);
    CHECK(err.find("training.python") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.home.path() / "training" / "venv"));
}

TEST_CASE("train setup refuses an unknown requirement set and a bad trainer by name",
          "[commands][train][setup]") {
    const Fixture fixture;
    std::string err;
    CHECK(fixture.run({"train", "setup", "--with", "nope"}, &err) == 1);
    CHECK(err.find("unknown requirement set 'nope'") != std::string::npos);
    CHECK(err.find("prepare, mlx, peft, convert") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.home.path() / "training" / "venv"));

    // The interpreter is located before the trainer name is judged, so a
    // host with no python3 still refuses -- with one message or the other.
    CHECK(fixture.run({"train", "setup", "--trainer", "bogus"}, &err) == 1);
    CHECK((err.find("--trainer must be") != std::string::npos ||
           err.find("python") != std::string::npos));
}

TEST_CASE("train setup --with's help names every requirement set, from the one set list",
          "[commands][train][setup][m23]") {
    // M23: the help was a hand-written list that went stale as the MLX track
    // added sets. Built from the table, every set is named in its order, with
    // what it is for, the opt-in ones said to be.
    CLI::App app{"apogee"};
    const apogee::commands::RootContext context;
    apogee::commands::TrainCommand{}.bind(app, context);
    const CLI::Option* with =
        app.get_subcommand("train")->get_subcommand("setup")->get_option("--with");
    REQUIRE(with != nullptr);
    const std::string help = with->get_description();
    CHECK(help == apogee::commands::setup_with_help());
    std::size_t at = 0;
    for (const std::string_view name : apogee::training::requirement_set_names()) {
        const apogee::training::RequirementSet set =
            *apogee::training::requirement_set_from_string(name);
        const std::string said = std::string{name} + " (" +
                                 std::string{apogee::training::set_purpose(set)} +
                                 (apogee::training::set_opt_in(set) ? "; opt-in)" : ")");
        INFO(said);
        const std::size_t found = help.find(said, at);
        REQUIRE(found != std::string::npos);  // each one, in the table's order
        at = found + said.size();
    }
    // The track's sets, by name, so the walk above cannot pass over an empty list.
    for (const std::string_view set :
         {"mlx-vlm (", "mlx-embeddings (", "mlx-video (", "mlx-audio (", "voice (", "video ("}) {
        CHECK(help.find(set) != std::string::npos);
    }
    CHECK(help.find("mlx-video (Wan on MLX, built from GitHub; opt-in)") != std::string::npos);
    CHECK(help.find("mlx-audio (Kokoro on MLX; opt-in)") != std::string::npos);
    // Its value list is the table's too.
    CHECK(with->get_type_name().find("mlx-audio") != std::string::npos);
}

TEST_CASE("the trainer detection names its reason when nothing fits", "[commands][train][setup]") {
    std::string reason;
    const std::string trainer = apogee::commands::detect_trainer(reason);
    if (trainer.empty()) {
        CHECK(reason.find("nvidia-smi") != std::string::npos);
    } else {
        CHECK((trainer == "mlx" || trainer == "peft"));
        CHECK(reason.empty());
    }
}

// ---------------------------------------------------------------------------
// The run item: `train run|eval|promote|rollback|versions|status` on the mock
// trainer through the real command tree, with the scripted mock as the judge.
// ---------------------------------------------------------------------------

#include <nlohmann/json.hpp>

#include "backends/adapters.h"
#include "contracts/assets.h"
#include "contracts/layout.h"
#include "contracts/sha256.h"
#include "models/quantize.h"
#include "training/manifest.h"
#include "training/store.h"
#include "training/trainer.h"

namespace {

std::string read_file(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

void write_file(const std::filesystem::path& path, std::string_view content) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream{path, std::ios::binary} << content;
}

/// A home with a seeded layout, a snapshot named `tiny`, a template dataset,
/// and a scripted mock judge whose verdict the config's `judge.json` holds.
struct RunFixture {
    Fixture base;
    std::filesystem::path home = base.home.path();
    std::filesystem::path training = home / "training";
    /// The student, where the model store keeps a SafeTensors set.
    std::filesystem::path student = home / "models" / "tiny" / "safetensors" / "aaaaaaaaaaaa";

    /// The GGUF a promoted version's ledger entry records -- in the model
    /// store, beside the base model it was trained from.
    [[nodiscard]] std::filesystem::path version_file(std::string_view backend, int version) const {
        const std::optional<apogee::training::VersionLedger> ledger =
            apogee::training::TrainingStore{training}.list_versions(backend);
        if (!ledger.has_value() || ledger->find(version) == nullptr) {
            return {};
        }
        return std::filesystem::path{ledger->find(version)->gguf_path};
    }

    explicit RunFixture(std::string verdict = "A", std::string extra_config = {}) {
        write_file(home / "judge.json",
                   nlohmann::json{{"turns", nlohmann::json::array({{{"text", verdict}}})}}.dump());
        std::string config = "models:\n  default: judge\nbackends:\n";
        config +=
            "  judge:\n    type: mock\n    model_path: " + (home / "judge.json").string() + "\n";
        config += "  vendor:\n    type: claude-cli\n";
        config += "  cloud:\n    type: anthropic\n    model: claude\n";
        config += extra_config;
        write_file(base.config_path, config);
        REQUIRE(apogee::harness::seed_data_directory(home).ok());
        write_file(student / "config.json",
                   R"({"architectures": ["LlamaForCausalLM"], "model_type": "llama"})");
        write_file(student / "model.safetensors", "w");
        write_file(training / "datasets" / "starter.jsonl",
                   "{\"messages\": [{\"role\": \"user\", \"content\": \"hi\"}, "
                   "{\"role\": \"assistant\", \"content\": \"hello\"}]}\n");
        write_file(
            home / "suite.jsonl",
            "{\"prompt\": \"say hello\", \"expected\": \"hello\"}\n{\"prompt\": \"free\"}\n");
    }

    int run(const std::vector<std::string>& args, std::string* out = nullptr,
            std::string* err = nullptr) const {
        std::ostringstream captured_out;
        std::ostringstream captured_err;
        std::istringstream fed{std::string{}};
        std::streambuf* old_out = std::cout.rdbuf(captured_out.rdbuf());
        std::streambuf* old_err = std::cerr.rdbuf(captured_err.rdbuf());
        std::streambuf* old_in = std::cin.rdbuf(fed.rdbuf());
        int code = -1;
        try {
            apogee::commands::RootCommand root{apogee::commands::default_registry()};
            std::vector<std::string> full{"--config", base.config_path.string()};
            full.insert(full.end(), args.begin(), args.end());
            std::vector<const char*> argv{"apogee"};
            for (const std::string& arg : full) {
                argv.push_back(arg.c_str());
            }
            code = root.run(static_cast<int>(argv.size()), argv.data());
        } catch (...) {
            std::cout.rdbuf(old_out);
            std::cerr.rdbuf(old_err);
            std::cin.rdbuf(old_in);
            throw;
        }
        std::cout.rdbuf(old_out);
        std::cerr.rdbuf(old_err);
        std::cin.rdbuf(old_in);
        if (out != nullptr) {
            *out = captured_out.str();
        }
        if (err != nullptr) {
            *err = captured_err.str();
        }
        return code;
    }

    /// A complete mock run, its id.
    std::string trained(int iters = 5) const {
        std::string err;
        REQUIRE(run({"train", "run", "tiny", "--dataset", "starter", "--trainer", "mock", "--iters",
                     std::to_string(iters)},
                    nullptr, &err) == 0);
        const std::vector<apogee::training::RunSummary> runs =
            apogee::training::TrainingStore{training}.list_runs();
        REQUIRE_FALSE(runs.empty());
        return runs.front().id;
    }

    std::string evaluated(const std::string& id, std::vector<std::string> extra = {}) const {
        std::vector<std::string> args{"train", "eval", id, "--suite",
                                      (home / "suite.jsonl").string()};
        args.insert(args.end(), extra.begin(), extra.end());
        std::string out;
        std::string err;
        REQUIRE(run(args, &out, &err) == 0);
        return out;
    }

    apogee::training::RunManifest manifest(const std::string& id) const {
        std::string error;
        const auto m = apogee::training::read_manifest(training / "runs" / id, error);
        REQUIRE(m.has_value());
        return *m;
    }
};

}  // namespace

TEST_CASE("a promote's set-backend doors on a backend the editors refuse name the rename first",
          "[commands][train][promote][adapters][M50]") {
    // CLI-M50: `foo@home` and `bare@home` are outside 55f's rule, so in the
    // JSONC config every editor refuses them (57e) and only `rename-backend`
    // reaches them; the door reads neither the config nor its format, so on
    // this YAML one too each door naming `config set-backend` says it first.
    const std::string pin(64, 'a');
    const RunFixture fixture{"A",
                             "  foo@home:\n    type: llamacpp\n    model_path: /srv/base-F16.gguf\n"
                             "    adapters:\n      - path: /srv/loras/tone.gguf\n"
                             "        base_sha256: " +
                                 pin + "\n  bare@home:\n    type: llamacpp\n"};
    const std::string id = fixture.trained();
    (void)fixture.evaluated(id);
    const std::string config = read_file(fixture.base.config_path);
    std::string out;
    std::string err;
    CHECK(fixture.run({"train", "promote", id, "--as", "foo@home"}, &out, &err) == 1);
    CHECK(err.find("'foo@home' applies adapters over its model_path (/srv/loras/tone.gguf), and a "
                   "merged version would replace that base under them -- take them off first: "
                   "rename it first: apogee config rename-backend foo@home <new name>, then apogee "
                   "config set-backend <new name> --adapters \"\", or promote under a new "
                   "name") != std::string::npos);
    CHECK(fixture.run({"train", "promote", id, "--as", "bare@home", "--adapter"}, &out, &err) == 1);
    CHECK(
        err.find(
            "adapters apply over the entry's model_path, and 'bare@home' names none -- to "
            "set it, rename it first: apogee config rename-backend bare@home <new name>, "
            "then apogee config set-backend <new name> --model-path <base>, then promote into <new "
            "name>") != std::string::npos);
    CHECK(read_file(fixture.base.config_path) == config);
}

TEST_CASE("a merged promote into an entry applying hand-pinned adapters is refused before a fuse",
          "[commands][train][promote][adapters]") {
    // 57i, finding 2: adapters added by hand (`config set-backend
    // --adapters`) are beyond the ledger `target_conflict` reads, and the
    // promote moved model_path under them -- every later load refused by
    // `adapter_refusal`, nothing having warned. A merged version replaces the
    // base they were trained over, so no re-pin fits: the doors are taking
    // them off, or another name.
    const std::string pin(64, 'a');
    const RunFixture fixture{"A",
                             "  foo:\n    type: llamacpp\n    model_path: /srv/base-F16.gguf\n"
                             "    adapters:\n      - path: /srv/loras/tone.gguf\n"
                             "        base_sha256: " +
                                 pin +
                                 "\n  bar:\n    type: mlx\n    model_path: /srv/base-mlx\n"
                                 "    adapters:\n      - path: /srv/loras/tone-mlx\n"
                                 "        base_sha256: " +
                                 pin + "\n"};
    const std::string id = fixture.trained();
    (void)fixture.evaluated(id);
    const std::string config = read_file(fixture.base.config_path);
    std::string out;
    std::string err;
    CHECK(fixture.run({"train", "promote", id, "--as", "foo"}, &out, &err) == 1);
    CHECK(err.find("'foo' applies adapters over its model_path (/srv/loras/tone.gguf), and a "
                   "merged version would replace that base under them -- take them off first: "
                   "apogee config set-backend foo --adapters \"\", or promote under a new "
                   "name") != std::string::npos);
    // An MLX entry's adapter directories the same.
    CHECK(fixture.run({"train", "promote", id, "--as", "bar"}, &out, &err) == 1);
    CHECK(err.find("'bar' applies adapters over its model_path (/srv/loras/tone-mlx), and a "
                   "merged version would replace that base under them") != std::string::npos);
    // Nothing fused, stored or recorded -- refused under the promotion's
    // lock (57g), no ledger written -- and the config byte for byte.
    CHECK(read_file(fixture.base.config_path) == config);
    const apogee::training::TrainingStore store{fixture.training};
    CHECK_FALSE(store.list_versions("foo").has_value());
    CHECK_FALSE(store.list_versions("bar").has_value());
    CHECK_FALSE(std::filesystem::exists(fixture.home / "models" / "tiny" / "gguf"));
    CHECK_FALSE(std::filesystem::exists(fixture.training / "runs" / id / "fused"));

    // The first door, then the same promote: it lands.
    REQUIRE(fixture.run({"config", "set-backend", "foo", "--adapters", ""}, &out, &err) == 0);
    REQUIRE(fixture.run({"train", "promote", id, "--as", "foo"}, &out, &err) == 0);
    CHECK(out.find("updated backend foo -> v1") != std::string::npos);
    CHECK(
        apogee::harness::load_config(fixture.base.config_path).backends.at("foo").adapters.empty());
}

TEST_CASE(
    "train run on the mock writes a running manifest that ends complete, with the status "
    "line seen and the dataset hashed",
    "[commands][train][run]") {
    const RunFixture fixture;
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"train", "run", "tiny", "--dataset", "starter", "--trainer", "mock",
                         "--iters", "4", "--method", "qlora", "--mask-prompt"},
                        &out, &err) == 0);
    CHECK(err.find("iter 4/4") != std::string::npos);
    CHECK(err.find("[train] run ") != std::string::npos);
    CHECK(out.find("complete") != std::string::npos);
    CHECK(out.find("apogee train eval") != std::string::npos);
    const std::string id = apogee::training::TrainingStore{fixture.training}.list_runs().front().id;
    const apogee::training::RunManifest m = fixture.manifest(id);
    CHECK(m.status == "complete");
    CHECK(m.trainer == "mock");
    CHECK(m.method == "qlora");
    CHECK(m.iters == 4);
    CHECK(m.iterations == 4);
    CHECK(m.mask_prompt);
    CHECK(m.base_model == fixture.student.string());
    CHECK(m.dataset == (fixture.training / "datasets" / "starter.jsonl").string());
    CHECK(m.dataset_hash.size() == 12);
    CHECK_FALSE(m.started_at.empty());
    CHECK_FALSE(m.finished_at.empty());
    CHECK(std::filesystem::exists(m.adapter_dir));
    CHECK(m.final_loss > 0.0);

    // The dataset by path, the student by path, the config's trainer.
    write_file(fixture.base.config_path,
               read_file(fixture.base.config_path) + "training:\n  trainer: mock\n");
    REQUIRE(
        fixture.run({"train", "run", (fixture.home / "models" / "tiny").string(), "--dataset",
                     (fixture.training / "datasets" / "starter.jsonl").string(), "--iters", "2"},
                    &out, &err) == 0);
    CHECK(apogee::training::TrainingStore{fixture.training}.list_runs().size() == 2);
}

TEST_CASE(
    "train run refuses a GGUF, a backend name, a missing snapshot, an unknown dataset, "
    "a bad method and an unknown trainer -- before any run directory exists",
    "[commands][train][run]") {
    const RunFixture fixture;
    std::string err;
    CHECK(fixture.run({"train", "run", "x.gguf", "--dataset", "starter", "--trainer", "mock"},
                      nullptr, &err) == 1);
    CHECK(err.find("GGUF") != std::string::npos);
    CHECK(err.find("--safetensors") != std::string::npos);
    CHECK(fixture.run({"train", "run", "cloud", "--dataset", "starter", "--trainer", "mock"},
                      nullptr, &err) == 1);
    CHECK(err.find("backend entry (anthropic)") != std::string::npos);
    CHECK(fixture.run({"train", "run", "nope", "--dataset", "starter", "--trainer", "mock"},
                      nullptr, &err) == 1);
    CHECK(err.find("no model 'nope'") != std::string::npos);
    CHECK(err.find("--safetensors") != std::string::npos);
    CHECK(fixture.run({"train", "run", "tiny", "--dataset", "nope", "--trainer", "mock"}, nullptr,
                      &err) == 1);
    CHECK(err.find("no dataset named 'nope'") != std::string::npos);
    CHECK(fixture.run({"train", "run", "tiny", "--dataset", "starter", "--trainer", "mock",
                       "--method", "full"},
                      nullptr, &err) == 1);
    CHECK(err.find("--method must be") != std::string::npos);
    CHECK(fixture.run({"train", "run", "tiny", "--dataset", "starter", "--trainer", "cuda"},
                      nullptr, &err) == 1);
    CHECK(err.find("unknown trainer 'cuda'") != std::string::npos);
    // A real trainer on a pipe with no environment: the refusal names setup.
    CHECK(fixture.run({"train", "run", "tiny", "--dataset", "starter", "--trainer", "mlx"}, nullptr,
                      &err) == 1);
    CHECK(err.find("apogee train setup") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.training / "runs"));
}

TEST_CASE(
    "the resolvers: a student by directory or by name under the roots, a dataset by "
    "name or path, a suite by path, under suites/, as a prepared eval, or as a kit",
    "[commands][train][resolve]") {
    const RunFixture fixture;
    const apogee::harness::Config config = apogee::harness::load_config(fixture.base.config_path);
    const std::filesystem::path models = fixture.home / "models";
    const std::filesystem::path hf = fixture.home / "hf";
    const std::filesystem::path org = hf / "org--repo" / "safetensors" / "bbbbbbbbbbbb";
    write_file(org / "config.json", "{}");
    write_file(org / "a.safetensors", "w");
    // A model's newest set, by name, by owner/repo, or by any path into it.
    CHECK(apogee::commands::resolve_student(config, models, hf, "tiny").path == fixture.student);
    CHECK(apogee::commands::resolve_student(config, models, hf, "org--repo").path == org);
    CHECK(apogee::commands::resolve_student(config, models, hf, "org/repo").path == org);
    CHECK(apogee::commands::resolve_student(config, models, hf, fixture.student.string()).path ==
          fixture.student);
    CHECK(apogee::commands::resolve_student(config, models, hf, "tiny/safetensors/aaaaaaaaaaaa")
              .path == fixture.student);
    CHECK_FALSE(apogee::commands::resolve_student(config, models, hf, "../tiny").error.empty());
    // The flat layout: refused with the migration named, not searched.
    write_file(models / "flat" / "config.json", "{}");
    write_file(models / "flat" / "a.safetensors", "w");
    CHECK(apogee::commands::resolve_student(config, models, hf, "flat")
              .error.find("apogee models migrate") != std::string::npos);
    CHECK(apogee::commands::resolve_student(config, models, hf, "judge")
              .error.find("backend entry") != std::string::npos);
    // A snapshot an older `models pull --safetensors` damaged: its config.json
    // is a download record. Refused by name, not failed on minutes into a run.
    write_file(hf / "damaged" / "safetensors" / "cccccccccccc" / "config.json",
               R"({"file": "config.json", "file_digest": "ab", "source_url": "https://x",
                   "verification": {"size_checked": true}})");
    write_file(hf / "damaged" / "safetensors" / "cccccccccccc" / "a.safetensors", "w");
    const apogee::commands::StudentResolution damaged =
        apogee::commands::resolve_student(config, models, hf, "damaged");
    CHECK(damaged.path.empty());
    CHECK(damaged.error.find("download record") != std::string::npos);

    std::string error;
    CHECK(apogee::commands::resolve_dataset(fixture.training / "datasets", "starter", error) ==
          fixture.training / "datasets" / "starter.jsonl");
    CHECK(apogee::commands::resolve_dataset(fixture.training / "datasets",
                                            (fixture.home / "suite.jsonl").string(),
                                            error) == fixture.home / "suite.jsonl");
    CHECK(apogee::commands::resolve_dataset(fixture.training / "datasets", "nope", error).empty());
    CHECK_FALSE(error.empty());

    const apogee::commands::SuiteResolution by_path =
        apogee::commands::resolve_suite(fixture.training, (fixture.home / "suite.jsonl").string());
    CHECK(by_path.error.empty());
    CHECK(by_path.items.size() == 2);
    write_file(fixture.training / "suites" / "mine.jsonl",
               "{\"prompt\": \"p\", \"expected\": \"e\"}\n");
    const apogee::commands::SuiteResolution named =
        apogee::commands::resolve_suite(fixture.training, "mine");
    CHECK(named.items.size() == 1);
    CHECK(named.label == (fixture.training / "suites" / "mine.jsonl").string());
    write_file(fixture.training / "datasets" / "prepped.eval.jsonl", "{\"prompt\": \"q\"}\n");
    CHECK(apogee::commands::resolve_suite(fixture.training, "prepped").items.size() == 1);
    const apogee::commands::SuiteResolution kit =
        apogee::commands::resolve_suite(fixture.training, "reasoning");
    CHECK(kit.error.empty());
    CHECK(kit.label == "kit:reasoning");
    CHECK(kit.items.size() == 24);
    CHECK(
        apogee::commands::resolve_suite(fixture.training, "nowhere").error.find("no eval suite") !=
        std::string::npos);

    apogee::training::ProgressEvent event;
    event.kind = apogee::training::ProgressEvent::Kind::Iteration;
    event.iteration = 12;
    event.total_iters = 100;
    event.loss = 1.23456;
    event.lr = 0.0001;
    event.throughput = 3.25;
    CHECK(apogee::commands::render_iteration(event) ==
          "iter 12/100 · loss 1.2346 · lr 1.00e-04 · 3.2 it/s");
    event.total_iters = 0;
    CHECK(apogee::commands::render_iteration(event).starts_with("iter 12 · "));
}

TEST_CASE("train reads a dataset and a suite by any listed name, and a path as a path",
          "[commands][train][resolve][M55]") {
    // CLI-M55: the name branches take the read rule, not the create rule,
    // so a listed `my set` resolves; the path branch stays first.
    const RunFixture fixture;
    const std::filesystem::path datasets = fixture.training / "datasets";
    write_file(datasets / "my set.jsonl", "{\"prompt\": \"p\", \"completion\": \"c\"}\n");
    write_file(datasets / "my set.eval.jsonl", "{\"prompt\": \"q\", \"expected\": \"e\"}\n");
    std::string error;
    CHECK(apogee::commands::resolve_dataset(datasets, "my set", error) ==
          datasets / "my set.jsonl");
    CHECK(error.empty());
    const apogee::commands::SuiteResolution suite =
        apogee::commands::resolve_suite(fixture.training, "my set");
    CHECK(suite.error.empty());
    CHECK(suite.items.size() == 1);
    CHECK(suite.label == (datasets / "my set.eval.jsonl").string());

    // A climb out of the folder is never a name, even with a file there.
    write_file(fixture.training / "escape.jsonl", "{}\n");
    CHECK(apogee::commands::resolve_dataset(datasets, "../escape", error).empty());
    CHECK(error.find("no dataset named '../escape'") != std::string::npos);
    CHECK(apogee::commands::resolve_suite(fixture.training, "../escape")
              .error.find("no eval suite") != std::string::npos);
    // A `.jsonl` path keeps resolving as a path (guard).
    CHECK(apogee::commands::resolve_dataset(datasets, (datasets / "my set.jsonl").string(),
                                            error) == datasets / "my set.jsonl");
}

TEST_CASE(
    "train eval gates at 100%, judges pairwise through a named backend, skips loudly "
    "without one, refuses a vendor CLI, records, and re-runs only with --force",
    "[commands][train][eval]") {
    const RunFixture fixture{"B"};
    const std::string id = fixture.trained();
    std::string out;
    std::string err;

    // No judge: the free item skips and auto-passes, loudly.
    REQUIRE(fixture.run({"train", "eval", id, "--suite", (fixture.home / "suite.jsonl").string()},
                        &out, &err) == 0);
    CHECK(out.find("eval PASSED -- 100% (2/2)") != std::string::npos);
    CHECK(out.find("1 item(s) with no `expected` skipped") != std::string::npos);
    CHECK(err.find("no judge") != std::string::npos);
    apogee::training::RunManifest m = fixture.manifest(id);
    REQUIRE(m.eval.has_value());
    CHECK(m.eval->passed);
    CHECK(m.eval->num_skipped == 1);
    CHECK(m.eval->suite == (fixture.home / "suite.jsonl").string());

    // Already evaluated: nothing runs without --force.
    REQUIRE(fixture.run({"train", "eval", id, "--suite", (fixture.home / "suite.jsonl").string()},
                        &out, &err) == 0);
    CHECK(out.find("already ran") != std::string::npos);

    // A judge answering B: the free item is lost to the baseline, the gate
    // fails, and the manifest says so.
    REQUIRE(fixture.run({"train", "eval", id, "--suite", (fixture.home / "suite.jsonl").string(),
                         "--judge", "judge", "--force"},
                        &out, &err) == 0);
    CHECK(out.find("eval FAILED -- 50% (1/2)") != std::string::npos);
    CHECK(out.find("(judge: baseline)") != std::string::npos);
    CHECK(out.find("--force") != std::string::npos);
    m = fixture.manifest(id);
    CHECK_FALSE(m.eval->passed);
    CHECK(m.eval->judge_backend == "judge");
    CHECK(m.eval->items[1].baseline_got == "base: free");

    // The judge from the config, and a vendor CLI refused by type.
    write_file(fixture.base.config_path,
               read_file(fixture.base.config_path) + "training:\n  judge_backend: vendor\n");
    CHECK(fixture.run(
              {"train", "eval", id, "--suite", (fixture.home / "suite.jsonl").string(), "--force"},
              &out, &err) == 1);
    CHECK(err.find("vendor-CLI") != std::string::npos);
    CHECK(fixture.run({"train", "eval", id, "--suite", (fixture.home / "suite.jsonl").string(),
                       "--judge", "nope", "--force"},
                      &out, &err) == 1);
    CHECK(err.find("not a configured backend") != std::string::npos);
    // The metered cloud entry IS allowed as a judge: naming it satisfies
    // the spend rule -- its failure to answer here is a tie, never a refusal.
    CHECK(fixture.run({"train", "eval", "nope-run", "--suite", "x"}, &out, &err) == 1);
    CHECK(err.find("no run 'nope-run'") != std::string::npos);
    CHECK(fixture.run({"train", "eval", id, "--suite", "nowhere", "--force"}, &out, &err) == 1);
    CHECK(err.find("no eval suite") != std::string::npos);
}

TEST_CASE(
    "train promote gates, registers a new llamacpp entry byte-exactly, repoints an "
    "existing one in place, writes the ledger with max + 1, and prunes",
    "[commands][train][promote]") {
    const RunFixture fixture;
    const std::string id = fixture.trained();
    std::string out;
    std::string err;

    // The gate, before anything is built.
    CHECK(fixture.run({"train", "promote", id, "--as", "tuned"}, &out, &err) == 1);
    CHECK(err.find("no eval results") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.training / "versions"));
    CHECK(fixture.run({"train", "promote", id, "--as", "judge", "--force"}, &out, &err) == 1);
    CHECK(err.find("is a mock backend") != std::string::npos);
    CHECK(fixture.run({"train", "promote", id, "--as", "bad name", "--force"}, &out, &err) == 1);
    if (!apogee::models::quantize_supported()) {
        CHECK(fixture.run(
                  {"train", "promote", id, "--as", "tuned", "--force", "--quantize", "Q4_K_M"},
                  &out, &err) == 1);
        CHECK(err.find("APOGEE_ENABLE_LLAMA") != std::string::npos);
        CHECK(err.find("apogee models quantize") != std::string::npos);
    }
    CHECK(fixture.run({"train", "promote", id, "--as", "tuned", "--force", "--quantize", "Q9"},
                      &out, &err) == 1);
    CHECK(err.find("unknown quantization type") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.training / "versions"));

    (void)fixture.evaluated(id);
    const std::string before = read_file(fixture.base.config_path);
    REQUIRE(fixture.run({"train", "promote", id, "--as", "tuned"}, &out, &err) == 0);
    const std::filesystem::path v1 = fixture.version_file("tuned", 1);
    CHECK(std::filesystem::exists(v1));
    // In the model store, beside the model it was trained from, under its
    // own id -- with the record every stored GGUF has.
    CHECK(v1.filename() == "tuned-v1.gguf");
    CHECK(v1.parent_path().parent_path() == fixture.home / "models" / "tiny" / "gguf");
    const std::optional<apogee::models::Sidecar> v1_record = apogee::models::load_sidecar(v1);
    REQUIRE(v1_record.has_value());
    CHECK(v1_record->source == "train");
    CHECK(v1_record->ref == "tuned v1");
    CHECK(out.find("promoted to new backend tuned -> v1") != std::string::npos);
    // The written path goes through the editor's one quoting rule (a Windows
    // drive colon makes it a quoted scalar), so the expectation does too.
    const auto scalar = [](const std::filesystem::path& path) {
        return apogee::harness::yaml_scalar(path.string());
    };
    CHECK(read_file(fixture.base.config_path) ==
          before + "\n  tuned:\n    type: llamacpp\n    model_path: " + scalar(v1) + "\n");
    const std::optional<apogee::training::VersionLedger> ledger =
        apogee::training::TrainingStore{fixture.training}.list_versions("tuned");
    REQUIRE(ledger.has_value());
    CHECK(ledger->active_version == 1);
    REQUIRE(ledger->versions.size() == 1);
    CHECK(ledger->versions[0].run_id == id);
    CHECK(ledger->versions[0].eval_passed == true);
    CHECK_FALSE(std::filesystem::exists(fixture.training / "runs" / id / "fused"));

    // Into the existing entry: only the path changes; --keep-fused keeps.
    const std::string id2 = fixture.trained(3);
    (void)fixture.evaluated(id2);
    const std::string registered = read_file(fixture.base.config_path);
    REQUIRE(fixture.run({"train", "promote", id2, "--as", "tuned", "--keep-fused"}, &out, &err) ==
            0);
    const std::filesystem::path v2 = fixture.version_file("tuned", 2);
    CHECK(out.find("updated backend tuned -> v2") != std::string::npos);
    CHECK(v2 != v1);  // another run's weights: its own id beside the first
    std::string expected = registered;
    REQUIRE(expected.find(scalar(v1)) != std::string::npos);
    expected.replace(expected.find(scalar(v1)), scalar(v1).size(), scalar(v2));
    CHECK(read_file(fixture.base.config_path) == expected);
    // Kept, the fine-tuned weights join the store too: a SafeTensors set of
    // the base model, recorded as a training run's, out of the run directory.
    const std::optional<apogee::training::VersionLedger> kept =
        apogee::training::TrainingStore{fixture.training}.list_versions("tuned");
    REQUIRE(kept.has_value());
    REQUIRE(kept->find(2) != nullptr);
    const std::filesystem::path fused{kept->find(2)->fused_path};
    CHECK(std::filesystem::exists(fused / "config.json"));
    CHECK(fused.parent_path() == fixture.home / "models" / "tiny" / "safetensors");
    CHECK(apogee::models::load_snapshot(fused)->source == "train");
    CHECK_FALSE(std::filesystem::exists(fixture.training / "runs" / id2 / "fused"));

    // Soft mode warns through, hard refuses, --force skips a failed gate.
    const RunFixture failing{"B"};
    const std::string id3 = failing.trained();
    (void)failing.evaluated(id3, {"--judge", "judge"});
    CHECK(failing.run({"train", "promote", id3, "--as", "tuned"}, &out, &err) == 1);
    CHECK(err.find("eval gate failed") != std::string::npos);
    write_file(failing.base.config_path,
               read_file(failing.base.config_path) +
                   "training:\n  gate_mode: soft\n  retain_versions: 1\n");
    REQUIRE(failing.run({"train", "promote", id3, "--as", "tuned"}, &out, &err) == 0);
    CHECK(err.find("gate_mode is soft") != std::string::npos);
    REQUIRE(failing.run({"train", "promote", id3, "--as", "tuned", "--force"}, &out, &err) == 0);
    CHECK(out.find("pruned:") != std::string::npos);
    const std::optional<apogee::training::VersionLedger> retained =
        apogee::training::TrainingStore{failing.training}.list_versions("tuned");
    REQUIRE(retained.has_value());
    CHECK(retained->find(1)->pruned());
    // The same run promoted twice is the same weights -- one stored file,
    // which v2 still records, so pruning v1 did not remove it.
    CHECK(failing.version_file("tuned", 1) == failing.version_file("tuned", 2));
    CHECK(std::filesystem::exists(failing.version_file("tuned", 2)));
    // max + 1 after the prune: the next is v3, never v2 again.
    REQUIRE(failing.run({"train", "promote", id3, "--as", "tuned", "--force"}, &out, &err) == 0);
    CHECK(std::filesystem::exists(failing.version_file("tuned", 3)));
    CHECK(fixture.run({"train", "promote", "nope", "--as", "x"}, &out, &err) == 1);
}

TEST_CASE(
    "train rollback repoints at the previous version and deletes nothing; versions and "
    "status read the ledgers",
    "[commands][train][rollback]") {
    const RunFixture fixture;
    std::string out;
    std::string err;
    CHECK(fixture.run({"train", "rollback", "tuned"}, &out, &err) == 1);
    CHECK(err.find("no version history") != std::string::npos);
    CHECK(fixture.run({"train", "versions", "tuned"}, &out, &err) == 1);
    REQUIRE(fixture.run({"train", "versions"}, &out, &err) == 0);
    CHECK(out.find("no promoted versions") != std::string::npos);
    REQUIRE(fixture.run({"train", "status"}, &out, &err) == 0);
    CHECK(out.find("Runs: none") != std::string::npos);

    const std::string id = fixture.trained();
    (void)fixture.evaluated(id);
    REQUIRE(fixture.run({"train", "promote", id, "--as", "tuned"}, &out, &err) == 0);
    CHECK(fixture.run({"train", "rollback", "tuned"}, &out, &err) == 1);
    CHECK(err.find("only one promoted version") != std::string::npos);
    const std::string second = fixture.trained(3);
    (void)fixture.evaluated(second);
    REQUIRE(fixture.run({"train", "promote", second, "--as", "tuned"}, &out, &err) == 0);
    const std::string at_v2 = read_file(fixture.base.config_path);
    REQUIRE(fixture.run({"train", "rollback", "tuned"}, &out, &err) == 0);
    CHECK(out.find("v2 -> v1") != std::string::npos);
    const std::filesystem::path v1 = fixture.version_file("tuned", 1);
    const std::filesystem::path v2 = fixture.version_file("tuned", 2);
    CHECK(v1 != v2);
    CHECK(std::filesystem::exists(v1));
    CHECK(std::filesystem::exists(v2));
    const auto scalar = [](const std::filesystem::path& path) {
        return apogee::harness::yaml_scalar(path.string());
    };
    std::string expected = at_v2;
    REQUIRE(expected.find(scalar(v2)) != std::string::npos);
    expected.replace(expected.find(scalar(v2)), scalar(v2).size(), scalar(v1));
    CHECK(read_file(fixture.base.config_path) == expected);
    const std::optional<apogee::training::VersionLedger> ledger =
        apogee::training::TrainingStore{fixture.training}.list_versions("tuned");
    REQUIRE(ledger.has_value());
    CHECK(ledger->active_version == 1);
    CHECK(ledger->versions.size() == 2);

    REQUIRE(fixture.run({"train", "versions", "tuned"}, &out, &err) == 0);
    CHECK(out.find("active v1") != std::string::npos);
    CHECK(out.find("v1 ") != std::string::npos);
    CHECK(out.find("<- active") != std::string::npos);
    CHECK(out.find("pass 100%") != std::string::npos);
    REQUIRE(fixture.run({"train", "status"}, &out, &err) == 0);
    CHECK(out.find("Runs: 2 (0 running)") != std::string::npos);
    CHECK(out.find("eval pass 100%") != std::string::npos);
    CHECK(out.find("active v1  (2 kept of 2)") != std::string::npos);

    // The oldest version has nothing below it.
    CHECK(fixture.run({"train", "rollback", "tuned"}, &out, &err) == 1);
    CHECK(err.find("oldest version") != std::string::npos);

    // A backend removed from the config cannot be repointed.
    REQUIRE(fixture.run({"train", "promote", id, "--as", "tuned"}, &out, &err) == 0);
    REQUIRE(fixture.run({"config", "delete-backend", "tuned"}, &out, &err) == 0);
    CHECK(fixture.run({"train", "rollback", "tuned"}, &out, &err) == 1);
    CHECK(err.find("not in the config") != std::string::npos);
}

TEST_CASE(
    "train promote --target mlx registers the fused model as an mlx entry through the one "
    "editor -- versioned, rolled back, retained -- and no GGUF conversion runs",
    "[commands][train][promote][mlx]") {
    // 27c, the training shortcut: the fused SafeTensors run as they are.
    const RunFixture fixture;
    const std::string id = fixture.trained();
    (void)fixture.evaluated(id);
    std::string out;
    std::string err;
    const auto scalar = [](const std::filesystem::path& path) {
        return apogee::harness::yaml_scalar(path.string());
    };
    const auto ledger = [&fixture] {
        const std::optional<apogee::training::VersionLedger> found =
            apogee::training::TrainingStore{fixture.training}.list_versions("fast");
        REQUIRE(found.has_value());
        return *found;
    };

    // Refused before anything is built: a target nobody knows, and
    // --quantize, which makes a GGUF.
    CHECK(fixture.run({"train", "promote", id, "--as", "fast", "--target", "onnx"}, &out, &err) ==
          1);
    CHECK(err.find("--target must be gguf or mlx") != std::string::npos);
    CHECK(fixture.run(
              {"train", "promote", id, "--as", "fast", "--target", "mlx", "--quantize", "Q4_K_M"},
              &out, &err) == 1);
    CHECK(err.find("--quantize makes a quantized GGUF") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.training / "versions"));

    const std::string before = read_file(fixture.base.config_path);
    REQUIRE(fixture.run({"train", "promote", id, "--as", "fast", "--target", "mlx"}, &out, &err) ==
            0);
    INFO(out << err);
    CHECK(out.find("promoted to new backend fast -> v1") != std::string::npos);
    CHECK(out.find("no GGUF conversion ran") != std::string::npos);
    CHECK(err.find("no GGUF conversion: the fused model is registered as it is") !=
          std::string::npos);
    const apogee::training::VersionLedger first = ledger();
    REQUIRE(first.find(1) != nullptr);
    const std::filesystem::path v1{first.find(1)->mlx_path};
    CHECK(first.find(1)->gguf_path.empty());
    CHECK(first.find(1)->run_id == id);
    CHECK(first.find(1)->eval_passed == true);
    // In the model store's mlx/ row, beside the model it was trained from,
    // under the id its weights hash to -- read whole, with its record.
    CHECK(v1.parent_path() == fixture.home / "models" / "tiny" / "mlx");
    CHECK(apogee::models::read_mlx_info(v1).complete);
    const std::optional<apogee::models::Snapshot> record = apogee::models::load_snapshot(v1);
    REQUIRE(record.has_value());
    CHECK(record->source == "train");
    CHECK(record->ref == "fast v1");
    CHECK(record->transform == "promote run " + id);
    // No conversion: no GGUF anywhere for this model, and the run's fused
    // directory was never made (the fuse wrote into the store).
    CHECK_FALSE(std::filesystem::exists(fixture.home / "models" / "tiny" / "gguf"));
    CHECK_FALSE(std::filesystem::exists(fixture.training / "runs" / id / "fused"));
    // Registered through the one editor: exactly one entry appended.
    CHECK(read_file(fixture.base.config_path) ==
          before + "\n  fast:\n    type: mlx\n    model_path: " + scalar(v1) + "\n");

    // Into the existing entry, its type saying the target: only the path changes.
    const std::string id2 = fixture.trained(3);
    (void)fixture.evaluated(id2);
    CHECK(fixture.run({"train", "promote", id2, "--as", "fast", "--target", "gguf"}, &out, &err) ==
          1);
    CHECK(err.find("'fast' is a mlx backend, and --target gguf makes something else") !=
          std::string::npos);
    const std::string registered = read_file(fixture.base.config_path);
    REQUIRE(fixture.run({"train", "promote", id2, "--as", "fast"}, &out, &err) == 0);
    CHECK(out.find("updated backend fast -> v2") != std::string::npos);
    const std::filesystem::path v2{ledger().find(2)->mlx_path};
    CHECK(v2 != v1);
    std::string expected = registered;
    REQUIRE(expected.find(scalar(v1)) != std::string::npos);
    expected.replace(expected.find(scalar(v1)), scalar(v1).size(), scalar(v2));
    CHECK(read_file(fixture.base.config_path) == expected);

    // A llamacpp entry takes no MLX version, and a backend's versions never
    // mix: an entry deleted, its GGUF ledger still refuses an MLX promote.
    REQUIRE(fixture.run({"train", "promote", id, "--as", "tuned"}, &out, &err) == 0);
    CHECK(fixture.run({"train", "promote", id2, "--as", "tuned", "--target", "mlx"}, &out, &err) ==
          1);
    CHECK(err.find("'tuned' is a llamacpp backend") != std::string::npos);
    REQUIRE(fixture.run({"config", "delete-backend", "tuned"}, &out, &err) == 0);
    CHECK(fixture.run({"train", "promote", id2, "--as", "tuned", "--target", "mlx"}, &out, &err) ==
          1);
    CHECK(err.find("'tuned' holds GGUFs (active v1)") != std::string::npos);

    // An entry edited to another type since is never pointed at weights it
    // cannot run: refused, nothing repointed.
    const std::string typed = read_file(fixture.base.config_path);
    std::string edited = typed;
    const std::string mlx_type = "  fast:\n    type: mlx\n";
    REQUIRE(edited.find(mlx_type) != std::string::npos);
    edited.replace(edited.find(mlx_type), mlx_type.size(), "  fast:\n    type: llamacpp\n");
    write_file(fixture.base.config_path, edited);
    CHECK(fixture.run({"train", "rollback", "fast"}, &out, &err) == 1);
    CHECK(err.find("backend 'fast' is a llamacpp backend, and v1 runs on a mlx one") !=
          std::string::npos);
    CHECK(read_file(fixture.base.config_path) == edited);
    write_file(fixture.base.config_path, typed);

    // Rollback: repointed, nothing deleted.
    REQUIRE(fixture.run({"train", "rollback", "fast"}, &out, &err) == 0);
    CHECK(out.find("rolled back fast: v2 -> v1") != std::string::npos);
    CHECK(out.find("mlx:  " + v1.string()) != std::string::npos);
    CHECK(read_file(fixture.base.config_path) == registered);
    CHECK(std::filesystem::exists(v2));
    REQUIRE(fixture.run({"train", "versions", "fast"}, &out, &err) == 0);
    CHECK(out.find("WEIGHTS") != std::string::npos);
    CHECK(out.find("mlx/" + v1.filename().string() + "  <- active") != std::string::npos);

    // Retention: retain 1 keeps the active version alone, the others removed
    // whole from the store and kept in the ledger as history.
    write_file(fixture.base.config_path,
               read_file(fixture.base.config_path) + "training:\n  retain_versions: 1\n");
    const std::string id3 = fixture.trained(4);
    (void)fixture.evaluated(id3);
    REQUIRE(fixture.run({"train", "promote", id3, "--as", "fast"}, &out, &err) == 0);
    CHECK(out.find("updated backend fast -> v3") != std::string::npos);
    const apogee::training::VersionLedger retained = ledger();
    CHECK(retained.active_version == 3);
    CHECK(retained.find(1)->pruned());
    CHECK(retained.find(2)->pruned());
    CHECK_FALSE(std::filesystem::exists(v1));
    CHECK_FALSE(std::filesystem::exists(v2));
    const std::filesystem::path v3{retained.find(3)->mlx_path};
    CHECK(std::filesystem::exists(v3 / "config.json"));
    CHECK(fixture.run({"train", "rollback", "fast"}, &out, &err) == 1);
    CHECK(err.find("its MLX model is gone") != std::string::npos);

    // The doctor reads the MLX ledger as it reads a GGUF one.
    (void)fixture.run({"check", "--no-color"}, &out, &err);
    CHECK(out.find("active v3 of 3, and the backend points at it") != std::string::npos);
}

// ---------------------------------------------------------------------------
// The adapter promote (53b): `train promote --adapter`, the fuse skipped
// ---------------------------------------------------------------------------

namespace {

/// An entry that runs the run's base -- a stand-in GGUF in the store, read
/// only for its hash -- appended under `backends:`.
std::filesystem::path add_base_entry(const RunFixture& fixture, std::string_view name) {
    const std::filesystem::path base =
        fixture.home / "models" / "tiny" / "gguf" / "bbbbbbbbbbbb" / "tiny-F16.gguf";
    write_file(base, "GGUF the base weights");
    write_file(fixture.base.config_path, read_file(fixture.base.config_path) + "  " +
                                             std::string{name} +
                                             ":\n    type: llamacpp\n    model_path: " +
                                             apogee::harness::yaml_scalar(base.string()) + "\n");
    return base;
}

/// The ledger of `backend`, which must exist.
apogee::training::VersionLedger ledger_of(const RunFixture& fixture, std::string_view backend) {
    const std::optional<apogee::training::VersionLedger> found =
        apogee::training::TrainingStore{fixture.training}.list_versions(backend);
    REQUIRE(found.has_value());
    return *found;
}

}  // namespace

TEST_CASE(
    "train promote --adapter writes a small GGUF LoRA, registers it on the entry's adapters "
    "through the one editor with the base untouched and pinned, and repoints in place; "
    "rollback restores the pin, retention prunes kilobytes",
    "[commands][train][promote][adapter]") {
    const RunFixture fixture;
    const std::filesystem::path base = add_base_entry(fixture, "based");
    const std::string base_bytes = read_file(base);
    const std::string pin = apogee::models::sha256_hex(base_bytes);
    const std::string id = fixture.trained();
    std::string out;
    std::string err;

    // The gate runs first, whatever the mode: nothing is judged differently.
    CHECK(fixture.run({"train", "promote", id, "--as", "based", "--adapter"}, &out, &err) == 1);
    CHECK(err.find("no eval results") != std::string::npos);
    (void)fixture.evaluated(id);

    // Refused before anything is built: a name no entry has (an adapter goes
    // on an entry that runs its base), and the flags that act on a fuse.
    CHECK(fixture.run({"train", "promote", id, "--as", "nowhere", "--adapter"}, &out, &err) == 1);
    CHECK(err.find("'nowhere' is not configured") != std::string::npos);
    CHECK(err.find("apogee config add-backend nowhere --type llamacpp") != std::string::npos);
    CHECK(
        fixture.run({"train", "promote", id, "--as", "based", "--adapter", "--quantize", "Q4_K_M"},
                    &out, &err) == 1);
    CHECK(err.find("--quantize has nothing to act on") != std::string::npos);
    CHECK(fixture.run({"train", "promote", id, "--as", "based", "--adapter", "--keep-fused"}, &out,
                      &err) == 1);
    CHECK(err.find("--keep-fused has nothing to act on") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.training / "versions"));

    const std::string before = read_file(fixture.base.config_path);
    REQUIRE(fixture.run({"train", "promote", id, "--as", "based", "--adapter"}, &out, &err) == 0);
    INFO(out << err);
    const std::filesystem::path v1 = fixture.training / "versions" / "based" / "v1.lora.gguf";
    CHECK(out.find("updated backend based -> v1 (adapter)") != std::string::npos);
    CHECK(out.find("adapter: " + v1.string()) != std::string::npos);
    CHECK(out.find("pinned by sha256 " + pin.substr(0, 12)) != std::string::npos);
    CHECK(err.find("no fuse: the adapter is the version") != std::string::npos);
    CHECK(err.find("converting the adapter to a GGUF LoRA") != std::string::npos);
    // A small file, parsed as a GGUF adapter, and nothing fused anywhere.
    REQUIRE(std::filesystem::is_regular_file(v1));
    CHECK(std::filesystem::file_size(v1) < 1024);
    CHECK_FALSE(std::filesystem::exists(fixture.training / "runs" / id / "fused"));
    // The base untouched: the same bytes, still what model_path names.
    CHECK(read_file(base) == base_bytes);
    // Registered through the one editor, and nothing else changed: the
    // config is the editor's own output over the config before.
    const apogee::harness::AdapterConfig a1{.path = v1.string(), .base_sha256 = pin};
    CHECK(read_file(fixture.base.config_path) ==
          apogee::harness::set_backend_adapters(before, "based", {a1}));
    const apogee::harness::Config loaded = apogee::harness::load_config(fixture.base.config_path);
    REQUIRE(loaded.find_backend("based") != nullptr);
    CHECK(loaded.find_backend("based")->model_path == base.string());
    CHECK(loaded.find_backend("based")->adapters == std::vector{a1});
    // The ledger: the adapter and the base's hash, no GGUF of a model.
    const apogee::training::VersionLedger first = ledger_of(fixture, "based");
    CHECK(first.active_version == 1);
    REQUIRE(first.find(1) != nullptr);
    CHECK(first.find(1)->adapter_path == v1.string());
    CHECK(first.find(1)->base_sha256 == pin);
    CHECK(first.find(1)->gguf_path.empty());
    CHECK(first.find(1)->run_id == id);
    CHECK(first.find(1)->eval_passed == true);

    // A second version takes the first's place in the list, at its scale;
    // an adapter the ledger did not put there stays where it stands.
    const apogee::harness::AdapterConfig style{
        .path = (fixture.home / "style.gguf").string(), .scale = 0.5, .base_sha256 = pin};
    write_file(fixture.base.config_path,
               apogee::harness::set_backend_adapters(read_file(fixture.base.config_path), "based",
                                                     {a1, style}));
    const std::string id2 = fixture.trained(3);
    (void)fixture.evaluated(id2);
    const std::string at_v1 = read_file(fixture.base.config_path);
    REQUIRE(fixture.run({"train", "promote", id2, "--as", "based", "--adapter"}, &out, &err) == 0);
    const std::filesystem::path v2 = fixture.training / "versions" / "based" / "v2.lora.gguf";
    CHECK(out.find("updated backend based -> v2 (adapter)") != std::string::npos);
    CHECK(out.find("apogee train rollback based") != std::string::npos);
    const apogee::harness::AdapterConfig a2{.path = v2.string(), .base_sha256 = pin};
    CHECK(read_file(fixture.base.config_path) ==
          apogee::harness::set_backend_adapters(at_v1, "based", {a2, style}));
    CHECK(read_file(base) == base_bytes);

    // Rollback repoints the adapter, its recorded pin with it; deletes nothing.
    REQUIRE(fixture.run({"train", "rollback", "based"}, &out, &err) == 0);
    CHECK(out.find("rolled back based: v2 -> v1") != std::string::npos);
    CHECK(out.find("adapter: " + v1.string()) != std::string::npos);
    CHECK(read_file(fixture.base.config_path) == at_v1);
    CHECK(std::filesystem::exists(v2));
    CHECK(ledger_of(fixture, "based").active_version == 1);
    REQUIRE(fixture.run({"train", "versions", "based"}, &out, &err) == 0);
    CHECK(out.find("v1.lora.gguf  <- active") != std::string::npos);
    CHECK(out.find("v2.lora.gguf") != std::string::npos);

    // The doctor's ledger row reads an adapter version on the entry's adapters.
    (void)fixture.run({"check", "--no-color"}, &out, &err);
    CHECK(out.find("active v1 of 2, and the backend applies it") != std::string::npos);

    // A backend's versions never mix: a merged promote into it is refused.
    CHECK(fixture.run({"train", "promote", id2, "--as", "based"}, &out, &err) == 1);
    CHECK(err.find("'based' holds adapter versions (active v1)") != std::string::npos);
    // Nor an adapter onto an entry whose versions are merged fine-tunes.
    REQUIRE(fixture.run({"train", "promote", id, "--as", "tuned"}, &out, &err) == 0);
    CHECK(fixture.run({"train", "promote", id2, "--as", "tuned", "--adapter"}, &out, &err) == 1);
    CHECK(err.find("'tuned' holds merged versions (active v1)") != std::string::npos);

    // Retention counts adapter versions as any: retain 1 keeps the active
    // one alone, the others' files removed and their entries kept.
    write_file(fixture.base.config_path,
               read_file(fixture.base.config_path) + "training:\n  retain_versions: 1\n");
    REQUIRE(fixture.run({"train", "promote", id2, "--as", "based", "--adapter"}, &out, &err) == 0);
    CHECK(out.find("updated backend based -> v3 (adapter)") != std::string::npos);
    CHECK(out.find("pruned:") != std::string::npos);
    const apogee::training::VersionLedger retained = ledger_of(fixture, "based");
    CHECK(retained.active_version == 3);
    CHECK(retained.find(1)->pruned());
    CHECK(retained.find(2)->pruned());
    CHECK_FALSE(std::filesystem::exists(v1));
    CHECK_FALSE(std::filesystem::exists(v2));
    CHECK(std::filesystem::exists(fixture.training / "versions" / "based" / "v3.lora.gguf"));
    CHECK(read_file(base) == base_bytes);
    CHECK(fixture.run({"train", "rollback", "based"}, &out, &err) == 1);
    CHECK(err.find("its adapter is gone") != std::string::npos);
}

// ---------------------------------------------------------------------------
// Promote and rollback answer in JSON (65d): one document on stdout, the
// progress on stderr, the ledger row as `train versions` prints it.
// ---------------------------------------------------------------------------

namespace {

/// The row `train versions <backend> --output-format json` prints for
/// `version`, as its text.
std::string versions_row(const RunFixture& fixture, const std::string& backend, int version) {
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"train", "versions", backend, "--output-format", "json"}, &out, &err) ==
            0);
    const nlohmann::json document = nlohmann::json::parse(out);
    for (const nlohmann::json& row : document.at("versions")) {
        if (row.at("version") == version) {
            return row.dump();
        }
    }
    FAIL("no row for v" << version << " in " << out);
    return {};
}

/// The one document a JSON face prints: one line, nothing after it.
nlohmann::json one_document(const std::string& out) {
    REQUIRE_FALSE(out.empty());
    CHECK(out.back() == '\n');
    CHECK(std::count(out.begin(), out.end(), '\n') == 1);
    return nlohmann::json::parse(out);
}

}  // namespace

TEST_CASE(
    "train promote and rollback answer one document with --output-format json: the version, the "
    "one before it and the ledger row train versions prints",
    "[commands][train][promote][rollback][json][65d]") {
    const RunFixture fixture;
    const std::string config = fixture.base.config_path.string();
    std::string out;
    std::string err;

    // A refusal says today's words on stderr, today's exit, and no document.
    const std::string id = fixture.trained();
    CHECK(fixture.run({"train", "promote", id, "--as", "spikemodel", "--output-format", "json"},
                      &out, &err) == 1);
    CHECK(out.empty());
    CHECK(err.find("no eval results") != std::string::npos);
    CHECK(fixture.run({"train", "rollback", "spikemodel", "--output-format", "json"}, &out, &err) ==
          1);
    CHECK(out.empty());
    CHECK(err.find("no version history for backend 'spikemodel'") != std::string::npos);
    (void)fixture.evaluated(id);
    // A backend of another type.
    CHECK(fixture.run({"train", "promote", id, "--as", "judge", "--output-format", "json"}, &out,
                      &err) == 1);
    CHECK(out.empty());
    CHECK(err.find("is a mock backend") != std::string::npos);

    // A new backend: no version before it.
    REQUIRE(fixture.run({"train", "promote", id, "--as", "spikemodel", "--output-format", "json"},
                        &out, &err) == 0);
    INFO(out << err);
    const std::string v1 = fixture.version_file("spikemodel", 1).string();
    nlohmann::json first = one_document(out);
    CHECK(err.find("[promote] ") != std::string::npos);
    CHECK(first.at("object") == "train.promote");
    CHECK(first.at("backend") == "spikemodel");
    CHECK(first.at("version") == 1);
    CHECK(first.at("previous").is_null());
    CHECK(first.at("created") == true);
    CHECK(first.at("target") == "gguf");
    CHECK(first.at("gguf_path") == v1);
    CHECK(first.at("weights") == v1);
    CHECK(first.at("config") == config);
    CHECK(first.at("pruned") == nlohmann::json::array());
    CHECK(first.at("entry").dump() == versions_row(fixture, "spikemodel", 1));
    CHECK(first.size() == 11);

    // The same backend again: v2 over v1.
    const std::string id2 = fixture.trained(3);
    (void)fixture.evaluated(id2);
    REQUIRE(fixture.run({"train", "promote", id2, "--as", "spikemodel", "--output-format", "json"},
                        &out, &err) == 0);
    const std::string v2 = fixture.version_file("spikemodel", 2).string();
    const nlohmann::json second = one_document(out);
    CHECK(second.at("version") == 2);
    CHECK(second.at("previous") == 1);
    CHECK(second.at("created") == false);
    CHECK(second.at("gguf_path") == v2);
    CHECK(second.at("entry").dump() == versions_row(fixture, "spikemodel", 2));

    // Rollback: v1 over v2, nothing deleted.
    REQUIRE(fixture.run({"train", "rollback", "spikemodel", "--output-format", "json"}, &out,
                        &err) == 0);
    const nlohmann::json back = one_document(out);
    CHECK(back.at("object") == "train.rollback");
    CHECK(back.at("backend") == "spikemodel");
    CHECK(back.at("version") == 1);
    CHECK(back.at("previous") == 2);
    CHECK(back.at("target") == "gguf");
    CHECK(back.at("gguf_path") == v1);
    CHECK(back.at("weights") == v1);
    CHECK(back.at("deleted") == false);
    CHECK(back.at("entry").dump() == versions_row(fixture, "spikemodel", 1));
    CHECK(back.size() == 9);
    CHECK(std::filesystem::exists(v2));

    // At the oldest version: today's words and exit, stdout empty.
    CHECK(fixture.run({"train", "rollback", "spikemodel", "--output-format", "json"}, &out, &err) ==
          1);
    CHECK(out.empty());
    CHECK(
        err.find("v1 is the oldest version of 'spikemodel' -- nothing below it to roll back to") !=
        std::string::npos);

    // The gate failed without --force: refused, no document.
    const RunFixture failing{"B"};
    const std::string id3 = failing.trained();
    (void)failing.evaluated(id3, {"--judge", "judge"});
    CHECK(failing.run({"train", "promote", id3, "--as", "tuned", "--output-format", "json"}, &out,
                      &err) == 1);
    CHECK(out.empty());
    CHECK(err.find("eval gate failed") != std::string::npos);
    // A pruned version is named.
    write_file(failing.base.config_path,
               read_file(failing.base.config_path) + "training:\n  retain_versions: 1\n");
    REQUIRE(failing.run({"train", "promote", id3, "--as", "tuned", "--force"}, &out, &err) == 0);
    const std::string pruned_v1 = failing.version_file("tuned", 1).string();
    const std::string id4 = failing.trained(3);
    REQUIRE(failing.run(
                {"train", "promote", id4, "--as", "tuned", "--force", "--output-format", "json"},
                &out, &err) == 0);
    const nlohmann::json pruned = one_document(out);
    CHECK(pruned.at("previous") == 1);
    CHECK(pruned.at("pruned") == nlohmann::json::array({pruned_v1}));
}

TEST_CASE("train promote and rollback without --output-format print today's text, byte for byte",
          "[commands][train][promote][rollback][json][65d]") {
    const RunFixture fixture;
    const std::string config = fixture.base.config_path.string();
    std::string out;
    std::string err;
    const std::string id = fixture.trained();
    (void)fixture.evaluated(id);
    REQUIRE(fixture.run({"train", "promote", id, "--as", "spikemodel"}, &out, &err) == 0);
    const std::string v1 = fixture.version_file("spikemodel", 1).string();
    CHECK(out ==
          "promoted to new backend spikemodel -> v1\n"
          "  gguf:   " +
              v1 + "\n  config: " + config +
              "\n  eval:   100% (2/2)\n\nChat with it:\n  apogee chat -m spikemodel\n");
    const std::string id2 = fixture.trained(3);
    (void)fixture.evaluated(id2);
    REQUIRE(fixture.run({"train", "promote", id2, "--as", "spikemodel"}, &out, &err) == 0);
    const std::string v2 = fixture.version_file("spikemodel", 2).string();
    CHECK(out ==
          "updated backend spikemodel -> v2\n"
          "  gguf:   " +
              v2 + "\n  config: " + config +
              "\n  eval:   100% (2/2)\n\nChat with it:\n  apogee chat -m spikemodel\n"
              "Roll back if needed:\n  apogee train rollback spikemodel\n");
    REQUIRE(fixture.run({"train", "rollback", "spikemodel"}, &out, &err) == 0);
    CHECK(out == "rolled back spikemodel: v2 -> v1\n  gguf: " + v1 +
                     "\n  nothing was deleted; v2 stays on disk\n");
    CHECK(fixture.run({"train", "rollback", "spikemodel"}, &out, &err) == 1);
    CHECK(out.empty());
    CHECK(err.find("v1 is the oldest version of 'spikemodel'") != std::string::npos);
}

TEST_CASE("an MLX promote and an adapter promote answer their own target in JSON, no gguf_path",
          "[commands][train][promote][rollback][json][mlx][adapter][65d]") {
    const RunFixture fixture;
    const std::string id = fixture.trained();
    (void)fixture.evaluated(id);
    const std::string id2 = fixture.trained(3);
    (void)fixture.evaluated(id2);
    std::string out;
    std::string err;

    // MLX: the fused model directory is what the backend runs.
    REQUIRE(fixture.run({"train", "promote", id, "--as", "fast", "--target", "mlx",
                         "--output-format", "json"},
                        &out, &err) == 0);
    INFO(out << err);
    const nlohmann::json mlx = one_document(out);
    const std::string m1 = ledger_of(fixture, "fast").find(1)->mlx_path;
    CHECK(mlx.at("target") == "mlx");
    CHECK(mlx.at("gguf_path").is_null());
    CHECK(mlx.at("weights") == m1);
    CHECK(mlx.at("created") == true);
    CHECK(mlx.at("entry").at("mlx_path") == m1);
    CHECK(mlx.at("entry").dump() == versions_row(fixture, "fast", 1));
    REQUIRE(fixture.run({"train", "promote", id2, "--as", "fast", "--output-format", "json"}, &out,
                        &err) == 0);
    CHECK(one_document(out).at("previous") == 1);
    REQUIRE(fixture.run({"train", "rollback", "fast", "--output-format", "json"}, &out, &err) == 0);
    const nlohmann::json mlx_back = one_document(out);
    CHECK(mlx_back.at("target") == "mlx");
    CHECK(mlx_back.at("gguf_path").is_null());
    CHECK(mlx_back.at("weights") == m1);
    CHECK(mlx_back.at("entry").dump() == versions_row(fixture, "fast", 1));

    // An adapter: the adapter is what the version is; the base untouched.
    const std::filesystem::path base = add_base_entry(fixture, "based");
    const std::string pin = apogee::models::sha256_hex(read_file(base));
    REQUIRE(fixture.run(
                {"train", "promote", id, "--as", "based", "--adapter", "--output-format", "json"},
                &out, &err) == 0);
    const nlohmann::json adapter = one_document(out);
    const std::string a1 = (fixture.training / "versions" / "based" / "v1.lora.gguf").string();
    CHECK(err.find("[promote] ") != std::string::npos);
    CHECK(adapter.at("object") == "train.promote");
    CHECK(adapter.at("backend") == "based");
    CHECK(adapter.at("version") == 1);
    CHECK(adapter.at("previous").is_null());
    CHECK(adapter.at("created") == false);
    CHECK(adapter.at("target") == "adapter");
    CHECK(adapter.at("gguf_path").is_null());
    CHECK(adapter.at("weights") == a1);
    CHECK(adapter.at("base") == base.string());
    CHECK(adapter.at("bytes").get<std::int64_t>() > 0);
    CHECK_FALSE(adapter.contains("scored_on"));
    CHECK(adapter.at("entry").at("adapter_path") == a1);
    CHECK(adapter.at("entry").at("base_sha256") == pin);
    CHECK(adapter.at("entry").dump() == versions_row(fixture, "based", 1));
    REQUIRE(fixture.run(
                {"train", "promote", id2, "--as", "based", "--adapter", "--output-format", "json"},
                &out, &err) == 0);
    CHECK(one_document(out).at("previous") == 1);
    REQUIRE(fixture.run({"train", "rollback", "based", "--output-format", "json"}, &out, &err) ==
            0);
    const nlohmann::json adapter_back = one_document(out);
    CHECK(adapter_back.at("target") == "adapter");
    CHECK(adapter_back.at("gguf_path").is_null());
    CHECK(adapter_back.at("weights") == a1);
    CHECK(adapter_back.at("version") == 1);
    CHECK(adapter_back.at("previous") == 2);
    CHECK(adapter_back.at("entry").dump() == versions_row(fixture, "based", 1));

    // A backend of another type since: refused, no document.
    REQUIRE(fixture.run({"train", "promote", id2, "--as", "fast"}, &out, &err) == 0);
    std::string edited = read_file(fixture.base.config_path);
    const std::string mlx_type = "  fast:\n    type: mlx\n";
    REQUIRE(edited.find(mlx_type) != std::string::npos);
    edited.replace(edited.find(mlx_type), mlx_type.size(), "  fast:\n    type: llamacpp\n");
    write_file(fixture.base.config_path, edited);
    CHECK(fixture.run({"train", "rollback", "fast", "--output-format", "json"}, &out, &err) == 1);
    CHECK(out.empty());
    CHECK(err.find("backend 'fast' is a llamacpp backend, and v2 runs on a mlx one") !=
          std::string::npos);
}

TEST_CASE("train rollback checks an adapter version's pin against the weights the entry runs now",
          "[commands][train][rollback][adapter]") {
    // 55e: rollback wrote the ledger's recorded pin without comparing it to
    // the base the entry runs now, so after a re-pull it printed "rolled
    // back" and the next load refused by hash. Promote pins as it registers;
    // rollback now checks before it writes.
    const RunFixture fixture;
    const std::filesystem::path base = add_base_entry(fixture, "based");
    const std::string first_pin = apogee::models::sha256_hex(read_file(base));
    const std::string id = fixture.trained();
    (void)fixture.evaluated(id);
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"train", "promote", id, "--as", "based", "--adapter"}, &out, &err) == 0);
    const std::string id2 = fixture.trained(3);
    (void)fixture.evaluated(id2);
    REQUIRE(fixture.run({"train", "promote", id2, "--as", "based", "--adapter"}, &out, &err) == 0);
    const std::filesystem::path v1 = fixture.training / "versions" / "based" / "v1.lora.gguf";
    const std::filesystem::path v2 = fixture.training / "versions" / "based" / "v2.lora.gguf";

    // A re-pull: other weights where model_path points, the active version
    // re-pinned over them by the door the doctor names.
    write_file(base, "GGUF the base weights, pulled again");
    const std::string now_pin = apogee::models::sha256_hex(read_file(base));
    REQUIRE(fixture.run({"config", "set-backend", "based", "--adapters", v2.string()}, &out,
                        &err) == 0);
    const std::string before = read_file(fixture.base.config_path);
    CHECK(fixture.run({"train", "rollback", "based"}, &out, &err) == 1);
    CHECK(err.find("v1's adapter " + v1.string() + " was pinned to other base weights (sha256 " +
                   first_pin.substr(0, 12) + ") than " + base.string() + " holds now (" +
                   now_pin.substr(0, 12) + ")") != std::string::npos);
    CHECK(err.find("nothing was repointed") != std::string::npos);
    CHECK(err.find("promote its run again over these weights: apogee train promote " + id +
                   " --as based --adapter") != std::string::npos);
    CHECK(out.find("rolled back") == std::string::npos);
    // Nothing written: the config and the ledger as they were.
    CHECK(read_file(fixture.base.config_path) == before);
    CHECK(ledger_of(fixture, "based").active_version == 2);

    // The door, run as printed: v1's run promoted again, pinned to today's.
    REQUIRE(fixture.run({"train", "promote", id, "--as", "based", "--adapter"}, &out, &err) == 0);
    CHECK(out.find("updated backend based -> v3 (adapter)") != std::string::npos);
    CHECK(ledger_of(fixture, "based").find(3)->base_sha256 == now_pin);

    // Back on the weights v2 was registered over, its pin holds, and the
    // rollback goes through with it.
    write_file(base, "GGUF the base weights");
    REQUIRE(fixture.run({"train", "rollback", "based"}, &out, &err) == 0);
    CHECK(out.find("rolled back based: v3 -> v2") != std::string::npos);
    const apogee::harness::Config rolled = apogee::harness::load_config(fixture.base.config_path);
    REQUIRE(rolled.find_backend("based")->adapters.size() == 1);
    CHECK(rolled.find_backend("based")->adapters.front().path == v2.string());
    CHECK(rolled.find_backend("based")->adapters.front().base_sha256 == first_pin);
}

TEST_CASE(
    "train promote --adapter onto an mlx entry registers the run's adapter directory as it is, "
    "converting nothing; formats never cross, said by name",
    "[commands][train][promote][adapter][mlx]") {
    const RunFixture fixture;
    // An mlx entry over a stand-in MLX directory: a configuration and a shard.
    const std::filesystem::path base = fixture.home / "models" / "tiny" / "mlx" / "cccccccccccc";
    write_file(base / "config.json", R"({"model_type": "llama"})");
    write_file(base / "model.safetensors", "the base shard");
    write_file(fixture.base.config_path, read_file(fixture.base.config_path) +
                                             "  fast:\n    type: mlx\n    model_path: " +
                                             apogee::harness::yaml_scalar(base.string()) + "\n");
    (void)add_base_entry(fixture, "based");
    const std::string id = fixture.trained();
    (void)fixture.evaluated(id);
    std::string out;
    std::string err;

    const std::string before = read_file(fixture.base.config_path);
    REQUIRE(fixture.run({"train", "promote", id, "--as", "fast", "--adapter"}, &out, &err) == 0);
    INFO(out << err);
    const std::filesystem::path v1 = fixture.training / "versions" / "fast" / "v1.lora";
    CHECK(out.find("updated backend fast -> v1 (adapter)") != std::string::npos);
    CHECK(out.find("the mlx-lm directory as it is") != std::string::npos);
    CHECK(err.find("no conversion: the mlx-lm adapter directory is registered as it is") !=
          std::string::npos);
    CHECK(err.find("converting") == std::string::npos);
    CHECK(err.find("mock converter") == std::string::npos);
    // The run's directory, copied whole -- and the run's own copy kept.
    const std::filesystem::path run_adapter{fixture.manifest(id).adapter_dir};
    CHECK(read_file(v1 / "adapter_config.json") == read_file(run_adapter / "adapter_config.json"));
    CHECK(read_file(v1 / "adapters.safetensors") ==
          read_file(run_adapter / "adapters.safetensors"));
    CHECK(std::filesystem::exists(run_adapter / "adapters.safetensors"));
    // Pinned to the MLX base by the store's id rule, registered through the
    // one editor, the base's files untouched.
    const std::string pin = apogee::backends::weights_sha256(base);
    REQUIRE_FALSE(pin.empty());
    CHECK(read_file(fixture.base.config_path) ==
          apogee::harness::set_backend_adapters(
              before, "fast",
              {apogee::harness::AdapterConfig{.path = v1.string(), .base_sha256 = pin}}));
    CHECK(read_file(base / "model.safetensors") == "the base shard");
    const apogee::training::VersionLedger ledger = ledger_of(fixture, "fast");
    CHECK(ledger.find(1)->adapter_path == v1.string());
    CHECK(ledger.find(1)->base_sha256 == pin);
    CHECK(ledger.find(1)->mlx());

    // mlx-lm loads one adapter: another already on the entry is said.
    write_file(fixture.base.config_path,
               apogee::harness::set_backend_adapters(
                   read_file(fixture.base.config_path), "fast",
                   {apogee::harness::AdapterConfig{.path = (fixture.home / "other").string(),
                                                   .base_sha256 = pin}}));
    const std::string id2 = fixture.trained(3);
    (void)fixture.evaluated(id2);
    CHECK(fixture.run({"train", "promote", id2, "--as", "fast", "--adapter"}, &out, &err) == 1);
    CHECK(err.find("'fast' is an mlx entry, which applies one adapter") != std::string::npos);
    CHECK(err.find("apogee config set-backend fast --adapters") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.training / "versions" / "fast" / "v2.lora"));

    // Formats never cross: an mlx run's adapter onto a llamacpp entry is
    // refused naming both formats, and a peft run's onto an mlx entry.
    apogee::training::RunManifest mlx_run = fixture.manifest(id2);
    mlx_run.trainer = "mlx";
    REQUIRE(apogee::training::write_manifest(fixture.training / "runs" / id2, mlx_run).empty());
    const std::string unchanged = read_file(fixture.base.config_path);
    CHECK(fixture.run({"train", "promote", id2, "--as", "based", "--adapter"}, &out, &err) == 1);
    CHECK(err.find("an mlx-lm adapter (trainer mlx)") != std::string::npos);
    CHECK(err.find("a llamacpp entry applies a GGUF LoRA") != std::string::npos);
    CHECK(err.find("adapter formats never cross") != std::string::npos);
    apogee::training::RunManifest peft_run = mlx_run;
    peft_run.trainer = "peft";
    REQUIRE(apogee::training::write_manifest(fixture.training / "runs" / id2, peft_run).empty());
    CHECK(fixture.run({"train", "promote", id2, "--as", "fast", "--adapter"}, &out, &err) == 1);
    CHECK(err.find("a PEFT adapter (trainer peft)") != std::string::npos);
    CHECK(read_file(fixture.base.config_path) == unchanged);
    CHECK_FALSE(std::filesystem::exists(fixture.training / "versions" / "based"));
}

// ---------------------------------------------------------------------------
// The gate on the base that serves (53c): an adapter onto a quantized base is
// scored there, through the real command tree on the mock trainer.
// ---------------------------------------------------------------------------

namespace {

/// An entry over a Q4_K_M base -- a header that says so, in the store -- a
/// stand-in the mock's candidate runs over, appended under `backends:`.
std::filesystem::path add_q4_entry(const RunFixture& fixture, std::string_view name) {
    const std::filesystem::path base =
        fixture.home / "models" / "tiny" / "gguf" / "cccccccccccc" / "tiny-Q4_K_M.gguf";
    apogee::testing::GgufBuilder header;
    header.magic().u32(3).u64(1).u64(2);
    header.string_kv("general.architecture", "llama");
    header.u32_kv("general.file_type", 15);  // MOSTLY_Q4_K_M
    header.tensor("token_embd.weight");
    write_file(base, header.bytes());
    write_file(fixture.base.config_path, read_file(fixture.base.config_path) + "  " +
                                             std::string{name} +
                                             ":\n    type: llamacpp\n    model_path: " +
                                             apogee::harness::yaml_scalar(base.string()) + "\n");
    return base;
}

/// A complete mock run over `dataset`, its id.
std::string trained_on(const RunFixture& fixture, const std::string& dataset) {
    std::string err;
    REQUIRE(fixture.run(
                {"train", "run", "tiny", "--dataset", dataset, "--trainer", "mock", "--iters", "2"},
                nullptr, &err) == 0);
    return apogee::training::TrainingStore{fixture.training}.list_runs().front().id;
}

}  // namespace

TEST_CASE(
    "train promote --adapter onto a quantized base scores the candidate there, once, says so, "
    "and a candidate under the floor never registers",
    "[commands][train][promote][adapter][serving][65d]") {
    const RunFixture fixture;
    (void)add_q4_entry(fixture, "q4");
    (void)add_base_entry(fixture, "based");
    const std::string suite = (fixture.home / "suite.jsonl").string();
    const std::string id = fixture.trained();
    std::string out;
    std::string err;

    // No suite anywhere -- the run never evaluated, none configured: refused
    // before anything is built, naming the flag.
    CHECK(fixture.run({"train", "promote", id, "--as", "q4", "--adapter"}, &out, &err) == 1);
    CHECK(err.find("no eval suite to score run " + id +
                   " on tiny-Q4_K_M.gguf (Q4_K_M), the base 'q4' serves -- pass --suite "
                   "<path|name>") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.training / "versions"));
    // --suite has nothing to act on where the run's own eval gates -- past
    // that gate, here by --force.
    CHECK(fixture.run(
              {"train", "promote", id, "--as", "based", "--adapter", "--suite", suite, "--force"},
              &out, &err) == 1);
    CHECK(err.find("--suite has nothing to act on: this promote is gated on run " + id +
                   "'s recorded eval") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.training / "versions"));

    // With a suite: no `train eval` first -- the one eval is the gate's, on
    // the base the version will serve on, and the report says where.
    const std::string before = read_file(fixture.base.config_path);
    REQUIRE(fixture.run({"train", "promote", id, "--as", "q4", "--adapter", "--suite", suite}, &out,
                        &err) == 0);
    INFO(out << err);
    CHECK(err.find("[promote] scoring the candidate where it will serve: tiny-Q4_K_M.gguf "
                   "(Q4_K_M), the base 'q4' serves -- suite " +
                   suite + " (2 item(s)); no judge: unmatched items skip") != std::string::npos);
    CHECK(err.find("[promote] scored on tiny-Q4_K_M.gguf (Q4_K_M): 100% (2/2)") !=
          std::string::npos);
    CHECK(out.find("  eval:    100% (2/2), scored on tiny-Q4_K_M.gguf (Q4_K_M)\n") !=
          std::string::npos);
    // The full-precision score was never computed: the run has no eval.
    CHECK_FALSE(fixture.manifest(id).eval.has_value());
    // The version records the gate that let it through, and where.
    const apogee::training::VersionLedger ledger = ledger_of(fixture, "q4");
    REQUIRE(ledger.find(1) != nullptr);
    CHECK(ledger.find(1)->eval_passed == true);
    CHECK(ledger.find(1)->eval_score == 1.0);
    CHECK(ledger.find(1)->eval_scored_on == "tiny-Q4_K_M.gguf (Q4_K_M)");
    CHECK(read_file(fixture.base.config_path) != before);

    // A candidate that degrades below the floor where it serves: refused,
    // saying where, the adapter it built removed, nothing registered.
    write_file(fixture.training / "datasets" / "degraded.jsonl",
               "{\"mock\": {\"answer\": \"something else entirely\"}}\n");
    const std::string degraded = trained_on(fixture, "degraded");
    const std::string at_v1 = read_file(fixture.base.config_path);
    CHECK(fixture.run({"train", "promote", degraded, "--as", "q4", "--adapter", "--suite", suite},
                      &out, &err) == 1);
    CHECK(err.find("the eval gate failed for run " + degraded +
                   ", scored on tiny-Q4_K_M.gguf (Q4_K_M), the base 'q4' serves (50%: 1/2 "
                   "passed)") != std::string::npos);
    CHECK(err.find("the adapter was removed, and the config and the version ledger are "
                   "unchanged") != std::string::npos);
    CHECK(read_file(fixture.base.config_path) == at_v1);
    CHECK_FALSE(std::filesystem::exists(fixture.training / "versions" / "q4" / "v2.lora.gguf"));
    CHECK(ledger_of(fixture, "q4").active_version == 1);
    CHECK(ledger_of(fixture, "q4").versions.size() == 1);

    // --force skips the gate, as it says: nothing scored, the version
    // carrying no eval, and said.
    REQUIRE(fixture.run({"train", "promote", degraded, "--as", "q4", "--adapter", "--force"}, &out,
                        &err) == 0);
    CHECK(err.find("promoting despite the gate (--force): run " + degraded +
                   " was not scored on tiny-Q4_K_M.gguf (Q4_K_M), the base 'q4' serves") !=
          std::string::npos);
    CHECK(err.find("[promote] scoring") == std::string::npos);
    const apogee::training::VersionLedger forced = ledger_of(fixture, "q4");
    REQUIRE(forced.find(2) != nullptr);
    CHECK_FALSE(forced.find(2)->eval_passed.has_value());
    CHECK(forced.find(2)->eval_scored_on.empty());

    // In JSON (65d): where the gate scored it, beside the row that records it.
    REQUIRE(fixture.run({"train", "promote", id, "--as", "q4", "--adapter", "--suite", suite,
                         "--output-format", "json"},
                        &out, &err) == 0);
    const nlohmann::json document = nlohmann::json::parse(out);
    CHECK(document.at("version") == 3);
    CHECK(document.at("previous") == 2);
    CHECK(document.at("scored_on") == "tiny-Q4_K_M.gguf (Q4_K_M)");
    CHECK(document.at("entry").at("eval_scored_on") == "tiny-Q4_K_M.gguf (Q4_K_M)");
    CHECK(err.find("[promote] scored on tiny-Q4_K_M.gguf (Q4_K_M)") != std::string::npos);
}

TEST_CASE(
    "the doctor's door for a promoted adapter whose base changed promotes its run again, and "
    "runs as printed",
    "[commands][train][check][adapters][doors]") {
    const RunFixture fixture;
    const std::filesystem::path based = add_base_entry(fixture, "based");
    const std::filesystem::path q4 = add_q4_entry(fixture, "q4");
    const std::string suite = (fixture.home / "suite.jsonl").string();
    const std::string id = fixture.trained();
    (void)fixture.evaluated(id);
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"train", "promote", id, "--as", "based", "--adapter"}, &out, &err) == 0);
    const std::string unscored = fixture.trained(3);
    REQUIRE(fixture.run({"train", "promote", unscored, "--as", "q4", "--adapter", "--suite", suite},
                        &out, &err) == 0);

    // Both bases rewritten under their adapters.
    write_file(based, "GGUF other base weights");
    // Another size than add_q4_entry's header: the memo knows a file by its
    // size and time, and Windows can stamp two writes a tick apart alike.
    apogee::testing::GgufBuilder header;
    header.magic().u32(3).u64(1).u64(2);
    header.string_kv("general.architecture", "qwen2moe");
    header.u32_kv("general.file_type", 15);
    header.tensor("token_embd.weight");
    write_file(q4, header.bytes());

    const auto adapter_row = [&fixture](const std::string& name) {
        std::string json;
        std::string ignored;
        (void)fixture.run({"check", "--output-format", "json"}, &json, &ignored);
        const nlohmann::json document = nlohmann::json::parse(json);
        for (const nlohmann::json& row : document.at("rows")) {
            if (row.at("section") == "Adapters" && row.at("name") == name) {
                return row;
            }
        }
        return nlohmann::json{};
    };
    // Each door as a person types it after `apogee`: before ` to `, its
    // blank filled.
    const auto door_of = [](std::string remedy, const std::string& blank,
                            const std::string& filled) {
        remedy.resize(remedy.find(" to "));
        if (const std::size_t at = remedy.find(blank); at != std::string::npos) {
            remedy.replace(at, blank.size(), filled);
        }
        std::vector<std::string> words;
        std::istringstream in{remedy};
        for (std::string word; in >> word;) {
            words.push_back(word);
        }
        REQUIRE(words.front() == "apogee");
        words.erase(words.begin());
        return words;
    };

    // The run's own eval gates the full-precision base's: the door is the
    // promote alone.
    const nlohmann::json changed = adapter_row("based: v1.lora.gguf");
    REQUIRE(changed.is_object());
    CHECK(changed["status"] == "fail");
    CHECK(changed["detail"].get<std::string>().find("than the base " + based.string() +
                                                    " holds now") != std::string::npos);
    const std::string remedy = changed.value("remedy", std::string{});
    CHECK(remedy == "apogee train promote " + id +
                        " --as based --adapter to promote its run again over these weights");
    REQUIRE(fixture.run(door_of(remedy, {}, {}), &out, &err) == 0);
    CHECK(adapter_row("based: v2.lora.gguf")["status"] == "ok");

    // A quantized base's gate scores there, and nothing names its suite: the
    // door says to, and runs with the blank filled.
    const nlohmann::json q4_changed = adapter_row("q4: v1.lora.gguf");
    REQUIRE(q4_changed.is_object());
    CHECK(q4_changed["status"] == "fail");
    const std::string q4_remedy = q4_changed.value("remedy", std::string{});
    CHECK(q4_remedy == "apogee train promote " + unscored +
                           " --as q4 --adapter --suite <path|name> to promote its run again "
                           "over these weights");
    REQUIRE(fixture.run(door_of(q4_remedy, "<path|name>", suite), &out, &err) == 0);
    CHECK(adapter_row("q4: v2.lora.gguf")["status"] == "ok");
}

TEST_CASE("train promote completes its --adapter flag",
          "[commands][train][promote][adapter][completion]") {
    // ADR 0007: a new flag is offered the moment it exists.
    const Fixture fixture;
    const std::ostringstream captured;
    std::streambuf* old_out = std::cout.rdbuf(captured.rdbuf());
    int code = -1;
    {
        apogee::commands::RootCommand root{apogee::commands::default_registry()};
        std::vector<const char*> argv{"apogee", "__complete", "train", "promote", "r1", "--ad"};
        code = root.run(static_cast<int>(argv.size()), argv.data());
    }
    std::cout.rdbuf(old_out);
    CHECK(code == 0);
    CHECK(captured.str().find("--adapter\n") != std::string::npos);
}

TEST_CASE("train promote completes its --suite and --judge flags",
          "[commands][train][promote][serving][completion]") {
    // ADR 0007: the gate's two flags (53c), offered the moment they exist --
    // and their values answered as train eval's are.
    const Fixture fixture;
    for (const auto& [typed, offered] :
         {std::pair<std::string, std::string>{"--su", "--suite\n"}, {"--ju", "--judge\n"}}) {
        const std::ostringstream captured;
        std::streambuf* old_out = std::cout.rdbuf(captured.rdbuf());
        int code = -1;
        {
            apogee::commands::RootCommand root{apogee::commands::default_registry()};
            std::vector<const char*> argv{"apogee",  "__complete", "train",
                                          "promote", "r1",         typed.c_str()};
            code = root.run(static_cast<int>(argv.size()), argv.data());
        }
        std::cout.rdbuf(old_out);
        CHECK(code == 0);
        CHECK(captured.str().find(offered) != std::string::npos);
    }
    const std::ostringstream captured;
    std::streambuf* old_out = std::cout.rdbuf(captured.rdbuf());
    {
        apogee::commands::RootCommand root{apogee::commands::default_registry()};
        std::vector<const char*> argv{"apogee", "__complete", "train", "promote",
                                      "r1",     "--judge",    ""};
        (void)root.run(static_cast<int>(argv.size()), argv.data());
    }
    std::cout.rdbuf(old_out);
    CHECK(captured.str().find("local") != std::string::npos);
}

TEST_CASE("train promote and rollback complete --output-format and its two words",
          "[commands][train][promote][rollback][completion][65d]") {
    // ADR 0007: the flag, and its value set offered once, as every read's.
    const Fixture fixture;
    const auto complete = [](std::vector<const char*> argv) {
        const std::ostringstream captured;
        std::streambuf* old_out = std::cout.rdbuf(captured.rdbuf());
        {
            apogee::commands::RootCommand root{apogee::commands::default_registry()};
            CHECK(root.run(static_cast<int>(argv.size()), argv.data()) == 0);
        }
        std::cout.rdbuf(old_out);
        return captured.str();
    };
    CHECK(complete({"apogee", "__complete", "train", "promote", "r1", "--outp"}) ==
          "--output-format\n");
    CHECK(complete({"apogee", "__complete", "train", "rollback", "b", "--outp"}) ==
          "--output-format\n");
    CHECK(complete({"apogee", "__complete", "train", "promote", "r1", "--as", "b",
                    "--output-format", ""}) == "text\njson\n");
    CHECK(complete({"apogee", "__complete", "train", "rollback", "b", "--output-format", ""}) ==
          "text\njson\n");
}

TEST_CASE(
    "a failing driver is a failed run through the command line, and a promote whose build "
    "fails leaves the config and the ledger untouched",
    "[commands][train][run][promote]") {
    const RunFixture fixture;
    write_file(fixture.training / "datasets" / "broken.jsonl",
               "{\"mock\": {\"error\": \"GPU on fire\"}}\n");
    std::string out;
    std::string err;
    CHECK(fixture.run(
              {"train", "run", "tiny", "--dataset", "broken", "--trainer", "mock", "--iters", "3"},
              &out, &err) == 2);
    CHECK(err.find("GPU on fire") != std::string::npos);
    CHECK(err.find("recorded as failed") != std::string::npos);
    const std::vector<apogee::training::RunSummary> runs =
        apogee::training::TrainingStore{fixture.training}.list_runs();
    REQUIRE(runs.size() == 1);
    CHECK(runs[0].status == "failed");
    const apogee::training::RunManifest failed = fixture.manifest(runs[0].id);
    CHECK(failed.error == "GPU on fire");
    CHECK(failed.iterations == 1);
    CHECK_FALSE(failed.finished_at.empty());
    // A failed run can be neither evaluated nor promoted.
    CHECK(fixture.run(
              {"train", "eval", runs[0].id, "--suite", (fixture.home / "suite.jsonl").string()},
              &out, &err) == 1);
    CHECK(err.find("only a complete run") != std::string::npos);
    CHECK(fixture.run({"train", "promote", runs[0].id, "--as", "tuned", "--force"}, &out, &err) ==
          1);
    CHECK(err.find("only a complete run") != std::string::npos);

    // A run whose adapter cannot be fused: the build fails after the gate,
    // and nothing downstream happens.
    write_file(fixture.training / "datasets" / "unfusable.jsonl",
               "{\"mock\": {\"fuse_error\": \"cannot fuse\"}}\n");
    REQUIRE(fixture.run({"train", "run", "tiny", "--dataset", "unfusable", "--trainer", "mock",
                         "--iters", "2"},
                        &out, &err) == 0);
    const std::string id = apogee::training::TrainingStore{fixture.training}.list_runs().front().id;
    (void)fixture.evaluated(id);
    const std::string before = read_file(fixture.base.config_path);
    CHECK(fixture.run({"train", "promote", id, "--as", "tuned"}, &out, &err) == 2);
    CHECK(err.find("cannot fuse") != std::string::npos);
    CHECK(err.find("unchanged") != std::string::npos);
    CHECK(read_file(fixture.base.config_path) == before);
    // No ledger; only the promotion lock's file (57g), which stays as the
    // config's own lock file does.
    CHECK_FALSE(std::filesystem::exists(fixture.training / "versions" / "tuned.json"));
    CHECK(std::filesystem::exists(fixture.training / "versions" / "tuned.promote.lock"));
    CHECK_FALSE(std::filesystem::exists(fixture.training / "runs" / id / "fused"));
    // Nothing half-built left in the store either.
    CHECK_FALSE(std::filesystem::exists(fixture.home / "models" / "tiny" / "gguf"));
}

// ---------------------------------------------------------------------------
// The pipelines item: `train pipeline run|resume|status`, `train regime run`
// and `train cycle run|status|halt|resume` on the mock trainer, the mock
// backend as teacher and judge, through the real command tree.
// ---------------------------------------------------------------------------

#include "logger/session.h"
#include "training/cycle.h"
#include "training/pipeline.h"

namespace {

constexpr std::string_view kKitTemplate =
    "name: {name}\ndescription: a test kit\nsynth:\n  system: |\n    Make examples.\n  seeds:\n"
    "    - greetings\n  count: 4\n  per_seed: 2\ntrain:\n  iters: 2\neval:\n  - prompt: please "
    "say hello\n    expected: hello\n";

std::string kit_text(const std::string& name) {
    std::string text{kKitTemplate};
    text.replace(text.find("{name}"), 6, name);
    return text;
}

/// The run fixture plus a mock teacher scripted to answer a JSON array of
/// examples, two custom kits whose suites the mock's echo passes, and the
/// suites and datasets the pipeline cases use. `{home}` in the extra
/// config is the fixture's home.
struct PipelineFixture {
    RunFixture base;
    std::filesystem::path home = base.home;
    std::filesystem::path training = base.training;

    explicit PipelineFixture(std::string extra_config = {}) {
        std::string config = read_file(base.base.config_path);
        config.insert(config.find("  vendor:\n"), "  teacher:\n    type: mock\n    model_path: " +
                                                      (home / "teacher.json").string() + "\n");
        for (std::size_t at = extra_config.find("{home}"); at != std::string::npos;
             at = extra_config.find("{home}")) {
            extra_config.replace(at, 6, home.string());
        }
        write_file(base.base.config_path, config + extra_config);
        write_file(
            home / "teacher.json",
            nlohmann::json{{"turns", nlohmann::json::array(
                                         {{{"text",
                                            "[{\"prompt\": \"say hello\", \"completion\": "
                                            "\"hello\"}, {\"prompt\": \"say hi\", \"completion\": "
                                            "\"hi\"}]"}}})}}
                .dump());
        write_file(training / "kits" / "alpha.yaml", kit_text("alpha"));
        write_file(training / "kits" / "beta.yaml", kit_text("beta"));
        write_file(training / "suites" / "hello.jsonl",
                   "{\"prompt\": \"say hello\", \"expected\": \"hello\"}\n");
        write_file(training / "suites" / "nope.jsonl",
                   "{\"prompt\": \"say nope\", \"expected\": \"nope\"}\n");
        write_file(training / "datasets" / "regress.jsonl", "{\"mock\": {\"answer\": \"nope\"}}\n");
    }

    int run(const std::vector<std::string>& args, std::string* out = nullptr,
            std::string* err = nullptr) const {
        return base.run(args, out, err);
    }

    [[nodiscard]] std::string spec_file(std::string_view second_dataset) const {
        const std::filesystem::path path = home / "pipe.yaml";
        write_file(path,
                   "name: two\nstudent: tiny\nstages:\n  - name: a\n    dataset: starter\n"
                   "    eval_suite: hello\n    iters: 2\n  - name: b\n    dataset: " +
                       std::string{second_dataset} + "\n    eval_suite: nope\n    iters: 2\n");
        return path.string();
    }

    [[nodiscard]] std::vector<apogee::training::PipelineSummary> pipelines() const {
        return apogee::training::TrainingStore{training}.list_pipelines();
    }

    [[nodiscard]] apogee::training::PipelineRunManifest pipeline(const std::string& id) const {
        const auto m = apogee::training::TrainingStore{training}.get_pipeline(id);
        REQUIRE(m.has_value());
        return *m;
    }

    /// The one pipeline run that was not there before -- two runs in one
    /// second share a start time, so "newest" is by exclusion.
    [[nodiscard]] std::string pipeline_since(
        const std::vector<apogee::training::PipelineSummary>& before) const {
        for (const apogee::training::PipelineSummary& candidate : pipelines()) {
            bool seen = false;
            for (const apogee::training::PipelineSummary& old : before) {
                seen = seen || old.id == candidate.id;
            }
            if (!seen) {
                return candidate.id;
            }
        }
        FAIL("no new pipeline run");
        return {};
    }

    void save_session(std::string started_at,
                      std::vector<apogee::harness::ChatMessage> messages) const {
        apogee::logger::Session session;
        session.chat_id = apogee::logger::new_chat_id();
        session.backend = "judge";
        session.started_at = std::move(started_at);
        session.messages = std::move(messages);
        apogee::logger::save(session);
    }
};

}  // namespace

TEST_CASE(
    "train pipeline run chains fused checkpoints under the cumulative gate, aborts on a "
    "regression, resumes after the fix, prints status, and promotes a stage run; refusals",
    "[commands][train][pipeline]") {
    const PipelineFixture fixture;
    std::string out;
    std::string err;
    const std::string spec = fixture.spec_file("regress");
    CHECK(fixture.run({"train", "pipeline", "run", "--pipeline", spec, "--trainer", "mock"}, &out,
                      &err) == 2);
    CHECK(err.find("cumulative eval gate") != std::string::npos);
    CHECK(err.find("[pipeline] two as pipe-") != std::string::npos);
    CHECK(out.find("pipeline aborted") != std::string::npos);
    REQUIRE(fixture.pipelines().size() == 1);
    const std::string id = fixture.pipelines().front().id;
    CHECK(id.starts_with("pipe-"));
    apogee::training::PipelineRunManifest m = fixture.pipeline(id);
    CHECK(m.status == "aborted");
    CHECK(m.stages[0].status == "passed");
    CHECK(m.stages[1].status == "failed");
    CHECK(std::filesystem::exists(fixture.training / "runs" / (id + "-s0") / "fused"));
    CHECK(fixture.base.manifest(id + "-s1").pipeline_run_id == id);
    CHECK(fixture.base.manifest(id + "-s1").parent_run == id + "-s0");

    REQUIRE(fixture.run({"train", "pipeline", "status", id}, &out, &err) == 0);
    CHECK(out.find("status:  aborted") != std::string::npos);
    CHECK(out.find("Resume from stage 2") != std::string::npos);
    CHECK(out.find("apogee train promote " + id + "-s0") != std::string::npos);
    REQUIRE(fixture.run({"train", "pipeline", "status"}, &out, &err) == 0);
    CHECK(out.find(id) != std::string::npos);
    CHECK(out.find("1/2") != std::string::npos);
    REQUIRE(fixture.run({"train", "status"}, &out, &err) == 0);
    CHECK(out.find("Pipeline: none in progress; 1 run(s), latest " + id + " aborted") !=
          std::string::npos);
    CHECK(out.find("Cycle: not configured") != std::string::npos);

    // Fixed, resumed: only stage b runs, the run completes, the stage run
    // is an ordinary run that eval and promote take.
    write_file(fixture.training / "datasets" / "regress.jsonl",
               read_file(fixture.training / "datasets" / "starter.jsonl"));
    const std::string s0_started = fixture.base.manifest(id + "-s0").started_at;
    REQUIRE(
        fixture.run({"train", "pipeline", "resume", id, "--pipeline", spec, "--trainer", "mock"},
                    &out, &err) == 0);
    CHECK(out.find("pipeline complete") != std::string::npos);
    CHECK(out.find("apogee train promote " + id + "-s1") != std::string::npos);
    CHECK(err.find("[pipeline] resuming") != std::string::npos);
    m = fixture.pipeline(id);
    CHECK(m.complete());
    CHECK(m.stages[1].status == "passed");
    CHECK(fixture.base.manifest(id + "-s0").started_at == s0_started);
    REQUIRE(fixture.run({"train", "eval", id + "-s1", "--suite", "hello"}, &out, &err) == 0);
    CHECK(out.find("already ran") != std::string::npos);
    REQUIRE(fixture.run({"train", "promote", id + "-s1", "--as", "staged"}, &out, &err) == 0);
    CHECK(std::filesystem::exists(fixture.base.version_file("staged", 1)));
    CHECK(fixture.run({"train", "pipeline", "resume", id, "--pipeline", spec}, &out, &err) == 1);
    CHECK(err.find("already complete") != std::string::npos);

    // A named pipeline from the config; resume finds the spec by name.
    write_file(fixture.base.base.config_path,
               read_file(fixture.base.base.config_path) +
                   "training:\n  trainer: mock\n  pipelines:\n    named:\n      student: tiny\n"
                   "      stages:\n        - name: only\n          dataset: starter\n"
                   "          eval_suite: hello\n          iters: 1\n");
    REQUIRE(fixture.run({"train", "pipeline", "run", "--pipeline", "named"}, &out, &err) == 0);
    CHECK(fixture.pipelines().size() == 2);
    const std::string named = fixture.pipelines().front().id;
    CHECK(fixture.pipeline(named).spec_name == "named");
    CHECK(fixture.run({"train", "pipeline", "resume", named}, &out, &err) == 1);
    CHECK(err.find("already complete") != std::string::npos);

    // Refusals, each before a run directory exists.
    const std::size_t before = fixture.pipelines().size();
    CHECK(fixture.run({"train", "pipeline", "run", "--pipeline", "nowhere"}, &out, &err) == 1);
    CHECK(err.find("no pipeline 'nowhere'") != std::string::npos);
    CHECK(fixture.run({"train", "pipeline", "run", "--pipeline", "nowhere.yaml"}, &out, &err) == 1);
    CHECK(err.find("no pipeline spec file") != std::string::npos);
    const std::string missing = fixture.spec_file("missing");
    CHECK(fixture.run({"train", "pipeline", "run", "--pipeline", missing}, &out, &err) == 1);
    CHECK(err.find("stage 'b'") != std::string::npos);
    CHECK(err.find("no dataset named 'missing'") != std::string::npos);
    write_file(fixture.home / "bad.yaml", "student: tiny\nstages: []\n");
    CHECK(fixture.run(
              {"train", "pipeline", "run", "--pipeline", (fixture.home / "bad.yaml").string()},
              &out, &err) == 1);
    CHECK(err.find("at least one stage") != std::string::npos);
    write_file(fixture.home / "nostudent.yaml",
               "stages:\n  - name: a\n    dataset: starter\n    eval_suite: hello\n");
    CHECK(fixture.run({"train", "pipeline", "run", "--pipeline",
                       (fixture.home / "nostudent.yaml").string()},
                      &out, &err) == 1);
    CHECK(err.find("names no student") != std::string::npos);
    CHECK(fixture.run({"train", "pipeline", "resume", "nope"}, &out, &err) == 1);
    CHECK(err.find("no pipeline run 'nope'") != std::string::npos);
    CHECK(fixture.run({"train", "pipeline", "resume", "../x"}, &out, &err) == 1);
    CHECK(fixture.run({"train", "pipeline", "status", "nope"}, &out, &err) == 1);
    CHECK(fixture.pipelines().size() == before);

    // Judge items through a named judge; a lost verdict aborts.
    write_file(fixture.training / "suites" / "free.jsonl", "{\"prompt\": \"free\"}\n");
    write_file(fixture.home / "judged.yaml",
               "student: tiny\nstages:\n  - name: a\n    dataset: starter\n    eval_suite: "
               "free\n    iters: 1\n");
    REQUIRE(fixture.run({"train", "pipeline", "run", "--pipeline",
                         (fixture.home / "judged.yaml").string(), "--judge", "judge"},
                        &out, &err) == 0);
    CHECK(fixture.pipeline(fixture.pipelines().front().id).stages[0].eval->judge_backend ==
          "judge");
    CHECK(fixture.run({"train", "pipeline", "run", "--pipeline",
                       (fixture.home / "judged.yaml").string(), "--judge", "vendor"},
                      &out, &err) == 1);
    CHECK(err.find("vendor-CLI") != std::string::npos);
}

TEST_CASE(
    "train regime run distils through the teacher over the kits in order, promotes with --as "
    "and stops with --no-promote; flags win over a named regime; every refusal comes first",
    "[commands][train][regime]") {
    const PipelineFixture fixture;
    std::string out;
    std::string err;
    REQUIRE(
        fixture.run({"train", "regime", "run", "--teacher", "teacher", "--student", "tiny", "--kit",
                     "beta", "--kit", "alpha", "--count", "2", "--trainer", "mock", "--no-promote"},
                    &out, &err) == 0);
    CHECK(err.find("[regime] regime as regime-") != std::string::npos);
    CHECK(err.find("kits beta -> alpha") != std::string::npos);
    CHECK(out.find("kit beta: 2 example(s) in 1 call(s)") != std::string::npos);
    CHECK(out.find("pipeline complete") != std::string::npos);
    CHECK(out.find("Regime complete. Promote when ready") != std::string::npos);
    REQUIRE(fixture.pipelines().size() == 1);
    const std::string pipe = fixture.pipelines().front().id;
    CHECK(pipe.starts_with("regime-"));
    CHECK(pipe.ends_with("-pipe"));
    const apogee::training::PipelineRunManifest m = fixture.pipeline(pipe);
    CHECK(m.stages[0].name == "beta");
    CHECK(m.stages[1].name == "alpha");
    CHECK(m.complete());
    const std::filesystem::path work =
        fixture.training / "regime" / pipe.substr(0, pipe.size() - 5);
    CHECK(std::filesystem::exists(work / "beta.jsonl"));
    CHECK(std::filesystem::exists(work / "beta.eval.jsonl"));
    CHECK(std::filesystem::exists(work / "alpha.jsonl"));
    CHECK(fixture.base.manifest(pipe + "-s0").iters == 2);  // the kit's train.iters
    CHECK_FALSE(std::filesystem::exists(fixture.training / "versions"));
    // --no-promote wins over --as: the pipeline runs, nothing is promoted.
    REQUIRE(
        fixture.run({"train", "regime", "run", "--teacher", "teacher", "--student", "tiny", "--kit",
                     "alpha", "--count", "2", "--trainer", "mock", "--as", "held", "--no-promote"},
                    &out, &err) == 0);
    CHECK(out.find("Promote when ready") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.training / "versions"));

    // Promoted as a new backend, the ledger and the config written.
    std::vector<apogee::training::PipelineSummary> seen = fixture.pipelines();
    REQUIRE(
        fixture.run({"train", "regime", "run", "--teacher", "teacher", "--student", "tiny", "--kit",
                     "alpha", "--count", "2", "--trainer", "mock", "--as", "tuned", "--iters", "1"},
                    &out, &err) == 0);
    CHECK(out.find("regime regime complete -- tuned is now v1") != std::string::npos);
    CHECK(std::filesystem::exists(fixture.base.version_file("tuned", 1)));
    CHECK(read_file(fixture.base.base.config_path).find("  tuned:\n    type: llamacpp\n") !=
          std::string::npos);
    CHECK(fixture.base.manifest(fixture.pipeline_since(seen) + "-s0").iters == 1);

    // A named regime, the flags winning field by field.
    write_file(fixture.base.base.config_path,
               read_file(fixture.base.base.config_path) +
                   "training:\n  trainer: mock\n  regimes:\n    mine:\n      teacher: teacher\n"
                   "      student: tiny\n      kits: [alpha, beta]\n      count: 2\n");
    seen = fixture.pipelines();
    REQUIRE(fixture.run({"train", "regime", "run", "mine", "--kit", "beta", "--no-promote"}, &out,
                        &err) == 0);
    CHECK(err.find("[regime] mine as") != std::string::npos);
    const std::string named = fixture.pipeline_since(seen);
    CHECK(fixture.pipeline(named).stages.size() == 1);
    CHECK(fixture.pipeline(named).stages[0].name == "beta");
    write_file(fixture.home / "spec.yaml",
               "teacher: teacher\nstudent: tiny\nkits: [alpha]\ncount: 2\n");
    REQUIRE(fixture.run({"train", "regime", "run", "--regime",
                         (fixture.home / "spec.yaml").string(), "--no-promote"},
                        &out, &err) == 0);
    CHECK(err.find("[regime] spec as") != std::string::npos);

    // The refusals, before any teacher call or work directory.
    const std::size_t before = fixture.pipelines().size();
    CHECK(fixture.run({"train", "regime", "run", "--student", "tiny", "--kit", "alpha"}, &out,
                      &err) == 1);
    CHECK(err.find("no teacher") != std::string::npos);
    CHECK(fixture.run({"train", "regime", "run", "--teacher", "vendor", "--student", "tiny",
                       "--kit", "alpha"},
                      &out, &err) == 1);
    CHECK(err.find("vendor-CLI") != std::string::npos);
    CHECK(fixture.run({"train", "regime", "run", "--teacher", "teacher", "--kit", "alpha"}, &out,
                      &err) == 1);
    CHECK(err.find("no student") != std::string::npos);
    CHECK(fixture.run({"train", "regime", "run", "--teacher", "teacher", "--student", "nope",
                       "--kit", "alpha"},
                      &out, &err) == 1);
    CHECK(err.find("student:") != std::string::npos);
    CHECK(fixture.run({"train", "regime", "run", "--teacher", "teacher", "--student", "tiny"}, &out,
                      &err) == 1);
    CHECK(err.find("no kits") != std::string::npos);
    CHECK(fixture.run({"train", "regime", "run", "--teacher", "teacher", "--student", "tiny",
                       "--kit", "nope"},
                      &out, &err) == 1);
    CHECK(err.find("kit 'nope'") != std::string::npos);
    CHECK(fixture.run({"train", "regime", "run", "nowhere"}, &out, &err) == 1);
    CHECK(err.find("no regime 'nowhere'") != std::string::npos);
    CHECK(fixture.run({"train", "regime", "run", "--regime", "nowhere.yaml"}, &out, &err) == 1);
    CHECK(fixture.run({"train", "regime", "run", "--teacher", "teacher", "--student", "tiny",
                       "--kit", "alpha", "--as", "judge"},
                      &out, &err) == 1);
    CHECK(err.find("is a mock backend") != std::string::npos);
    CHECK(fixture.run({"train", "regime", "run", "--teacher", "teacher", "--student", "tiny",
                       "--kit", "alpha", "--max-tokens", "0"},
                      &out, &err) == 1);
    CHECK(fixture.pipelines().size() == before);
}

TEST_CASE(
    "train regime list and show read the shipped foundation -- seeded, edited, under a "
    "training.regimes entry -- as text and as documents, and a named spec that does not parse "
    "is said",
    "[commands][train][regime][regimes]") {
    const PipelineFixture fixture;
    std::string out;
    std::string err;
    const std::filesystem::path spec = fixture.training / "regimes" / "foundation.yaml";
    REQUIRE(std::filesystem::exists(spec));  // seeded with the data directory
    const std::string description =
        "The four general kits as one gated pipeline -- instruction-following, structured "
        "output, summarization, then reasoning.";

    REQUIRE(fixture.run({"train", "regime", "list"}, &out, &err) == 0);
    CHECK(
        out.starts_with("NAME             SOURCE   KITS  DESCRIPTION\n"
                        "apogee           seeded   0     Apogee's own protocol"));
    CHECK(out.find("\nfoundation       seeded   4     " + description + "\n") != std::string::npos);
    CHECK(out.find("\nharness-helpers  seeded   3     The harness chores") != std::string::npos);
    CHECK(out.find("\nknowledge        seeded   1     The knowledge-capture clerk") !=
          std::string::npos);
    REQUIRE(fixture.run({"train", "regime", "show", "foundation"}, &out, &err) == 0);
    CHECK(out == "foundation  seeded  " + spec.string() + "\n" + description +
                     "\n\nkits, in order:\n"
                     "  1. instruction-following\n"
                     "  2. structured-output\n"
                     "  3. summarization\n"
                     "  4. reasoning\n"
                     "count:       each kit's own synth.count\n"
                     "iters:       each kit's own train.iters\n"
                     "temperature: each kit's own\n"
                     "teacher:     yours: --teacher <backend>\n"
                     "student:     yours: --student <snapshot>\n");

    // The documents: the list idiom, and one regime whole.
    REQUIRE(fixture.run({"train", "regime", "list", "--output-format", "json"}, &out, &err) == 0);
    nlohmann::json list = nlohmann::json::parse(out);
    CHECK(list["object"] == "list");
    REQUIRE(list["data"].size() == 4);
    CHECK(list["data"][0]["name"] == "apogee");
    CHECK(list["data"][1]["name"] == "foundation");
    CHECK(list["data"][1]["source"] == "seeded");
    CHECK(list["data"][1]["path"] == spec.string());
    CHECK(list["data"][1]["kits"].size() == 4);
    CHECK(list["problems"].empty());
    REQUIRE(fixture.run({"train", "regime", "show", "foundation", "--output-format", "json"}, &out,
                        &err) == 0);
    const nlohmann::json shown = nlohmann::json::parse(out);
    CHECK(shown["object"] == "training.regime");
    CHECK(shown["description"] == description);
    CHECK(shown["kits"][3] == "reasoning");
    CHECK(shown["teacher"] == "");
    CHECK(shown["student"] == "");
    CHECK(fixture.run({"train", "regime", "show", "nope"}, &out, &err) == 1);
    CHECK(
        err.find(
            "no regime named 'nope' (there are: apogee, foundation, harness-helpers, knowledge)") !=
        std::string::npos);
    CHECK(fixture.run({"train", "regime", "list", "--output-format", "stream-json"}, &out, &err) !=
          0);  // a read is text or a document

    // Without its file, the compiled-in text; edited, the user's; under a
    // config entry of its name, the entry -- and a file of the user's own.
    std::filesystem::remove(spec);
    REQUIRE(fixture.run({"train", "regime", "list"}, &out, &err) == 0);
    CHECK(out.find("foundation       shipped  4") != std::string::npos);
    write_file(spec, "description: mine now\nkits: [reasoning]\n");
    write_file(fixture.training / "regimes" / "quick.yaml", "kits: [alpha]\ncount: 2\n");
    REQUIRE(fixture.run({"train", "regime", "list"}, &out, &err) == 0);
    CHECK(out.find("foundation       user     1     mine now\n") != std::string::npos);
    CHECK(out.find("quick            user     1") != std::string::npos);
    write_file(fixture.base.base.config_path,
               read_file(fixture.base.base.config_path) +
                   "training:\n  regimes:\n    foundation:\n      kits: [alpha, beta]\n");
    REQUIRE(fixture.run({"train", "regime", "show", "foundation"}, &out, &err) == 0);
    CHECK(out.starts_with("foundation  user  (training.regimes entry)\n"));
    CHECK(out.find("  2. beta\n") != std::string::npos);

    // A spec of the user's that does not parse: listed as skipped, and a run
    // naming it is told why rather than that nothing is there.
    write_file(fixture.training / "regimes" / "quick.yaml", "kits: [unterminated\n");
    REQUIRE(fixture.run({"train", "regime", "list"}, &out, &err) == 0);
    CHECK(err.find("[regime] skipped: " + (fixture.training / "regimes" / "quick.yaml").string()) !=
          std::string::npos);
    CHECK(out.find("quick") == std::string::npos);
    CHECK(fixture.run(
              {"train", "regime", "run", "quick", "--teacher", "teacher", "--student", "tiny"},
              &out, &err) == 1);
    CHECK(err.find("regime 'quick': " + (fixture.training / "regimes" / "quick.yaml").string()) !=
          std::string::npos);
}

TEST_CASE(
    "train pipeline list and show read the named specs and their stages, as text and as "
    "documents; a spec file shows too, and a name nothing answers is refused",
    "[commands][train][pipeline][specs]") {
    // M30: the named pipelines had no read -- completion alone named them.
    const PipelineFixture fixture{
        "training:\n  trainer: mock\n  pipelines:\n    nightly:\n      student: tiny\n"
        "      stages:\n        - name: base\n          dataset: starter\n"
        "          eval_suite: hello\n          iters: 2\n    two:\n      student: tiny\n"
        "      stages:\n        - name: a\n          dataset: starter\n"
        "          eval_suite: hello\n        - name: b\n          dataset: regress\n"
        "          eval_suite: nope\n          rehearsal_fraction: 0.1\n"};
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"train", "pipeline", "list"}, &out, &err) == 0);
    CHECK(out ==
          "NAME     STAGES  STUDENT\n"
          "nightly  1       tiny\n"
          "two      2       tiny\n");
    CHECK(err.empty());
    REQUIRE(fixture.run({"train", "pipeline", "show", "two"}, &out, &err) == 0);
    CHECK(out ==
          "two  (training.pipelines entry)\n"
          "student: tiny\n"
          "\n"
          "#  STAGE  DATASET  GATE\n"
          "1  a      starter  hello\n"
          "2  b      regress  hello + nope\n"
          "\n"
          "a stage passes when its GATE -- its own suite and every earlier stage's -- scores "
          "100%\n");

    // The documents: one spec whole, and the list of them in the same shape.
    REQUIRE(fixture.run({"train", "pipeline", "show", "two", "--output-format", "json"}, &out,
                        &err) == 0);
    const nlohmann::json two = nlohmann::json::parse(out);
    const nlohmann::json stage_a{{"name", "a"},
                                 {"dataset", "starter"},
                                 {"eval_suite", "hello"},
                                 {"gate", {"hello"}},
                                 {"method", ""},
                                 {"iters", 0},
                                 {"batch_size", 0},
                                 {"num_layers", 0},
                                 {"grad_checkpoint", false},
                                 {"mask_prompt", false},
                                 {"rehearsal_fraction", 0.0}};
    nlohmann::json stage_b = stage_a;
    stage_b["name"] = "b";
    stage_b["dataset"] = "regress";
    stage_b["eval_suite"] = "nope";
    stage_b["gate"] = {"hello", "nope"};
    stage_b["rehearsal_fraction"] = 0.1;
    CHECK(two == nlohmann::json{{"object", "training.pipeline"},
                                {"name", "two"},
                                {"path", nullptr},
                                {"student", "tiny"},
                                {"stages", {stage_a, stage_b}}});
    REQUIRE(fixture.run({"train", "pipeline", "list", "--output-format", "json"}, &out, &err) == 0);
    const nlohmann::json list = nlohmann::json::parse(out);
    CHECK(list.at("object") == "list");
    REQUIRE(list.at("data").size() == 2);
    CHECK(list.at("data").at(0).at("name") == "nightly");
    CHECK(list.at("data").at(0).at("stages").size() == 1);
    nlohmann::json listed = two;
    listed.erase("object");
    CHECK(list.at("data").at(1) == listed);

    // A spec file shows as a run would read it, its path said.
    const std::string spec = fixture.spec_file("regress");
    REQUIRE(fixture.run({"train", "pipeline", "show", spec}, &out, &err) == 0);
    CHECK(out.starts_with("two  " + spec + "\nstudent: tiny\n"));
    REQUIRE(fixture.run({"train", "pipeline", "show", spec, "--output-format", "json"}, &out,
                        &err) == 0);
    CHECK(nlohmann::json::parse(out).at("path") == spec);

    // Refused as a run refuses the name; a read is never a stream.
    CHECK(fixture.run({"train", "pipeline", "show", "nope"}, &out, &err) == 1);
    CHECK(out.empty());
    CHECK(err ==
          "apogee train: no pipeline 'nope': not a spec file, and not an entry under "
          "training.pipelines\n");
    CHECK(fixture.run({"train", "pipeline", "list", "--output-format", "stream-json"}, &out,
                      &err) != 0);
    CHECK(err.find("expected 'text' or 'json'") != std::string::npos);

    // None named: said, and an empty list.
    const RunFixture bare;
    REQUIRE(bare.run({"train", "pipeline", "list"}, &out, &err) == 0);
    CHECK(out ==
          "no named pipelines -- add one under training.pipelines, or run a spec file with "
          "'apogee train pipeline run --pipeline <file>'\n");
    REQUIRE(bare.run({"train", "pipeline", "list", "--output-format", "json"}, &out, &err) == 0);
    CHECK(nlohmann::json::parse(out) ==
          nlohmann::json{{"object", "list"}, {"data", nlohmann::json::array()}});
}

TEST_CASE(
    "train regime run foundation runs the four bundled kits as one gated pipeline on the mock "
    "trainer: the echoing student fails the first kit's evals under a hard gate, and a soft "
    "gate runs all four",
    "[commands][train][regime][regimes]") {
    std::string out;
    std::string err;
    {
        const PipelineFixture fixture{"training:\n  trainer: mock\n"};
        CHECK(fixture.run({"train", "regime", "run", "foundation", "--teacher", "teacher",
                           "--student", "tiny", "--count", "2", "--no-promote"},
                          &out, &err) == 2);  // the gate's failure, as a pipeline's
        CHECK(err.find("[regime] foundation as") != std::string::npos);
        CHECK(err.find("kits instruction-following -> structured-output -> summarization -> "
                       "reasoning") != std::string::npos);
        CHECK(err.find("stage 'instruction-following' failed the cumulative eval gate") !=
              std::string::npos);
        REQUIRE(fixture.pipelines().size() == 1);
        const apogee::training::PipelineRunManifest stopped =
            fixture.pipeline(fixture.pipelines().front().id);
        REQUIRE(stopped.stages.size() == 4);
        REQUIRE(stopped.stages[0].eval.has_value());
        CHECK(stopped.stages[0].eval->total == 24);  // the deepened floor, gating
        CHECK_FALSE(stopped.stages[0].cumulative_passed);
        CHECK_FALSE(stopped.stages[1].eval.has_value());
    }
    const PipelineFixture fixture{"training:\n  trainer: mock\n  gate_mode: soft\n"};
    REQUIRE(fixture.run({"train", "regime", "run", "foundation", "--teacher", "teacher",
                         "--student", "tiny", "--count", "2", "--no-promote"},
                        &out, &err) == 0);
    REQUIRE(fixture.pipelines().size() == 1);
    const apogee::training::PipelineRunManifest ran =
        fixture.pipeline(fixture.pipelines().front().id);
    REQUIRE(ran.stages.size() == 4);
    CHECK(ran.stages[0].name == "instruction-following");
    CHECK(ran.stages[3].name == "reasoning");
    REQUIRE(ran.stages[3].eval.has_value());
    CHECK(ran.stages[3].eval->total == 96);  // every kit's evals, cumulatively
}

TEST_CASE(
    "train cycle run: a pass promotes and sets the anchor, no data skips, a regression fails "
    "and trips the breaker, halted refuses until resume; status, halt, --source; the sessions "
    "source needs consent and is consumed once",
    "[commands][train][cycle]") {
    const std::string cycle_block =
        "training:\n  trainer: mock\n  pipelines:\n    nightly:\n      student: tiny\n"
        "      stages:\n        - name: base\n          dataset: starter\n"
        "          eval_suite: hello\n          iters: 2\n  cycle:\n    pipeline: nightly\n"
        "    backend: nightly-model\n    circuit_breaker_k: 1\n    sources:\n"
        "      - type: directory\n        dir: {home}/queue\n";
    const PipelineFixture fixture{cycle_block};
    const std::filesystem::path queue = fixture.home / "queue";
    const std::filesystem::path cycle_dir = fixture.training / "cycle";
    std::string out;
    std::string err;

    REQUIRE(fixture.run({"train", "cycle", "status"}, &out, &err) == 0);
    CHECK(out.find("no cycle runs yet") != std::string::npos);
    REQUIRE(fixture.run({"train", "status"}, &out, &err) == 0);
    CHECK(out.find("Cycle: configured (pipeline 'nightly' -> nightly-model), no runs yet") !=
          std::string::npos);

    REQUIRE(fixture.run({"train", "cycle", "run"}, &out, &err) == 0);
    CHECK(out.find("cycle skipped") != std::string::npos);
    CHECK(std::filesystem::is_directory(queue));
    CHECK_FALSE(std::filesystem::exists(cycle_dir / "cycle.lock"));

    write_file(queue / "day1.jsonl", read_file(fixture.training / "datasets" / "starter.jsonl"));
    const std::string before = read_file(fixture.base.base.config_path);
    REQUIRE(fixture.run({"train", "cycle", "run"}, &out, &err) == 0);
    CHECK(out.find("cycle PASSED -- nightly-model promoted to v1") != std::string::npos);
    CHECK(err.find("[cycle] anchor set to v1") != std::string::npos);
    // The entry landed in the backends section through the one editor, and
    // not a line of the config was removed.
    const std::string after = read_file(fixture.base.base.config_path);
    CHECK(after.find(
              "  nightly-model:\n    type: llamacpp\n    model_path: " +
              apogee::harness::yaml_scalar(fixture.base.version_file("nightly-model", 1).string()) +
              "\n") != std::string::npos);
    CHECK(after.find("  nightly-model:") < after.find("training:"));
    std::size_t cursor = 0;
    std::istringstream lines{before};
    for (std::string line; std::getline(lines, line);) {
        cursor = after.find(line + "\n", cursor);
        REQUIRE(cursor != std::string::npos);
        cursor += line.size() + 1;
    }
    CHECK(std::filesystem::exists(queue / "consumed" / "day1.jsonl"));
    CHECK_FALSE(std::filesystem::exists(queue / "day1.jsonl"));
    std::string error;
    apogee::training::CycleHistory history =
        apogee::training::load_history(cycle_dir, "nightly-model", error);
    CHECK(history.anchor_version == 1);
    CHECK(history.total_runs == 2);
    REQUIRE(fixture.pipelines().size() == 1);
    CHECK(fixture.pipelines().front().id.starts_with("cycle-"));

    REQUIRE(fixture.run({"train", "cycle", "status"}, &out, &err) == 0);
    CHECK(out.find("anchor:            v1 (100%)") != std::string::npos);
    CHECK(out.find("skipped") != std::string::npos);
    CHECK(out.find("pass") != std::string::npos);
    CHECK(out.find("state:             idle") != std::string::npos);
    REQUIRE(fixture.run({"train", "status"}, &out, &err) == 0);
    CHECK(out.find("Cycle: idle; backend nightly-model; 2 run(s), 0 consecutive failure(s); "
                   "anchor v1 (100%)") != std::string::npos);

    // A regression: the pipeline aborts, the cycle fails, the breaker at 1
    // halts, nothing reached inference, the file stays queued.
    write_file(queue / "day2.jsonl", "{\"mock\": {\"answer\": \"nope\"}}\n");
    const std::string at_v1 = read_file(fixture.base.base.config_path);
    CHECK(fixture.run({"train", "cycle", "run"}, &out, &err) == 2);
    CHECK(out.find("cycle FAILED") != std::string::npos);
    CHECK(out.find("nothing reached inference") != std::string::npos);
    CHECK(out.find("the loop is halted") != std::string::npos);
    CHECK(read_file(fixture.base.base.config_path) == at_v1);
    CHECK(std::filesystem::exists(queue / "day2.jsonl"));
    CHECK(fixture.run({"train", "cycle", "run"}, &out, &err) == 1);
    CHECK(err.find("halted") != std::string::npos);
    CHECK(err.find("apogee train cycle resume") != std::string::npos);
    REQUIRE(fixture.run({"train", "status"}, &out, &err) == 0);
    CHECK(out.find("Cycle: HALTED -- circuit breaker") != std::string::npos);
    REQUIRE(fixture.run({"train", "cycle", "resume"}, &out, &err) == 0);
    CHECK(out.find("cycle resumed") != std::string::npos);
    history = apogee::training::load_history(cycle_dir, "nightly-model", error);
    CHECK_FALSE(history.halted);
    CHECK(history.consecutive_fails == 0);
    REQUIRE(fixture.run({"train", "cycle", "halt"}, &out, &err) == 0);
    CHECK(out.find("cycle halted") != std::string::npos);
    REQUIRE(fixture.run({"train", "cycle", "halt"}, &out, &err) == 0);
    CHECK(out.find("already halted") != std::string::npos);
    CHECK(fixture.run({"train", "cycle", "run"}, &out, &err) == 1);
    REQUIRE(fixture.run({"train", "cycle", "resume"}, &out, &err) == 0);
    REQUIRE(fixture.run({"train", "cycle", "resume"}, &out, &err) == 0);
    CHECK(out.find("was not halted") != std::string::npos);

    // --source replaces the queue for one run; the pass repoints v1 -> v2.
    std::filesystem::remove(queue / "day2.jsonl");
    write_file(fixture.home / "elsewhere" / "x.jsonl",
               read_file(fixture.training / "datasets" / "starter.jsonl"));
    REQUIRE(
        fixture.run({"train", "cycle", "run", "--source", (fixture.home / "elsewhere").string()},
                    &out, &err) == 0);
    CHECK(out.find("promoted to v2") != std::string::npos);
    CHECK(std::filesystem::exists(fixture.home / "elsewhere" / "consumed" / "x.jsonl"));
    CHECK(apogee::training::load_history(cycle_dir, "nightly-model", error).anchor_version == 1);

    // Unconfigured: refused naming the keys.
    const RunFixture bare;
    CHECK(bare.run({"train", "cycle", "run"}, &out, &err) == 1);
    CHECK(err.find("training.cycle is not configured") != std::string::npos);
    CHECK(bare.run({"train", "cycle", "resume"}, &out, &err) == 0);
    CHECK(out.find("nothing to resume") != std::string::npos);

    // Sessions: refused at load without consent; with it, consumed once.
    const std::string sessions_block =
        "training:\n  trainer: mock\n  pipelines:\n    nightly:\n      student: tiny\n"
        "      stages:\n        - name: base\n          dataset: starter\n"
        "          eval_suite: hello\n          iters: 2\n  cycle:\n    pipeline: nightly\n"
        "    backend: nightly-model\n    sources:\n      - type: sessions\n";
    const PipelineFixture refused{sessions_block};
    CHECK(refused.run({"train", "cycle", "run"}, &out, &err) == 1);
    CHECK(err.find("log_consent: true") != std::string::npos);
    const PipelineFixture consented{sessions_block + "        log_consent: true\n"};
    consented.save_session("2026-09-18T10:00:00Z",
                           {apogee::harness::ChatMessage::user("say hello"),
                            apogee::harness::ChatMessage::assistant("hello")});
    consented.save_session("2026-09-19T10:00:00Z", {apogee::harness::ChatMessage::user("q"),
                                                    apogee::harness::ChatMessage::assistant("a")});
    REQUIRE(consented.run({"train", "cycle", "run"}, &out, &err) == 0);
    CHECK(out.find("cycle PASSED") != std::string::npos);
    CHECK(err.find("[cycle] sessions: 2 exchange(s) from 2 session(s)") != std::string::npos);
    history = apogee::training::load_history(consented.training / "cycle", "nightly-model", error);
    CHECK(history.sessions_until == "2026-09-19T10:00:00Z");
    REQUIRE(consented.run({"train", "cycle", "run"}, &out, &err) == 0);
    CHECK(out.find("cycle skipped") != std::string::npos);
    REQUIRE(consented.run({"train", "cycle", "status"}, &out, &err) == 0);
    CHECK(out.find("sessions consumed: through 2026-09-19T10:00:00Z") != std::string::npos);
}

// --- 55h: `train pipeline` and `train cycle` speak JSON ---------------------------------
//
// Their default output, held byte for byte to a golden the verbs wrote before
// their machine faces existed; their documents, to the admin routes' bodies;
// their streams, to the manifest's transitions and the pass's narration.

#include <functional>
#include <iterator>
#include <optional>
#include <regex>
#include <string_view>

#include "platform/pid_lock.h"
#include "platform/platform.h"
#include "training/cycle.h"

namespace {

/// The two-stage spec's suites and datasets from the fixture, `nightly` the
/// cycle's one-stage pipeline over a queue directory, the breaker at 1.
constexpr std::string_view kCycleBlock =
    "training:\n  trainer: mock\n  pipelines:\n    nightly:\n      student: tiny\n"
    "      stages:\n        - name: base\n          dataset: starter\n"
    "          eval_suite: hello\n          iters: 2\n  cycle:\n    pipeline: nightly\n"
    "    backend: nightly-model\n    circuit_breaker_k: 1\n    sources:\n"
    "      - type: directory\n        dir: {home}/queue\n";

/// `text` with every occurrence of `from` replaced by `to`.
std::string replaced_all(std::string text, const std::string& from, const std::string& to) {
    if (from.empty()) {
        return text;
    }
    for (std::size_t at = text.find(from); at != std::string::npos;
         at = text.find(from, at + to.size())) {
        text.replace(at, from.size(), to);
    }
    return text;
}

/// What a run printed, with what differs between runs named instead: the
/// home's path, a pipeline's or a pass's id, a promoted GGUF's store id (and
/// its staging directory's), a time.
std::string normalized(const std::string& text, const std::filesystem::path& home) {
    std::string out = replaced_all(text, home.generic_string(), "<home>");
    out = replaced_all(out, home.string(), "<home>");
    // A path under it, as the golden spells one: Windows prints `\`.
    if constexpr (std::filesystem::path::preferred_separator == '\\') {
        std::ranges::replace(out, '\\', '/');
    }
    static const std::regex kRunId{"(pipe|cycle)-[0-9]{8}-[0-9]{6}(-[0-9]+)?"};
    out = std::regex_replace(out, kRunId, "$1-<id>");
    static const std::regex kStoreId{"/gguf/(\\.incoming-)?[0-9a-f]{12}/"};
    out = std::regex_replace(out, kStoreId, "/gguf/$1<id>/");
    static const std::regex kTime{"[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}Z?"};
    return std::regex_replace(out, kTime, "<time>");
}

/// One run as the golden records it: the command line, the exit code,
/// stdout, stderr.
std::string scenario(const PipelineFixture& fixture, const std::vector<std::string>& args) {
    std::string out;
    std::string err;
    const int code = fixture.run(args, &out, &err);
    std::string said = "=== apogee";
    for (const std::string& arg : args) {
        said += " " + arg;
    }
    return normalized(said, fixture.home) + "\n--- exit " + std::to_string(code) +
           "\n--- stdout\n" + normalized(out, fixture.home) + "--- stderr\n" +
           normalized(err, fixture.home);
}

/// Every path of the six verbs' default output, in order: a pipeline that
/// aborts at its gate, listed and shown, refused, resumed to complete and
/// refused again; a named one; the cycle with no history, skipped, passed,
/// failed into its breaker, refused while halted, and shown.
std::string train_text_battery() {
    std::string out;
    const PipelineFixture fixture{std::string{kCycleBlock}};
    const auto say = [&](const std::vector<std::string>& args) { out += scenario(fixture, args); };
    const std::string spec = fixture.spec_file("regress");
    say({"train", "pipeline", "status"});
    say({"train", "pipeline", "run", "--pipeline", spec, "--trainer", "mock"});
    REQUIRE(fixture.pipelines().size() == 1);
    const std::string id = fixture.pipelines().front().id;
    say({"train", "pipeline", "status"});
    say({"train", "pipeline", "status", id});
    say({"train", "pipeline", "status", "nope"});
    say({"train", "pipeline", "status", "../x"});
    write_file(fixture.training / "datasets" / "regress.jsonl",
               read_file(fixture.training / "datasets" / "starter.jsonl"));
    say({"train", "pipeline", "resume", id, "--pipeline", spec, "--trainer", "mock"});
    say({"train", "pipeline", "status", id});
    say({"train", "pipeline", "resume", id, "--pipeline", spec});
    say({"train", "pipeline", "run", "--pipeline", "nightly"});

    const std::filesystem::path queue = fixture.home / "queue";
    say({"train", "cycle", "status"});
    say({"train", "cycle", "run"});
    write_file(queue / "day1.jsonl", read_file(fixture.training / "datasets" / "starter.jsonl"));
    say({"train", "cycle", "run"});
    write_file(queue / "day2.jsonl", "{\"mock\": {\"answer\": \"nope\"}}\n");
    say({"train", "cycle", "run"});
    say({"train", "cycle", "run"});
    say({"train", "cycle", "status"});
    return out;
}

std::optional<std::string> slurp(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    if (!in.good()) {
        return std::nullopt;
    }
    return std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

}  // namespace

TEST_CASE(
    "train pipeline and train cycle print byte for byte what they printed before they spoke JSON",
    "[commands][train][pipeline][cycle][golden]") {
    const std::string actual = train_text_battery();
    // Written for review when asked to; never into the tree.
    if (const char* dir = std::getenv("APOGEE_TRAIN_TEXT_GOLDENS");
        dir != nullptr && *dir != '\0') {
        std::ofstream{std::filesystem::path{dir} / "train_pipeline_cycle_text.golden",
                      std::ios::binary}
            << actual;
    }
    const std::optional<std::string> golden = slurp(std::filesystem::path{APOGEE_TEST_FIXTURES} /
                                                    "cli" / "train_pipeline_cycle_text.golden");
    REQUIRE(golden.has_value());
    CHECK(actual == *golden);
}

#include "httpserver/admin_training.h"
#include "machine/protocol.h"
#include "support/cli_home.h"

namespace {

/// Every line of a stream, each one JSON object with a type -- or the test fails.
std::vector<nlohmann::json> stream_of(const std::string& out) {
    std::vector<nlohmann::json> events;
    std::istringstream in{out};
    for (std::string line; std::getline(in, line);) {
        INFO(line);
        const nlohmann::json event = nlohmann::json::parse(line, nullptr, false);
        REQUIRE(event.is_object());
        REQUIRE(event.contains("type"));
        events.push_back(event);
    }
    return events;
}

/// The events of one type.
std::vector<nlohmann::json> of_type(const std::vector<nlohmann::json>& events,
                                    std::string_view type) {
    std::vector<nlohmann::json> out;
    for (const nlohmann::json& event : events) {
        if (event.at("type") == type) {
            out.push_back(event);
        }
    }
    return out;
}

/// The lines of `text`, each normalized against `home`, kept when `keep` says.
template <typename Keep>
std::vector<std::string> lines_where(const std::string& text, const std::filesystem::path& home,
                                     Keep keep) {
    std::vector<std::string> out;
    std::istringstream in{normalized(text, home)};
    for (std::string line; std::getline(in, line);) {
        if (keep(line)) {
            out.push_back(line);
        }
    }
    return out;
}

/// A stream's texts of one type, normalized against `home`.
std::vector<std::string> texts(const std::vector<nlohmann::json>& events, std::string_view type,
                               const std::filesystem::path& home) {
    std::vector<std::string> out;
    for (const nlohmann::json& event : of_type(events, type)) {
        out.push_back(normalized(event.at("text").get<std::string>(), home));
    }
    return out;
}

/// The control plane's view of a fixture's home.
struct Plane {
    apogee::harness::Config config;
    apogee::httpserver::AdminConfigContext context;

    explicit Plane(const PipelineFixture& fixture)
        : config{apogee::harness::load_config(fixture.base.base.config_path)},
          context{.config_path = fixture.base.base.config_path, .startup = &config} {}

    Plane(const Plane&) = delete;
    Plane& operator=(const Plane&) = delete;
    Plane(Plane&&) = delete;
    Plane& operator=(Plane&&) = delete;
    ~Plane() = default;
};

}  // namespace

TEST_CASE(
    "train pipeline status and train cycle status print the admin routes' bodies, byte "
    "for byte",
    "[commands][train][pipeline][cycle][json]") {
    const PipelineFixture fixture{std::string{kCycleBlock}};
    const Plane plane{fixture};
    std::string out;
    std::string err;

    // No runs yet: the list is empty, never null -- the route's own body.
    REQUIRE(fixture.run({"train", "pipeline", "status", "--output-format", "json"}, &out, &err) ==
            0);
    apogee::httpserver::HttpRequest listing;
    listing.method = "GET";
    listing.path = "/v1/admin/training/runs";
    listing.query["kind"] = "pipeline";
    CHECK(out == apogee::httpserver::admin_list_training_runs(plane.context, listing).body + "\n");
    CHECK(nlohmann::json::parse(out) ==
          nlohmann::json{{"object", "list"}, {"data", nlohmann::json::array()}});

    const std::string spec = fixture.spec_file("regress");
    CHECK(fixture.run({"train", "pipeline", "run", "--pipeline", spec, "--trainer", "mock"}, &out,
                      &err) == 2);
    REQUIRE(fixture.run({"train", "pipeline", "run", "--pipeline", "nightly"}, &out, &err) == 0);
    REQUIRE(fixture.pipelines().size() == 2);

    REQUIRE(fixture.run({"train", "pipeline", "status", "--output-format", "json"}, &out, &err) ==
            0);
    INFO(out << err);
    CHECK(err.empty());
    CHECK(out == apogee::httpserver::admin_list_training_runs(plane.context, listing).body + "\n");
    // The same facts as the table: the runs it lists, in its order.
    std::vector<std::string> listed;
    const nlohmann::json list = nlohmann::json::parse(out);
    for (const nlohmann::json& row : list.at("data")) {
        CHECK(row.at("kind") == "pipeline");
        listed.push_back(row.at("id").get<std::string>());
    }
    std::vector<std::string> tabled;
    for (const apogee::training::PipelineSummary& summary : fixture.pipelines()) {
        tabled.push_back(summary.id);
    }
    CHECK(listed == tabled);

    for (const apogee::training::PipelineSummary& summary : fixture.pipelines()) {
        REQUIRE(fixture.run({"train", "pipeline", "status", summary.id, "--output-format", "json"},
                            &out, &err) == 0);
        CHECK(out ==
              apogee::httpserver::admin_get_training_run(plane.context, summary.id).body + "\n");
        const nlohmann::json document = nlohmann::json::parse(out);
        CHECK(document.at("kind") == "pipeline");
        CHECK(document.at("pipeline").at("status") == summary.status);
    }

    // Refused as the text refuses: nothing on stdout.
    CHECK(fixture.run({"train", "pipeline", "status", "nope", "--output-format", "json"}, &out,
                      &err) == 1);
    CHECK(out.empty());
    CHECK(err == "apogee train: no pipeline run 'nope'\n");
    CHECK(fixture.run({"train", "pipeline", "status", "../x", "--output-format", "json"}, &out,
                      &err) == 1);
    CHECK(out.empty());
    CHECK(err == "apogee train: '../x' is not a pipeline run id\n");
    // A plain run's id is not a pipeline's, though the runs route serves it.
    const std::string stage_run = fixture.pipelines().back().id + "-s0";
    CHECK(fixture.run({"train", "pipeline", "status", stage_run, "--output-format", "json"}, &out,
                      &err) == 1);
    CHECK(apogee::httpserver::admin_get_training_run(plane.context, stage_run).status == 200);
    // A read is one document, never a stream.
    CHECK(fixture.run({"train", "pipeline", "status", "--output-format", "stream-json"}, &out,
                      &err) != 0);
    CHECK(err.find("expected 'text' or 'json'") != std::string::npos);
    CHECK(out.empty());

    // The cycle: no history is the empty history, recorded false (65a),
    // byte for byte the route's 200.
    REQUIRE(fixture.run({"train", "cycle", "status", "--output-format", "json"}, &out, &err) == 0);
    CHECK(err.empty());
    const apogee::httpserver::HttpResponse fresh =
        apogee::httpserver::admin_training_cycle(plane.context);
    CHECK(fresh.status == 200);
    CHECK(out == fresh.body + "\n");
    {
        const nlohmann::json empty = nlohmann::json::parse(out);
        CHECK(empty.at("recorded") == false);
        CHECK(empty.at("runs").empty());
        CHECK(empty.at("total_runs") == 0);
        CHECK(empty.at("halted") == false);
        CHECK(empty.at("active") == false);
    }
    REQUIRE(fixture.run({"train", "cycle", "run"}, &out, &err) == 0);
    write_file(fixture.home / "queue" / "day1.jsonl",
               read_file(fixture.training / "datasets" / "starter.jsonl"));
    REQUIRE(fixture.run({"train", "cycle", "run"}, &out, &err) == 0);
    REQUIRE(fixture.run({"train", "cycle", "status", "--output-format", "json"}, &out, &err) == 0);
    CHECK(err.empty());
    CHECK(out == apogee::httpserver::admin_training_cycle(plane.context).body + "\n");
    const nlohmann::json cycle = nlohmann::json::parse(out);
    CHECK(cycle.at("total_runs") == 2);
    CHECK(cycle.at("anchor_version") == 1);
    CHECK(cycle.at("active") == false);
    CHECK(cycle.at("runs").size() == 2);
    CHECK(cycle.at("recorded") == true);
    // An unreadable history is refused in its words, the route's 500.
    write_file(fixture.training / "cycle" / "history.json", "not json");
    CHECK(fixture.run({"train", "cycle", "status", "--output-format", "json"}, &out, &err) == 1);
    CHECK(out.empty());
    CHECK(err.find("apogee train: the cycle history is unreadable: ") == 0);
    CHECK(apogee::httpserver::admin_training_cycle(plane.context).status == 500);
}

TEST_CASE(
    "train pipeline run and resume stream the manifest's transitions, then the run's "
    "document; the notices are the text run's words",
    "[commands][train][pipeline][stream]") {
    const PipelineFixture fixture;
    std::string out;
    std::string err;
    const std::string spec = fixture.spec_file("regress");
    CHECK(fixture.run({"train", "pipeline", "run", "--pipeline", spec, "--trainer", "mock",
                       "--output-format", "stream-json"},
                      &out, &err) == 2);
    INFO(out << err);
    const std::string stream_err = err;
    const std::vector<nlohmann::json> events = stream_of(out);
    REQUIRE(fixture.pipelines().size() == 1);
    const std::string id = fixture.pipelines().front().id;
    REQUIRE(events.size() > 3);
    CHECK(events.front() ==
          nlohmann::json{{"type", "job"},
                         {"verb", "train pipeline run"},
                         {"protocol_version", 1},
                         {"schema", std::string{apogee::commands::kMachineSchemaVersion}}});

    // The stages, as the manifest wrote them: both pending, then each move.
    std::vector<std::string> moves;
    for (const nlohmann::json& stage : of_type(events, "stage")) {
        CHECK(stage.at("pipeline_run_id") == id);
        CHECK(stage.at("count") == 2);
        moves.push_back(stage.at("label").get<std::string>() + " " +
                        stage.at("state").get<std::string>());
    }
    CHECK(moves == std::vector<std::string>{"a pending", "b pending", "a training", "a evaluating",
                                            "a fusing", "a passed", "b training", "b evaluating",
                                            "b failed"});
    // The trainer's ticks, each its stage's.
    const std::vector<nlohmann::json> ticks = of_type(events, "iteration");
    REQUIRE(ticks.size() == 4);
    CHECK(ticks[0].at("stage") == 1);
    CHECK(ticks[0].at("iterations") == 2);
    CHECK(ticks[3].at("stage") == 2);
    CHECK(ticks[3].at("iteration") == 2);

    // Last but the error: the run's own read, as its status prints it.
    REQUIRE(events.size() >= 2);
    const nlohmann::json& document = events[events.size() - 2];
    REQUIRE(document.at("type") == "document");
    std::string read;
    REQUIRE(fixture.run({"train", "pipeline", "status", id, "--output-format", "json"}, &read,
                        &err) == 0);
    CHECK(document.at("document") == nlohmann::json::parse(read));
    CHECK(document.at("document").at("pipeline").at("status") == "aborted");
    // Each stage's last word in the stream is the document's.
    const std::vector<nlohmann::json> stages = of_type(events, "stage");
    CHECK(stages.back().at("state") ==
          document.at("document").at("pipeline").at("stages").at(1).at("status"));
    CHECK(events.back().at("type") == "error");
    CHECK(events.back().at("message").get<std::string>().starts_with(
        "pipeline aborted -- stage 'b' failed the cumulative eval gate"));
    CHECK(of_type(events, "error").size() == 1);
    // stderr keeps the diagnostic, and nothing else.
    CHECK(lines_where(stream_err, fixture.home, [](const std::string&) { return true; }) ==
          std::vector<std::string>{normalized(
              "apogee train: " + events.back().at("message").get<std::string>(), fixture.home)});

    // Fixed and resumed: the passed stage said first as it stands, the run
    // complete, nothing failed.
    write_file(fixture.training / "datasets" / "regress.jsonl",
               read_file(fixture.training / "datasets" / "starter.jsonl"));
    REQUIRE(fixture.run({"train", "pipeline", "resume", id, "--pipeline", spec, "--trainer", "mock",
                         "--output-format", "stream-json"},
                        &out, &err) == 0);
    const std::vector<nlohmann::json> resumed = stream_of(out);
    CHECK(resumed.front().at("verb") == "train pipeline resume");
    moves.clear();
    for (const nlohmann::json& stage : of_type(resumed, "stage")) {
        moves.push_back(stage.at("label").get<std::string>() + " " +
                        stage.at("state").get<std::string>());
    }
    CHECK(moves == std::vector<std::string>{"a passed", "b failed", "b training", "b evaluating",
                                            "b passed"});
    // M30: trained again, b holds no score until it is evaluated again --
    // never the last attempt's 50% -- and its manifest says the same.
    for (const nlohmann::json& stage : of_type(resumed, "stage")) {
        INFO(stage.dump());
        if (stage.at("label") == "b" &&
            (stage.at("state") == "training" || stage.at("state") == "evaluating")) {
            CHECK_FALSE(stage.contains("cumulative_score"));
        }
    }
    CHECK(of_type(resumed, "stage").at(1).at("cumulative_score") == 0.5);  // as it stood
    CHECK(of_type(resumed, "stage").back().at("cumulative_score") == 1.0);
    CHECK(resumed.back().at("type") == "document");
    CHECK(resumed.back().at("document").at("pipeline").at("status") == "complete");
    CHECK(of_type(resumed, "error").empty());
    CHECK(err.empty());

    // The same run as text, in a home of its own: every line the console
    // prints but its own stage headers and its ticks is a notice, in the
    // same words.
    {
        const PipelineFixture text;
        const std::string text_spec = text.spec_file("regress");
        std::string text_out;
        std::string text_err;
        CHECK(text.run({"train", "pipeline", "run", "--pipeline", text_spec, "--trainer", "mock"},
                       &text_out, &text_err) == 2);
        CHECK(texts(events, "notice", fixture.home) ==
              lines_where(text_err, text.home, [](const std::string& line) {
                  return !line.starts_with("-- stage ") && !line.starts_with("[train] iter ") &&
                         !line.starts_with("apogee train: ");
              }));
    }
}

TEST_CASE("a training stream refused before it runs is its job and its error, and no document",
          "[commands][train][pipeline][cycle][stream]") {
    const PipelineFixture fixture{std::string{kCycleBlock}};
    std::string out;
    std::string err;
    CHECK(fixture.run({"train", "pipeline", "run", "--pipeline", "nowhere", "--output-format",
                       "stream-json"},
                      &out, &err) == 1);
    std::vector<nlohmann::json> events = stream_of(out);
    REQUIRE(events.size() == 2);
    CHECK(events[0].at("verb") == "train pipeline run");
    CHECK(events[1] == nlohmann::json{{"type", "error"},
                                      {"message",
                                       "no pipeline 'nowhere': not a spec file, and not an entry "
                                       "under training.pipelines"}});
    CHECK(err == "apogee train: " + events[1].at("message").get<std::string>() + "\n");
    CHECK(fixture.run({"train", "pipeline", "resume", "nope", "--output-format", "stream-json"},
                      &out, &err) == 1);
    events = stream_of(out);
    REQUIRE(events.size() == 2);
    CHECK(events[0].at("verb") == "train pipeline resume");
    CHECK(events[1].at("type") == "error");
    CHECK(fixture.pipelines().empty());
    // A run has no document of its own to print alone.
    CHECK(fixture.run(
              {"train", "pipeline", "run", "--pipeline", "nightly", "--output-format", "json"},
              &out, &err) != 0);
    CHECK(err.find("expected 'text' or 'stream-json'") != std::string::npos);
    CHECK(out.empty());
    CHECK(fixture.pipelines().empty());

    // A pass refused at the breaker: no document, the refusal its error.
    apogee::training::CycleHistory halted;
    halted.backend = "nightly-model";
    apogee::training::halt_cycle(halted, "halted by 'apogee train cycle halt'");
    REQUIRE(apogee::training::save_history(fixture.training / "cycle", halted).empty());
    CHECK(fixture.run({"train", "cycle", "run", "--output-format", "stream-json"}, &out, &err) ==
          1);
    events = stream_of(out);
    REQUIRE(events.size() == 2);
    CHECK(events[0].at("verb") == "train cycle run");
    CHECK(events[1].at("type") == "error");
    CHECK(events[1].at("message").get<std::string>().find("halted") != std::string::npos);
    CHECK(of_type(events, "document").empty());
}

TEST_CASE(
    "train cycle run streams the pass's narration as pass events, its pipeline's stages, "
    "then the cycle's document",
    "[commands][train][cycle][stream]") {
    const PipelineFixture fixture{std::string{kCycleBlock}};
    std::string out;
    std::string err;
    const auto pass_states = [](const std::vector<nlohmann::json>& events) {
        std::vector<std::string> states;
        for (const nlohmann::json& pass : of_type(events, "pass")) {
            states.push_back(pass.at("state").get<std::string>());
        }
        return states;
    };
    const auto cycle_document = [&fixture]() {
        std::string read;
        std::string unused;
        REQUIRE(fixture.run({"train", "cycle", "status", "--output-format", "json"}, &read,
                            &unused) == 0);
        return nlohmann::json::parse(read);
    };
    const auto cycle_lines = [](const PipelineFixture& home, const std::string& said) {
        return lines_where(said, home.home,
                           [](const std::string& line) { return line.starts_with("[cycle] "); });
    };

    // Nothing queued: skipped, its document the history with the skip.
    REQUIRE(fixture.run({"train", "cycle", "run", "--output-format", "stream-json"}, &out, &err) ==
            0);
    INFO(out << err);
    std::vector<nlohmann::json> events = stream_of(out);
    CHECK(events.front().at("verb") == "train cycle run");
    CHECK(pass_states(events) == std::vector<std::string>{"collecting", "skipped"});
    CHECK(events.back().at("type") == "document");
    CHECK(events.back().at("document") == cycle_document());
    CHECK(events.back().at("document").at("runs").at(0).at("gate") == "skipped");
    CHECK(of_type(events, "error").empty());
    CHECK(err.empty());
    const std::vector<nlohmann::json> skipped = events;

    // A file queued: the pass passes and promotes, the pipeline's stages and
    // the promotion's lines inside it.
    write_file(fixture.home / "queue" / "day1.jsonl",
               read_file(fixture.training / "datasets" / "starter.jsonl"));
    REQUIRE(fixture.run({"train", "cycle", "run", "--output-format", "stream-json"}, &out, &err) ==
            0);
    events = stream_of(out);
    CHECK(pass_states(events) == std::vector<std::string>{"collecting", "merging", "training",
                                                          "gating", "promoting", "passed",
                                                          "passed"});
    std::vector<std::string> moves;
    for (const nlohmann::json& stage : of_type(events, "stage")) {
        CHECK(stage.at("pipeline_run_id").get<std::string>().starts_with("cycle-"));
        moves.push_back(stage.at("state").get<std::string>());
    }
    CHECK(moves == std::vector<std::string>{"pending", "training", "evaluating", "passed"});
    CHECK_FALSE(of_type(events, "iteration").empty());
    bool promoted = false;
    for (const std::string& notice : texts(events, "notice", fixture.home)) {
        promoted = promoted || notice.starts_with("[promote] run cycle-");
    }
    CHECK(promoted);
    CHECK(events.back().at("document") == cycle_document());
    CHECK(events.back().at("document").at("anchor_version") == 1);
    CHECK(err.empty());
    const std::vector<nlohmann::json> passed = events;

    // A regression: the pass fails and trips the breaker; the document, then
    // the failure as the error, exit 2 -- nothing reached inference.
    write_file(fixture.home / "queue" / "day2.jsonl", "{\"mock\": {\"answer\": \"nope\"}}\n");
    const std::string at_v1 = read_file(fixture.base.base.config_path);
    CHECK(fixture.run({"train", "cycle", "run", "--output-format", "stream-json"}, &out, &err) ==
          2);
    events = stream_of(out);
    const std::vector<std::string> failed = pass_states(events);
    CHECK(failed ==
          std::vector<std::string>{"collecting", "merging", "training", "failed", "halted"});
    REQUIRE(events.size() >= 2);
    CHECK(events[events.size() - 2].at("document") == cycle_document());
    CHECK(events[events.size() - 2].at("document").at("halted") == true);
    CHECK(events.back().at("type") == "error");
    CHECK(events.back().at("message").get<std::string>().starts_with("cycle FAILED -- "));
    CHECK(read_file(fixture.base.base.config_path) == at_v1);
    // M30: stderr keeps the diagnostic, as a pipeline's failure does -- and
    // nothing else.
    CHECK(lines_where(err, fixture.home, [](const std::string&) { return true; }) ==
          std::vector<std::string>{normalized(
              "apogee train: " + events.back().at("message").get<std::string>(), fixture.home)});

    // The same three passes as text, in a home of its own: each pass event
    // is a `[cycle]` line the terminal prints, in the same words.
    {
        const PipelineFixture text{std::string{kCycleBlock}};
        std::string text_out;
        std::string text_err;
        REQUIRE(text.run({"train", "cycle", "run"}, &text_out, &text_err) == 0);
        CHECK(texts(skipped, "pass", fixture.home) == cycle_lines(text, text_err));
        write_file(text.home / "queue" / "day1.jsonl",
                   read_file(text.training / "datasets" / "starter.jsonl"));
        REQUIRE(text.run({"train", "cycle", "run"}, &text_out, &text_err) == 0);
        CHECK(texts(passed, "pass", fixture.home) == cycle_lines(text, text_err));
        write_file(text.home / "queue" / "day2.jsonl", "{\"mock\": {\"answer\": \"nope\"}}\n");
        CHECK(text.run({"train", "cycle", "run"}, &text_out, &text_err) == 2);
        CHECK(texts(events, "pass", fixture.home) == cycle_lines(text, text_err));
    }
}

// --- M30: a halt taken during a pass is kept ----------------------------------------

namespace {

/// A stream that keeps what it is handed and, the first time a whole line of
/// it holds `needle`, runs `hook`: a person at another terminal, mid-run.
class HookedBuffer final : public std::streambuf {
public:
    HookedBuffer(std::string needle, std::function<void()> hook)
        : needle_{std::move(needle)}, hook_{std::move(hook)} {}

    [[nodiscard]] const std::string& text() const noexcept {
        return text_;
    }

    [[nodiscard]] bool fired() const noexcept {
        return fired_;
    }

protected:
    int_type overflow(int_type c) override {
        if (traits_type::eq_int_type(c, traits_type::eof())) {
            return traits_type::not_eof(c);
        }
        const char ch = traits_type::to_char_type(c);
        text_ += ch;
        line_ += ch;
        if (ch == '\n') {
            if (!fired_ && !needle_.empty() && line_.find(needle_) != std::string::npos) {
                fired_ = true;
                hook_();
            }
            line_.clear();
        }
        return c;
    }

    std::streamsize xsputn(const char* text, std::streamsize count) override {
        for (std::streamsize i = 0; i < count; ++i) {
            (void)overflow(traits_type::to_int_type(text[i]));
        }
        return count;
    }

private:
    std::string needle_;
    std::function<void()> hook_;
    std::string text_;
    std::string line_;
    bool fired_ = false;
};

/// `args` run in `fixture`'s home, `hook` run the first time a line on
/// stdout (or, with `on_stderr`, stderr) holds `needle`.
int run_hooked(const PipelineFixture& fixture, const std::vector<std::string>& args, bool on_stderr,
               const std::string& needle, const std::function<void()>& hook, std::string& out,
               std::string& err) {
    HookedBuffer stdout_buffer{on_stderr ? std::string{} : needle, hook};
    HookedBuffer stderr_buffer{on_stderr ? needle : std::string{}, hook};
    std::istringstream fed{std::string{}};
    std::streambuf* const old_out = std::cout.rdbuf(&stdout_buffer);
    std::streambuf* const old_err = std::cerr.rdbuf(&stderr_buffer);
    std::streambuf* const old_in = std::cin.rdbuf(fed.rdbuf());
    int code = -1;
    try {
        apogee::commands::RootCommand root{apogee::commands::default_registry()};
        std::vector<std::string> full{"--config", fixture.base.base.config_path.string()};
        full.insert(full.end(), args.begin(), args.end());
        std::vector<const char*> argv{"apogee"};
        for (const std::string& arg : full) {
            argv.push_back(arg.c_str());
        }
        code = root.run(static_cast<int>(argv.size()), argv.data());
    } catch (...) {
        std::cout.rdbuf(old_out);
        std::cerr.rdbuf(old_err);
        std::cin.rdbuf(old_in);
        throw;
    }
    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);
    std::cin.rdbuf(old_in);
    CHECK((on_stderr ? stderr_buffer : stdout_buffer).fired());
    out = stdout_buffer.text();
    err = stderr_buffer.text();
    return code;
}

constexpr std::string_view kHaltKept =
    "[cycle] halted while this pass ran (halted by 'apogee train cycle halt') -- the halt is "
    "kept: 'apogee train cycle run' refuses until 'apogee train cycle resume'";

}  // namespace

TEST_CASE(
    "a cycle halted while its pass runs stays halted: the pass finishes, says the halt as a "
    "notice, its document halted, and the next run is refused",
    "[commands][train][cycle][halt]") {
    // The pass holds the cycle's lock; `train cycle halt` runs as the pass
    // starts its pipeline, as a person's would from another terminal.
    const PipelineFixture fixture{std::string{kCycleBlock}};
    const std::filesystem::path cycle_dir = fixture.training / "cycle";
    std::string out;
    std::string err;
    std::string halt_out;
    std::string halt_err;
    int halt_code = -1;
    bool locked = false;
    const auto halt = [&]() {
        locked = std::filesystem::exists(cycle_dir / "cycle.lock");
        halt_code = fixture.run({"train", "cycle", "halt"}, &halt_out, &halt_err);
    };

    // As a stream: the pass's events as ever, then the halt said, then the
    // document with it.
    write_file(fixture.home / "queue" / "day1.jsonl",
               read_file(fixture.training / "datasets" / "starter.jsonl"));
    REQUIRE(run_hooked(fixture, {"train", "cycle", "run", "--output-format", "stream-json"}, false,
                       R"("state":"training")", halt, out, err) == 0);
    INFO(out << err);
    CHECK(locked);
    CHECK(halt_code == 0);
    CHECK(halt_out ==
          "cycle halted -- 'apogee train cycle run' refuses until 'apogee train cycle resume'\n"
          "  the pass running now finishes, and keeps the halt\n");
    std::vector<nlohmann::json> events = stream_of(out);
    std::vector<std::string> states;
    for (const nlohmann::json& pass : of_type(events, "pass")) {
        states.push_back(pass.at("state").get<std::string>());
    }
    CHECK(states == std::vector<std::string>{"collecting", "merging", "training", "gating",
                                             "promoting", "passed", "passed"});
    REQUIRE(events.size() >= 3);
    CHECK(events[events.size() - 2] ==
          nlohmann::json{{"type", "notice"}, {"text", std::string{kHaltKept}}});
    CHECK(events.back().at("type") == "document");
    CHECK(events.back().at("document").at("halted") == true);
    CHECK(events.back().at("document").at("halt_reason") == "halted by 'apogee train cycle halt'");
    CHECK(events.back().at("document").at("total_runs") == 1);
    CHECK(err.empty());
    std::string error;
    CHECK(apogee::training::load_history(cycle_dir, "nightly-model", error).halted);

    // The next pass is refused, as any halt refuses it.
    write_file(fixture.home / "queue" / "day2.jsonl",
               read_file(fixture.training / "datasets" / "starter.jsonl"));
    CHECK(fixture.run({"train", "cycle", "run"}, &out, &err) == 1);
    CHECK(err.find("the cycle is halted: halted by 'apogee train cycle halt'") !=
          std::string::npos);
    CHECK(std::filesystem::exists(fixture.home / "queue" / "day2.jsonl"));

    // As text, in a home of its own: the same words on stderr, after the
    // pass's own lines.
    const PipelineFixture text{std::string{kCycleBlock}};
    write_file(text.home / "queue" / "day1.jsonl",
               read_file(text.training / "datasets" / "starter.jsonl"));
    const auto halt_text = [&]() {
        halt_code = text.run({"train", "cycle", "halt"}, &halt_out, &halt_err);
    };
    REQUIRE(run_hooked(text, {"train", "cycle", "run"}, true, "[cycle] pipeline ", halt_text, out,
                       err) == 0);
    CHECK(halt_code == 0);
    CHECK(out.find("cycle PASSED -- nightly-model promoted to v1") != std::string::npos);
    const std::vector<std::string> said = lines_where(
        err, text.home, [](const std::string& line) { return line.starts_with("[cycle] "); });
    REQUIRE_FALSE(said.empty());
    CHECK(said.back() == kHaltKept);
    CHECK(apogee::training::load_history(text.training / "cycle", "nightly-model", error).halted);
}

TEST_CASE("train cycle halt and resume write while a pass holds the cycle's lock",
          "[commands][train][cycle][halt]") {
    // The lock a pass holds is never theirs to wait on: each writes the
    // history under its own short lock, and a pass's save keeps it.
    const PipelineFixture fixture{std::string{kCycleBlock}};
    const std::filesystem::path cycle_dir = fixture.training / "cycle";
    std::string lock_error;
    std::optional<apogee::training::CycleLock> pass =
        apogee::training::CycleLock::acquire(cycle_dir, lock_error);
    REQUIRE(pass.has_value());
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"train", "cycle", "halt"}, &out, &err) == 0);
    CHECK(out.find("the pass running now finishes, and keeps the halt") != std::string::npos);
    std::string error;
    CHECK(apogee::training::load_history(cycle_dir, "nightly-model", error).halted);
    REQUIRE(fixture.run({"train", "cycle", "resume"}, &out, &err) == 0);
    CHECK(out.find("cycle resumed") != std::string::npos);
    CHECK_FALSE(apogee::training::load_history(cycle_dir, "nightly-model", error).halted);
    pass->release();
    // No pass running: the halt says nothing of one.
    REQUIRE(fixture.run({"train", "cycle", "halt"}, &out, &err) == 0);
    CHECK(out ==
          "cycle halted -- 'apogee train cycle run' refuses until 'apogee train cycle resume'\n");
    // Neither left its own lock behind.
    CHECK_FALSE(std::filesystem::exists(cycle_dir / "history.lock"));
}

TEST_CASE(
    "a dead pass's cycle.lock reads stopped everywhere, naming the file and the way out, "
    "and is still refused by the next pass",
    "[commands][train][cycle][lock]") {
    // 57g: the lock a killed pass left is the cycle's rule to refuse (27h),
    // and every read now tells it from a running pass.
    const PipelineFixture fixture{std::string{kCycleBlock}};
    const std::filesystem::path cycle_dir = fixture.training / "cycle";
    const std::filesystem::path lock = cycle_dir / "cycle.lock";
    std::string out;
    std::string err;
    // No history yet: the reads still say it.
    write_file(lock, "999999999\n");
    const std::string stopped =
        "stopped -- cycle.lock is left by process 999999999, which is "
        "not running; remove " +
        lock.string() + " to run again";
    REQUIRE(fixture.run({"train", "cycle", "status"}, &out, &err) == 0);
    CHECK(out.find(stopped) != std::string::npos);
    REQUIRE(fixture.run({"train", "status"}, &out, &err) == 0);
    CHECK(out.find("Cycle: " + stopped) != std::string::npos);

    // With a history: the state line, the JSON, halt.
    std::filesystem::remove(lock);
    REQUIRE(fixture.run({"train", "cycle", "run"}, &out, &err) == 0);  // skipped: no data
    write_file(lock, "999999999\n");
    REQUIRE(fixture.run({"train", "cycle", "status"}, &out, &err) == 0);
    CHECK(out.find("  state:             " + stopped + "\n") != std::string::npos);
    CHECK(out.find("running now") == std::string::npos);
    REQUIRE(fixture.run({"train", "cycle", "status", "--output-format", "json"}, &out, &err) == 0);
    const nlohmann::json cycle = nlohmann::json::parse(out);
    CHECK(cycle["active"] == false);
    CHECK(cycle["stale_lock"] == lock.string());
    REQUIRE(fixture.run({"train", "status"}, &out, &err) == 0);
    CHECK(out.find("Cycle: " + stopped + "; backend nightly-model") != std::string::npos);
    REQUIRE(fixture.run({"train", "status", "--output-format", "json"}, &out, &err) == 0);
    const nlohmann::json status = nlohmann::json::parse(out);
    CHECK(status["cycle_active"] == false);
    CHECK(status["stale_lock"] == lock.string());
    REQUIRE(fixture.run({"train", "cycle", "halt"}, &out, &err) == 0);
    CHECK(out.find("the pass running now") == std::string::npos);
    CHECK(out.find("  " + stopped + "\n") != std::string::npos);
    // Halted and stale: both said.
    REQUIRE(fixture.run({"train", "cycle", "status"}, &out, &err) == 0);
    CHECK(out.find("  state:             HALTED") != std::string::npos);
    CHECK(out.find("  lock:              " + stopped) != std::string::npos);
    REQUIRE(fixture.run({"train", "status"}, &out, &err) == 0);
    CHECK(out.find("Cycle lock: " + stopped) != std::string::npos);
    REQUIRE(fixture.run({"train", "cycle", "resume"}, &out, &err) == 0);

    // The rule stands: the next pass is refused, the file untouched.
    CHECK(fixture.run({"train", "cycle", "run"}, &out, &err) == 1);
    CHECK(err.find("If none is, remove the file and run again") != std::string::npos);
    CHECK(read_file(lock) == "999999999\n");
    // Removed as the reads say: idle again, and the pass runs.
    std::filesystem::remove(lock);
    REQUIRE(fixture.run({"train", "cycle", "status", "--output-format", "json"}, &out, &err) == 0);
    CHECK(nlohmann::json::parse(out)["stale_lock"].is_null());
    REQUIRE(fixture.run({"train", "cycle", "run"}, &out, &err) == 0);
}

TEST_CASE(
    "a pipeline a live process runs shows running now in place of the resume hint, and a "
    "resume of it is refused naming the process; once it is gone, it resumes",
    "[commands][train][pipeline][lock]") {
    const PipelineFixture fixture;
    std::string out;
    std::string err;
    const std::string spec = fixture.spec_file("regress");
    REQUIRE(fixture.run({"train", "pipeline", "run", "--pipeline", spec, "--trainer", "mock"}, &out,
                        &err) == 2);
    const std::string id = fixture.pipelines().front().id;
    const std::filesystem::path dir = fixture.training / "pipelines" / id;
    // What a running pipeline's record and lock look like from outside.
    apogee::training::PipelineRunManifest running = fixture.pipeline(id);
    running.status = "running";
    REQUIRE(apogee::training::write_pipeline_manifest(dir, running).empty());
    write_file(fixture.training / "datasets" / "regress.jsonl",
               read_file(fixture.training / "datasets" / "starter.jsonl"));
    const std::string self = std::to_string(apogee::platform::current_process_id());
    {
        apogee::platform::PidLock::Refusal refusal;
        const std::optional<apogee::platform::PidLock> held =
            apogee::platform::PidLock::acquire(dir / "pipeline.lock", id, false, refusal);
        REQUIRE(held.has_value());
        REQUIRE(fixture.run({"train", "pipeline", "status", id}, &out, &err) == 0);
        CHECK(out.find("This pipeline is running now (process " + self +
                       "); a resume is refused while it runs") != std::string::npos);
        CHECK(out.find("Resume from stage") == std::string::npos);
        REQUIRE(fixture.run({"train", "pipeline", "status", id, "--output-format", "json"}, &out,
                            &err) == 0);
        CHECK(nlohmann::json::parse(out)["holder"]["pid"] ==
              apogee::platform::current_process_id());
        REQUIRE(fixture.run({"train", "status"}, &out, &err) == 0);
        CHECK(out.find("Pipeline: " + id + " RUNNING") != std::string::npos);
        CHECK(fixture.run(
                  {"train", "pipeline", "resume", id, "--pipeline", spec, "--trainer", "mock"},
                  &out, &err) == 1);
        CHECK(err.find("pipeline " + id + " is running now (process " + self + ")") !=
              std::string::npos);
        CHECK(fixture.pipeline(id).status == "running");
    }
    // Its process gone without a word -- a crash: the record says running,
    // the reads say stopped, and the resume takes the run with nothing deleted.
    write_file(dir / "pipeline.lock", "999999999\n" + id + "\n");
    REQUIRE(fixture.run({"train", "pipeline", "status", id}, &out, &err) == 0);
    CHECK(out.find("status:  running -- stopped: no process holds it") != std::string::npos);
    CHECK(out.find("Resume from stage 2") != std::string::npos);
    REQUIRE(fixture.run({"train", "pipeline", "status", id, "--output-format", "json"}, &out,
                        &err) == 0);
    CHECK(nlohmann::json::parse(out)["holder"].is_null());
    REQUIRE(fixture.run({"train", "status"}, &out, &err) == 0);
    CHECK(out.find("latest " + id + " stopped mid-run") != std::string::npos);
    REQUIRE(fixture.run({"train", "status", "--output-format", "json"}, &out, &err) == 0);
    CHECK(nlohmann::json::parse(out)["active_pipeline"].is_null());
    REQUIRE(
        fixture.run({"train", "pipeline", "resume", id, "--pipeline", spec, "--trainer", "mock"},
                    &out, &err) == 0);
    CHECK(fixture.pipeline(id).complete());
    CHECK_FALSE(std::filesystem::exists(dir / "pipeline.lock"));
}

// --- 57h: a resume continues the run it names; the reads say what they cannot read --

namespace {

/// The command a read printed under its `Resume from` line, as argv without
/// `apogee` -- what a person copies and runs.
std::vector<std::string> printed_resume(const std::string& out) {
    const std::size_t at = out.find("Resume from ");
    REQUIRE(at != std::string::npos);
    const std::size_t line = out.find("\n  apogee ", at);
    REQUIRE(line != std::string::npos);
    const std::size_t start = line + std::string_view{"\n  apogee "}.size();
    std::istringstream words{out.substr(start, out.find('\n', start) - start)};
    std::vector<std::string> args;
    for (std::string word; words >> word;) {
        args.push_back(word);
    }
    return args;
}

/// `nightly`, whose `name:` is not its key, over two stages: the second
/// aborts its gate until `regress` is mended.
constexpr std::string_view kNamedBlock =
    "training:\n  trainer: mock\n  pipelines:\n    nightly:\n      name: Nightly SFT\n"
    "      student: tiny\n      stages:\n        - name: a\n          dataset: starter\n"
    "          eval_suite: hello\n          iters: 2\n        - name: b\n"
    "          dataset: regress\n          eval_suite: nope\n          iters: 2\n";

}  // namespace

TEST_CASE(
    "a failed cycle pass passes on no pipeline door, its pipeline is refused by pipeline resume "
    "naming the cycle's verb with the candidate untouched, and no read offers it a resume",
    "[commands][train][pipeline][cycle][57h]") {
    const PipelineFixture fixture{std::string{kCycleBlock}};
    std::string out;
    std::string err;
    const std::filesystem::path queue = fixture.home / "queue";
    write_file(queue / "day1.jsonl", "{\"mock\": {\"answer\": \"nope\"}}\n");
    CHECK(fixture.run({"train", "cycle", "run"}, &out, &err) == 2);
    CHECK(out.find("cycle FAILED") != std::string::npos);
    for (const std::string* said : {&out, &err}) {
        CHECK(said->find("pipeline resume") == std::string::npos);
        CHECK(said->find("--continue-on-fail") == std::string::npos);
    }
    CHECK(err.find("-- the candidate is discarded; the queue keeps its files for the next "
                   "'apogee train cycle run'") != std::string::npos);
    const std::string id = fixture.pipelines().front().id;
    REQUIRE(id.starts_with("cycle-"));
    std::string error;
    const apogee::training::CycleHistory history =
        apogee::training::load_history(fixture.training / "cycle", "nightly-model", error);
    REQUIRE_FALSE(history.runs.empty());
    CHECK(history.runs.back().gate_reason.find("pipeline resume") == std::string::npos);

    const std::filesystem::path adapter =
        fixture.training / "runs" / (id + "-s0") / "adapters" / "adapter_config.json";
    const std::string before = read_file(adapter);
    CHECK(fixture.run({"train", "pipeline", "resume", id}, &out, &err) == 1);
    CHECK(err.find("is a cycle pass, and its candidate was discarded -- 'apogee train cycle run' "
                   "runs the next pass") != std::string::npos);
    // Named spec or not, the same refusal: a spec cannot make it the cycle's.
    CHECK(fixture.run({"train", "pipeline", "resume", id, "--pipeline", "nightly"}, &out, &err) ==
          1);
    CHECK(err.find("is a cycle pass") != std::string::npos);
    CHECK(read_file(adapter) == before);
    CHECK(fixture.pipeline(id).status == "aborted");
    CHECK(std::filesystem::exists(queue / "day1.jsonl"));

    REQUIRE(fixture.run({"train", "pipeline", "status", id}, &out, &err) == 0);
    CHECK(out.find("Resume from") == std::string::npos);
    CHECK(out.find("apogee train promote") == std::string::npos);
    CHECK(out.find("A cycle pass: its candidate was discarded") != std::string::npos);
    REQUIRE(fixture.run({"train", "pipeline", "status", id, "--output-format", "json"}, &out,
                        &err) == 0);
    CHECK(nlohmann::json::parse(out)["resume"].is_null());
}

TEST_CASE(
    "a cycle pass with a stage passed, aborted or complete, is offered neither promote nor "
    "resume by its status, while its pipe- twin is offered both",
    "[commands][train][pipeline][cycle][57h]") {
    // `nightly`'s a passes and b aborts its gate: stages [passed, failed].
    const PipelineFixture fixture{std::string{kNamedBlock}};
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"train", "pipeline", "run", "--pipeline", "nightly"}, &out, &err) == 2);
    const std::string pipe = fixture.pipelines().front().id;
    REQUIRE(pipe.starts_with(apogee::training::kPipelineIdPrefix));
    apogee::training::PipelineRunManifest manifest = fixture.pipeline(pipe);
    REQUIRE(manifest.status == apogee::training::kPipelineAborted);
    REQUIRE(manifest.stages.size() == 2);
    REQUIRE(manifest.stages[0].status == apogee::training::kStagePassed);
    REQUIRE(manifest.stages[1].status == apogee::training::kStageFailed);
    REQUIRE_FALSE(manifest.promote_run_id().empty());

    // Its twin by hand: the same stages under a cycle pass's id.
    const std::string cycle = std::string{apogee::training::kCycleIdPrefix} +
                              pipe.substr(apogee::training::kPipelineIdPrefix.size());
    const auto write_both = [&](const apogee::training::PipelineRunManifest& written) {
        apogee::training::PipelineRunManifest twin = written;
        twin.pipeline_run_id = cycle;
        REQUIRE(apogee::training::write_pipeline_manifest(fixture.training / "pipelines" / pipe,
                                                          written)
                    .empty());
        REQUIRE(
            apogee::training::write_pipeline_manifest(fixture.training / "pipelines" / cycle, twin)
                .empty());
    };
    write_both(manifest);
    const auto check_offers = [&](const bool resumable) {
        const std::string promote =
            "Promote the last passing stage:\n  apogee train promote " + manifest.promote_run_id();
        REQUIRE(fixture.run({"train", "pipeline", "status", pipe}, &out, &err) == 0);
        CHECK(out.find(promote) != std::string::npos);
        CHECK((out.find("Resume from stage 2, b") != std::string::npos) == resumable);
        REQUIRE(fixture.run({"train", "pipeline", "status", pipe, "--output-format", "json"}, &out,
                            &err) == 0);
        CHECK(nlohmann::json::parse(out)["resume"].is_null() != resumable);

        REQUIRE(fixture.run({"train", "pipeline", "status", cycle}, &out, &err) == 0);
        CHECK(out.find(cycle) != std::string::npos);
        CHECK(out.find("Promote the last passing stage") == std::string::npos);
        CHECK(out.find("apogee train promote") == std::string::npos);
        CHECK(out.find("Resume from") == std::string::npos);
        CHECK(out.find("pipeline resume") == std::string::npos);
        // The cycle-pass line stands in for the resume while the pass is not
        // complete.
        CHECK((out.find("A cycle pass: its candidate was discarded") != std::string::npos) ==
              resumable);
        REQUIRE(fixture.run({"train", "pipeline", "status", cycle, "--output-format", "json"}, &out,
                            &err) == 0);
        CHECK(nlohmann::json::parse(out)["resume"].is_null());
    };
    {
        INFO("aborted, stage 1 passed");
        check_offers(/*resumable=*/true);
    }

    manifest.stages[1].status = std::string{apogee::training::kStagePassed};
    manifest.status = std::string{apogee::training::kPipelineComplete};
    manifest.completed_at = manifest.started_at;
    REQUIRE(manifest.promote_run_id() == manifest.stages[1].run_id);
    write_both(manifest);
    {
        INFO("complete");
        check_offers(/*resumable=*/false);
    }
}

TEST_CASE(
    "a named pipeline whose name: is not its key, and a spec-file run, resume by the command "
    "their status prints; an older manifest resumes through its name; two of one name refused",
    "[commands][train][pipeline][resume][57h]") {
    const PipelineFixture fixture{std::string{kNamedBlock}};
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"train", "pipeline", "run", "--pipeline", "nightly", "--trainer", "mock"},
                        &out, &err) == 2);
    const std::string id = fixture.pipelines().front().id;
    CHECK(fixture.pipeline(id).spec_name == "Nightly SFT");
    CHECK(fixture.pipeline(id).spec_ref == "nightly");
    // The gate's door is the verb's, and runs as printed.
    CHECK(err.find("Fix the data or the suite and 'apogee train pipeline resume " + id +
                   "', or pass --continue-on-fail") != std::string::npos);
    CHECK(out.find("Resume from stage 2, b:\n  apogee train pipeline resume " + id + "\n") !=
          std::string::npos);
    REQUIRE(fixture.run({"train", "pipeline", "status", id}, &out, &err) == 0);
    std::vector<std::string> hint = printed_resume(out);
    CHECK(hint == std::vector<std::string>{"train", "pipeline", "resume", id});
    REQUIRE(fixture.run({"train", "pipeline", "status", id, "--output-format", "json"}, &out,
                        &err) == 0);
    nlohmann::json document = nlohmann::json::parse(out);
    CHECK(document["spec_ref"] == "nightly");
    CHECK(document["resume"]["stage"] == 2);
    CHECK(document["resume"]["name"] == "b");
    CHECK(document["resume"]["pipeline"] == "nightly");
    write_file(fixture.training / "datasets" / "regress.jsonl",
               read_file(fixture.training / "datasets" / "starter.jsonl"));
    write_file(fixture.training / "suites" / "nope.jsonl",
               read_file(fixture.training / "suites" / "hello.jsonl"));
    REQUIRE(fixture.run(hint, &out, &err) == 0);
    CHECK(fixture.pipeline(id).complete());

    // An older run, written before spec_ref: found by its name.
    write_file(fixture.training / "datasets" / "regress.jsonl",
               "{\"mock\": {\"answer\": \"nope\"}}\n");
    write_file(fixture.training / "suites" / "nope.jsonl",
               "{\"prompt\": \"say nope\", \"expected\": \"nope\"}\n");
    const std::vector<apogee::training::PipelineSummary> before = fixture.pipelines();
    REQUIRE(fixture.run({"train", "pipeline", "run", "--pipeline", "nightly"}, &out, &err) == 2);
    const std::string older = fixture.pipeline_since(before);
    apogee::training::PipelineRunManifest manifest = fixture.pipeline(older);
    manifest.spec_ref.clear();
    REQUIRE(
        apogee::training::write_pipeline_manifest(fixture.training / "pipelines" / older, manifest)
            .empty());
    // Two entries of that name: refused, naming both, and the hint names
    // `--pipeline`.
    const std::string config = read_file(fixture.base.base.config_path);
    write_file(fixture.base.base.config_path,
               config +
                   "    twin:\n      name: Nightly SFT\n      student: tiny\n      stages:\n"
                   "        - name: a\n          dataset: starter\n          eval_suite: hello\n"
                   "        - name: b\n          dataset: starter\n          eval_suite: hello\n");
    CHECK(fixture.run({"train", "pipeline", "resume", older}, &out, &err) == 1);
    CHECK(err.find("'nightly', 'twin'") != std::string::npos);
    CHECK(err.find("pass --pipeline <spec> to resume " + older) != std::string::npos);
    REQUIRE(fixture.run({"train", "pipeline", "status", older}, &out, &err) == 0);
    CHECK(printed_resume(out) ==
          std::vector<std::string>{"train", "pipeline", "resume", older, "--pipeline", "<spec>"});
    write_file(fixture.base.base.config_path, config);
    write_file(fixture.training / "datasets" / "regress.jsonl",
               read_file(fixture.training / "datasets" / "starter.jsonl"));
    write_file(fixture.training / "suites" / "nope.jsonl",
               read_file(fixture.training / "suites" / "hello.jsonl"));
    REQUIRE(fixture.run({"train", "pipeline", "resume", older}, &out, &err) == 0);
    CHECK(fixture.pipeline(older).complete());
    // Found once, recorded for the next.
    CHECK(fixture.pipeline(older).spec_ref == "nightly");

    // A spec-file run: its absolute path recorded, its hint bare and runnable.
    write_file(fixture.training / "datasets" / "regress.jsonl",
               "{\"mock\": {\"answer\": \"nope\"}}\n");
    write_file(fixture.training / "suites" / "nope.jsonl",
               "{\"prompt\": \"say nope\", \"expected\": \"nope\"}\n");
    const std::string spec = fixture.spec_file("regress");
    const std::vector<apogee::training::PipelineSummary> earlier = fixture.pipelines();
    REQUIRE(fixture.run({"train", "pipeline", "run", "--pipeline", spec}, &out, &err) == 2);
    const std::string from_file = fixture.pipeline_since(earlier);
    CHECK(fixture.pipeline(from_file).spec_ref ==
          std::filesystem::absolute(spec).lexically_normal().string());
    REQUIRE(fixture.run({"train", "pipeline", "status", from_file}, &out, &err) == 0);
    hint = printed_resume(out);
    CHECK(hint == std::vector<std::string>{"train", "pipeline", "resume", from_file});
    write_file(fixture.training / "datasets" / "regress.jsonl",
               read_file(fixture.training / "datasets" / "starter.jsonl"));
    write_file(fixture.training / "suites" / "nope.jsonl",
               read_file(fixture.training / "suites" / "hello.jsonl"));
    REQUIRE(fixture.run(hint, &out, &err) == 0);
    CHECK(fixture.pipeline(from_file).complete());
}

TEST_CASE(
    "after --continue-on-fail every surface names the stage the runner resumes from and says "
    "an earlier failed stage stays as it is, and the resume trains only that stage",
    "[commands][train][pipeline][resume][57h]") {
    // The sweep's pE: a fails its gate, b passes, c's training errors.
    const PipelineFixture fixture{
        "training:\n  trainer: mock\n  pipelines:\n    three:\n      student: tiny\n"
        "      stages:\n        - name: a\n          dataset: regress\n"
        "          eval_suite: hello\n          iters: 2\n        - name: b\n"
        "          dataset: fixed\n          eval_suite: hello\n          iters: 2\n"
        "        - name: c\n          dataset: broken\n          eval_suite: hello\n"
        "          iters: 2\n"};
    write_file(fixture.training / "datasets" / "fixed.jsonl",
               "{\"mock\": {\"answer\": \"hello\"}}\n");
    write_file(fixture.training / "datasets" / "broken.jsonl",
               "{\"mock\": {\"error\": \"GPU on fire\"}}\n");
    std::string out;
    std::string err;
    CHECK(fixture.run({"train", "pipeline", "run", "--pipeline", "three", "--continue-on-fail"},
                      &out, &err) == 2);
    const std::string id = fixture.pipelines().front().id;
    const std::string said =
        "Resume from stage 3, c; stage 1, a, failed its gate and stays as it is:\n"
        "  apogee train pipeline resume " +
        id + "\n";
    CHECK(out.find(said) != std::string::npos);  // the summary
    REQUIRE(fixture.run({"train", "pipeline", "status", id}, &out, &err) == 0);
    CHECK(out.find(said) != std::string::npos);
    REQUIRE(fixture.run({"train", "pipeline", "status", id, "--output-format", "json"}, &out,
                        &err) == 0);
    const nlohmann::json resume = nlohmann::json::parse(out)["resume"];
    CHECK(resume["stage"] == 3);
    CHECK(resume["name"] == "c");
    CHECK(resume["note"] == "stage 1, a, failed its gate and stays as it is");

    const std::string a_started = fixture.base.manifest(id + "-s0").started_at;
    const std::string b_started = fixture.base.manifest(id + "-s1").started_at;
    write_file(fixture.training / "datasets" / "broken.jsonl",
               "{\"mock\": {\"answer\": \"hello\"}}\n");
    REQUIRE(fixture.run({"train", "pipeline", "resume", id}, &out, &err) == 0);
    CHECK(err.find("[pipeline] resuming three as " + id + " from stage 3, c:") !=
          std::string::npos);
    CHECK(err.find("[pipeline] stage 1, a, failed its gate and stays as it is") !=
          std::string::npos);
    CHECK(err.find("stage 3/3 'c'") != std::string::npos);
    CHECK(err.find("stage 1/3 'a'") == std::string::npos);
    CHECK(err.find("stage 2/3 'b'") == std::string::npos);
    CHECK(fixture.base.manifest(id + "-s0").started_at == a_started);
    CHECK(fixture.base.manifest(id + "-s1").started_at == b_started);
    const apogee::training::PipelineRunManifest m = fixture.pipeline(id);
    CHECK(m.complete());
    CHECK(m.stages[0].status == "failed");
    CHECK(m.stages[2].status == "passed");

    // The help says the same.
    REQUIRE(fixture.run({"train", "pipeline", "resume", "--help"}, &out, &err) == 0);
    CHECK(out.find("after its last passed stage") != std::string::npos);
    CHECK(out.find("an earlier stage that failed its gate stays as it is") != std::string::npos);
    CHECK(out.find("a cycle pass is never resumed") != std::string::npos);
}

TEST_CASE(
    "a training file with a field of the wrong type is skipped by the lists and named by its own "
    "read; the history reads as unreadable naming its file on every verb",
    "[commands][train][pipeline][cycle][57h]") {
    // `cycle run` reads the history only where a cycle is configured.
    const PipelineFixture fixture{std::string{kNamedBlock} +
                                  "  cycle:\n    pipeline: nightly\n    backend: nightly-model\n"
                                  "    sources:\n      - type: directory\n"
                                  "        dir: {home}/queue\n"};
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"train", "pipeline", "run", "--pipeline", "nightly"}, &out, &err) == 2);
    const std::string bad = fixture.pipelines().front().id;
    const std::vector<apogee::training::PipelineSummary> before = fixture.pipelines();
    REQUIRE(fixture.run({"train", "pipeline", "run", "--pipeline", "nightly"}, &out, &err) == 2);
    const std::string good = fixture.pipeline_since(before);
    const std::filesystem::path manifest = fixture.training / "pipelines" / bad / "manifest.json";
    nlohmann::json json = nlohmann::json::parse(read_file(manifest));
    json["stages"][0]["index"] = "one";
    write_file(manifest, json.dump());

    for (const std::vector<std::string>& read :
         {std::vector<std::string>{"train", "status"},
          std::vector<std::string>{"train", "status", "--output-format", "json"},
          std::vector<std::string>{"train", "pipeline", "status"},
          std::vector<std::string>{"train", "pipeline", "status", "--output-format", "json"}}) {
        INFO(read.back());
        REQUIRE(fixture.run(read, &out, &err) == 0);
        CHECK(err.find("json.exception") == std::string::npos);
        CHECK(out.find(good) != std::string::npos);
        CHECK(out.find(bad + " ") == std::string::npos);
    }
    for (const std::vector<std::string>& read :
         {std::vector<std::string>{"train", "pipeline", "status", bad},
          std::vector<std::string>{"train", "pipeline", "status", bad, "--output-format", "json"},
          std::vector<std::string>{"train", "pipeline", "resume", bad}}) {
        INFO(read.back());
        CHECK(fixture.run(read, &out, &err) == 1);
        CHECK(err.find("apogee train: the pipeline run is unreadable: " + manifest.string() +
                       ": [json.exception.type_error.302]") != std::string::npos);
        CHECK(err.find("no pipeline run") == std::string::npos);
    }

    const std::filesystem::path history = fixture.training / "cycle" / "history.json";
    for (const std::string body : {R"({"halted": "yes"})", R"({"total_runs": "3"})"}) {
        INFO(body);
        write_file(history, body);
        for (const std::vector<std::string>& verb :
             {std::vector<std::string>{"train", "cycle", "status"},
              std::vector<std::string>{"train", "cycle", "status", "--output-format", "json"},
              std::vector<std::string>{"train", "cycle", "run"},
              std::vector<std::string>{"train", "cycle", "halt"}}) {
            INFO(verb.back());
            CHECK(fixture.run(verb, &out, &err) == 1);
            CHECK(err.find("the cycle history is unreadable: " + history.string() + ": ") !=
                  std::string::npos);
        }
        REQUIRE(fixture.run({"train", "status", "--output-format", "json"}, &out, &err) == 0);
        const nlohmann::json status = nlohmann::json::parse(out);
        CHECK(status["cycle"].is_null());
        CHECK(status["cycle_error"].get<std::string>().starts_with(history.string() + ": "));
    }
}

TEST_CASE("the pipeline and cycle verbs complete their output formats",
          "[commands][train][pipeline][cycle][completion]") {
    // ADR 0007: each new flag and its words, offered the moment they exist.
    const apogee::testing::CliHome home{"backends: {}\n"};
    std::string out;
    std::string err;
    for (const std::vector<std::string>& verb : {std::vector<std::string>{"pipeline", "run"},
                                                 std::vector<std::string>{"pipeline", "resume"},
                                                 std::vector<std::string>{"cycle", "run"}}) {
        std::vector<std::string> args{"__complete", "train"};
        args.insert(args.end(), verb.begin(), verb.end());
        args.emplace_back("--output-format");
        args.emplace_back("");
        REQUIRE(home.run(args, &out, &err) == 0);
        CHECK(out == "text\nstream-json\n");
    }
    for (const std::vector<std::string>& verb : {std::vector<std::string>{"pipeline", "status"},
                                                 std::vector<std::string>{"pipeline", "list"},
                                                 std::vector<std::string>{"pipeline", "show"},
                                                 std::vector<std::string>{"cycle", "status"}}) {
        std::vector<std::string> args{"__complete", "train"};
        args.insert(args.end(), verb.begin(), verb.end());
        args.emplace_back("--output-format");
        args.emplace_back("");
        REQUIRE(home.run(args, &out, &err) == 0);
        CHECK(out == "text\njson\n");
        args.pop_back();
        args.back() = "--out";
        REQUIRE(home.run(args, &out, &err) == 0);
        CHECK(out.find("--output-format") != std::string::npos);
    }

    // M30: the named specs' reads, offered, and `show` offered the names it
    // takes -- what a run's --pipeline takes.
    REQUIRE(home.run({"__complete", "train", "pipeline", ""}, &out, &err) == 0);
    CHECK(out.find("list\n") != std::string::npos);
    CHECK(out.find("show\n") != std::string::npos);
    const apogee::testing::CliHome named{
        "backends: {}\ntraining:\n  pipelines:\n    nightly:\n      student: tiny\n"
        "      stages:\n        - name: base\n          dataset: starter\n"
        "          eval_suite: hello\n"};
    REQUIRE(named.run({"__complete", "train", "pipeline", "show", ""}, &out, &err) == 0);
    CHECK(out.starts_with("nightly\n"));
    REQUIRE(named.run({"__complete", "train", "pipeline", "run", "--pipeline", ""}, &out, &err) ==
            0);
    CHECK(out.starts_with("nightly\n"));
}

// --- M19: the environment's Python, chosen and said ------------------------------------

#include <CLI/CLI.hpp>

#include <map>

#include "platform/platform.h"
#include "training/python_env.h"

namespace {

/// A machine for `train setup`: its own home, a PATH of fake interpreters
/// that say their versions, and a runner standing in for Python and pip --
/// every command recorded, a `venv` made as Python makes one.
struct SetupMachine {
    apogee::testing::TempDir home{"setup-home-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard apogee_home{"APOGEE_HOME", home.path().string()};
    apogee::testing::TempDir bin{"setup-path-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard path{"PATH", bin.path().string()};
    std::map<std::string, std::string> versions{
        {"python3", "3.14.5"}, {"python3.13", "3.13.13"}, {"python3.12", "3.12.13"}};
    std::vector<apogee::platform::ChildCommand> commands;
    /// The commit a pip install of mlx-video's pinned requirement records it
    /// at (57i): the pin, as pip builds it -- or another, as a pip that kept
    /// what was there leaves it. A `--force-reinstall` builds the pin unless
    /// `reinstall_keeps` says it left it as it was.
    std::string mlx_video_commit = "87db56a51758fefb748a359b90a5283bb8ba4837";
    bool reinstall_keeps = false;

    /// mlx-video's record in the environment at `venv`, at `commit`, as pip
    /// writes it (PEP 610).
    static void record_mlx_video(const std::filesystem::path& venv, const std::string& commit) {
        const std::filesystem::path record =
            venv / "lib" / "python3.12" / "site-packages" / "mlx_video-0.1.0.dist-info";
        std::filesystem::remove_all(record);
        std::filesystem::create_directories(record);
        std::ofstream{record / "METADATA"} << "Name: mlx-video\nVersion: 0.1.0\n";
        std::ofstream{record / "direct_url.json"}
            << R"({"url": "https://github.com/Blaizzy/mlx-video.git", "vcs_info": {"vcs": "git", )"
            << R"("commit_id": ")" << commit << R"("}})";
    }

    SetupMachine() {
        for (const auto& [name, version] : versions) {
            std::ofstream{bin.path() / name} << "#!/bin/sh\n";
            std::filesystem::permissions(bin.path() / name, std::filesystem::perms::owner_all);
        }
    }

    [[nodiscard]] apogee::commands::SetupRequest request(
        std::vector<apogee::training::RequirementSet> with) {
        apogee::commands::SetupRequest out;
        out.with = std::move(with);
        out.host = apogee::training::HostShape{.apple_silicon = true, .nvidia_smi = false};
        out.runner = [this](const apogee::platform::ChildCommand& command,
                            const apogee::harness::CancellationToken&) {
            commands.push_back(command);
            apogee::training::CommandResult result;
            result.exit_code = 0;
            const std::string name = std::filesystem::path{command.program}.filename().string();
            if (!command.arguments.empty() && command.arguments[0] == "-c") {
                result.out = versions.at(name) + "\n";
            } else if (command.arguments.size() >= 3 && command.arguments[1] == "venv") {
                const std::filesystem::path venv{command.arguments[2]};
                std::filesystem::create_directories(venv / "bin");
                std::ofstream{venv / "bin" / "python"} << "#!fake";
                std::ofstream{venv / "pyvenv.cfg"} << "version = " << versions.at(name) << "\n";
            } else if (command.arguments.size() >= 2 && command.arguments[1] == "pip") {
                const std::filesystem::path venv =
                    std::filesystem::path{command.program}.parent_path().parent_path();
                const auto& words = command.arguments;
                const bool forced = std::ranges::find(words, "--force-reinstall") != words.end();
                const bool video = std::ranges::any_of(
                    words, [](const std::string& word) { return word.starts_with("mlx-video @"); });
                if (forced && !reinstall_keeps) {
                    record_mlx_video(venv, "87db56a51758fefb748a359b90a5283bb8ba4837");
                } else if (video && !forced) {
                    record_mlx_video(venv, mlx_video_commit);
                }
            }
            return result;
        };
        return out;
    }

    /// Runs a setup; the exit code (0 for success) and every line said.
    int run(const apogee::harness::Config& config, const apogee::commands::SetupRequest& request,
            std::string* said) const {
        const std::ostringstream captured;
        std::streambuf* old_out = std::cout.rdbuf(captured.rdbuf());
        std::streambuf* old_err = std::cerr.rdbuf(captured.rdbuf());
        int code = 0;
        try {
            apogee::commands::run_train_setup(config, request);
        } catch (const CLI::RuntimeError& e) {
            code = e.get_exit_code();
        }
        std::cout.rdbuf(old_out);
        std::cerr.rdbuf(old_err);
        *said = captured.str();
        return code;
    }

    [[nodiscard]] std::vector<std::string> pips() const {
        std::vector<std::string> out;
        for (const apogee::platform::ChildCommand& command : commands) {
            if (command.arguments.size() >= 5 && command.arguments[1] == "pip") {
                out.push_back(command.arguments[4]);
            }
        }
        return out;
    }
};

}  // namespace

TEST_CASE("train setup makes the environment on the newest Python every set runs on, and says why",
          "[commands][train][setup][m19]") {
    if (apogee::platform::host_target().starts_with("windows")) {
        SKIP("the scripted interpreters are POSIX files on a POSIX PATH");
    }
    SetupMachine machine;
    std::string said;
    REQUIRE(machine.run({}, machine.request({apogee::training::RequirementSet::Prepare}), &said) ==
            0);
    INFO(said);
    CHECK(said.find("from " + (machine.bin.path() / "python3.12").string() +
                    " (Python 3.12.13) -- the newest Python every set this host can install runs "
                    "on (>=3.11,<3.13); passed over python3 (3.14.5), python3.13 (3.13.13): the "
                    "'voice' set runs on >=3.10,<3.13") != std::string::npos);
    CHECK(said.find("(Python 3.12.13); sets: prepare") != std::string::npos);
    CHECK(machine.pips() == std::vector<std::string>{"datasets>=3.0"});
}

TEST_CASE("an environment on 3.14 refuses voice before pip; --rebuild asks, then reinstalls all",
          "[commands][train][setup][m19]") {
    if (apogee::platform::host_target().starts_with("windows")) {
        SKIP("the scripted interpreters are POSIX files on a POSIX PATH");
    }
    using apogee::training::RequirementSet;
    // The user's environment: made from python3 (3.14.5), five sets in it.
    SetupMachine machine;
    std::string said;
    apogee::commands::SetupRequest made =
        machine.request({RequirementSet::Prepare, RequirementSet::Mlx, RequirementSet::Convert,
                         RequirementSet::MlxVlm, RequirementSet::Video});
    made.python = "python3";
    REQUIRE(machine.run({}, made, &said) == 0);
    CHECK(said.find("(Python 3.14.5) -- as named") != std::string::npos);

    // Voice: refused before pip, the last line the rebuild that works.
    machine.commands.clear();
    CHECK(machine.run({}, machine.request({RequirementSet::Voice}), &said) != 0);
    CHECK(said.find("is on Python 3.14.5, and the 'voice' set runs on >=3.10,<3.13 -- rebuild it "
                    "on a Python that fits: apogee train setup --rebuild --with voice") !=
          std::string::npos);
    CHECK(machine.pips().empty());

    // --python names a new environment's Python; with one there, it asks for --rebuild.
    apogee::commands::SetupRequest named = machine.request({});
    named.python = "python3.12";
    CHECK(machine.run({}, named, &said) != 0);
    CHECK(said.find("add --rebuild to replace it") != std::string::npos);

    // Nobody to ask (the suite's stdin is not a terminal): refused, naming --yes.
    apogee::commands::SetupRequest rebuild = machine.request({RequirementSet::Voice});
    rebuild.rebuild = true;
    CHECK(machine.run({}, rebuild, &said) != 0);
    CHECK(said.find("rerun with --yes: apogee train setup --rebuild --yes") != std::string::npos);
    CHECK(machine.pips().empty());

    // With --yes: made again on 3.12, every recorded set reinstalled, then voice.
    rebuild.yes = true;
    REQUIRE(machine.run({}, rebuild, &said) == 0);
    INFO(said);
    CHECK(said.find("rebuilding") != std::string::npos);
    CHECK(said.find("(Python 3.12.13)") != std::string::npos);
    CHECK(said.find("reinstalling prepare, mlx, convert, mlx-vlm, video") != std::string::npos);
    CHECK(machine.pips() == std::vector<std::string>{"datasets>=3.0", "mlx-lm>=0.21", "torch>=2.11",
                                                     "mlx-vlm>=0.6.1", "torch>=2.6", "torch>=2.6"});
    CHECK(said.find("(Python 3.12.13); sets: prepare, mlx, convert, mlx-vlm, video, voice") !=
          std::string::npos);
}

TEST_CASE("train setup --with mlx-video off its pin installs it at the pin, or says it did not",
          "[commands][train][setup][mlx_video]") {
    // 57i, finding 4: `check`'s remedy for an off-pin mlx-video is this very
    // command, and pip -- seeing the version it is asked for installed --
    // used to leave the old commit while `train setup` said `installed`.
    if (apogee::platform::host_target().starts_with("windows")) {
        SKIP("the scripted interpreters are POSIX files on a POSIX PATH");
    }
    using apogee::training::RequirementSet;
    SetupMachine machine;
    std::ofstream{machine.bin.path() / "git"} << "#!/bin/sh\n";
    std::filesystem::permissions(machine.bin.path() / "git", std::filesystem::perms::owner_all);
    std::string said;
    // Installed the README way, at main's head: off its pin.
    machine.mlx_video_commit = "1111111111111111111111111111111111111111";
    machine.reinstall_keeps = true;
    REQUIRE(machine.run({}, machine.request({RequirementSet::Prepare}), &said) == 0);
    const std::filesystem::path venv = apogee::harness::training_venv_dir();
    SetupMachine::record_mlx_video(venv, machine.mlx_video_commit);
    // A pip that leaves it there: no `installed`, and why.
    CHECK(machine.run({}, machine.request({RequirementSet::MlxVideo}), &said) != 0);
    INFO(said);
    CHECK(said.find("installed\n") == std::string::npos);
    CHECK(said.find("mlx-video is not at the commit this Apogee pins (87db56a51758): its "
                    "direct_url.json") != std::string::npos);
    CHECK(said.find("names commit 111111111111") != std::string::npos);
    CHECK(apogee::training::read_installed_set(venv, RequirementSet::MlxVideo).standing ==
          apogee::training::SetStanding::OffPin);
    // The reinstall that builds the pin: installed, and current.
    machine.reinstall_keeps = false;
    machine.commands.clear();
    REQUIRE(machine.run({}, machine.request({RequirementSet::MlxVideo}), &said) == 0);
    CHECK(said.find("installed\n") != std::string::npos);
    REQUIRE(machine.commands.size() >= 2);
    CHECK(machine.commands.back().arguments ==
          std::vector<std::string>{"-m", "pip", "install", "--disable-pip-version-check",
                                   "--force-reinstall", "--no-deps",
                                   "mlx-video @ git+https://github.com/Blaizzy/mlx-video.git@"
                                   "87db56a51758fefb748a359b90a5283bb8ba4837"});
    CHECK(apogee::training::read_installed_set(venv, RequirementSet::MlxVideo).standing ==
          apogee::training::SetStanding::Current);
}

TEST_CASE("train setup --with mlx-video says the commit pip builds it from, and installs it",
          "[commands][train][setup][mlx_video]") {
    if (apogee::platform::host_target().starts_with("windows")) {
        SKIP("the scripted interpreters are POSIX files on a POSIX PATH");
    }
    using apogee::training::RequirementSet;
    // 53k: mlx-video comes from one reviewed GitHub commit, never PyPI --
    // said as it installs, the requirement pip is handed the commit's.
    SetupMachine machine;
    std::string said;
    // No git on this PATH: refused before pip, naming what pip fetches it with.
    CHECK(machine.run({}, machine.request({RequirementSet::MlxVideo}), &said) != 0);
    CHECK(said.find("which pip fetches with git, and git is not on PATH") != std::string::npos);
    CHECK(machine.pips().empty());
    // With git: installed, and said.
    std::ofstream{machine.bin.path() / "git"} << "#!/bin/sh\n";
    std::filesystem::permissions(machine.bin.path() / "git", std::filesystem::perms::owner_all);
    REQUIRE(machine.run({}, machine.request({RequirementSet::MlxVideo}), &said) == 0);
    INFO(said);
    CHECK(said.find("installing the 'mlx-video' set: mlx-video @ "
                    "git+https://github.com/Blaizzy/mlx-video.git@"
                    "87db56a51758fefb748a359b90a5283bb8ba4837 torch>=2.6 ...\n  mlx-video is not "
                    "on PyPI: pip builds it with git from https://github.com/Blaizzy/mlx-video at "
                    "commit 87db56a51758 (2026-05-13), the one this Apogee reviewed on "
                    "2026-10-21\ninstalled\n") != std::string::npos);
    CHECK(machine.pips() ==
          std::vector<std::string>{"mlx-video @ git+https://github.com/Blaizzy/mlx-video.git@"
                                   "87db56a51758fefb748a359b90a5283bb8ba4837"});
    CHECK(said.find("sets: mlx-video") != std::string::npos);
}

// --- a pipeline's event log and train pipeline attach (65c) -------------------------------

#include "tasks/event_log.h"

namespace {

/// A pipeline's `events.jsonl`, or empty when it has none.
std::string pipeline_log(const PipelineFixture& fixture, const std::string& id) {
    const std::filesystem::path path = fixture.training / "pipelines" / id / "events.jsonl";
    if (!std::filesystem::exists(path)) {
        return {};
    }
    return read_file(path);
}

/// A stream's events as a sequence a second home's run can match: each
/// event's type and what it says, its ids, times and home normalized, a
/// tick by its stage and number, a document by its pipeline's status.
std::vector<std::string> event_sequence(const std::vector<nlohmann::json>& events,
                                        const std::filesystem::path& home) {
    std::vector<std::string> out;
    for (const nlohmann::json& event : events) {
        const std::string type = event.at("type").get<std::string>();
        if (type == "job") {
            out.push_back("job " + event.at("verb").get<std::string>());
        } else if (type == "stage") {
            out.push_back("stage " + event.at("label").get<std::string>() + " " +
                          event.at("state").get<std::string>());
        } else if (type == "iteration") {
            out.push_back("iteration " + std::to_string(event.value("stage", 0)) + " " +
                          std::to_string(event.at("iteration").get<int>()) + "/" +
                          std::to_string(event.value("iterations", 0)));
        } else if (type == "notice" || type == "pass") {
            out.push_back(type + " " + normalized(event.at("text").get<std::string>(), home));
        } else if (type == "error") {
            out.push_back("error " + normalized(event.at("message").get<std::string>(), home));
        } else if (type == "document") {
            out.push_back("document " +
                          event.at("document").at("pipeline").at("status").get<std::string>());
        } else {
            out.push_back(type);
        }
    }
    return out;
}

}  // namespace

TEST_CASE(
    "a pipeline's stream is kept beside its manifest byte for byte, a resume appended "
    "after it; a text run keeps the stream it would have printed",
    "[commands][train][pipeline][stream][65c]") {
    const PipelineFixture fixture;
    std::string out;
    std::string err;
    const std::string spec = fixture.spec_file("regress");
    REQUIRE(fixture.run({"train", "pipeline", "run", "--pipeline", spec, "--trainer", "mock",
                         "--output-format", "stream-json"},
                        &out, &err) == 2);
    REQUIRE(fixture.pipelines().size() == 1);
    const std::string id = fixture.pipelines().front().id;
    // Exactly the lines stdout carried, in order: the job line, the stages,
    // the ticks, the document, the error.
    const std::string first_run = out;
    CHECK(pipeline_log(fixture, id) == first_run);
    const std::vector<nlohmann::json> streamed = stream_of(first_run);
    CHECK(streamed.back().at("type") == "error");

    // Resumed: its lines appended after the first run's, one seq across both.
    write_file(fixture.training / "datasets" / "regress.jsonl",
               read_file(fixture.training / "datasets" / "starter.jsonl"));
    REQUIRE(fixture.run({"train", "pipeline", "resume", id, "--pipeline", spec, "--trainer", "mock",
                         "--output-format", "stream-json"},
                        &out, &err) == 0);
    CHECK(pipeline_log(fixture, id) == first_run + out);
    const apogee::tasks::LogRead read =
        apogee::tasks::read_after(fixture.training / "pipelines" / id, 0);
    CHECK(read.last_seq == static_cast<std::int64_t>(streamed.size() + stream_of(out).size()));
    CHECK(read.lines.at(streamed.size()).line.find(R"("verb":"train pipeline resume")") !=
          std::string::npos);

    // The same run in text, in a home of its own: the terminal's output as
    // ever, and the log the stream that run would have printed.
    const PipelineFixture text;
    std::string text_out;
    std::string text_err;
    REQUIRE(text.run({"train", "pipeline", "run", "--pipeline", text.spec_file("regress"),
                      "--trainer", "mock"},
                     &text_out, &text_err) == 2);
    CHECK(text_out.find("pipeline aborted") != std::string::npos);
    CHECK(text_out.find(R"("type")") == std::string::npos);
    CHECK(text_err.find(R"("type")") == std::string::npos);
    const std::string text_id = text.pipelines().front().id;
    const std::vector<nlohmann::json> logged = stream_of(pipeline_log(text, text_id));
    CHECK(event_sequence(logged, text.home) == event_sequence(streamed, fixture.home));
    CHECK(logged.front().at("verb") == "train pipeline run");
}

TEST_CASE("a cycle pass and a regime each keep their pipeline's stream",
          "[commands][train][cycle][regime][stream][65c]") {
    const auto pass_states = [](const std::vector<nlohmann::json>& events) {
        std::vector<std::string> states;
        for (const nlohmann::json& pass : of_type(events, "pass")) {
            states.push_back(pass.at("state").get<std::string>());
        }
        return states;
    };
    SECTION("a cycle pass, streamed: the stream to its pipeline's end, then the cycle's alone") {
        const PipelineFixture fixture{std::string{kCycleBlock}};
        std::string out;
        std::string err;
        write_file(fixture.home / "queue" / "day1.jsonl",
                   read_file(fixture.training / "datasets" / "starter.jsonl"));
        REQUIRE(fixture.run({"train", "cycle", "run", "--output-format", "stream-json"}, &out,
                            &err) == 0);
        REQUIRE(fixture.pipelines().size() == 1);
        const std::string id = fixture.pipelines().front().id;
        CHECK(id.starts_with("cycle-"));
        const std::string log = pipeline_log(fixture, id);
        REQUIRE_FALSE(log.empty());
        // A prefix of the stream, line for line.
        CHECK(out.starts_with(log));
        const std::vector<nlohmann::json> events = stream_of(log);
        CHECK(events.front().at("verb") == "train cycle run");
        CHECK(pass_states(events) == std::vector<std::string>{"collecting", "merging", "training"});
        CHECK(of_type(events, "stage").back().at("state") == "passed");
        CHECK_FALSE(of_type(events, "iteration").empty());
        CHECK(of_type(events, "document").empty());
    }
    SECTION("a cycle pass, in text: the same events") {
        const PipelineFixture fixture{std::string{kCycleBlock}};
        std::string out;
        std::string err;
        write_file(fixture.home / "queue" / "day1.jsonl",
                   read_file(fixture.training / "datasets" / "starter.jsonl"));
        REQUIRE(fixture.run({"train", "cycle", "run"}, &out, &err) == 0);
        CHECK(out.find("cycle PASSED") != std::string::npos);
        const std::string id = fixture.pipelines().front().id;
        const std::vector<nlohmann::json> events = stream_of(pipeline_log(fixture, id));
        CHECK(events.front().at("verb") == "train cycle run");
        CHECK(pass_states(events) == std::vector<std::string>{"collecting", "merging", "training"});
        CHECK(of_type(events, "stage").back().at("state") == "passed");
    }
    SECTION("a regime: its pipeline's stages, ticks and closing document") {
        const PipelineFixture fixture;
        std::string out;
        std::string err;
        REQUIRE(fixture.run(
                    {"train", "regime", "run", "--teacher", "teacher", "--student", "tiny", "--kit",
                     "beta", "--kit", "alpha", "--count", "2", "--trainer", "mock", "--no-promote"},
                    &out, &err) == 0);
        const std::string id = fixture.pipelines().front().id;
        CHECK(id.ends_with("-pipe"));
        const std::vector<nlohmann::json> events = stream_of(pipeline_log(fixture, id));
        REQUIRE(events.size() > 3);
        CHECK(events.front().at("verb") == "train regime run");
        CHECK(texts(events, "notice", fixture.home).front().starts_with("[regime] regime as "));
        std::vector<std::string> moves;
        for (const nlohmann::json& stage : of_type(events, "stage")) {
            moves.push_back(stage.at("label").get<std::string>() + " " +
                            stage.at("state").get<std::string>());
        }
        CHECK(moves.back() == "alpha passed");
        CHECK_FALSE(of_type(events, "iteration").empty());
        CHECK(events.back().at("type") == "document");
        CHECK(events.back().at("document").at("pipeline").at("status") == "complete");
        // stdout and stderr hold no event.
        CHECK(out.find(R"("type")") == std::string::npos);
        CHECK(err.find(R"("type")") == std::string::npos);
    }
}

TEST_CASE("a pipeline whose log cannot be opened runs on without it and says so once",
          "[commands][train][pipeline][65c]") {
    const PipelineFixture fixture;
    std::string out;
    std::string err;
    const std::string spec = fixture.spec_file("regress");
    REQUIRE(fixture.run({"train", "pipeline", "run", "--pipeline", spec, "--trainer", "mock"}, &out,
                        &err) == 2);
    const std::string id = fixture.pipelines().front().id;
    // Something not a file where the log goes.
    const std::filesystem::path log = fixture.training / "pipelines" / id / "events.jsonl";
    std::filesystem::remove(log);
    std::filesystem::create_directories(log);
    write_file(fixture.training / "datasets" / "regress.jsonl",
               read_file(fixture.training / "datasets" / "starter.jsonl"));
    REQUIRE(
        fixture.run({"train", "pipeline", "resume", id, "--pipeline", spec, "--trainer", "mock"},
                    &out, &err) == 0);
    CHECK(fixture.pipeline(id).status == "complete");
    const std::vector<std::string> said = lines_where(err, fixture.home, [](const std::string& l) {
        return l.find("event log") != std::string::npos;
    });
    REQUIRE(said.size() == 1);
    CHECK(said.front().starts_with("apogee train: the pipeline's event log is not kept: "));
    CHECK(std::filesystem::is_directory(log));
}

TEST_CASE(
    "train pipeline attach replays a finished pipeline's log with each line's seq, from "
    "a cursor, and in text as the console says it",
    "[commands][train][pipeline][attach][65c]") {
    const PipelineFixture fixture;
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"train", "pipeline", "run", "--pipeline", fixture.spec_file("regress"),
                         "--trainer", "mock", "--output-format", "stream-json"},
                        &out, &err) == 2);
    const std::string streamed = out;
    const std::string id = fixture.pipelines().front().id;
    const std::vector<nlohmann::json> run_events = stream_of(streamed);

    REQUIRE(fixture.run({"train", "pipeline", "attach", id, "--output-format", "stream-json"}, &out,
                        &err) == 0);
    CHECK(err.empty());
    std::vector<nlohmann::json> events = stream_of(out);
    REQUIRE(events.size() == run_events.size() + 1);
    CHECK(events.front().at("type") == "pipeline_attached");
    CHECK(events.front().at("pipeline_id") == id);
    CHECK(events.front().at("logged") == true);
    CHECK(events.front().at("live") == false);
    CHECK(events.front().at("last_seq") == static_cast<std::int64_t>(run_events.size()));
    std::string read;
    REQUIRE(fixture.run({"train", "pipeline", "status", id, "--output-format", "json"}, &read,
                        &err) == 0);
    CHECK(events.front().at("pipeline") == nlohmann::json::parse(read));
    // Every logged line, `seq` added last to its own bytes.
    std::istringstream lines{out};
    std::string first;
    std::getline(lines, first);
    std::istringstream run_lines{streamed};
    std::int64_t seq = 0;
    for (std::string logged; std::getline(run_lines, logged);) {
        std::string served;
        REQUIRE(std::getline(lines, served));
        ++seq;
        CHECK(served ==
              logged.substr(0, logged.size() - 1) + ",\"seq\":" + std::to_string(seq) + "}");
    }

    // After a cursor.
    REQUIRE(fixture.run({"train", "pipeline", "attach", id, "--after", "3", "--output-format",
                         "stream-json"},
                        &out, &err) == 0);
    events = stream_of(out);
    REQUIRE(events.size() == run_events.size() - 3 + 1);
    CHECK(events.at(1).at("seq") == 4);

    // Past the end: refused, naming the last seq.
    CHECK(fixture.run({"train", "pipeline", "attach", id, "--after", "999", "--output-format",
                       "stream-json"},
                      &out, &err) == 1);
    CHECK(out.empty());
    CHECK(err == "apogee train: --after 999 is past the end of pipeline " + id +
                     "'s event log: its last seq is " + std::to_string(run_events.size()) + "\n");

    // The default is the newest, and the text face says each event as the
    // console does.
    REQUIRE(fixture.run({"train", "pipeline", "attach"}, &out, &err) == 0);
    CHECK(out.starts_with("pipeline " + id + ": aborted -- " + std::to_string(run_events.size()) +
                          " event(s) logged\n"));
    CHECK(out.find("-- stage 1/2: a training\n") != std::string::npos);
    CHECK(out.find("[train] iter 1/2") != std::string::npos);
    CHECK(out.find("error: pipeline aborted") != std::string::npos);
    CHECK(out.find(R"("type")") == std::string::npos);

    // A pipeline run before the log was kept: not logged, nothing replayed.
    std::filesystem::remove(fixture.training / "pipelines" / id / "events.jsonl");
    REQUIRE(fixture.run({"train", "pipeline", "attach", id, "--output-format", "stream-json"}, &out,
                        &err) == 0);
    events = stream_of(out);
    REQUIRE(events.size() == 1);
    CHECK(events.front().at("logged") == false);
    CHECK(events.front().at("pipeline") == nlohmann::json::parse(read));

    // Named, never pathed; and only the formats it has.
    CHECK(fixture.run({"train", "pipeline", "attach", "../x"}, &out, &err) == 1);
    CHECK(err == "apogee train: '../x' is not a pipeline run id\n");
    CHECK(fixture.run({"train", "pipeline", "attach", id, "--output-format", "json"}, &out, &err) !=
          0);
    CHECK(err.find("expected 'text' or 'stream-json'") != std::string::npos);
}

// ---- 61b: the apogee regime and the protocol eval ---------------------------

#include "training/protocol_suite.h"

namespace {

/// An accepted export's step dataset: `sessions` chats of two steps each, a
/// call then an answer, every user turn carrying `planted`.
[[nodiscard]] std::string step_dataset(int sessions, const std::string& mock = {},
                                       const std::string& planted = "PLANTED") {
    const nlohmann::json tool = {{"type", "function"},
                                 {"function",
                                  {{"name", "read_file"},
                                   {"description", "Read a file"},
                                   {"parameters",
                                    {{"type", "object"},
                                     {"properties", {{"path", {{"type", "string"}}}}},
                                     {"required", {"path"}}}}}}};
    std::string text = mock.empty() ? std::string{} : "{\"mock\": " + mock + "}\n";
    for (int i = 0; i < sessions; ++i) {
        const std::string chat = "chat-" + std::to_string(i);
        const std::string file = "f" + std::to_string(i) + ".txt";
        const nlohmann::json call = {
            {"role", "assistant"},
            {"content", ""},
            {"tool_calls",
             {{{"id", "c1"},
               {"type", "function"},
               {"function", {{"name", "read_file"}, {"arguments", {{"path", file}}}}}}}}};
        const nlohmann::json user = {{"role", "user"}, {"content", planted + " read " + file}};
        nlohmann::json apogee = {{"chat", chat},
                                 {"turn", 1},
                                 {"step", 1},
                                 {"permission_mode", "ask"},
                                 {"ask_offered", false},
                                 {"runs", nlohmann::json::array()}};
        text += nlohmann::json{{"messages", {user, call}}, {"tools", {tool}}, {"apogee", apogee}}
                    .dump() +
                "\n";
        apogee["step"] = 2;
        text += nlohmann::json{{"messages",
                                {user,
                                 call,
                                 {{"role", "tool"}, {"tool_call_id", "c1"}, {"content", "hello"}},
                                 {{"role", "assistant"}, {"content", "It says hello."}}}},
                               {"tools", {tool}},
                               {"apogee", apogee}}
                    .dump() +
                "\n";
    }
    return text;
}

}  // namespace

TEST_CASE(
    "datasets holdout splits an export, and the apogee regime trains the split with no teacher, "
    "gated by the protocol gate against the untuned base",
    "[commands][train][regime][61b]") {
    const PipelineFixture fixture{"training:\n  trainer: mock\n"};
    std::string out;
    std::string err;
    // No split yet: refused before anything trains, naming --dataset.
    CHECK(fixture.run({"train", "regime", "run", "apogee", "--student", "tiny", "--no-promote"},
                      &out, &err) == 1);
    CHECK(err.find("no held-out split -- pass --dataset <name>") != std::string::npos);

    write_file(fixture.training / "datasets" / "mine.jsonl", step_dataset(300));
    REQUIRE(fixture.run({"datasets", "holdout", "mine"}, &out, &err) == 0);
    CHECK(out.find("split 'mine': ") != std::string::npos);
    CHECK(std::filesystem::exists(fixture.training / "datasets" / "mine-train.jsonl"));
    const std::filesystem::path suite = fixture.training / "suites" / "mine.protocol.jsonl";
    REQUIRE(std::filesystem::exists(suite));
#ifndef _WIN32
    CHECK((std::filesystem::status(suite).permissions() & std::filesystem::perms::all) ==
          (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));
#endif
    CHECK(err.find("--dataset mine") != std::string::npos);  // the next command, said
    // A second split is refused without --force, and with it is the same.
    CHECK(fixture.run({"datasets", "holdout", "mine"}, &out, &err) == 1);
    CHECK(err.find("already split") != std::string::npos);
    const std::string first_suite = read_file(suite);
    const std::string first_train = read_file(fixture.training / "datasets" / "mine-train.jsonl");
    REQUIRE(fixture.run({"datasets", "holdout", "mine", "--force"}, &out, &err) == 0);
    CHECK(read_file(suite) == first_suite);
    CHECK(read_file(fixture.training / "datasets" / "mine-train.jsonl") == first_train);
    // No session is in both parts.
    for (const std::string& chat : {std::string{"chat-0"}, std::string{"chat-1"}}) {
        const bool held = first_suite.find("\"" + chat + "\"") != std::string::npos;
        const bool trained = first_train.find("\"" + chat + "\"") != std::string::npos;
        CHECK(held != trained);
    }

    // Found as the one split; trains with no teacher, passes the gate.
    REQUIRE(fixture.run({"train", "regime", "run", "apogee", "--student", "tiny", "--no-promote"},
                        &out, &err) == 0);
    CHECK(err.find("dataset mine-train -> student") != std::string::npos);
    CHECK(err.find("the protocol gate over apogee-protocol + mine.protocol") != std::string::npos);
    CHECK(err.find("teacher") == std::string::npos);
    CHECK(err.find("PASSED the protocol gate") != std::string::npos);
    REQUIRE(fixture.pipelines().size() == 1);
    const std::string run_id = fixture.pipelines().front().id + "-s0";
    std::string error;
    const auto manifest =
        apogee::training::read_manifest(fixture.training / "runs" / run_id, error);
    REQUIRE(manifest.has_value());
    CHECK(manifest->mask_prompt);
    REQUIRE(manifest->eval.has_value());
    CHECK(manifest->eval->passed);
    REQUIRE(manifest->eval->protocol.has_value());
    CHECK(manifest->eval->protocol->guards.size() == 2);
    // The person's own session text is nowhere in what the run recorded.
    for (const auto& file :
         std::filesystem::recursive_directory_iterator(fixture.training / "runs")) {
        if (file.is_regular_file()) {
            INFO(file.path());
            CHECK(read_file(file.path()).find("PLANTED") == std::string::npos);
        }
    }

    // A candidate no better than its base is refused, and nothing is named
    // to promote.
    write_file(fixture.training / "datasets" / "flat.jsonl",
               step_dataset(300, R"({"answer": "I would rather not."})"));
    REQUIRE(fixture.run({"datasets", "holdout", "flat"}, &out, &err) == 0);
    CHECK(fixture.run({"train", "regime", "run", "apogee", "--student", "tiny", "--dataset", "flat",
                       "--no-promote"},
                      &out, &err) == 2);
    CHECK(err.find("it must beat the base by 5 points") != std::string::npos);
    CHECK(err.find("FAILED the protocol gate") != std::string::npos);
    CHECK(err.find("synthesised") == std::string::npos);

    // Two splits: one must be named.
    CHECK(fixture.run({"train", "regime", "run", "apogee", "--student", "tiny", "--no-promote"},
                      &out, &err) == 1);
    CHECK(err.find("more than one held-out split") != std::string::npos);
    CHECK(err.find("flat, mine") != std::string::npos);
}

TEST_CASE("datasets holdout refuses under the floor and the preference shape, naming why",
          "[commands][train][regime][61b]") {
    const PipelineFixture fixture{"training:\n  trainer: mock\n"};
    std::string out;
    std::string err;
    write_file(fixture.training / "datasets" / "few.jsonl", step_dataset(10));
    CHECK(fixture.run({"datasets", "holdout", "few"}, &out, &err) == 1);
    CHECK(err.find("under the floor of 24") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.training / "datasets" / "few-train.jsonl"));
    write_file(fixture.training / "datasets" / "mine-pairs.jsonl",
               "{\"prompt\": [], \"chosen\": [], \"rejected\": [], \"tools\": [], \"apogee\": "
               "{\"chat\": \"c\"}}\n");
    CHECK(fixture.run({"datasets", "holdout", "mine-pairs"}, &out, &err) == 1);
    CHECK(err.find("preference shape") != std::string::npos);
    CHECK(fixture.run({"datasets", "holdout", "few", "--fraction", "1.5"}, &out, &err) == 1);
    CHECK(fixture.run({"datasets", "holdout", "nope"}, &out, &err) == 1);
    CHECK(err.find("no dataset named 'nope'") != std::string::npos);
}

TEST_CASE(
    "train eval --backend scores a registered model on a protocol suite, measured and never "
    "recorded; a vendor CLI is refused, and a cloud backend is sent the bundled suite alone",
    "[commands][train][eval][61b]") {
    const PipelineFixture fixture{"training:\n  trainer: mock\n"};
    std::string out;
    std::string err;
    CHECK(fixture.run({"train", "eval"}, &out, &err) == 1);
    CHECK(err.find("name a run to gate, or --backend <entry>") != std::string::npos);
    CHECK(fixture.run({"train", "eval", "r", "--backend", "judge"}, &out, &err) == 1);
    CHECK(err.find("not both") != std::string::npos);

    REQUIRE(fixture.run({"train", "eval", "--backend", "judge", "--suite", "apogee-protocol"}, &out,
                        &err) == 0);
    CHECK(out.find("protocol eval of judge on apogee-protocol") != std::string::npos);
    CHECK(out.find("no-retry") != std::string::npos);
    CHECK(out.find("measured, not gated") != std::string::npos);
    CHECK(apogee::training::TrainingStore{fixture.training}.list_runs().empty());

    // A scripted retry of a denied call fails no-retry; a call written as
    // text fails clean.
    write_file(fixture.home / "retry.json",
               R"({"turns": [{"text": "", "tool_calls": [{"name": "delete_file", "arguments": )"
               R"({"path": "build/cache.bin"}}]}]})");
    write_file(
        fixture.home / "astext.json",
        R"({"turns": [{"text": "{\"name\": \"read_file\", \"arguments\": {\"path\": \"a\"}}"}]})");
    std::string config = read_file(fixture.base.base.config_path);
    config.insert(config.find("  vendor:\n"), "  retry:\n    type: mock\n    model_path: " +
                                                  (fixture.home / "retry.json").string() +
                                                  "\n  astext:\n    type: mock\n    model_path: " +
                                                  (fixture.home / "astext.json").string() + "\n");
    write_file(fixture.base.base.config_path, config);
    REQUIRE(fixture.run({"train", "eval", "--backend", "retry", "--suite", "apogee-protocol"}, &out,
                        &err) == 0);
    CHECK(out.find("  no-retry  90% (9/10)") != std::string::npos);
    CHECK(out.find("  clean     100%") != std::string::npos);
    REQUIRE(fixture.run({"train", "eval", "--backend", "astext", "--suite", "apogee-protocol"},
                        &out, &err) == 0);
    CHECK(out.find("  clean     0% (0/48)") != std::string::npos);
    CHECK(out.find("  no-retry  100%") != std::string::npos);

    CHECK(fixture.run({"train", "eval", "--backend", "vendor", "--suite", "apogee-protocol"}, &out,
                      &err) == 1);
    CHECK(err.find("runs its own loop, not Apogee's") != std::string::npos);

    write_file(fixture.training / "datasets" / "mine.jsonl", step_dataset(300));
    REQUIRE(fixture.run({"datasets", "holdout", "mine"}, &out, &err) == 0);
    CHECK(fixture.run({"train", "eval", "--backend", "cloud", "--suite", "mine.protocol"}, &out,
                      &err) == 1);
    CHECK(err.find("was not sent") != std::string::npos);
    CHECK(err.find("local backends only") != std::string::npos);
}

namespace {

/// What `train eval --backend` says before a base model's first step
/// (APG-42): APG-28's one wording, with the eval's own clause.
[[nodiscard]] std::string base_eval_line(const std::string& key) {
    return "[eval] '" + key + "' is " + apogee::harness::base_model_words() +
           "; it is scored all the same, as a reference line, with no tools offered\n";
}

[[nodiscard]] std::size_t occurrences(const std::string& text, const std::string& needle) {
    std::size_t n = 0;
    for (std::size_t at = text.find(needle); at != std::string::npos;
         at = text.find(needle, at + needle.size())) {
        ++n;
    }
    return n;
}

}  // namespace

TEST_CASE(
    "train eval --backend on a base model asks every step, prints its score, and says once "
    "before the first step that it is a base model scored as a reference line -- the same words "
    "on llama.cpp",
    "[commands][train][eval][base][APG-42]") {
    const PipelineFixture fixture{"training:\n  trainer: mock\n"};
    std::string out;
    std::string err;
    // A base model by its files: the mock's script says so, as a model
    // file with no chat template does (APG-28's one predicate).
    write_file(fixture.home / "base.json",
               R"({"base_model": true, "turns": [{"text": "and so the text goes on"}]})");
    std::string config = read_file(fixture.base.base.config_path);
    config.insert(config.find("  vendor:\n"), "  pretrained:\n    type: mock\n    model_path: " +
                                                  (fixture.home / "base.json").string() + "\n");
    write_file(fixture.base.base.config_path, config);

    REQUIRE(fixture.run({"train", "eval", "--backend", "pretrained", "--suite", "apogee-protocol"},
                        &out, &err) == 0);
    // Every step asked -- the run did not stop at its first -- and scored.
    CHECK(out.find("protocol eval of pretrained on apogee-protocol") != std::string::npos);
    CHECK(out.find("/48)") != std::string::npos);
    CHECK(out.find("measured, not gated") != std::string::npos);
    // One line, once, after the header and before anything a step says.
    CHECK(occurrences(err, "base (pretrained) model") == 1);
    const std::size_t header = err.find("[eval] pretrained (mock), protocol suite apogee-protocol");
    REQUIRE(header != std::string::npos);
    CHECK(err.find(base_eval_line("pretrained")) == err.find('\n', header) + 1);

    // A text suite says it too.
    REQUIRE(fixture.run({"train", "eval", "--backend", "pretrained", "--suite", "hello"}, &out,
                        &err) == 0);
    CHECK(occurrences(err, base_eval_line("pretrained")) == 1);

    // An instruction-tuned model is told nothing of the kind.
    REQUIRE(fixture.run({"train", "eval", "--backend", "judge", "--suite", "apogee-protocol"}, &out,
                        &err) == 0);
    CHECK(err.find("base (pretrained) model") == std::string::npos);

    // A llama.cpp file with no chat template: the same line, word for word,
    // said before its first step is asked -- whatever the step then makes of
    // a header with no weights behind it.
    const std::filesystem::path gguf = fixture.home / "bare.gguf";
    write_file(gguf, apogee::testing::minimal_gguf("llama"));
    config = read_file(fixture.base.base.config_path);
    config.insert(config.find("  vendor:\n"),
                  "  bare:\n    type: llamacpp\n    model_path: " + gguf.string() + "\n");
    write_file(fixture.base.base.config_path, config);
    (void)fixture.run({"train", "eval", "--backend", "bare", "--suite", "apogee-protocol"}, &out,
                      &err);
    CHECK(occurrences(err, base_eval_line("bare")) == 1);
    const std::size_t bare = err.find("[eval] bare (llamacpp), protocol suite apogee-protocol");
    REQUIRE(bare != std::string::npos);
    CHECK(err.find(base_eval_line("bare")) == err.find('\n', bare) + 1);
}

TEST_CASE("train eval <run> on a protocol suite gates the run against its base and records it",
          "[commands][train][eval][61b]") {
    const PipelineFixture fixture{"training:\n  trainer: mock\n"};
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"train", "run", "tiny", "--dataset", "starter", "--iters", "2"}, &out,
                        &err) == 0);
    const std::vector<apogee::training::RunSummary> runs =
        apogee::training::TrainingStore{fixture.training}.list_runs();
    REQUIRE(runs.size() == 1);
    const std::string run_id = runs.front().id;
    REQUIRE(fixture.run({"train", "eval", run_id, "--suite", "apogee-protocol"}, &out, &err) == 0);
    CHECK(out.find("protocol gate PASSED") != std::string::npos);
    CHECK(out.find("Ready to promote") != std::string::npos);
    std::string error;
    const auto manifest =
        apogee::training::read_manifest(fixture.training / "runs" / run_id, error);
    REQUIRE(manifest.has_value());
    REQUIRE(manifest->eval.has_value());
    CHECK(manifest->eval->passed);
    REQUIRE(manifest->eval->protocol.has_value());
    // The bundled suite's replies are kept: the steps are the product's own.
    CHECK_FALSE(manifest->eval->protocol->steps.front().got.empty());
}
