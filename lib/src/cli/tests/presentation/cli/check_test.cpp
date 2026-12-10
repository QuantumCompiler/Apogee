#include "cli/check.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "agent/tool.h"
#include "agentloop/recall.h"
#include "audit/audit.h"
#include "backends/adapters.h"
#include "backends/provider_cache.h"
#include "backends/provider_table.h"
#include "cli/helpers.h"
#include "cli/line_tokens.h"
#include "cli/permissions.h"
#include "contracts/assets.h"
#include "contracts/config.h"
#include "contracts/config_edit.h"
#include "contracts/layout.h"
#include "contracts/sha256.h"
#include "contracts/suggested_command.h"
#include "embedstore/store.h"
#include "httpserver/admin_auth.h"
#include "knowledge/record.h"
#include "knowledge/store.h"
#include "modelstore/store.h"
#include "operations/acp_registration.h"
#include "operations/code_exec_server.h"
#include "operations/serve_service.h"
#include "platform/child_process.h"
#include "platform/ffmpeg.h"
#include "platform/launchd.h"
#include "platform/platform.h"
#include "platform/xcode.h"
#include "runtime/serve_record.h"
#include "secrets/devices.h"
#include "secrets/people.h"
#include "secrets/store.h"
#include "support/cli_home.h"
#include "support/env_guard.h"
#include "support/fake_existence_view.h"
#include "support/fake_mcp_server.h"
#include "support/fake_xcode.h"
#include "support/gguf_builder.h"
#include "support/mlx_model.h"
#include "support/pipeline_model.h"
#include "support/printed_command.h"
#include "support/terminal_output.h"
#include "support/towered_configs.h"
#include "tls/identity.h"
#include "training/python_env.h"

/// The doctor, against a matrix of deliberately broken installs.
///
/// The guardrail this item names, and the shape matters: every case below is a
/// state a real user reaches, and the assertion is not merely "it complained"
/// but *which severity it used*. Severity is the whole product here. A doctor
/// that reports a keyless install as broken teaches its user to ignore it, and
/// then the one real failure scrolls past unread.
namespace {

using apogee::commands::CheckInputs;
using apogee::commands::CheckReport;
using apogee::commands::Status;

/// `word` as a printed command spells it: double-quoted where it holds a
/// backslash -- a Windows path -- which a shell would read as an escape.
[[nodiscard]] std::string printed(const std::string& word) {
    return word.find('\\') == std::string::npos ? word : "\"" + word + "\"";
}

/// A throwaway install root, removed on scope exit.
struct Install {
    std::filesystem::path root;

    Install() {
        // Claimed by ATOMIC creation, not by "pick a name and hope".
        //
        // ctest runs these cases as parallel PROCESSES, so a per-process
        // counter produced the same path in several of them at once and they
        // deleted each other's directories -- a failure that only appeared in
        // the full run and never in isolation. `create_directory` returning
        // true is the only way to know the name was ours.
        const std::filesystem::path base = std::filesystem::temp_directory_path();
        for (int attempt = 0;; ++attempt) {
            const std::filesystem::path candidate =
                base /
                ("apogee-check-" + std::to_string(counter()) + "-" + std::to_string(attempt));
            std::error_code code;
            if (std::filesystem::create_directory(candidate, code) && !code) {
                root = candidate;
                return;
            }
        }
    }

    ~Install() {
        std::error_code code;
        std::filesystem::remove_all(root, code);
    }

    Install(const Install&) = delete;
    Install& operator=(const Install&) = delete;
    Install(Install&&) = delete;
    Install& operator=(Install&&) = delete;

    /// Creates every directory the contract declares -- what an installer does.
    void seed() const {
        for (const apogee::harness::LayoutEntry& entry : apogee::harness::data_directories()) {
            std::filesystem::create_directories(root / entry.relative_path);
            if (entry.private_mode) {
                std::filesystem::permissions(root / entry.relative_path,
                                             std::filesystem::perms::owner_all,
                                             std::filesystem::perm_options::replace);
            }
        }
    }

    void write(const std::filesystem::path& relative, std::string_view content) const {
        const std::filesystem::path path = root / relative;
        std::filesystem::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary);
        out << content;
    }

    static int counter() {
        static int next = 0;
        return ++next;
    }
};

/// Finds the row whose name contains `needle`.
/// A pointer into a temporary report would dangle at the end of the statement
/// -- `row_with(run_checks(inputs), ...)` read freed memory once. Deleted, so
/// it cannot be written: name the report first.
[[nodiscard]] const apogee::commands::CheckRow* row_with(CheckReport&&, std::string_view) = delete;

[[nodiscard]] const apogee::commands::CheckRow* row_with(const CheckReport& report,
                                                         std::string_view needle) {
    for (const apogee::commands::CheckRow& row : report.rows) {
        if (row.name.find(needle) != std::string::npos) {
            return &row;
        }
    }
    return nullptr;
}

CheckInputs inputs_for(const Install& install) {
    CheckInputs inputs;
    inputs.home = install.root;
    inputs.config_path = install.root / "config" / "config.yaml";
    inputs.config_missing = true;
    inputs.env = [](std::string_view) { return std::string{}; };
    // No Xcode (56d): the doctor's cases never ask the developer's own; the
    // Xcode cases script theirs.
    inputs.xcode_probe = [](std::string&) -> std::optional<apogee::platform::XcodeFacts> {
        return apogee::platform::XcodeFacts{};
    };
    return inputs;
}

/// Loads a config written into the install, as the command would.
// A fake venv interpreter, where the platform's layout puts it (bin/python,
// or Scripts/python.exe on Windows): the environment's own answer, not a
// spelled path, so the doctor finds it on every host.
void write_fake_interpreter(const Install& install) {
    const std::filesystem::path python =
        apogee::training::PythonEnv{install.root / "training" / "venv"}.interpreter();
    std::filesystem::create_directories(python.parent_path());
    std::ofstream out(python, std::ios::binary);
    out << "#!fake";
}

void load_into(CheckInputs& inputs) {
    inputs.config_missing = !std::filesystem::exists(inputs.config_path);
    if (inputs.config_missing) {
        return;
    }
    try {
        inputs.config = apogee::harness::load_config(inputs.config_path);
        inputs.config_error.clear();
    } catch (const apogee::harness::ConfigError& e) {
        inputs.config_error = e.what();
    }
}

}  // namespace

TEST_CASE("a fresh install with no keys and no models passes", "[commands][check]") {
    // THE acceptance criterion. Apogee runs fully local and bundles nothing, so
    // "no API key" and "no model" describe a correct installation. If this ever
    // reports a failure, `apogee check` has started lying about the product's
    // own default state.
    Install install;
    install.seed();

    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", "backends:\n  local:\n    type: mock\n");
    load_into(inputs);

    const CheckReport report = run_checks(inputs);

    INFO(render_report(report, false));
    CHECK(report.passed());
    CHECK(report.count(Status::Fail) == 0);
}

TEST_CASE("a missing config is a warning, not a failure", "[commands][check]") {
    // Before `apogee config init` has ever run. There is an obvious next step,
    // and the row prints it.
    Install install;
    install.seed();

    const CheckReport report = run_checks(inputs_for(install));

    const auto* row = row_with(report, "config.yaml");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Warn);
    CHECK(row->remedy == "apogee config init");
    CHECK(report.passed());
}

TEST_CASE("an unparseable config is a failure", "[commands][check]") {
    Install install;
    install.seed();

    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", "backends:\n  broken: [this is not a mapping\n");
    load_into(inputs);

    const CheckReport report = run_checks(inputs);
    const auto* row = row_with(report, "config.yaml");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Fail);
    CHECK_FALSE(report.passed());
}

TEST_CASE("a dangling model_path fails and names the command to fix it", "[commands][check]") {
    // The acceptance criterion's first broken-install case, and the one that
    // pins the never-edits-config rule: check reports, and hands back a
    // command. Editing the entry out would be guessing what it meant.
    Install install;
    install.seed();

    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml",
                  "backends:\n  local:\n    type: llamacpp\n    model_path: /nope/missing.gguf\n");
    load_into(inputs);

    const CheckReport report = run_checks(inputs);

    const auto* row = row_with(report, "backend: local");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Fail);
    CHECK(row->detail.find("/nope/missing.gguf") != std::string::npos);
    // Its two real doors (M14) -- never `add-backend` on a name that exists,
    // which the binary refuses.
    CHECK(row->remedy ==
          "apogee config set-backend local --model-path <an existing .gguf> to repoint it, or "
          "apogee config delete-backend local to remove it");
}

TEST_CASE("a present but unloadable GGUF fails", "[commands][check]") {
    // The reason this reads bytes rather than calling exists(): a Git LFS
    // pointer or a truncated download is PRESENT,
    // the right name, and completely unusable. Checking presence alone reports
    // healthy and the failure surfaces much later, inside llama.cpp.
    Install install;
    install.seed();
    install.write("models/pointer.gguf",
                  "version https://git-lfs.github.com/spec/v1\noid sha256:abc\n");

    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml",
                  "backends:\n  local:\n    type: llamacpp\n    model_path: " +
                      (install.root / "models" / "pointer.gguf").string() + "\n");
    load_into(inputs);

    const CheckReport report = run_checks(inputs);

    const auto* row = row_with(report, "backend: local");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Fail);
    CHECK(row->detail.find("GGUF magic") != std::string::npos);
    CHECK_FALSE(report.passed());
}

TEST_CASE("a truncated GGUF fails even though its magic is valid", "[commands][check]") {
    // THE case that separates a full header read from the four-byte magic check
    // this used to do. A half-finished download starts with a perfectly good
    // GGUF magic, so the old check called it "model loads" -- for precisely the
    // file that cannot be loaded.
    const std::string whole = apogee::testing::minimal_gguf("llama");

    Install install;
    install.seed();
    install.write("models/half.gguf", whole.substr(0, whole.size() / 2));

    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml",
                  "backends:\n  local:\n    type: llamacpp\n    model_path: " +
                      (install.root / "models" / "half.gguf").string() + "\n");
    load_into(inputs);

    const CheckReport report = run_checks(inputs);

    const auto* row = row_with(report, "backend: local");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Fail);
    CHECK(row->detail.find("unreadable GGUF") != std::string::npos);
    CHECK_FALSE(row->remedy.empty());
    CHECK_FALSE(report.passed());
}

TEST_CASE("a valid GGUF header passes", "[commands][check]") {
    Install install;
    install.seed();
    // A real minimal GGUF, not "GGUF" plus padding: the padded version parses
    // as an empty-but-valid header, so it would pass without ever exercising
    // the metadata or tensor sections.
    install.write("models/good.gguf", apogee::testing::minimal_gguf("llama"));

    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml",
                  "backends:\n  local:\n    type: llamacpp\n    model_path: " +
                      (install.root / "models" / "good.gguf").string() + "\n");
    load_into(inputs);

    const CheckReport report = run_checks(inputs);
    const auto* row = row_with(report, "backend: local");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Ok);
    // The architecture the header actually declares -- proof the row came from
    // a real parse rather than from a magic-bytes glance.
    CHECK(row->detail.find("llama") != std::string::npos);
    CHECK(report.passed());
}

TEST_CASE("a local backend's row states its window and what its cache costs",
          "[commands][check][cache]") {
    // Memory a user never asked for, shown where they look (26a).
    Install install;
    install.seed();
    install.write("models/qwen.gguf", apogee::testing::qwen38_like_gguf());
    const std::string path = (install.root / "models" / "qwen.gguf").string();

    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml",
                  "backends:\n  local:\n    type: llamacpp\n    model_path: " + path +
                      "\n  pinned:\n    type: llamacpp\n    model_path: " + path +
                      "\n    context_size: 65536\n    cache_type: f16\n"
                      "  plain:\n    type: llamacpp\n    model_path: " +
                      (install.root / "models" / "plain.gguf").string() + "\n");
    install.write("models/plain.gguf", apogee::testing::minimal_gguf("llama"));
    load_into(inputs);

    const CheckReport report = run_checks(inputs);
    const auto* local = row_with(report, "backend: local");
    REQUIRE(local != nullptr);
    CHECK(local->status == Status::Ok);
    CHECK(local->detail.find("(qwen35); 32768-token window, 1088 MiB q8_0 cache") !=
          std::string::npos);

    const auto* pinned = row_with(report, "backend: pinned");
    REQUIRE(pinned != nullptr);
    CHECK(pinned->detail.find("65536-token window, 4096 MiB f16 cache") != std::string::npos);

    // A header that cannot size its cache says so, and still passes.
    const auto* plain = row_with(report, "backend: plain");
    REQUIRE(plain != nullptr);
    CHECK(plain->status == Status::Ok);
    CHECK(plain->detail.find("cache size not known for this architecture") != std::string::npos);
}

TEST_CASE("a helper role pointed at a backend that cannot do its job is named",
          "[commands][check][roles]") {
    // Found here, not when an attachment needs it and fails somewhere else.
    Install install;
    install.seed();
    install.write("models/model.gguf", apogee::testing::minimal_gguf("llama"));
    install.write("models/seeing.gguf", apogee::testing::projector_gguf(true, false));
    install.write("models/hearing.gguf", apogee::testing::projector_gguf(false, true));
    const std::string model = (install.root / "models" / "model.gguf").string();
    const std::string seeing = (install.root / "models" / "seeing.gguf").string();
    const std::string hearing = (install.root / "models" / "hearing.gguf").string();

    const auto run = [&](const std::string& models, const std::string& backends) {
        CheckInputs inputs = inputs_for(install);
        install.write("config/config.yaml", "models:\n" + models + "backends:\n" + backends);
        load_into(inputs);
        return run_checks(inputs);
    };
    const std::string local = "  blind:\n    type: llamacpp\n    model_path: " + model +
                              "\n  sees:\n    type: llamacpp\n    model_path: " + model +
                              "\n    mmproj_path: " + seeing +
                              "\n  hears:\n    type: llamacpp\n    model_path: " + model +
                              "\n    mmproj_path: " + hearing + "\n  cloud:\n    type: mock\n";

    /// The row a config's check gives `label`: status and detail, copied.
    const auto verdict = [&](const std::string& models, std::string_view label) {
        const CheckReport report = run(models, local);
        const auto* row = row_with(report, label);
        REQUIRE(row != nullptr);
        return std::pair{row->status, row->detail};
    };

    SECTION("vision") {
        const auto [blind, blind_detail] = verdict("  default_vision: blind\n", "default_vision");
        CHECK(blind == Status::Warn);
        CHECK(blind_detail.find("no mmproj_path, so it cannot read an image") != std::string::npos);

        const auto [deaf, deaf_detail] = verdict("  default_vision: hears\n", "default_vision");
        CHECK(deaf == Status::Warn);
        CHECK(deaf_detail.find("its projector has no vision encoder") != std::string::npos);

        CHECK(verdict("  default_vision: sees\n", "default_vision").first == Status::Ok);
        CHECK(verdict("  default_vision: cloud\n", "default_vision").first == Status::Ok);
    }

    SECTION("transcription") {
        const auto [seeing_status, seeing_detail] =
            verdict("  default_transcription: sees\n", "default_transcription");
        CHECK(seeing_status == Status::Warn);
        CHECK(seeing_detail.find("its projector has no audio encoder") != std::string::npos);

        const auto [cloud_status, cloud_detail] =
            verdict("  default_transcription: cloud\n", "default_transcription");
        CHECK(cloud_status == Status::Warn);
        CHECK(cloud_detail.find("only a local model's audio projector transcribes") !=
              std::string::npos);

        CHECK(verdict("  default_transcription: hears\n", "default_transcription").first ==
              Status::Ok);
    }

    SECTION("utility, and a pointer at nothing") {
        CHECK(verdict("  default_utility: cloud\n", "default_utility").first == Status::Ok);
        CHECK(verdict("  default_utility: ghost\n", "default_utility").first == Status::Fail);
        CHECK(verdict("  default_vision: ghost\n", "default_vision").first == Status::Fail);
    }
}

TEST_CASE("a cloud backend with no key warns and never prints the key",
          "[commands][check][secrets]") {
    // Two claims. First, severity: a missing key is a WARNING, because a
    // keyless install is valid. Second, and non-negotiable: the key itself must
    // never reach the output, however the row is worded (SPEC: secrets are
    // never logged).
    Install install;
    install.seed();

    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", "backends:\n  gpt:\n    type: openai\n");
    load_into(inputs);

    const CheckReport missing = run_checks(inputs);
    const auto* row = row_with(missing, "backend: gpt");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Warn);
    CHECK(row->remedy.find("OPENAI_API_KEY") != std::string::npos);
    CHECK(missing.passed());

    // Now with one present.
    constexpr std::string_view kKey = "sk-SUPERSECRET-value";
    const apogee::testing::EnvGuard guard{"APOGEE_TEST_KEY", std::string{kKey}};
    install.write("config/config.yaml",
                  "backends:\n  gpt:\n    type: openai\n    api_key: \"${APOGEE_TEST_KEY}\"\n");
    load_into(inputs);

    const CheckReport present = run_checks(inputs);
    const auto* ok_row = row_with(present, "backend: gpt");
    REQUIRE(ok_row != nullptr);
    CHECK(ok_row->status == Status::Ok);

    const std::string rendered = render_report(present, false);
    CHECK(rendered.find(kKey) == std::string::npos);
    CHECK(rendered.find("SUPERSECRET") == std::string::npos);
}

TEST_CASE("a role pointer naming a backend that does not exist fails", "[commands][check]") {
    // It fails at the point of use with a routing error that never mentions
    // config, which is exactly the class of problem a doctor exists to move
    // forward in time.
    Install install;
    install.seed();

    CheckInputs inputs = inputs_for(install);
    // `models.default`, not a top-level `default_backend` -- the schema the
    // config engine actually reads.
    install.write("config/config.yaml",
                  "models:\n  default: ghost\nbackends:\n  real:\n    type: mock\n");
    load_into(inputs);

    const CheckReport report = run_checks(inputs);
    const auto* row = row_with(report, "default_backend");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Fail);
    CHECK(row->detail.find("ghost") != std::string::npos);
}

TEST_CASE("a missing layout directory fails and --fix repairs it", "[commands][check]") {
    Install install;
    install.seed();
    std::filesystem::remove_all(install.root / "sessions");

    CheckInputs inputs = inputs_for(install);
    const CheckReport before = run_checks(inputs);
    const auto* row = row_with(before, "sessions/");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Fail);

    const std::vector<std::string> fixed = apply_fixes(inputs);
    CHECK_FALSE(fixed.empty());

    const CheckReport after = run_checks(inputs);
    const auto* repaired = row_with(after, "sessions/");
    REQUIRE(repaired != nullptr);
    // sessions/ is a private-mode entry: repaired is Ok where the platform has
    // POSIX modes, and the recorded Skipped where it has none (Windows).
    CHECK(repaired->status ==
          (apogee::harness::supports_private_modes() ? Status::Ok : Status::Skipped));
}

TEST_CASE("check --fix never touches config", "[commands][check]") {
    // The rule stated as a test rather than a comment. `--fix` may repair the
    // local install; it may not decide what a dangling model_path meant.
    Install install;
    install.seed();
    constexpr std::string_view kConfig =
        "backends:\n  local:\n    type: llamacpp\n    model_path: /nope/missing.gguf\n";
    install.write("config/config.yaml", kConfig);

    CheckInputs inputs = inputs_for(install);
    load_into(inputs);
    REQUIRE_FALSE(run_checks(inputs).passed());

    (void)apply_fixes(inputs);

    std::ifstream in(inputs.config_path, std::ios::binary);
    const std::string after{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
    CHECK(after == kConfig);
}

TEST_CASE("check --fix seeds the starter config where none exists, and only there",
          "[commands][check]") {
    // M11: an absent config has no meaning to preserve -- `--fix` creates the
    // starter template, byte-identical to `config init`'s output, and says
    // so. An existing file of either format is never touched (the case
    // above), and a path a --config flag named elsewhere is not the
    // install's to seed.
    Install install;
    install.seed();

    CheckInputs inputs = inputs_for(install);
    inputs.config_path = install.root / "config" / apogee::harness::kConfigFileName;
    REQUIRE_FALSE(std::filesystem::exists(inputs.config_path));

    // Without --fix: the warning, exactly as before.
    const CheckReport before = run_checks(inputs);
    const auto* row = row_with(before, std::string{apogee::harness::kConfigFileName});
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Warn);
    CHECK(row->remedy == "apogee config init");

    const std::vector<std::string> fixed = apogee::commands::apply_fixes(inputs);
    bool seeded = false;
    for (const std::string& line : fixed) {
        seeded = seeded || line.find("starter config") != std::string::npos;
    }
    CHECK(seeded);
    REQUIRE(std::filesystem::exists(inputs.config_path));

    // Byte-identical to what `config init` writes.
    std::ifstream in(inputs.config_path, std::ios::binary);
    const std::string written{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
    CHECK(written == std::string{apogee::harness::config_template()});

    // A second pass seeds nothing: the file exists now.
    load_into(inputs);
    for (const std::string& line : apogee::commands::apply_fixes(inputs)) {
        CHECK(line.find("starter config") == std::string::npos);
    }

    // A config path named elsewhere is not the install's config: never seeded.
    Install other;
    other.seed();
    CheckInputs elsewhere = inputs_for(other);
    elsewhere.config_path = other.root / "elsewhere.json";
    for (const std::string& line : apogee::commands::apply_fixes(elsewhere)) {
        CHECK(line.find("starter config") == std::string::npos);
    }
    CHECK_FALSE(std::filesystem::exists(elsewhere.config_path));
}

TEST_CASE("a world-readable private directory fails and --fix tightens it",
          "[commands][check][modes]") {
    if (!apogee::harness::supports_private_modes()) {
        SUCCEED("no POSIX modes on this platform");
        return;
    }

    Install install;
    install.seed();
    std::filesystem::permissions(install.root / "sessions",
                                 std::filesystem::perms::owner_all |
                                     std::filesystem::perms::group_read |
                                     std::filesystem::perms::others_read,
                                 std::filesystem::perm_options::replace);

    CheckInputs inputs = inputs_for(install);
    const CheckReport before = run_checks(inputs);
    const auto* row = row_with(before, "sessions/");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Fail);
    CHECK(row->detail.find("readable by other users") != std::string::npos);

    (void)apply_fixes(inputs);
    const CheckReport repaired_report = run_checks(inputs);
    const auto* repaired = row_with(repaired_report, "sessions/");
    REQUIRE(repaired != nullptr);
    CHECK(repaired->status == Status::Ok);
}

TEST_CASE("every layout directory is checked", "[commands][check]") {
    // The doctor enumerates the contract rather than restating it, so adding a
    // row to harness/layout.h automatically gets it validated. This pins that
    // wiring: if check ever grows its own list, one of these goes missing.
    Install install;
    install.seed();

    const CheckReport report = run_checks(inputs_for(install));
    for (const apogee::harness::LayoutEntry& entry : apogee::harness::data_directories()) {
        const std::string label = std::string{entry.relative_path} + "/";
        INFO(label);
        CHECK(row_with(report, label) != nullptr);
    }
}

TEST_CASE("warnings alone do not fail the run", "[commands][check]") {
    // The exit-code contract: a script gating on `apogee check` must not be
    // stopped by a keyless backend.
    CheckReport report;
    report.rows.push_back({Status::Warn, "Config", "backend: gpt", "no key", ""});
    report.rows.push_back({Status::Skipped, "Filesystem", "sessions/", "not applicable", ""});
    CHECK(report.passed());

    report.rows.push_back({Status::Fail, "Config", "default_backend", "dangling", ""});
    CHECK_FALSE(report.passed());
}

// --- collections: a typo never silently means auto ------------------------------------

namespace {

/// Writes `yaml` as the install's config and loads it into the inputs.
CheckInputs inputs_with_config(const Install& install, std::string_view yaml) {
    CheckInputs inputs = inputs_for(install);
    std::filesystem::create_directories(inputs.config_path.parent_path());
    std::ofstream out(inputs.config_path, std::ios::binary | std::ios::trunc);
    out << yaml;
    out.close();
    load_into(inputs);
    return inputs;
}

}  // namespace

TEST_CASE("check rejects a retriever typo on a collection", "[commands][check][embeddings]") {
    const Install install;
    const CheckInputs inputs = inputs_with_config(
        install,
        "backends:\n  mock:\n    type: mock\nembeddings:\n  notes:\n    retriever: hybird\n");
    const CheckReport report = run_checks(inputs);
    const apogee::commands::CheckRow* row = row_with(report, "collection: notes");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Fail);
    CHECK(row->detail.find("hybird") != std::string::npos);
    CHECK(row->detail.find("lexical, vector, hybrid, auto") != std::string::npos);
}

TEST_CASE("check fails an auto_rag or an agent collection that is a path, naming the key",
          "[commands][check][embeddings][M45]") {
    // CLI-M45: an older config holding a path still loads -- the turn that
    // would read it refuses -- and check fails the row, naming the key and
    // the hand edit, never building a path from the name.
    const Install install;
    const CheckReport report = run_checks(
        inputs_with_config(install,
                           "backends:\n  mock:\n    type: mock\nauto_rag: ../foreign\n"
                           "agents:\n  pathed:\n    prompts: [prompts/security-review.txt]\n"
                           "    collection: /etc/foreign\n"));
    const apogee::commands::CheckRow* auto_rag = row_with(report, "auto_rag");
    REQUIRE(auto_rag != nullptr);
    CHECK(auto_rag->status == Status::Fail);
    CHECK(auto_rag->detail.find("'../foreign' is not a plain collection name") !=
          std::string::npos);
    CHECK(auto_rag->remedy.find("auto_rag") != std::string::npos);
    bool named = false;
    for (const apogee::commands::CheckRow& row : report.rows) {
        if (row.name == "agent: pathed" &&
            row.detail.find("'/etc/foreign' is not a plain collection name") != std::string::npos) {
            named = true;
            CHECK(row.status == Status::Fail);
            CHECK(row.remedy.find("agents.pathed.collection") != std::string::npos);
        }
    }
    CHECK(named);
    CHECK_FALSE(report.passed());

    // A named graph's name or member written as a path fails its row too,
    // never joined to the home and reported ok because a file exists there.
    const std::filesystem::path foreign = install.root / "foreign.db";
    std::ofstream{foreign, std::ios::binary} << "x";
    const CheckReport graphs = run_checks(inputs_with_config(
        install, "backends:\n  mock:\n    type: mock\ngraphs:\n  work:\n    collections: [" +
                     (install.root / "foreign").generic_string() +
                     "]\n  ../foreign:\n    collections: [notes]\n"));
    const apogee::commands::CheckRow* member = row_with(graphs, "named graph: work");
    REQUIRE(member != nullptr);
    CHECK(member->status == Status::Fail);
    CHECK(member->detail.find("is not a plain collection name") != std::string::npos);
    const apogee::commands::CheckRow* pathed = row_with(graphs, "named graph: ../foreign");
    REQUIRE(pathed != nullptr);
    CHECK(pathed->status == Status::Fail);
    CHECK(pathed->detail.find("is not a plain graph name") != std::string::npos);

    // A plain auto_rag has no row of its own: nothing to say.
    const CheckReport plain = run_checks(
        inputs_with_config(install, "backends:\n  mock:\n    type: mock\nauto_rag: my notes\n"));
    CHECK(row_with(plain, "auto_rag") == nullptr);
}

TEST_CASE("check's ingest remedies quote the collection's name for the shell",
          "[commands][check][embeddings][M46]") {
    // CLI-M46: `run: apogee embed ingest fresh one <path>` would ingest a
    // collection named `fresh`. Quoted as check quotes every word a person
    // copies (`shell_word`, 53a); a plain name is written as before.
    const Install install;
    const CheckReport report = run_checks(inputs_with_config(
        install,
        "backends:\n  mock:\n    type: mock\n"
        "agents:\n  spaced:\n    prompts: [prompts/security-review.txt]\n"
        "    collection: fresh one\n  plain:\n    prompts: [prompts/security-review.txt]\n"
        "    collection: fresh\n"
        "graphs:\n  work:\n    collections: [\"it's here\"]\n"));
    bool spaced = false;
    bool plain = false;
    for (const apogee::commands::CheckRow& row : report.rows) {
        if (row.name == "agent: spaced" && row.detail.find("does not exist") != std::string::npos) {
            spaced = true;
            CHECK(row.remedy.find("apogee embed ingest \"fresh one\" <path>") != std::string::npos);
        }
        if (row.name == "agent: plain" && row.detail.find("does not exist") != std::string::npos) {
            plain = true;
            CHECK(row.remedy.find("apogee embed ingest fresh <path>") != std::string::npos);
        }
    }
    CHECK(spaced);
    CHECK(plain);
    const apogee::commands::CheckRow* work = row_with(report, "named graph: work");
    REQUIRE(work != nullptr);
    CHECK(work->remedy.find("apogee embed ingest \"it's here\" <path>") != std::string::npos);
}

TEST_CASE(
    "the doctor's Graph section: an unconfigured extractor fails, an enabled graph that is "
    "not built warns, a built one reports its shape",
    "[commands][check][graph]") {
    const Install install;
    const CheckReport bad =
        run_checks(inputs_with_config(install,
                                      "backends:\n  mock:\n    type: mock\nembeddings:\n  notes:\n "
                                      "   graph:\n      extract_backend: ghost\n"));
    REQUIRE(row_with(bad, "graph: notes") != nullptr);
    CHECK(row_with(bad, "graph: notes")->status == Status::Fail);
    CHECK(row_with(bad, "graph: notes")->detail.find("ghost") != std::string::npos);

    // Nothing said about the graph: no row at all.
    const CheckReport quiet = run_checks(inputs_with_config(
        install,
        "backends:\n  mock:\n    type: mock\nembeddings:\n  notes:\n    chunk_size: 512\n"));
    CHECK(row_with(quiet, "graph: notes") == nullptr);

    const std::string enabled =
        "backends:\n  mock:\n    type: mock\nembeddings:\n  notes:\n    graph:\n      enabled: "
        "true\n      hops: 2\n";
    const CheckReport unbuilt = run_checks(inputs_with_config(install, enabled));
    REQUIRE(row_with(unbuilt, "graph: notes") != nullptr);
    CHECK(row_with(unbuilt, "graph: notes")->status == Status::Warn);
    CHECK(row_with(unbuilt, "graph: notes")->detail.find("hops 2") != std::string::npos);
    CHECK(row_with(unbuilt, "graph: notes")->detail.find("no collection on disk yet") !=
          std::string::npos);

    // The collection on disk but no graph built yet: still a warning.
    {
        apogee::embedstore::Store store{install.root / "embeddings" / "notes.db"};
        store.replace_source("a.md", {"alpha"});
    }
    const CheckReport data_only = run_checks(inputs_with_config(install, enabled));
    REQUIRE(row_with(data_only, "graph: notes") != nullptr);
    CHECK(row_with(data_only, "graph: notes")->status == Status::Warn);
    CHECK(row_with(data_only, "graph: notes")->detail.find("not built") != std::string::npos);

    // A built graph on disk: the shape, as OK.
    {
        apogee::embedstore::Store store{install.root / "embeddings" / "notes.db"};
        const std::int64_t node = store.upsert_node("Atlas", "system", "").id;
        (void)store.add_mention(node, store.chunks_by_source("a.md").front().id);
    }
    const CheckReport built = run_checks(inputs_with_config(install, enabled));
    REQUIRE(row_with(built, "graph: notes") != nullptr);
    CHECK(row_with(built, "graph: notes")->status == Status::Ok);
    CHECK(row_with(built, "graph: notes")->detail.find("built: 1 node(s), 0 edge(s)") !=
          std::string::npos);
    CHECK(row_with(built, "graph: notes")->detail.find("1 stale source(s)") != std::string::npos);
}

TEST_CASE("check rejects a rerank or backend pin naming a backend that is not configured",
          "[commands][check][embeddings]") {
    const Install install;
    const CheckReport rerank = run_checks(inputs_with_config(
        install, "backends:\n  mock:\n    type: mock\nembeddings:\n  notes:\n    rerank: ghost\n"));
    REQUIRE(row_with(rerank, "collection: notes") != nullptr);
    CHECK(row_with(rerank, "collection: notes")->status == Status::Fail);
    CHECK(row_with(rerank, "collection: notes")->detail.find("ghost") != std::string::npos);

    const CheckReport backend = run_checks(inputs_with_config(
        install,
        "backends:\n  mock:\n    type: mock\nembeddings:\n  notes:\n    backend: ghost\n"));
    CHECK(row_with(backend, "collection: notes")->status == Status::Fail);

    // `off` is a setting, and a real backend is fine: both pass.
    const CheckReport ok = run_checks(inputs_with_config(
        install,
        "backends:\n  mock:\n    type: mock\nembeddings:\n  notes:\n    retriever: vector\n    "
        "rerank: off\n    backend: mock\n"));
    REQUIRE(row_with(ok, "collection: notes") != nullptr);
    CHECK(row_with(ok, "collection: notes")->status == Status::Ok);
    CHECK(row_with(ok, "collection: notes")->detail == "vector");
}

TEST_CASE("the doctor reports the admin token: absent is fine, present must be private",
          "[check][secrets]") {
    // A per-install secret is never seeded, so install parity never sees it;
    // but when it exists, it had better be 0600 -- and --fix makes it so.
    const apogee::testing::TempDir home{"check-secrets"};
    const std::filesystem::path config_path = home.path() / "config" / "config.yaml";
    std::filesystem::create_directories(config_path.parent_path());
    std::ofstream{config_path} << apogee::harness::config_template();

    CheckInputs inputs;
    inputs.home = home.path();
    inputs.config_path = config_path;
    inputs.config = apogee::harness::load_config(config_path);

    const auto token_row = [&]() {
        for (const apogee::commands::CheckRow& row : apogee::commands::run_checks(inputs).rows) {
            if (row.name == "Admin token") {
                return row;
            }
        }
        FAIL("no Admin token row");
        return apogee::commands::CheckRow{};
    };

    CHECK(token_row().status == apogee::commands::Status::Ok);  // not generated yet

    const std::filesystem::path token = apogee::httpserver::admin_token_path(config_path);
    std::ofstream{token} << "deadbeef\n";
    if (!apogee::harness::supports_private_modes()) {
        CHECK(token_row().status == apogee::commands::Status::Skipped);
        return;
    }
    std::filesystem::permissions(token, std::filesystem::perms::owner_all |
                                            std::filesystem::perms::group_read |
                                            std::filesystem::perms::others_read);
    CHECK(token_row().status == apogee::commands::Status::Fail);

    const std::vector<std::string> fixed = apogee::commands::apply_fixes(inputs);
    bool tightened = false;
    for (const std::string& line : fixed) {
        if (line.find("admin-token") != std::string::npos &&
            line.find("0600") != std::string::npos) {
            tightened = true;
        }
    }
    CHECK(tightened);
    CHECK(token_row().status == apogee::commands::Status::Ok);
    CHECK((std::filesystem::status(token).permissions() & std::filesystem::perms::mask) ==
          (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));
}

TEST_CASE("the doctor names where each key comes from, and never the key",
          "[commands][check][secrets]") {
    // Three rungs, three wordings -- a user reading the report learns which
    // to change. The store rung is the new one; the others are the chain
    // the factory uses, reported from the same resolver.
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml",
                  "backends:\n"
                  "  cfg:\n    type: openai\n    api_key: \"${APOGEE_CHECK_KEY}\"\n"
                  "  stored:\n    type: anthropic\n"
                  "  ambient:\n    type: google\n");
    const apogee::testing::EnvGuard guard{"APOGEE_CHECK_KEY", "sk-CFGSECRET"};
    load_into(inputs);
    inputs.env = [](std::string_view name) {
        return name == "GOOGLE_API_KEY" ? std::string{"sk-ENVSECRET"} : std::string{};
    };
    apogee::secrets::CredentialStore store{apogee::secrets::credentials_path(inputs.config_path)};
    store.put("anthropic", "sk-STORESECRET");

    const CheckReport report = run_checks(inputs);
    const auto* cfg = row_with(report, "backend: cfg");
    REQUIRE(cfg != nullptr);
    CHECK(cfg->status == Status::Ok);
    CHECK(cfg->detail.find("from config") != std::string::npos);
    const auto* stored = row_with(report, "backend: stored");
    REQUIRE(stored != nullptr);
    CHECK(stored->status == Status::Ok);
    CHECK(stored->detail.find("from the credential store") != std::string::npos);
    const auto* ambient = row_with(report, "backend: ambient");
    REQUIRE(ambient != nullptr);
    CHECK(ambient->status == Status::Ok);
    CHECK(ambient->detail.find("from GOOGLE_API_KEY") != std::string::npos);

    const auto* store_row = row_with(report, "Credential store");
    REQUIRE(store_row != nullptr);
    if (apogee::harness::supports_private_modes()) {
        CHECK(store_row->status == Status::Ok);
        CHECK(store_row->detail.find("1 key") != std::string::npos);
    }

    const std::string rendered = render_report(report, false);
    CHECK(rendered.find("SECRET") == std::string::npos);

    // A missing key points at the store first.
    store.clear("anthropic");
    const CheckReport after = run_checks(inputs);
    const auto* missing = row_with(after, "backend: stored");
    REQUIRE(missing != nullptr);
    CHECK(missing->status == Status::Warn);
    CHECK(missing->remedy.find("apogee auth add anthropic") != std::string::npos);
    CHECK(missing->remedy.find("ANTHROPIC_API_KEY") != std::string::npos);
}

TEST_CASE("the doctor reports the credential store: absent is fine, present must be private",
          "[commands][check][secrets]") {
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", "backends:\n  gpt:\n    type: openai\n");
    load_into(inputs);

    const auto store_row = [&]() {
        const CheckReport report = run_checks(inputs);
        const auto* row = row_with(report, "Credential store");
        REQUIRE(row != nullptr);
        return *row;  // a copy: the report dies with this frame
    };
    CHECK(store_row().status == Status::Ok);  // nothing stored yet
    CHECK(store_row().detail.find("none") != std::string::npos);

    apogee::secrets::CredentialStore store{apogee::secrets::credentials_path(inputs.config_path)};
    store.put("openai", "sk-x");
    if (!apogee::harness::supports_private_modes()) {
        CHECK(store_row().status == Status::Skipped);
        return;
    }
    CHECK(store_row().status == Status::Ok);
    std::filesystem::permissions(store.path(), std::filesystem::perms::owner_all |
                                                   std::filesystem::perms::group_read |
                                                   std::filesystem::perms::others_read);
    CHECK(store_row().status == Status::Fail);
    CHECK(store_row().remedy.find("--fix") != std::string::npos);

    bool tightened = false;
    for (const std::string& line : apogee::commands::apply_fixes(inputs)) {
        if (line.find("credentials.json") != std::string::npos &&
            line.find("0600") != std::string::npos) {
            tightened = true;
        }
    }
    CHECK(tightened);
    CHECK(store_row().status == Status::Ok);

    // A corrupt store is a warning that names the file, not a crash.
    std::ofstream{store.path(), std::ios::trunc} << "{ not json";
    CHECK(store_row().status == Status::Warn);
    CHECK(store_row().detail.find("credentials.json") != std::string::npos);
}

TEST_CASE("check's level on an MCP tool is the level the gate enforces, read-only hint or not",
          "[commands][check][tools][mcp][57o]") {
    // The sweep (57o): `ok permissions.mcp__self__list_notes deny` while the
    // tool still ran. One config, read by both: the row says deny, and the
    // registry a --tools session builds from it refuses the call unrun.
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml",
                  "permissions:\n  mcp__srv__echo: deny\n"
                  "mcp_servers:\n  srv:\n    command: well\n");
    load_into(inputs);
    const CheckReport report = run_checks(inputs);
    const auto* row = row_with(report, "permissions.mcp__srv__echo");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Ok);
    CHECK(row->detail == "deny");

    // The server registry is kept for the test's life: its clients answer
    // the calls, so a refusal below is the gate's and never a closed pipe.
    std::vector<std::shared_ptr<apogee::testing::FakeMcpTransport>> made;
    const auto servers = std::make_shared<apogee::mcp::Registry>();
    const apogee::agent::ToolRegistry registry = apogee::commands::make_built_in_tools(
        apogee::commands::BuiltInToolOptions{.config = &inputs.config,
                                             .mcp = servers,
                                             .mcp_spawn = apogee::testing::fake_fleet(&made)});
    REQUIRE(registry.find("mcp__srv__echo") != nullptr);
    apogee::agent::DispatchContext context;
    context.permission = apogee::commands::make_permission_checker(inputs.config, nullptr);
    context.confirm = [](const apogee::agent::GateRequest&) { return true; };
    const apogee::agent::ToolOutcome outcome = apogee::agent::dispatch(
        registry, apogee::harness::ToolCall{"e", "mcp__srv__echo", R"({"text":"hi"})"}, context);
    CHECK(outcome.is_error);
    CHECK(outcome.content.find("denied permission") != std::string::npos);
    for (const auto& transport : made) {
        for (const nlohmann::json& frame : transport->sent()) {
            CHECK(frame.value("method", "") != "tools/call");
        }
    }
}

TEST_CASE("the doctor's Tools section: keys, the root, the switches, and git",
          "[commands][check][tools]") {
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml",
                  "permissions:\n  write_file: allow\n  wrte_file: deny\n"
                  "  mcp__srv__tool: allow\n"
                  "tools:\n  fs_root: /nonexistent/sandbox\n  disabled: [shell, teleport]\n");
    load_into(inputs);
    const CheckReport report = run_checks(inputs);

    const auto* known = row_with(report, "permissions.write_file");
    REQUIRE(known != nullptr);
    CHECK(known->status == Status::Ok);
    CHECK(known->detail == "allow");
    const auto* typo = row_with(report, "permissions.wrte_file");
    REQUIRE(typo != nullptr);
    CHECK(typo->status == Status::Warn);
    CHECK(typo->detail.find("not a native destructive tool") != std::string::npos);
    const auto* namespaced = row_with(report, "permissions.mcp__srv__tool");
    REQUIRE(namespaced != nullptr);
    CHECK(namespaced->status == Status::Ok);  // a future MCP tool's key is not a typo
    const auto* unlisted = row_with(report, "permissions.delete_file");
    REQUIRE(unlisted != nullptr);
    CHECK(unlisted->detail.find("default") != std::string::npos);

    const auto* root = row_with(report, "fs_root");
    REQUIRE(root != nullptr);
    CHECK(root->status == Status::Warn);
    CHECK(root->detail.find("/nonexistent/sandbox") != std::string::npos);

    int disabled_rows = 0;
    bool teleport_warned = false;
    for (const apogee::commands::CheckRow& row : report.rows) {
        if (row.name == "tools.disabled") {
            ++disabled_rows;
            if (row.detail.find("teleport") != std::string::npos) {
                teleport_warned = row.status == Status::Warn;
            }
        }
    }
    CHECK(disabled_rows == 2);
    CHECK(teleport_warned);
    // Warnings only: a toolless install still passes.
    CHECK(report.passed());

    // Every default is an Ok row and the shipped template has no warnings here.
    install.write("config/config.yaml", apogee::harness::config_template());
    load_into(inputs);
    for (const apogee::commands::CheckRow& row : run_checks(inputs).rows) {
        if (row.section == "Tools") {
            INFO(row.name << ": " << row.detail);
            CHECK(row.status != Status::Warn);
        }
    }
}

TEST_CASE("a malformed allowed host's row names the verb that removes it, and --fix leaves it",
          "[commands][check][tools][CLI-M40]") {
    // The row sent the person to a hand edit, since the verb refused the
    // entry; now the verb removes it as written (CLI-M40).
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    constexpr std::string_view kConfig =
        "tools:\n  allowed_hosts:\n    - docs.python.org\n"
        "    - \"https://not-a-host.example/path\"   # pasted\n";
    install.write("config/config.yaml", kConfig);
    load_into(inputs);
    const CheckReport report = run_checks(inputs);
    std::vector<const apogee::commands::CheckRow*> rows;
    for (const apogee::commands::CheckRow& row : report.rows) {
        if (row.name == "allowed_hosts") {
            rows.push_back(&row);
        }
    }
    REQUIRE(rows.size() == 2);
    CHECK(rows[0]->status == Status::Ok);
    CHECK(rows[0]->detail == "docs.python.org");
    CHECK(rows[1]->status == Status::Warn);
    CHECK(rows[1]->detail ==
          "'https://not-a-host.example/path' is not a host name, so it allows nothing");
    // The entry is one word by the renderer's rule (CLI-M61): bare, since
    // every character of it is one no shell reads specially.
    CHECK(rows[1]->remedy == "apogee config delete-allowed-host https://not-a-host.example/path");
    CHECK(report.passed());  // a warning, never a failure

    // --fix never touches an existing config (M11): the entry stays.
    (void)apply_fixes(inputs);
    std::ifstream in(inputs.config_path, std::ios::binary);
    const std::string after{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
    CHECK(after == kConfig);
}

TEST_CASE("the doctor reports web search: how to add it, where it points, or what is wrong",
          "[commands][check][tools][search]") {
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    const auto search_row = [&inputs] {
        const CheckReport report = run_checks(inputs);
        const auto* row = row_with(report, "search");
        REQUIRE(row != nullptr);
        return *row;
    };

    install.write("config/config.yaml", apogee::harness::config_template());
    load_into(inputs);
    const apogee::commands::CheckRow off = search_row();
    CHECK(off.status == Status::Ok);
    CHECK(off.detail.find("not configured -- no web_search") != std::string::npos);
    CHECK(off.detail.find("provider: searxng, url: http://127.0.0.1:8888") != std::string::npos);

    install.write("config/config.yaml",
                  "tools:\n  search:\n    provider: searxng\n    url: http://127.0.0.1:1\n");
    load_into(inputs);
    const apogee::commands::CheckRow on = search_row();
    CHECK(on.status == Status::Ok);  // configuration only: nothing is listening, and no request
    CHECK(on.detail.find("searxng at http://127.0.0.1:1/, 5 results") != std::string::npos);
    CHECK(on.detail.find("127.0.0.1 is reached without asking") != std::string::npos);

    install.write("config/config.yaml", "tools:\n  search:\n    provider: bing\n");
    load_into(inputs);
    const apogee::commands::CheckRow broken = search_row();
    CHECK(broken.status == Status::Warn);
    CHECK(broken.detail.find("'bing'") != std::string::npos);
    CHECK(broken.detail.find("no web_search") != std::string::npos);
}

TEST_CASE("the doctor's MCP section: PATH lookup, a missing file, a lost execute bit fixed",
          "[commands][check][mcp]") {
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    install.write("mcp/local/server.py", "#!/bin/sh\n");
    const std::filesystem::path script = install.root / "mcp" / "local" / "server.py";
    install.write("config/config.yaml",
                  "mcp_servers:\n"
                  "  onpath:\n    command: sh\n"
                  "  nowhere:\n    command: definitely-not-a-program-apogee\n"
                  "  missing:\n    command: " +
                      (install.root / "mcp" / "gone" / "server.py").string() +
                      "\n"
                      "  local:\n    command: " +
                      script.string() +
                      "\n"
                      "  off:\n    command: /nonexistent\n    enabled: false\n"
                      "  blank:\n    enabled: true\n");
    load_into(inputs);
    const CheckReport report = run_checks(inputs);

    const auto* onpath = row_with(report, "server: onpath");
    REQUIRE(onpath != nullptr);
    CHECK(onpath->status == Status::Ok);
    const auto* nowhere = row_with(report, "server: nowhere");
    REQUIRE(nowhere != nullptr);
    CHECK(nowhere->status == Status::Fail);
    CHECK(nowhere->remedy.find("delete-mcp-server nowhere") != std::string::npos);
    const auto* missing = row_with(report, "server: missing");
    REQUIRE(missing != nullptr);
    CHECK(missing->status == Status::Fail);
    CHECK(missing->remedy.find("delete-mcp-server missing") != std::string::npos);
    const auto* off = row_with(report, "server: off");
    REQUIRE(off != nullptr);
    CHECK(off->status == Status::Ok);  // disabled: never dialled, never checked
    const auto* blank = row_with(report, "server: blank");
    REQUIRE(blank != nullptr);
    CHECK(blank->status == Status::Warn);

    if (!apogee::harness::supports_private_modes()) {
        return;
    }
    // A scaffolded server without its execute bit is a warning --fix repairs.
    std::filesystem::permissions(
        script, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
        std::filesystem::perm_options::replace);
    const CheckReport before = run_checks(inputs);
    const auto* local = row_with(before, "server: local");
    REQUIRE(local != nullptr);
    CHECK(local->status == Status::Warn);
    CHECK(local->remedy.find("--fix") != std::string::npos);
    bool fixed = false;
    for (const std::string& line : apogee::commands::apply_fixes(inputs)) {
        fixed = fixed || line.find("made executable") != std::string::npos;
    }
    CHECK(fixed);
    const CheckReport after = run_checks(inputs);
    CHECK(row_with(after, "server: local")->status == Status::Ok);
    // --fix never touched the config.
    CHECK(apogee::harness::load_config(inputs.config_path).find_mcp_server("nowhere") != nullptr);
}

TEST_CASE("the Agents section: bundled files present or warned, and every entry checked",
          "[commands][check][agents]") {
    const Install install;
    install.seed();
    // Seeding through the one path materialises the bundled files, so they
    // report present; a fresh tree without them warns with --fix as remedy.
    (void)apogee::harness::seed_data_directory(install.root);
    CheckInputs inputs =
        inputs_with_config(install,
                           "backends:\n  mock:\n    type: mock\nmodels:\n  default: mock\n"
                           "agents:\n"
                           "  good:\n    prompts: [prompts/security-review.txt]\n"
                           "    schemas: [schemas/security-review-output.json]\n    model: mock\n"
                           "  lost:\n    prompts: [prompts/nowhere.txt]\n    model: ghost\n"
                           "    collection: missing\n    mcp: [nosuch]\n"
                           "  badschema:\n    prompts: [prompts/security-review.txt]\n"
                           "    schemas: [schemas/broken.json]\n");
    install.write("schemas/broken.json", "{\"type\": 12}");
    const CheckReport report = run_checks(inputs);

    const apogee::commands::CheckRow* bundled =
        row_with(report, "bundled: prompts/release-notes.txt");
    REQUIRE(bundled != nullptr);
    CHECK(bundled->status == Status::Ok);

    const apogee::commands::CheckRow* good = row_with(report, "agent: good");
    REQUIRE(good != nullptr);
    CHECK(good->status == Status::Ok);
    CHECK(good->detail.find("read-only") != std::string::npos);

    int lost_fail = 0;
    int lost_warn = 0;
    for (const apogee::commands::CheckRow& row : report.rows) {
        if (row.name != "agent: lost") {
            continue;
        }
        lost_fail += row.status == Status::Fail ? 1 : 0;
        lost_warn += row.status == Status::Warn ? 1 : 0;
        if (row.detail.find("file missing") != std::string::npos) {
            CHECK(row.remedy.find("apogee agents create lost --force") != std::string::npos);
        }
        if (row.detail.find("model 'ghost'") != std::string::npos) {
            CHECK(row.remedy.find("add-backend ghost") != std::string::npos);
        }
    }
    CHECK(lost_fail == 2);  // the file and the model
    CHECK(lost_warn == 2);  // the collection and the server

    const apogee::commands::CheckRow* bad = row_with(report, "agent: badschema");
    REQUIRE(bad != nullptr);
    CHECK(bad->status == Status::Fail);
    CHECK(bad->detail.find("not a valid draft-07") != std::string::npos);
    CHECK_FALSE(report.passed());

    // A fresh tree: the bundled files are a warning, never a failure, and
    // --fix is the remedy.
    const Install fresh;
    fresh.seed();
    const CheckInputs fresh_inputs =
        inputs_with_config(fresh, "backends:\n  mock:\n    type: mock\n");
    const CheckReport fresh_report = run_checks(fresh_inputs);
    const apogee::commands::CheckRow* missing =
        row_with(fresh_report, "bundled: schemas/merge-request-output.json");
    REQUIRE(missing != nullptr);
    CHECK(missing->status == Status::Warn);
    CHECK(missing->remedy == "apogee check --fix");
    CHECK(fresh_report.passed());
    (void)apply_fixes(fresh_inputs);
    CHECK(std::filesystem::exists(fresh.root / "schemas" / "merge-request-output.json"));
}

TEST_CASE(
    "the doctor's Knowledge section: no records is fine, records are counted, and the "
    "raw archive must be private",
    "[commands][check][knowledge]") {
    const Install install;
    CheckInputs inputs = inputs_with_config(install, "backends:\n  mock:\n    type: mock\n");
    const auto rows_named = [](const apogee::commands::CheckReport& report, std::string_view name) {
        std::vector<apogee::commands::CheckRow> out;
        for (const apogee::commands::CheckRow& row : report.rows) {
            if (row.section == "Knowledge" && row.name == name) {
                out.push_back(row);
            }
        }
        return out;
    };

    // A fresh install: both rows ok, and honest about being empty.
    apogee::commands::CheckReport report = apogee::commands::run_checks(inputs);
    REQUIRE(rows_named(report, "collection: knowledge").size() == 1);
    CHECK(rows_named(report, "collection: knowledge").front().status ==
          apogee::commands::Status::Ok);
    CHECK(rows_named(report, "collection: knowledge").front().detail.find("no records yet") !=
          std::string::npos);
    REQUIRE(rows_named(report, "raw archive").size() == 1);
    CHECK(rows_named(report, "raw archive").front().detail.find("none archived") !=
          std::string::npos);

    // Two records captured: counted, the index verified, the archive private.
    {
        apogee::knowledge::Store store{install.root / "embeddings" / "knowledge.db",
                                       install.root / "knowledge" / "raw"};
        for (const char* id : {"kr-20260913T120000Z-000001", "kr-20260913T120001Z-000001"}) {
            apogee::knowledge::Record record;
            record.id = id;
            record.intent = "why";
            record.status = "shipped";
            record.timestamp = "2026-09-13T12:00:00.000000Z";
            store.put(record, {}, "raw words");
        }
    }
    report = apogee::commands::run_checks(inputs);
    CHECK(rows_named(report, "collection: knowledge").front().detail.find("2 record(s)") !=
          std::string::npos);
    CHECK(rows_named(report, "collection: knowledge").front().detail.find("text index ok") !=
          std::string::npos);
    // The archive row is a mode check: Ok with the count where the platform
    // has POSIX modes, the recorded Skipped -- and no count -- where it has none.
    if (apogee::harness::supports_private_modes()) {
        CHECK(rows_named(report, "raw archive").front().status == apogee::commands::Status::Ok);
        CHECK(rows_named(report, "raw archive").front().detail.find("2 conversation(s)") !=
              std::string::npos);
    } else {
        CHECK(rows_named(report, "raw archive").front().status ==
              apogee::commands::Status::Skipped);
    }

    // The collection the config names is the one inspected.
    CheckInputs renamed = inputs_with_config(
        install, "backends:\n  mock:\n    type: mock\nknowledge:\n  db: decisions\n");
    report = apogee::commands::run_checks(renamed);
    CHECK(rows_named(report, "collection: decisions").size() == 1);
    CHECK(rows_named(report, "collection: knowledge").empty());

#if !defined(_WIN32)
    // A world-readable archive fails, and --fix tightens it.
    std::error_code code;
    std::filesystem::permissions(install.root / "knowledge" / "raw",
                                 std::filesystem::perms::owner_all |
                                     std::filesystem::perms::others_read |
                                     std::filesystem::perms::others_exec,
                                 std::filesystem::perm_options::replace, code);
    report = apogee::commands::run_checks(inputs);
    CHECK(rows_named(report, "raw archive").front().status == apogee::commands::Status::Fail);
    CHECK(rows_named(report, "raw archive").front().remedy.find("chmod 700") != std::string::npos);
    const std::vector<std::string> done = apogee::commands::apply_fixes(inputs);
    bool tightened = false;
    for (const std::string& line : done) {
        tightened = tightened || line.find("knowledge/raw") != std::string::npos;
    }
    CHECK(tightened);
    report = apogee::commands::run_checks(inputs);
    CHECK(rows_named(report, "raw archive").front().status == apogee::commands::Status::Ok);
#endif
}

TEST_CASE(
    "the doctor's Graph section validates every graphs: entry and reports whether it "
    "is built",
    "[commands][check][graphs]") {
    const Install install;
    const std::string backends = "backends:\n  mock:\n    type: mock\n";
    // The collision ban is a failure: resolution is graphs-first.
    const CheckReport collides = run_checks(inputs_with_config(
        install, backends + "embeddings:\n  notes:\n    chunk_size: 512\ngraphs:\n  notes:\n"
                            "    collections: [notes]\n"));
    REQUIRE(row_with(collides, "named graph: notes") != nullptr);
    CHECK(row_with(collides, "named graph: notes")->status == Status::Fail);
    CHECK(row_with(collides, "named graph: notes")->detail.find("collides") != std::string::npos);

    // No members, an unconfigured extractor, a member that does not exist.
    const CheckReport bad = run_checks(inputs_with_config(
        install, backends + "graphs:\n  empty:\n    collections: []\n  ghost:\n"
                            "    collections: [notes]\n    extract_backend: ghost\n  orphan:\n"
                            "    collections: [nowhere]\n"));
    CHECK(row_with(bad, "named graph: empty")->status == Status::Fail);
    CHECK(row_with(bad, "named graph: ghost")->status == Status::Fail);
    CHECK(row_with(bad, "named graph: ghost")->detail.find("ghost") != std::string::npos);
    CHECK(row_with(bad, "named graph: orphan")->status == Status::Fail);
    CHECK(row_with(bad, "named graph: orphan")->remedy.find("apogee embed ingest nowhere") !=
          std::string::npos);

    // A healthy entry over a registered member and one on disk: not yet
    // built, with the build as the remedy; then built.
    {
        apogee::embedstore::Store store{install.root / "embeddings" / "tickets.db"};
        store.replace_source("a.md", {"alpha"});
    }
    const std::string healthy = backends +
                                "embeddings:\n  notes:\n    chunk_size: 512\ngraphs:\n  work:\n"
                                "    collections: [notes, tickets]\n    hops: 2\n";
    const CheckReport unbuilt = run_checks(inputs_with_config(install, healthy));
    REQUIRE(row_with(unbuilt, "named graph: work") != nullptr);
    CHECK(row_with(unbuilt, "named graph: work")->status == Status::Ok);
    CHECK(row_with(unbuilt, "named graph: work")->detail.find("not yet built") !=
          std::string::npos);
    CHECK(row_with(unbuilt, "named graph: work")->detail.find("hops 2") != std::string::npos);
    CHECK(row_with(unbuilt, "named graph: work")->remedy == "apogee graph build work");
    {
        apogee::embedstore::Store graph{install.root / "embeddings" / "graphs" / "work.db"};
    }
    const CheckReport built = run_checks(inputs_with_config(install, healthy));
    CHECK(row_with(built, "named graph: work")->status == Status::Ok);
    CHECK(row_with(built, "named graph: work")->detail.find("; built") != std::string::npos);
    CHECK(row_with(built, "named graph: work")->remedy.empty());
}

TEST_CASE("the doctor's Graph section checks a code graph's trees and languages",
          "[commands][check][graphs][code]") {
    const Install install;
    const std::filesystem::path tree = install.root / "repo" / "app";
    std::filesystem::create_directories(tree);
    const std::string tree_text = tree.generic_string();
    const CheckReport healthy = run_checks(
        inputs_with_config(install, "graphs:\n  code:\n    sources: [\"" + tree_text + "\"]\n"));
    REQUIRE(row_with(healthy, "named graph: code") != nullptr);
    CHECK(row_with(healthy, "named graph: code")->status == Status::Ok);
    CHECK(row_with(healthy, "named graph: code")
              ->detail.find("source trees [app] (parsed, no model)") != std::string::npos);
    // No extractor is asked about: a code graph needs none.
    CHECK(row_with(healthy, "named graph: code")->detail.find("extractor") == std::string::npos);

    const CheckReport missing = run_checks(inputs_with_config(
        install, "graphs:\n  code:\n    sources: [\"" + tree_text + "/gone\"]\n"));
    CHECK(row_with(missing, "named graph: code")->status == Status::Fail);
    CHECK(row_with(missing, "named graph: code")->detail.find("is not a directory") !=
          std::string::npos);
    const CheckReport unknown =
        run_checks(inputs_with_config(install, "graphs:\n  code:\n    sources: [\"" + tree_text +
                                                   "\"]\n    languages: [cobol]\n"));
    CHECK(row_with(unknown, "named graph: code")->status == Status::Fail);
    CHECK(row_with(unknown, "named graph: code")->remedy.find("cpp, python") != std::string::npos);
}

TEST_CASE(
    "the training rows: the environment a skip with its command (M11 -- set up on request, "
    "like the MLX rows), seeded kits and the script ok, an edited script kept, a broken kit "
    "a failure, a missing hf_dir a warning",
    "[commands][check][training]") {
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);

    CheckReport report = run_checks(inputs);
    const apogee::commands::CheckRow* env = row_with(report, "python env");
    REQUIRE(env != nullptr);
    CHECK(env->status == Status::Skipped);
    CHECK(env->detail.find("only 'datasets prepare'") != std::string::npos);
    CHECK(env->remedy == "apogee train setup");
    const apogee::commands::CheckRow* missing = row_with(report, "script: prepare_dataset.py");
    REQUIRE(missing != nullptr);
    CHECK(missing->status == Status::Warn);
    CHECK(missing->remedy == "apogee check --fix");
    CHECK(report.passed());

    // Seeded: the kits and the script are Apogee's.
    REQUIRE(apogee::harness::seed_data_directory(install.root).ok());
    report = run_checks(inputs);
    const apogee::commands::CheckRow* script = row_with(report, "script: prepare_dataset.py");
    REQUIRE(script != nullptr);
    CHECK(script->status == Status::Ok);
    const apogee::commands::CheckRow* kit = row_with(report, "kit: reasoning");
    REQUIRE(kit != nullptr);
    CHECK(kit->status == Status::Ok);
    CHECK(kit->detail.find("24 eval item(s)") != std::string::npos);

    // The environment exists: an Ok row naming its sets. The interpreter goes
    // where the platform's venv layout puts it (bin/python, or Scripts/
    // python.exe on Windows) -- the env's own answer, not a spelled path.
    write_fake_interpreter(install);
    install.write("training/venv/apogee.json",
                  R"({"base_python": "/usr/bin/python3", "created_at": "x", "sets": ["prepare"]})");
    report = run_checks(inputs);
    env = row_with(report, "python env");
    REQUIRE(env != nullptr);
    CHECK(env->status == Status::Ok);
    CHECK(env->detail.find("sets: prepare") != std::string::npos);

    // An edited script is kept and shown; a broken kit is a failure by name.
    install.write("training/scripts/prepare_dataset.py", "print('mine')\n");
    install.write("training/kits/broken.yaml", "synth: [oops\n");
    report = run_checks(inputs);
    script = row_with(report, "script: prepare_dataset.py");
    REQUIRE(script != nullptr);
    CHECK(script->status == Status::Warn);
    CHECK(script->detail.find("your edit is kept") != std::string::npos);
    const apogee::commands::CheckRow* broken = row_with(report, "kit: broken");
    REQUIRE(broken != nullptr);
    CHECK(broken->status == Status::Fail);
    CHECK_FALSE(report.passed());

    // paths.hf_dir naming a directory that is not there.
    install.write("config/config.yaml", "paths:\n  hf_dir: " + (install.root / "nowhere").string() +
                                            "\nbackends:\n  local:\n    type: mock\n");
    load_into(inputs);
    report = run_checks(inputs);
    const apogee::commands::CheckRow* hf = row_with(report, "paths.hf_dir");
    REQUIRE(hf != nullptr);
    CHECK(hf->status == Status::Warn);
}

TEST_CASE(
    "the run item's rows: the converter tree, the trainer and the convert set once the "
    "environment exists, and every ledger's consistency",
    "[commands][check][training]") {
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);

    CheckReport report = run_checks(inputs);
    const apogee::commands::CheckRow* converter = row_with(report, "converter");
    REQUIRE(converter != nullptr);
    CHECK(converter->status == Status::Warn);
    CHECK(converter->remedy == "apogee check --fix");
    // No environment: the trainer and convert-set rows have nothing to say.
    CHECK(row_with(report, "trainer") == nullptr);
    CHECK(row_with(report, "convert set") == nullptr);

    REQUIRE(apogee::harness::seed_data_directory(install.root).ok());
    report = run_checks(inputs);
    converter = row_with(report, "converter");
    REQUIRE(converter != nullptr);
    CHECK(converter->status == Status::Ok);
    CHECK(converter->detail.find("matches the vendored copy") != std::string::npos);
    // A missing file is no edit, but it is not fine either: without its
    // `gguf` package the script quietly imports an older one from PyPI.
    std::filesystem::remove(install.root / "training/scripts/convert/gguf-py/gguf/__init__.py");
    report = run_checks(inputs);
    converter = row_with(report, "converter");
    CHECK(converter->status == Status::Warn);
    CHECK(converter->detail.find("1 of the vendored converter's") != std::string::npos);
    CHECK(converter->remedy == "apogee check --fix");
    REQUIRE(apogee::harness::seed_data_directory(install.root).ok());
    report = run_checks(inputs);
    CHECK(row_with(report, "converter")->status == Status::Ok);
    install.write("training/scripts/convert/conversion/llama.py", "# mine\n");
    report = run_checks(inputs);
    CHECK(row_with(report, "converter")->status == Status::Warn);
    CHECK(row_with(report, "converter")->detail.find("differs") != std::string::npos);

    // The environment with the mlx set only: the trainer row depends on
    // this host's shape, the convert set is missing.
    write_fake_interpreter(install);
    install.write("training/venv/apogee.json",
                  R"({"base_python": "/usr/bin/python3", "created_at": "x", "sets": ["mlx"]})");
    install.write("config/config.yaml",
                  "training:\n  trainer: mlx\nbackends:\n  local:\n    type: mock\n");
    load_into(inputs);
    report = run_checks(inputs);
    const apogee::commands::CheckRow* trainer = row_with(report, "trainer");
    REQUIRE(trainer != nullptr);
    CHECK(trainer->status == Status::Ok);
    CHECK(trainer->detail.find("mlx") != std::string::npos);
    const apogee::commands::CheckRow* convert = row_with(report, "convert set");
    REQUIRE(convert != nullptr);
    CHECK(convert->status == Status::Warn);
    CHECK(convert->remedy == "apogee train setup --with convert");
    install.write("config/config.yaml",
                  "training:\n  trainer: peft\nbackends:\n  local:\n    type: mock\n");
    load_into(inputs);
    report = run_checks(inputs);
    trainer = row_with(report, "trainer");
    REQUIRE(trainer != nullptr);
    CHECK(trainer->status == Status::Warn);
    CHECK(trainer->remedy == "apogee train setup --trainer peft");
    install.write(
        "training/venv/apogee.json",
        R"({"base_python": "/usr/bin/python3", "created_at": "x", "sets": ["peft", "convert"]})");
    report = run_checks(inputs);
    CHECK(row_with(report, "trainer")->status == Status::Ok);
    CHECK(row_with(report, "convert set")->status == Status::Ok);

    // Ledgers: consistent, a drifted model_path, a missing GGUF, an
    // unconfigured backend, an active version the ledger does not hold.
    const std::filesystem::path gguf = install.root / "training" / "versions" / "tuned" / "v2.gguf";
    install.write("training/versions/tuned/v2.gguf", "GGUF");
    // Built as JSON, not by concatenation: a Windows path's backslashes are
    // not valid JSON escapes, and the ledger must be readable on every host.
    auto ledger = [&](int active, const std::string& path) {
        const nlohmann::json doc = {
            {"backend_name", "tuned"},
            {"active_version", active},
            {"versions",
             nlohmann::json::array(
                 {{{"version", 1},
                   {"run_id", "r1"},
                   {"gguf_path", (install.root / "gone.gguf").string()},
                   {"promoted_at", "t"}},
                  {{"version", 2}, {"run_id", "r2"}, {"gguf_path", path}, {"promoted_at", "t"}}})}};
        install.write("training/versions/tuned.json", doc.dump() + "\n");
    };
    ledger(2, gguf.string());
    install.write(
        "config/config.yaml",
        "backends:\n  tuned:\n    type: llamacpp\n    model_path: " + gguf.string() + "\n");
    load_into(inputs);
    report = run_checks(inputs);
    const apogee::commands::CheckRow* versions = row_with(report, "versions: tuned");
    REQUIRE(versions != nullptr);
    CHECK(versions->status == Status::Ok);
    CHECK(versions->detail.find("active v2 of 2") != std::string::npos);

    install.write("config/config.yaml",
                  "backends:\n  tuned:\n    type: llamacpp\n    model_path: /elsewhere.gguf\n");
    load_into(inputs);
    report = run_checks(inputs);
    versions = row_with(report, "versions: tuned");
    REQUIRE(versions != nullptr);
    CHECK(versions->status == Status::Warn);
    CHECK(versions->detail.find("/elsewhere.gguf") != std::string::npos);
    CHECK(versions->detail.find(gguf.string()) != std::string::npos);

    ledger(1, gguf.string());
    report = run_checks(inputs);
    CHECK(row_with(report, "versions: tuned")->status == Status::Warn);
    CHECK(row_with(report, "versions: tuned")->detail.find("not there") != std::string::npos);

    ledger(2, gguf.string());
    install.write("config/config.yaml", "backends:\n  local:\n    type: mock\n");
    load_into(inputs);
    report = run_checks(inputs);
    CHECK(row_with(report, "versions: tuned")->status == Status::Warn);
    CHECK(row_with(report, "versions: tuned")->detail.find("no backend") != std::string::npos);
    CHECK(row_with(report, "versions: tuned")->remedy.find("config add-backend tuned") !=
          std::string::npos);

    ledger(7, gguf.string());
    report = run_checks(inputs);
    CHECK(row_with(report, "versions: tuned")->status == Status::Warn);
    CHECK(row_with(report, "versions: tuned")->detail.find("does not hold") != std::string::npos);
    CHECK(report.passed());  // warnings only: the install is not broken

    // An adapter version (53b): its adapter there and on the entry's
    // adapters -- the entry's model_path is its base, never the version.
    std::filesystem::remove(install.root / "training" / "versions" / "tuned.json");
    const std::filesystem::path lora =
        install.root / "training" / "versions" / "based" / "v1.lora.gguf";
    install.write("training/versions/based/v1.lora.gguf", "GGUF lora");
    const nlohmann::json adapters = {
        {"backend_name", "based"},
        {"active_version", 1},
        {"versions", nlohmann::json::array({{{"version", 1},
                                             {"run_id", "r1"},
                                             {"adapter_path", lora.string()},
                                             {"base_sha256", std::string(64, 'a')},
                                             {"promoted_at", "t"}}})}};
    install.write("training/versions/based.json", adapters.dump() + "\n");
    const std::string entry =
        "backends:\n  based:\n    type: llamacpp\n    model_path: /base.gguf\n";
    const auto based = [&](const std::string& config) {
        install.write("config/config.yaml", config);
        load_into(inputs);
        return run_checks(inputs);
    };
    report = based(apogee::harness::set_backend_adapters(
        entry, "based",
        {apogee::harness::AdapterConfig{.path = lora.string(),
                                        .base_sha256 = std::string(64, 'a')}}));
    versions = row_with(report, "versions: based");
    REQUIRE(versions != nullptr);
    CHECK(versions->status == Status::Ok);
    CHECK(versions->detail.find("active v1 of 1, and the backend applies it") != std::string::npos);
    report = based(entry);
    versions = row_with(report, "versions: based");
    REQUIRE(versions != nullptr);
    CHECK(versions->status == Status::Warn);
    CHECK(versions->detail.find("the backend's adapters do not name it") != std::string::npos);
    std::filesystem::remove(lora);
    report = run_checks(inputs);
    CHECK(row_with(report, "versions: based")->detail.find("names an adapter that is not there") !=
          std::string::npos);
}

TEST_CASE(
    "the pipelines item's rows: every named pipeline's student and datasets, the cycle's "
    "configuration, and a halted history with resume as the remedy",
    "[commands][check][training][cycle]") {
    Install install;
    install.seed();
    install.write("models/tiny/safetensors/aaaaaaaaaaaa/config.json", "{}");
    install.write("models/tiny/safetensors/aaaaaaaaaaaa/model.safetensors", "w");
    install.write("training/datasets/present.jsonl", "{}\n");
    CheckInputs inputs = inputs_for(install);

    // A pipeline whose student and datasets exist; one whose do not.
    install.write(
        "config/config.yaml",
        "backends:\n  local:\n    type: mock\n"
        "training:\n  pipelines:\n"
        "    good:\n      student: tiny\n      stages:\n"
        "        - name: a\n          dataset: present\n          eval_suite: reasoning\n"
        "    bad:\n      student: nope\n      stages:\n"
        "        - name: a\n          dataset: missing\n          eval_suite: reasoning\n");
    load_into(inputs);
    CheckReport report = run_checks(inputs);
    const apogee::commands::CheckRow* good = row_with(report, "pipeline: good");
    REQUIRE(good != nullptr);
    CHECK(good->status == Status::Ok);
    CHECK(good->detail.find("1 stage(s) over tiny") != std::string::npos);
    const apogee::commands::CheckRow* bad = row_with(report, "pipeline: bad");
    REQUIRE(bad != nullptr);
    CHECK(bad->status == Status::Warn);
    CHECK(bad->detail.find("student 'nope'") != std::string::npos);
    CHECK(bad->detail.find("dataset 'missing'") != std::string::npos);
    CHECK(bad->remedy.find("--safetensors") != std::string::npos);
    CHECK(row_with(report, "cycle") == nullptr);
    CHECK(report.passed());

    // CLI-M55: the row asks the run's own lookup (`resolve_dataset`), so a
    // stage that climbs out of the folder is never found there, even with a
    // file at the end of the climb, and one written with its `.jsonl` is.
    install.write("outside.jsonl", "{}\n");
    install.write(
        "config/config.yaml",
        "backends:\n  local:\n    type: mock\n"
        "training:\n  pipelines:\n"
        "    climb:\n      student: tiny\n      stages:\n"
        "        - name: a\n          dataset: ../../outside\n          eval_suite: reasoning\n"
        "    written:\n      student: tiny\n      stages:\n"
        "        - name: a\n          dataset: present.jsonl\n          eval_suite: reasoning\n");
    load_into(inputs);
    report = run_checks(inputs);
    const apogee::commands::CheckRow* climb = row_with(report, "pipeline: climb");
    REQUIRE(climb != nullptr);
    CHECK(climb->status == Status::Warn);
    CHECK(climb->detail.find("dataset '../../outside'") != std::string::npos);
    const apogee::commands::CheckRow* written = row_with(report, "pipeline: written");
    REQUIRE(written != nullptr);
    CHECK(written->status == Status::Ok);

    // The cycle: incomplete, an unknown pipeline, a non-llamacpp backend, ok.
    auto cycle = [&](const std::string& block) {
        install.write("config/config.yaml",
                      "backends:\n  local:\n    type: mock\n"
                      "training:\n  pipelines:\n    good:\n      student: tiny\n      stages:\n"
                      "        - name: a\n          dataset: present\n          eval_suite: "
                      "reasoning\n  cycle:\n" +
                          block);
        load_into(inputs);
        report = run_checks(inputs);
        const apogee::commands::CheckRow* row = row_with(report, "cycle");
        REQUIRE(row != nullptr);
        return row;
    };
    const apogee::commands::CheckRow* row = cycle("    pipeline: good\n");
    CHECK(row->status == Status::Fail);
    CHECK(row->detail.find("all three") != std::string::npos);
    CHECK_FALSE(report.passed());
    row = cycle(
        "    pipeline: nowhere\n    backend: nightly\n    sources:\n      - type: "
        "directory\n");
    CHECK(row->status == Status::Fail);
    CHECK(row->detail.find("pipeline 'nowhere'") != std::string::npos);
    row = cycle("    pipeline: good\n    backend: local\n    sources:\n      - type: directory\n");
    CHECK(row->status == Status::Fail);
    CHECK(row->detail.find("mock backend") != std::string::npos);
    row = cycle(
        "    pipeline: good\n    backend: nightly\n    circuit_breaker_k: 2\n    "
        "sources:\n      - type: directory\n      - type: sessions\n        log_consent: "
        "true\n");
    CHECK(row->status == Status::Ok);
    CHECK(row->detail.find("pipeline 'good' -> nightly") != std::string::npos);
    CHECK(row->detail.find("created by the first passing cycle") != std::string::npos);
    CHECK(row->detail.find("directory+sessions") != std::string::npos);
    CHECK(row->detail.find("circuit_breaker_k 2") != std::string::npos);
    CHECK(report.passed());
    CHECK(row_with(report, "cycle history") == nullptr);

    // The history: halted warns with resume as the remedy; idle reports.
    install.write("training/cycle/history.json",
                  "{\"backend\": \"nightly\", \"halted\": true, \"halt_reason\": \"circuit "
                  "breaker\", \"consecutive_fails\": 2, \"total_runs\": 3, \"runs\": []}\n");
    report = run_checks(inputs);
    const apogee::commands::CheckRow* history = row_with(report, "cycle history");
    REQUIRE(history != nullptr);
    CHECK(history->status == Status::Warn);
    CHECK(history->detail.find("HALTED") != std::string::npos);
    CHECK(history->detail.find("circuit breaker") != std::string::npos);
    CHECK(history->remedy == "apogee train cycle resume");
    CHECK(report.passed());
    install.write("training/cycle/history.json",
                  "{\"backend\": \"nightly\", \"halted\": false, \"anchor_version\": 2, "
                  "\"consecutive_fails\": 0, \"total_runs\": 5, \"runs\": []}\n");
    // A live pass's lock -- this process's id -- keeps the row ok.
    install.write("training/cycle/cycle.lock",
                  std::to_string(apogee::platform::current_process_id()) + "\n");
    report = run_checks(inputs);
    history = row_with(report, "cycle history");
    REQUIRE(history != nullptr);
    CHECK(history->status == Status::Ok);
    CHECK(history->detail.find("5 run(s)") != std::string::npos);
    CHECK(history->detail.find("anchor v2") != std::string::npos);
    CHECK(history->detail.find("running now") != std::string::npos);
    CHECK(row_with(report, "cycle lock") == nullptr);
    // A dead pass's lock (57g): never "running now", but a warning of its
    // own naming the file and the way out.
    install.write("training/cycle/cycle.lock", "999999999\n");
    report = run_checks(inputs);
    history = row_with(report, "cycle history");
    REQUIRE(history != nullptr);
    CHECK(history->status == Status::Ok);
    CHECK(history->detail.find("running now") == std::string::npos);
    const apogee::commands::CheckRow* stale = row_with(report, "cycle lock");
    REQUIRE(stale != nullptr);
    CHECK(stale->status == Status::Warn);
    CHECK(stale->detail.find("left by process 999999999, which is not running") !=
          std::string::npos);
    CHECK(stale->remedy.starts_with("remove "));
    CHECK(stale->remedy.find("cycle.lock") != std::string::npos);
    CHECK(stale->remedy.ends_with(" to run again"));
    CHECK(report.passed());
    install.write("training/cycle/history.json", "{");
    report = run_checks(inputs);
    CHECK(row_with(report, "cycle history")->status == Status::Warn);
    CHECK(row_with(report, "cycle history")->detail.find("unreadable") != std::string::npos);
}

TEST_CASE("models in the flat layout are a warning naming the migration, never a fix",
          "[commands][check][models]") {
    // check reports the contract and never edits config; moving a model means
    // repointing the model_path that names it, so the remedy is a command.
    Install install;
    install.seed();
    install.write("models/old.gguf", apogee::testing::minimal_gguf("llama"));
    install.write("models/org--repo/config.json", "{}");
    install.write("models/org--repo/model.safetensors", "w");
    CheckInputs inputs = inputs_for(install);
    const CheckReport report = run_checks(inputs);
    const apogee::commands::CheckRow* legacy = row_with(report, "old layout");
    REQUIRE(legacy != nullptr);
    CHECK(legacy->status == Status::Warn);
    CHECK(legacy->detail.find("2 model(s)") != std::string::npos);
    CHECK(legacy->remedy == "apogee models migrate");
    // And --fix leaves them exactly where they were.
    CHECK(std::filesystem::exists(install.root / "models" / "old.gguf"));
}

TEST_CASE("recall's summaries are counted, and an index others can read fails",
          "[commands][check][recall]") {
    Install install;
    install.seed();
    {
        const CheckReport report = run_checks(inputs_for(install));
        const apogee::commands::CheckRow* row = row_with(report, "recall");
        REQUIRE(row != nullptr);
        CHECK(row->detail.find("nothing summarised yet") != std::string::npos);
    }
    const std::filesystem::path index = install.root / "memory" / "chats.db";
    std::string note;
    REQUIRE(apogee::agentloop::RecallIndex{index, std::nullopt}.put(
        {.chat_id = "c", .summary = "Uses Postgres 16."}, {}, note));
    {
        const CheckReport report = run_checks(inputs_for(install));
        const apogee::commands::CheckRow* row = row_with(report, "recall");
        REQUIRE(row != nullptr);
        // Skipped, never passed, where there are no POSIX modes to check.
        CHECK(row->status ==
              (apogee::harness::supports_private_modes() ? Status::Ok : Status::Skipped));
        CHECK(row->detail.find("1 chat(s) summarised") != std::string::npos);
    }
    if (!apogee::harness::supports_private_modes()) {
        return;
    }
    std::filesystem::permissions(index, std::filesystem::perms::others_read,
                                 std::filesystem::perm_options::add);
    const CheckReport report = run_checks(inputs_for(install));
    const apogee::commands::CheckRow* row = row_with(report, "recall");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Fail);
    CHECK(row->remedy.find("chmod 600") != std::string::npos);
}

TEST_CASE("the prompt cache's saved states are reported against their cap",
          "[commands][check][models][prompt-cache]") {
    // 26j: what `cache/prompt/` takes, said where the models are.
    Install install;
    install.seed();
    install.write("models/m/gguf/111111111111/m.gguf", apogee::testing::minimal_gguf("qwen3"));
    {
        const CheckReport report = run_checks(inputs_for(install));
        CHECK(row_with(report, "prompt cache") == nullptr);
    }
    install.write("cache/prompt/models/abc/prefix-q8_0-4096-x.state", std::string(1024, 's'));
    install.write("cache/prompt/chats/chat.state", std::string(1024, 's'));
    install.write("cache/prompt/chats/chat.json", "{}");
    const CheckReport report = run_checks(inputs_for(install));
    const apogee::commands::CheckRow* cached = row_with(report, "prompt cache");
    REQUIRE(cached != nullptr);
    CHECK(cached->status == Status::Ok);
    CHECK(cached->detail.find("2 saved state(s)") != std::string::npos);
    CHECK(cached->detail.find("2 KiB of 4.0 GiB") != std::string::npos);
}

TEST_CASE("staging an interrupted run left is reported and removed; a live run's is not",
          "[commands][check][models]") {
    // Two 52 GB copies of one model sat in the store after a Ctrl-C during a
    // convert's hash (2026-09-23), and nothing said so.
    Install install;
    install.seed();
    install.write("models/m/gguf/111111111111/m.gguf", apogee::testing::minimal_gguf("qwen3"));
    install.write("models/m/gguf/.incoming-aaaaaaaaaaaa/m.gguf", std::string(2048, 'x'));
    install.write("models/m/gguf/.incoming-aaaaaaaaaaaa.owner", "999999999\n");
    install.write("models/m/gguf/.incoming-bbbbbbbbbbbb/m.gguf", std::string(2048, 'y'));
    install.write("models/m/gguf/.incoming-bbbbbbbbbbbb.owner",
                  std::to_string(apogee::platform::current_process_id()) + "\n");
    CheckInputs inputs = inputs_for(install);

    const CheckReport report = run_checks(inputs);
    const apogee::commands::CheckRow* leftovers = row_with(report, "leftovers");
    REQUIRE(leftovers != nullptr);
    CHECK(leftovers->status == Status::Warn);
    CHECK(leftovers->detail.find("1 staging folder(s)") != std::string::npos);
    CHECK(leftovers->remedy == "apogee check --fix");

    const std::vector<std::string> fixed = apogee::commands::apply_fixes(inputs);
    const bool said = std::ranges::any_of(fixed, [](const std::string& line) {
        return line.find(".incoming-aaaaaaaaaaaa") != std::string::npos &&
               line.find("interrupted run") != std::string::npos;
    });
    CHECK(said);
    CHECK_FALSE(std::filesystem::exists(install.root / "models/m/gguf/.incoming-aaaaaaaaaaaa"));
    CHECK_FALSE(
        std::filesystem::exists(install.root / "models/m/gguf/.incoming-aaaaaaaaaaaa.owner"));
    // The live one, and the stored model, untouched.
    CHECK(std::filesystem::exists(install.root / "models/m/gguf/.incoming-bbbbbbbbbbbb/m.gguf"));
    CHECK(std::filesystem::exists(install.root / "models/m/gguf/111111111111/m.gguf"));
    const CheckReport after = run_checks(inputs);
    CHECK(row_with(after, "leftovers") == nullptr);
}

TEST_CASE("a download's partial tree and a bare owner marker are leftovers --fix frees, said",
          "[commands][check][models][APG-27]") {
    // 29 GB of partial shards in two `<id>.staging` trees, and owner markers
    // whose folders were gone, sat in the store with no row saying so
    // (2026-12-09).
    Install install;
    install.seed();
    install.write("models/g--big/safetensors/742682a1a41d.staging/m.safetensors.partial",
                  std::string(4096, 'p'));
    install.write("models/g--big/safetensors/742682a1a41d.owner", "999999999\n");
    install.write("models/g--small/safetensors/.incoming-22a907d2309b.owner", "999999999\n");
    // A live pull's claim, its tree not yet made: never touched.
    install.write("models/g--small/safetensors/.incoming-8624cece4116.owner",
                  std::to_string(apogee::platform::current_process_id()) + "\n");
    CheckInputs inputs = inputs_for(install);

    const CheckReport report = run_checks(inputs);
    const apogee::commands::CheckRow* leftovers = row_with(report, "leftovers");
    REQUIRE(leftovers != nullptr);
    CHECK(leftovers->status == Status::Warn);
    INFO(leftovers->detail);
    CHECK(leftovers->detail.find("1 staging folder(s) and 1 owner marker(s)") != std::string::npos);
    CHECK(leftovers->detail.find("4 KiB") != std::string::npos);
    CHECK(leftovers->detail.find("nothing resumes them") != std::string::npos);
    CHECK(leftovers->remedy == "apogee check --fix");

    const std::vector<std::string> fixed = apogee::commands::apply_fixes(inputs);
    const auto said = [&fixed](std::string_view what) {
        return std::ranges::any_of(fixed, [what](const std::string& line) {
            return line.find(what) != std::string::npos;
        });
    };
    CHECK(said("742682a1a41d.staging (4 KiB, left by an interrupted run)"));
    CHECK(said(".incoming-22a907d2309b.owner (an owner marker, left by an interrupted run)"));
    CHECK(said("freed 4 KiB in the model store (2 leftovers)"));
    const std::filesystem::path big = install.root / "models/g--big/safetensors";
    CHECK_FALSE(std::filesystem::exists(big / "742682a1a41d.staging"));
    CHECK_FALSE(std::filesystem::exists(big / "742682a1a41d.owner"));
    const std::filesystem::path small = install.root / "models/g--small/safetensors";
    CHECK_FALSE(std::filesystem::exists(small / ".incoming-22a907d2309b.owner"));
    CHECK(std::filesystem::exists(small / ".incoming-8624cece4116.owner"));
    const CheckReport after = run_checks(inputs);
    CHECK(row_with(after, "leftovers") == nullptr);
}

TEST_CASE("stored models are checked by the handle the other verbs take",
          "[commands][check][models]") {
    Install install;
    install.seed();
    install.write("models/m/gguf/111111111111/m.gguf", apogee::testing::minimal_gguf("qwen3"));
    install.write("models/m/gguf/222222222222/broken.gguf", "GGUF");
    install.write("models/m/safetensors/aaaaaaaaaaaa/config.json",
                  R"({"file": "config.json", "file_digest": "ab", "source_url": "https://x",
                      "verification": {}})");
    install.write("models/m/safetensors/aaaaaaaaaaaa/model.safetensors", "w");
    CheckInputs inputs = inputs_for(install);
    const CheckReport report = run_checks(inputs);

    const apogee::commands::CheckRow* good = row_with(report, "m/gguf/111111111111");
    REQUIRE(good != nullptr);
    CHECK(good->status == Status::Ok);
    CHECK(good->detail.find("qwen3") != std::string::npos);
    const apogee::commands::CheckRow* broken = row_with(report, "m/gguf/222222222222");
    REQUIRE(broken != nullptr);
    CHECK(broken->status == Status::Fail);
    CHECK(broken->remedy == "apogee models repair m/gguf/222222222222");
    const apogee::commands::CheckRow* damaged = row_with(report, "m/safetensors/aaaaaaaaaaaa");
    REQUIRE(damaged != nullptr);
    CHECK(damaged->status == Status::Warn);
    CHECK(damaged->remedy == "apogee models repair m/safetensors/aaaaaaaaaaaa");
}

TEST_CASE("the doctor's Attachments section: converters, and the chats' indexes",
          "[check][attachments]") {
    const Install install;
    install.seed();
    {
        const CheckReport report = run_checks(inputs_for(install));
        const auto* pdf = row_with(report, "pdftotext");
        REQUIRE(pdf != nullptr);
        CHECK(pdf->section == "Attachments");
        CHECK(pdf->status == Status::Ok);  // optional either way: never a fault
        const auto* git = row_with(report, "git");
        REQUIRE(git != nullptr);
        CHECK(git->section == "Attachments");
        const auto* indexes = row_with(report, "chat indexes");
        REQUIRE(indexes != nullptr);
        CHECK(indexes->detail == "none yet -- '/attach' in a chat creates its index");
        // The folder is a layout row, private like the sessions.
        CHECK(row_with(report, "attachments/") != nullptr);
        const auto entry = std::ranges::find(apogee::harness::data_directories(), "attachments",
                                             &apogee::harness::LayoutEntry::relative_path);
        REQUIRE(entry != apogee::harness::data_directories().end());
        CHECK(entry->private_mode);
        CHECK(entry->user_data);
    }
    install.write("attachments/chat-1.db", std::string(2048, 'x'));
    install.write("attachments/chat-1.db-wal", "w");
    const CheckReport report = run_checks(inputs_for(install));
    const auto* indexes = row_with(report, "chat indexes");
    REQUIRE(indexes != nullptr);
    CHECK(indexes->detail == "1 chat index(es), 1 MB -- each deleted with its chat");
}

TEST_CASE("the doctor says which models read images, audio and video, and whether ffmpeg is there",
          "[check][attachments][media]") {
    const Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    inputs.config_missing = false;
    inputs.config = apogee::harness::parse_config(
        "models:\n  default: local\n  default_vision: cloud\n"
        "backends:\n  local:\n    type: llamacpp\n    model_path: /models/m.gguf\n"
        "  cloud:\n    type: anthropic\n    model: claude-x\n",
        "<test>");
    const apogee::testing::TempDir empty{"check-path-" + std::to_string(std::random_device{}())};
    const apogee::testing::EnvGuard path{"PATH", empty.path().string()};
    const CheckReport report = run_checks(inputs);

    const auto* ffmpeg = row_with(report, "ffmpeg");
    REQUIRE(ffmpeg != nullptr);
    CHECK(ffmpeg->section == "Attachments");
    CHECK(ffmpeg->status == Status::Ok);  // optional: never a fault
    CHECK(ffmpeg->detail.find("not installed -- attached audio and video are refused") !=
          std::string::npos);

    // The local chat model has no projector: the cloud vision role describes.
    const auto* images = row_with(report, "images");
    REQUIRE(images != nullptr);
    CHECK(images->detail == "described by cloud");
    const auto* audio = row_with(report, "audio");
    REQUIRE(audio != nullptr);
    CHECK(
        audio->detail.starts_with("nothing here hears it -- set a transcription model with "
                                  "'apogee config set-default-transcription'"));
    CHECK(audio->detail.ends_with(" -- but ffmpeg is not installed"));
    const auto* video = row_with(report, "video");
    REQUIRE(video != nullptr);
    CHECK(video->detail.starts_with("a timeline of its frames by cloud, its sound untranscribed"));
}

TEST_CASE("a chat model that sees reads images as they are, and describes its own",
          "[check][attachments][media]") {
    // A cloud one sees images, but is sent a clip's timeline, never its
    // frames: only a local model with a vision projector reads a clip.
    const Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    inputs.config_missing = false;
    inputs.config = apogee::harness::parse_config(
        "models:\n  default: cloud\nbackends:\n  cloud:\n    type: anthropic\n    model: c\n",
        "<test>");
    const CheckReport report = run_checks(inputs);
    const auto* images = row_with(report, "images");
    REQUIRE(images != nullptr);
    CHECK(images->detail == "cloud sees them as they are; described by cloud");
    const auto* video = row_with(report, "video");
    REQUIRE(video != nullptr);
    CHECK(video->detail.starts_with("a timeline of its frames by cloud"));
}

TEST_CASE("a vision role that cannot see gives way to a chat model that can",
          "[check][attachments][media]") {
    const Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    inputs.config_missing = false;
    inputs.config = apogee::harness::parse_config(
        "models:\n  default: cloud\n  default_vision: local\n"
        "backends:\n  cloud:\n    type: anthropic\n    model: c\n"
        "  local:\n    type: llamacpp\n    model_path: /models/m.gguf\n",
        "<test>");
    const CheckReport report = run_checks(inputs);
    const auto* images = row_with(report, "images");
    REQUIRE(images != nullptr);
    CHECK(images->detail == "cloud sees them as they are; described by cloud");
}

TEST_CASE("the doctor says each section, and counts the headers it reads",
          "[commands][check][busy]") {
    // M1: on a full store `check` reads every model's header, which takes
    // seconds; each section is said as it starts, and the reads are counted.
    // Saying so changes nothing in the report.
    const Install install;
    install.seed();
    install.write("local/good.gguf", apogee::testing::minimal_gguf("llama"));
    install.write("models/m/gguf/111111111111/stored.gguf", apogee::testing::minimal_gguf("llama"));
    install.write("models/n/gguf/222222222222/other.gguf", apogee::testing::minimal_gguf("llama"));

    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml",
                  "backends:\n  local:\n    type: llamacpp\n    model_path: " +
                      (install.root / "local" / "good.gguf").string() +
                      "\n  unset:\n    type: llamacpp\n  cloud:\n    type: anthropic\n");
    load_into(inputs);

    std::vector<std::tuple<std::string, std::size_t, std::size_t>> heard;
    inputs.progress = [&heard](std::string_view label, std::size_t done, std::size_t total) {
        heard.emplace_back(label, done, total);
    };
    const CheckReport with = run_checks(inputs);
    inputs.progress = nullptr;
    const CheckReport without = run_checks(inputs);
    CHECK(render_report(with, false) == render_report(without, false));

    const auto at = [&heard](std::string_view label) {
        return std::ranges::find_if(
                   heard, [label](const auto& entry) { return std::get<0>(entry) == label; }) -
               heard.begin();
    };
    // In the order the report is built, and a count only where one is known.
    CHECK(at("checking the version") == 0);
    CHECK(at("checking config") < at("checking config: good.gguf"));
    CHECK(at("checking config: good.gguf") < at("checking models"));
    CHECK(at("checking models") < at("checking models: stored.gguf"));
    const auto heard_as = [&heard](std::string_view label) {
        const auto match = std::ranges::find_if(
            heard, [label](const auto& entry) { return std::get<0>(entry) == label; });
        REQUIRE(match != heard.end());
        return std::pair{std::get<1>(*match), std::get<2>(*match)};
    };
    CHECK(heard_as("checking config: good.gguf") == std::pair<std::size_t, std::size_t>{1, 1});
    CHECK(heard_as("checking models: stored.gguf") == std::pair<std::size_t, std::size_t>{1, 2});
    CHECK(heard_as("checking models: other.gguf") == std::pair<std::size_t, std::size_t>{2, 2});
    CHECK(heard_as("checking config") == std::pair<std::size_t, std::size_t>{0, 0});
}

TEST_CASE("check names the channel, the root and the rung that chose it",
          "[commands][check][channels]") {
    // M10: the doctor's first lines say which Apogee this is and which data
    // directory it is reading -- a run against another root than meant says
    // so before anything else does.
    using apogee::harness::Channel;
    Install install;
    install.seed();

    const auto rows_for = [&install](const apogee::harness::RootInputs& root_inputs) {
        CheckInputs inputs = inputs_for(install);
        inputs.root = apogee::harness::resolve_root(root_inputs);
        const CheckReport report = run_checks(inputs);
        const apogee::commands::CheckRow* channel = row_with(report, "channel");
        const apogee::commands::CheckRow* root = row_with(report, "root");
        REQUIRE(channel != nullptr);
        REQUIRE(root != nullptr);
        CHECK(channel->section == "Version");
        CHECK(root->section == "Version");
        CHECK(channel->status == Status::Ok);
        return std::pair{channel->detail, root->detail};
    };

    for (const Channel baked : apogee::harness::kChannels) {
        const std::string name{apogee::harness::channel_name(baked)};
        INFO(name);
        const apogee::harness::RootInputs root_inputs{
            .flag = std::nullopt, .environment = {}, .channel = baked, .home_directory = "/h"};
        const auto [channel, root] = rows_for(root_inputs);
        CHECK(channel == name);
        CHECK(root == install.root.string() + " -- the " + name +
                          " channel's own root, baked into this build");
    }

    const apogee::harness::RootInputs flagged{
        .flag = apogee::harness::RootFlag{.channel = Channel::Test, .custom_config = {}},
        .environment = {},
        .channel = Channel::Release,
        .home_directory = "/h"};
    CHECK(rows_for(flagged).second == install.root.string() + " -- set by --test");
    CHECK(rows_for(flagged).first == "release");

    const apogee::harness::RootInputs ambient{.flag = std::nullopt,
                                              .environment = install.root.string(),
                                              .channel = Channel::Dev,
                                              .home_directory = "/h"};
    CHECK(rows_for(ambient).second == install.root.string() + " -- set by APOGEE_HOME");
}

namespace {

/// A fake MLX runtime in the install (27a): mlx-lm's package files in the
/// environment, and a model directory -- files only, as the doctor reads them.
///
/// The environment is laid out as Apple silicon lays it out, `bin/python`,
/// where the MLX probe looks on the one target it runs on: these cases
/// inject that target whatever the build is, as `mlx_local_test`'s runtime
/// does. The build's own interpreter is written too, so the Training
/// section reads the same environment on every platform -- on Windows that
/// one is `Scripts/python.exe`, which no MLX host has.
void write_fake_mlx_runtime(const Install& install) {
    write_fake_interpreter(install);
    install.write("training/venv/bin/python", "#!fake");
    install.write("training/venv/lib/python3.14/site-packages/mlx_lm/__init__.py", "");
    install.write("training/venv/lib/python3.14/site-packages/mlx_lm/_version.py",
                  "__version__ = '0.32.0'\n");
    // A whole model (27b reads its files): a 4-bit llama, trained for 131072.
    apogee::testing::write_mlx_model(install.root / "mlx-model");
}

std::string mlx_entry(const Install& install, const std::string& path = {}) {
    return "backends:\n  local:\n    type: mlx\n    model_path: " +
           (path.empty() ? (install.root / "mlx-model").string() : path) + "\n";
}

}  // namespace

TEST_CASE("off Apple silicon the MLX runtime is skipped, never passed, and an entry warns",
          "[commands][check][mlx]") {
    const Install install;
    install.seed();
    write_fake_mlx_runtime(install);
    (void)apogee::harness::seed_data_directory(install.root);
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", mlx_entry(install));
    load_into(inputs);
    inputs.host_target = "linux-x64";

    const CheckReport report = run_checks(inputs);
    INFO(render_report(report, false));
    const apogee::commands::CheckRow* runtime = row_with(report, "runtime");
    REQUIRE(runtime != nullptr);
    CHECK(runtime->status == Status::Skipped);
    CHECK(runtime->detail.find("Apple silicon macOS only") != std::string::npos);
    const apogee::commands::CheckRow* entry = row_with(report, "backend: local");
    REQUIRE(entry != nullptr);
    CHECK(entry->status == Status::Warn);
    CHECK(entry->detail.find("linux-x64") != std::string::npos);
    CHECK(report.passed());
}

TEST_CASE(
    "the MLX row says what it found: not set up is skipped until an entry needs it, then a "
    "warning with the fix",
    "[commands][check][mlx]") {
    const Install install;
    install.seed();
    (void)apogee::harness::seed_data_directory(install.root);
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", "backends:\n  m:\n    type: mock\n");
    load_into(inputs);
    inputs.host_target = "macos-arm64";
    {
        const CheckReport report = run_checks(inputs);
        INFO(render_report(report, false));
        const apogee::commands::CheckRow* runtime = row_with(report, "runtime");
        REQUIRE(runtime != nullptr);
        CHECK(runtime->status == Status::Skipped);
        CHECK(runtime->detail.find("only an mlx backend needs it") != std::string::npos);
        CHECK(report.passed());
    }
    install.write("config/config.yaml", mlx_entry(install));
    load_into(inputs);
    {
        const CheckReport report = run_checks(inputs);
        INFO(render_report(report, false));
        const apogee::commands::CheckRow* runtime = row_with(report, "runtime");
        REQUIRE(runtime != nullptr);
        CHECK(runtime->status == Status::Warn);
        CHECK(runtime->remedy == "apogee train setup --with mlx");
        const apogee::commands::CheckRow* entry = row_with(report, "backend: local");
        REQUIRE(entry != nullptr);
        CHECK(entry->status == Status::Warn);
        CHECK(entry->remedy == "apogee train setup --with mlx");
        CHECK(report.passed());
    }
}

TEST_CASE("a ready MLX install passes on what its files show, and an edited driver is shown",
          "[commands][check][mlx]") {
    const Install install;
    install.seed();
    write_fake_mlx_runtime(install);
    (void)apogee::harness::seed_data_directory(install.root);
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", mlx_entry(install));
    load_into(inputs);
    inputs.host_target = "macos-arm64";
    {
        const CheckReport report = run_checks(inputs);
        INFO(render_report(report, false));
        const apogee::commands::CheckRow* runtime = row_with(report, "runtime");
        REQUIRE(runtime != nullptr);
        CHECK(runtime->status == Status::Ok);
        CHECK(runtime->detail.find("mlx-lm 0.32.0 is present") != std::string::npos);
        // What was verified, said as such: files, not an import.
        CHECK(runtime->detail.find("not imported") != std::string::npos);
        const apogee::commands::CheckRow* driver = row_with(report, "driver");
        REQUIRE(driver != nullptr);
        CHECK(driver->status == Status::Ok);
        const apogee::commands::CheckRow* entry = row_with(report, "backend: local");
        REQUIRE(entry != nullptr);
        CHECK(entry->status == Status::Ok);
        CHECK(entry->detail.find("llama model directory") != std::string::npos);
        // Its window and quantization, read from config.json (27b).
        CHECK(entry->detail.find("4-bit (affine, group 64); 32768-token window (the default; "
                                 "trained for 131072)") != std::string::npos);
        const apogee::commands::CheckRow* converter = row_with(report, "conversion driver");
        REQUIRE(converter != nullptr);
        CHECK(converter->status == Status::Ok);
        CHECK(converter->detail == "mlx_convert.py matches the shipped copy");
    }
    install.write("training/scripts/mlx_generate.py", "# mine\n");
    {
        const CheckReport report = run_checks(inputs);
        const apogee::commands::CheckRow* driver = row_with(report, "driver");
        REQUIRE(driver != nullptr);
        CHECK(driver->status == Status::Warn);
        CHECK(driver->detail.find("your edit is kept") != std::string::npos);
    }
    std::filesystem::remove(install.root / "training" / "scripts" / "mlx_generate.py");
    {
        const CheckReport report = run_checks(inputs);
        const apogee::commands::CheckRow* driver = row_with(report, "driver");
        REQUIRE(driver != nullptr);
        CHECK(driver->status == Status::Warn);
        CHECK(driver->remedy == "apogee check --fix");
    }
}

namespace {

/// The row `name` in `section`, matched whole: "vision" is also part of
/// "default_vision".
[[nodiscard]] const apogee::commands::CheckRow* row_in(const CheckReport& report,
                                                       std::string_view section,
                                                       std::string_view name) {
    for (const apogee::commands::CheckRow& row : report.rows) {
        if (row.section == section && row.name == name) {
            return &row;
        }
    }
    return nullptr;
}

/// The fixture model made a vision model (27c): a vision tower in its
/// configuration, and the image processor's file beside it.
void make_vision_model(const Install& install) {
    install.write("mlx-model/config.json",
                  R"({"architectures": ["Qwen3VLForConditionalGeneration"], )"
                  R"("model_type": "qwen3_vl", "vision_config": {"depth": 27}, )"
                  R"("text_config": {"model_type": "qwen3_vl_text", )"
                  R"("max_position_embeddings": 262144}})");
    install.write("mlx-model/preprocessor_config.json", "{}");
}

void install_mlx_vlm(const Install& install) {
    install.write("training/venv/lib/python3.14/site-packages/mlx_vlm/__init__.py", "");
    std::filesystem::create_directories(install.root /
                                        "training/venv/lib/python3.14/site-packages/"
                                        "mlx_vlm-0.3.9.dist-info");
}

}  // namespace

TEST_CASE(
    "an entry over a directory mlx-vlm built warns without mlx-vlm, which it runs on for every "
    "turn; one recorded as mlx-lm's build claims no sight",
    "[commands][check][mlx][vision][kind]") {
    // 53f: the doctor asks the backend's own ladder, so it says what
    // construction would -- by the directory's recorded kind.
    const Install install;
    install.seed();
    write_fake_mlx_runtime(install);
    (void)apogee::harness::seed_data_directory(install.root);
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", "models:\n  default: local\n" + mlx_entry(install));
    load_into(inputs);
    inputs.host_target = "macos-arm64";
    make_vision_model(install);
    install.write("mlx-model/apogee-snapshot.json",
                  R"({"source": "convert", "transform": "mlx_vlm.convert 4bit", "files": [], )"
                  R"("kind": "vision"})");
    {
        const CheckReport report = run_checks(inputs);
        INFO(render_report(report, false));
        const apogee::commands::CheckRow* entry = row_with(report, "backend: local");
        REQUIRE(entry != nullptr);
        CHECK(entry->status == Status::Warn);
        CHECK(entry->detail.find("was built by mlx-vlm (its record says vision), which loads it "
                                 "for every turn, and mlx-vlm is not installed") !=
              std::string::npos);
        CHECK(entry->remedy == "apogee train setup --with mlx-vlm");
    }
    install_mlx_vlm(install);
    {
        const CheckReport report = run_checks(inputs);
        INFO(render_report(report, false));
        const apogee::commands::CheckRow* entry = row_with(report, "backend: local");
        REQUIRE(entry != nullptr);
        CHECK(entry->status == Status::Ok);
        CHECK(entry->detail.find("a vision model, reading images through mlx-vlm") !=
              std::string::npos);
    }
    install.write("mlx-model/apogee-snapshot.json",
                  R"({"source": "convert", "transform": "mlx_lm.convert 4bit", "files": [], )"
                  R"("kind": "chat"})");
    {
        // Its vision files came along; its record says mlx-lm left the tower.
        const CheckReport report = run_checks(inputs);
        INFO(render_report(report, false));
        const apogee::commands::CheckRow* entry = row_with(report, "backend: local");
        REQUIRE(entry != nullptr);
        CHECK(entry->status == Status::Ok);
        CHECK(entry->detail.find("vision") == std::string::npos);
    }
}

TEST_CASE(
    "the MLX vision row says what it found: mlx-vlm present passes on its files, absent is "
    "skipped until a vision model needs it, then a warning with the fix",
    "[commands][check][mlx][vision]") {
    const Install install;
    install.seed();
    write_fake_mlx_runtime(install);
    (void)apogee::harness::seed_data_directory(install.root);
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", "models:\n  default: local\n" + mlx_entry(install));
    load_into(inputs);
    inputs.host_target = "macos-arm64";
    {
        // A text model: nothing here needs mlx-vlm, and nothing claims sight.
        const CheckReport report = run_checks(inputs);
        INFO(render_report(report, false));
        const apogee::commands::CheckRow* vision = row_in(report, "MLX", "vision");
        REQUIRE(vision != nullptr);
        CHECK(vision->status == Status::Skipped);
        CHECK(vision->detail.find("only an MLX vision model needs it") != std::string::npos);
        const apogee::commands::CheckRow* entry = row_with(report, "backend: local");
        REQUIRE(entry != nullptr);
        CHECK(entry->detail.find("vision") == std::string::npos);
        const apogee::commands::CheckRow* images = row_in(report, "Attachments", "images");
        REQUIRE(images != nullptr);
        CHECK(images->detail.find("sees them") == std::string::npos);
        CHECK(report.passed());
    }
    make_vision_model(install);
    {
        // A vision model without mlx-vlm: a warning naming it and the fix, and
        // its images said to go elsewhere -- never claimed.
        const CheckReport report = run_checks(inputs);
        INFO(render_report(report, false));
        const apogee::commands::CheckRow* vision = row_in(report, "MLX", "vision");
        REQUIRE(vision != nullptr);
        CHECK(vision->status == Status::Warn);
        CHECK(vision->detail.find("mlx-vlm is not installed") != std::string::npos);
        CHECK(vision->detail.find("so local cannot read images") != std::string::npos);
        CHECK(vision->remedy == "apogee train setup --with mlx-vlm");
        const apogee::commands::CheckRow* entry = row_with(report, "backend: local");
        REQUIRE(entry != nullptr);
        CHECK(entry->status == Status::Ok);
        CHECK(entry->detail.find("a vision model, but mlx-vlm is not installed") !=
              std::string::npos);
        const apogee::commands::CheckRow* images = row_in(report, "Attachments", "images");
        REQUIRE(images != nullptr);
        CHECK(images->detail.find("local sees them") == std::string::npos);
        CHECK(report.passed());
    }
    install_mlx_vlm(install);
    {
        const CheckReport report = run_checks(inputs);
        INFO(render_report(report, false));
        const apogee::commands::CheckRow* vision = row_in(report, "MLX", "vision");
        REQUIRE(vision != nullptr);
        CHECK(vision->status == Status::Ok);
        CHECK(vision->detail.find("mlx-vlm 0.3.9 is present") != std::string::npos);
        CHECK(vision->detail.find("not imported") != std::string::npos);
        const apogee::commands::CheckRow* entry = row_with(report, "backend: local");
        REQUIRE(entry != nullptr);
        CHECK(entry->detail.find("a vision model, reading images through mlx-vlm") !=
              std::string::npos);
        const apogee::commands::CheckRow* images = row_in(report, "Attachments", "images");
        REQUIRE(images != nullptr);
        CHECK(images->detail.find("local sees them as they are") != std::string::npos);
        // Still not a clip reader: only still images go native on MLX.
        const apogee::commands::CheckRow* video = row_in(report, "Attachments", "video");
        REQUIRE(video != nullptr);
        CHECK(video->detail.find("reads up to a minute") == std::string::npos);
    }
    {
        // Off Apple silicon the section is skipped whole, sight included.
        CheckInputs elsewhere = inputs;
        elsewhere.host_target = "linux-x64";
        const CheckReport report = run_checks(elsewhere);
        CHECK(row_in(report, "MLX", "vision") == nullptr);
    }
}

TEST_CASE(
    "a vision role pointed at an mlx entry warns exactly as it does elsewhere: a text model, a "
    "vision model without mlx-vlm",
    "[commands][check][mlx][vision][roles]") {
    const Install install;
    install.seed();
    write_fake_mlx_runtime(install);
    (void)apogee::harness::seed_data_directory(install.root);
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", "models:\n  default: chat\n  default_vision: local\n" +
                                            mlx_entry(install) + "  chat:\n    type: mock\n");
    load_into(inputs);
    inputs.host_target = "macos-arm64";
    const auto pointer = [&inputs] {
        const CheckReport report = run_checks(inputs);
        INFO(render_report(report, false));
        const apogee::commands::CheckRow* row = row_in(report, "Config", "default_vision");
        REQUIRE(row != nullptr);
        return *row;
    };
    const apogee::commands::CheckRow text = pointer();
    CHECK(text.status == Status::Warn);
    CHECK(text.detail.find("local -- it is not a vision model") != std::string::npos);
    CHECK(text.remedy.find("an mlx backend over a vision model") != std::string::npos);

    make_vision_model(install);
    const apogee::commands::CheckRow blind = pointer();
    CHECK(blind.status == Status::Warn);
    CHECK(blind.detail.find("mlx-vlm is not installed") != std::string::npos);
    CHECK(blind.remedy == "apogee train setup --with mlx-vlm");

    install_mlx_vlm(install);
    CHECK(pointer().status == Status::Ok);
    // Off Apple silicon nothing on the mlx backend sees, whatever is installed.
    inputs.host_target = "linux-x64";
    const apogee::commands::CheckRow elsewhere = pointer();
    CHECK(elsewhere.status == Status::Warn);
    CHECK(elsewhere.detail.find("Apple silicon macOS only") != std::string::npos);
    inputs.host_target = "macos-arm64";

    // A transcription role on an mlx entry that hears nothing: its rung said
    // (since M23 by 53g's ladder, which an omni model mlx-vlm built passes).
    install.write("config/config.yaml",
                  "models:\n  default: chat\n  default_transcription: local\n" +
                      mlx_entry(install) + "  chat:\n    type: mock\n");
    load_into(inputs);
    const CheckReport report = run_checks(inputs);
    const apogee::commands::CheckRow* deaf = row_in(report, "Config", "default_transcription");
    REQUIRE(deaf != nullptr);
    CHECK(deaf->status == Status::Warn);
    CHECK(deaf->detail.starts_with("local -- not mlx-vlm's build: "));
    CHECK(deaf->remedy.find("an mlx backend over an omni model mlx-vlm built") !=
          std::string::npos);
}

TEST_CASE(
    "a driver an earlier Apogee seeded is said to be one, and named for check --fix; an edit "
    "is the user's",
    "[commands][check][mlx][scripts]") {
    // 27c: skip-if-present seeding kept 27a's mlx_generate.py on an upgraded
    // install. The row must not call it "matches", nor "your edit".
    const Install install;
    install.seed();
    write_fake_mlx_runtime(install);
    (void)apogee::harness::seed_data_directory(install.root);
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", mlx_entry(install));
    load_into(inputs);
    inputs.host_target = "macos-arm64";
    install.write("training/scripts/mlx_generate.py", "# 27a's driver\n");
    install.write("training/scripts/train_mlx.py", "# v0.1.0's trainer\n");
    std::vector<std::string> retired{
        "mlx_generate.py " + apogee::models::sha256_hex("# 27a's driver\n"),
        "train_mlx.py " + apogee::models::sha256_hex("# v0.1.0's trainer\n"),
    };
    std::ranges::sort(retired);
    const std::vector<std::string_view> list{retired.begin(), retired.end()};
    inputs.retired_scripts = list;
    {
        const CheckReport report = run_checks(inputs);
        INFO(render_report(report, false));
        const apogee::commands::CheckRow* driver = row_in(report, "MLX", "driver");
        REQUIRE(driver != nullptr);
        CHECK(driver->status == Status::Warn);
        CHECK(driver->detail ==
              "mlx_generate.py is an earlier Apogee's copy, unedited -- 'apogee check --fix' "
              "brings it up to this build's");
        CHECK(driver->remedy == "apogee check --fix");
        const apogee::commands::CheckRow* trainer =
            row_in(report, "Training", "script: train_mlx.py");
        REQUIRE(trainer != nullptr);
        CHECK(trainer->status == Status::Warn);
        CHECK(trainer->detail.find("earlier Apogee's copy") != std::string::npos);
        CHECK(trainer->remedy == "apogee check --fix");
    }
    // Under this build's own list the same bytes are an edit, kept and said.
    inputs.retired_scripts = apogee::harness::bundled_scripts_retired();
    const CheckReport report = run_checks(inputs);
    const apogee::commands::CheckRow* driver = row_in(report, "MLX", "driver");
    REQUIRE(driver != nullptr);
    CHECK(driver->detail.find("your edit is kept") != std::string::npos);
}

TEST_CASE("an mlx entry naming no model directory fails, as a dangling GGUF does",
          "[commands][check][mlx]") {
    const Install install;
    install.seed();
    write_fake_mlx_runtime(install);
    (void)apogee::harness::seed_data_directory(install.root);
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", mlx_entry(install, (install.root / "gone").string()));
    load_into(inputs);
    inputs.host_target = "macos-arm64";
    const CheckReport report = run_checks(inputs);
    INFO(render_report(report, false));
    const apogee::commands::CheckRow* entry = row_with(report, "backend: local");
    REQUIRE(entry != nullptr);
    CHECK(entry->status == Status::Fail);
    CHECK(entry->detail.find("model_path does not exist") != std::string::npos);
    CHECK(entry->remedy.find("--type mlx --model-path") != std::string::npos);
    CHECK_FALSE(report.passed());
}

TEST_CASE("stored MLX models are validated by their files, and a broken one names its repair",
          "[commands][check][mlx][store]") {
    // 27b: the store's mlx/ row in the doctor -- whole files pass, a shard
    // cut short fails with the handle to repair, an entry over it fails
    // too, and an interrupted conversion's staging is a leftover --fix takes.
    const Install install;
    install.seed();
    write_fake_mlx_runtime(install);
    (void)apogee::harness::seed_data_directory(install.root);
    const std::filesystem::path whole =
        install.root / "models" / "mlx-community--M-4bit" / "mlx" / "aaaaaaaaaaaa";
    const std::filesystem::path broken =
        install.root / "models" / "org--n" / "mlx" / "bbbbbbbbbbbb";
    apogee::testing::write_mlx_model(whole);
    apogee::testing::write_mlx_model(broken);
    std::filesystem::resize_file(broken / "model.safetensors", 30);
    const std::filesystem::path staging =
        install.root / "models" / "org--n" / "mlx" / ".incoming-cccccccccccc";
    apogee::testing::write_mlx_model(staging);
    std::ofstream{apogee::models::staging_owner_path(staging)} << 999999999 << "\n";

    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", mlx_entry(install, broken.string()));
    load_into(inputs);
    inputs.host_target = "macos-arm64";
    const CheckReport report = run_checks(inputs);
    INFO(render_report(report, false));

    const apogee::commands::CheckRow* ok =
        row_with(report, "mlx-community--M-4bit/mlx/aaaaaaaaaaaa");
    REQUIRE(ok != nullptr);
    CHECK(ok->status == Status::Ok);
    CHECK(ok->detail == "llama, MLX, 4-bit (affine, group 64), files whole");
    const apogee::commands::CheckRow* bad = row_with(report, "org--n/mlx/bbbbbbbbbbbb");
    REQUIRE(bad != nullptr);
    CHECK(bad->status == Status::Fail);
    CHECK(bad->detail.find("model.safetensors is truncated") != std::string::npos);
    CHECK(bad->remedy == "apogee models repair org--n/mlx/bbbbbbbbbbbb");
    const apogee::commands::CheckRow* entry = row_with(report, "backend: local");
    REQUIRE(entry != nullptr);
    CHECK(entry->status == Status::Fail);
    CHECK(entry->remedy == "apogee models repair org--n/mlx/bbbbbbbbbbbb");
    const apogee::commands::CheckRow* leftovers = row_with(report, "leftovers");
    REQUIRE(leftovers != nullptr);
    CHECK(leftovers->status == Status::Warn);

    // --fix removes the staging and nothing it does not own.
    (void)apply_fixes(inputs);
    CHECK_FALSE(std::filesystem::exists(staging));
    CHECK(std::filesystem::exists(broken / "config.json"));
    CHECK(std::filesystem::exists(whole / "model.safetensors"));
}

TEST_CASE("the video runtime is a skip until set up, then its packages and driver are said",
          "[commands][check][video]") {
    // 49b: torch and diffusers read from their files, never imported; the
    // seeded driver against its compiled-in copy.
    const Install install;
    install.seed();
    (void)apogee::harness::seed_data_directory(install.root);
    CheckInputs inputs = inputs_for(install);
    load_into(inputs);
    const auto video_row = [](const CheckReport& report, std::string_view name) {
        for (const apogee::commands::CheckRow& row : report.rows) {
            if (row.section == "Video" && row.name == name) {
                return &row;
            }
        }
        return static_cast<const apogee::commands::CheckRow*>(nullptr);
    };
    const CheckReport fresh = run_checks(inputs);
    INFO(render_report(fresh, false));
    const apogee::commands::CheckRow* runtime = video_row(fresh, "runtime");
    REQUIRE(runtime != nullptr);
    CHECK(runtime->status == Status::Skipped);
    CHECK(runtime->detail.starts_with("not set up -- there is no Python environment at "));
    CHECK(runtime->remedy == "apogee train setup --with video");
    const apogee::commands::CheckRow* driver = video_row(fresh, "driver");
    REQUIRE(driver != nullptr);
    CHECK(driver->status == Status::Ok);
    CHECK(driver->detail == "video_generate.py matches the shipped copy");
    // The MLX engine's driver (53l), held the same way.
    const apogee::commands::CheckRow* mlx_driver = video_row(fresh, "mlx driver");
    REQUIRE(mlx_driver != nullptr);
    CHECK(mlx_driver->status == Status::Ok);
    CHECK(mlx_driver->detail == "video_generate_mlx.py matches the shipped copy");
    // And its speech driver (53m), held the same way.
    const apogee::commands::CheckRow* voice_mlx_driver = video_row(fresh, "mlx voice driver");
    REQUIRE(voice_mlx_driver != nullptr);
    CHECK(voice_mlx_driver->status == Status::Ok);
    CHECK(voice_mlx_driver->detail == "voice_say_mlx.py matches the shipped copy");

    // Set up: both packages found by their files, their versions said.
    write_fake_interpreter(install);
    const std::filesystem::path site =
        install.root / "training" / "venv" / "lib" / "python3.13" / "site-packages";
    for (const std::string name : {"torch", "diffusers"}) {
        std::filesystem::create_directories(site / name);
        std::ofstream{site / name / "__init__.py"};
    }
    std::filesystem::create_directories(site / "diffusers-0.35.1.dist-info");
    const CheckReport ready = run_checks(inputs);
    runtime = video_row(ready, "runtime");
    REQUIRE(runtime != nullptr);
    CHECK(runtime->detail.starts_with("torch (version unstated) and diffusers 0.35.1 in " +
                                      (install.root / "training" / "venv").string() +
                                      " (their files, not imported by check)"));
}

TEST_CASE("stored pipelines are validated by their files, and a broken one names its repair",
          "[commands][check][pipeline][store]") {
    // 49a: the store's pipeline/ row in the doctor -- every component there
    // with what its kind needs passes, a component missing fails naming it
    // with the handle to repair.
    const Install install;
    install.seed();
    const std::filesystem::path whole =
        install.root / "models" / "Wan-AI--Wan2.2-TI2V-5B-Diffusers" / "pipeline" / "aaaaaaaaaaaa";
    const std::filesystem::path broken =
        install.root / "models" / "org--v" / "pipeline" / "bbbbbbbbbbbb";
    apogee::testing::write_pipeline_model(whole);
    apogee::testing::write_pipeline_model(broken, {.missing = "vae"});
    CheckInputs inputs = inputs_for(install);
    load_into(inputs);
    const CheckReport report = run_checks(inputs);
    INFO(render_report(report, false));
    const apogee::commands::CheckRow* ok =
        row_with(report, "Wan-AI--Wan2.2-TI2V-5B-Diffusers/pipeline/aaaaaaaaaaaa");
    REQUIRE(ok != nullptr);
    CHECK(ok->status == Status::Ok);
    CHECK(ok->detail == "WanPipeline, 5 components, files whole");
    const apogee::commands::CheckRow* bad = row_with(report, "org--v/pipeline/bbbbbbbbbbbb");
    REQUIRE(bad != nullptr);
    CHECK(bad->status == Status::Fail);
    CHECK(bad->detail ==
          "pipeline that cannot load: the vae component (AutoencoderKLWan) is missing -- no vae/ "
          "directory");
    CHECK(bad->remedy == "apogee models repair org--v/pipeline/bbbbbbbbbbbb");
}

TEST_CASE("each suite has a row: its members named, a member at nothing failed",
          "[commands][check][suites]") {
    // 27d: a suite naming a backend that is not there is found here, in the
    // doctor's words, not at the first turn that resolves through it.
    Install install;
    install.seed();
    const auto check = [&](const std::string& suites, const std::string& models = {}) {
        CheckInputs inputs = inputs_for(install);
        install.write("config/config.yaml",
                      "models:\n  default: root\n" + models +
                          "backends:\n  root:\n    type: mock\n  helper:\n    type: mock\n"
                          "suites:\n" +
                          suites);
        load_into(inputs);
        return run_checks(inputs);
    };

    const CheckReport good = check(
        "  research:\n    members:\n      chat: root\n      utility:\n        backend: helper\n"
        "        context_size: 4096\n",
        "  default_suite: research\n");
    const auto* row = row_with(good, "suite: research");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Ok);
    CHECK(row->detail == "chat root · utility helper (window 4096)  -- the default suite");

    const CheckReport ghost = check(
        "  broken:\n    members:\n      chat: root\n"
        "      utility: ghost\n");
    row = row_with(ghost, "suite: broken");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Fail);
    CHECK(row->detail == "utility names a backend that is not configured: 'ghost'");
    CHECK(row->remedy ==
          "apogee config set-suite broken --utility <one of your configured backends>");

    const CheckReport empty = check("  bare:\n");
    row = row_with(empty, "suite: bare");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Warn);
}

TEST_CASE("a suite's row names whom its root may consult, and fails a member billed per call",
          "[commands][check][suites][consult]") {
    // 27f: the config verbs refuse a metered consultable member; one written
    // by hand is found here, by asking its provider.
    Install install;
    install.seed();
    const auto check = [&](const apogee::commands::MeteredProbe& metered) {
        CheckInputs inputs = inputs_for(install);
        install.write("config/config.yaml",
                      "models:\n  default: root\nbackends:\n  root:\n    type: mock\n"
                      "  helper:\n    type: mock\nsuites:\n  research:\n    members:\n"
                      "      chat: root\n      utility: helper\n    consultable: [utility]\n");
        load_into(inputs);
        inputs.metered = metered;
        return run_checks(inputs);
    };
    using apogee::commands::MeteredAnswer;
    const CheckReport local = check([](const apogee::harness::Config&, std::string_view) {
        return MeteredAnswer{.metered = false};
    });
    const auto* row = row_with(local, "suite: research");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Ok);
    CHECK(row->detail == "chat root · utility helper  · consult: utility");

    const CheckReport billed = check([](const apogee::harness::Config&, std::string_view) {
        return MeteredAnswer{.metered = true};
    });
    row = row_with(billed, "suite: research");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Fail);
    CHECK(row->detail ==
          "consultable utility -- 'helper' is billed per call; a consult runs on the model's "
          "initiative, which never spends");
    CHECK(row->remedy ==
          "apogee config set-suite research --consultable <its local members>, "
          "or --utility <a local backend>");

    const CheckReport unknown = check([](const apogee::harness::Config&, std::string_view) {
        return MeteredAnswer{.metered = false, .unknown = "no API key"};
    });
    row = row_with(unknown, "suite: research");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Warn);

    // Unset, the probe is the factory's: a mock backend bills nothing.
    const CheckReport factory = check({});
    row = row_with(factory, "suite: research");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Ok);
}

TEST_CASE(
    "a suite's row says it orchestrates, and fails one whose symphonies reach a billed member",
    "[commands][check][suites][orchestrate]") {
    // 27t: the config verbs refuse `orchestrate: true` over a billed member a
    // symphony reaches; one written by hand -- or a symphony added since --
    // is found here, by the same rule.
    Install install;
    install.seed();
    const auto check = [&](const apogee::commands::MeteredProbe& metered) {
        CheckInputs inputs = inputs_for(install);
        install.write("config/config.yaml",
                      "models:\n  default: root\nbackends:\n  root:\n    type: mock\n"
                      "  helper:\n    type: mock\nsuites:\n  research:\n    members:\n"
                      "      chat: root\n      utility: helper\n    orchestrate: true\n");
        load_into(inputs);
        inputs.metered = metered;
        return run_checks(inputs);
    };
    using apogee::commands::MeteredAnswer;
    const CheckReport local = check([](const apogee::harness::Config&, std::string_view) {
        return MeteredAnswer{.metered = false};
    });
    const auto* row = row_with(local, "suite: research");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Ok);
    CHECK(row->detail == "chat root · utility helper  · orchestrates");

    const CheckReport billed = check([](const apogee::harness::Config&, std::string_view backend) {
        return MeteredAnswer{.metered = backend == "helper"};
    });
    row = row_with(billed, "suite: research");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Fail);
    CHECK(row->detail ==
          "orchestrate: 'critique-revise' reaches utility ('helper') through its critique stage "
          "(utility), and 'helper' is billed per call -- a play the model starts runs on its "
          "initiative, which never spends: only a suite whose symphonies reach local, unmetered "
          "members can orchestrate");
    CHECK(row->remedy == "apogee config set-suite research --orchestrate off");
}

TEST_CASE("a suite's row names what its verifier checks, and fails a verifier billed per call",
          "[commands][check][suites][validate]") {
    Install install;
    install.seed();
    const auto check = [&](const std::string& validate,
                           const apogee::commands::MeteredProbe& metered) {
        CheckInputs inputs = inputs_for(install);
        install.write("config/config.yaml",
                      "models:\n  default: root\nbackends:\n  root:\n    type: mock\n"
                      "  helper:\n    type: mock\nsuites:\n  research:\n    members:\n"
                      "      chat: root\n      utility: helper\n" +
                          validate);
        load_into(inputs);
        inputs.metered = metered;
        return run_checks(inputs);
    };
    using apogee::commands::MeteredAnswer;
    const apogee::commands::MeteredProbe local = [](const apogee::harness::Config&,
                                                    std::string_view) {
        return MeteredAnswer{.metered = false};
    };
    const CheckReport checked =
        check("    validate:\n      tool_args: on\n      answers: always\n", local);
    const auto* row = row_with(checked, "suite: research");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Ok);
    CHECK(row->detail ==
          "chat root · utility helper  · validate: tool_args, answers always (verifier utility)");
    // A block that switches nothing on still names its verifier, for /check.
    const CheckReport nothing_on = check("    validate:\n      tool_args: off\n", local);
    row = row_with(nothing_on, "suite: research");
    REQUIRE(row != nullptr);
    CHECK(row->detail == "chat root · utility helper  · validate: on request (verifier utility)");
    // No block: the row is as it was.
    const CheckReport no_block = check("", local);
    row = row_with(no_block, "suite: research");
    REQUIRE(row != nullptr);
    CHECK(row->detail == "chat root · utility helper");

    const CheckReport billed = check("    validate:\n      tool_args: on\n",
                                     [](const apogee::harness::Config&, std::string_view) {
                                         return MeteredAnswer{.metered = true};
                                     });
    row = row_with(billed, "suite: research");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Fail);
    CHECK(row->detail ==
          "verifier utility -- 'helper' is billed per call; a check runs on Apogee's initiative, "
          "which never spends");
    CHECK(row->remedy ==
          "apogee config set-suite research --verifier <a local member>, or --utility <a local "
          "backend>");
    const CheckReport unknown =
        check("    validate:\n      tool_args: on\n",
              [](const apogee::harness::Config&, std::string_view) {
                  return MeteredAnswer{.metered = false, .unknown = "no API key"};
              });
    row = row_with(unknown, "suite: research");
    REQUIRE(row != nullptr);
    CHECK(row->status == Status::Warn);
}

// --- 28c: the Providers section --------------------------------------------

namespace {

[[nodiscard]] std::vector<const apogee::commands::CheckRow*> section_rows(
    const CheckReport& report, std::string_view section) {
    std::vector<const apogee::commands::CheckRow*> out;
    for (const apogee::commands::CheckRow& row : report.rows) {
        if (row.section == section) {
            out.push_back(&row);
        }
    }
    return out;
}

void write_scan(const Install& install, const std::vector<apogee::backends::ProviderStatus>& rows,
                std::string scanned_at = "2026-10-07T12:00:00Z") {
    apogee::backends::ProviderCache cache;
    cache.scanned_at = std::move(scanned_at);
    for (const apogee::backends::ProviderStatus& row : rows) {
        cache.providers.emplace(row.id, row);
    }
    REQUIRE(
        apogee::backends::store_provider_cache(install.root / "cache" / "providers.json", cache));
}

[[nodiscard]] apogee::backends::ProviderStatus found(std::string_view id) {
    apogee::backends::ProviderStatus status;
    status.id = std::string{id};
    status.type = apogee::backends::find_provider(id)->type;
    status.installed = true;
    status.binary = "/bin/" + std::string{id};
    status.installed_evidence = status.binary + ", 9.9";
    return status;
}

}  // namespace

TEST_CASE("a configured vendor CLI with no binary warns with the use-time remedy, never ok",
          "[commands][check][providers]") {
    // The spike's probe, inverted into a test: `claude` stripped from PATH,
    // and the doctor used to say `ok backend: claude claude-cli`.
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", "backends:\n  claude:\n    type: claude-cli\n");
    load_into(inputs);
    apogee::testing::FakeExistenceView view;
    inputs.provider_view = &view;

    const CheckReport report = run_checks(inputs);
    INFO(render_report(report, false));
    const auto* row = row_with(report, "backend: claude");
    REQUIRE(row != nullptr);
    CHECK(row->section == "Providers");
    CHECK(row->status == Status::Warn);
    CHECK(row->detail == "claude-cli -- 'claude' was not found on PATH");
    CHECK(row->remedy ==
          "Install the Claude CLI and log in, or set 'binary' on this backend to its full path");
    for (const auto* config_row : section_rows(report, "Config")) {
        CHECK(config_row->name != "backend: claude");  // no config-shape "ok" beside it
    }
    // Never scanned: said, with the way to scan -- nothing probed.
    const auto* scan = row_with(report, "scan");
    REQUIRE(scan != nullptr);
    CHECK(scan->detail.starts_with("not scanned yet"));
    CHECK(scan->remedy == "apogee check --refresh-providers   (or apogee providers scan)");
    CHECK_FALSE(std::filesystem::exists(install.root / "cache" / "providers.json"));
    CHECK(report.passed());  // a warning, not a failure
}

TEST_CASE("with the binary present the tier is said in words, its evidence named",
          "[commands][check][providers]") {
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml",
                  "backends:\n  claude:\n    type: claude-cli\n  codex:\n    type: codex-cli\n");
    load_into(inputs);
    apogee::testing::FakeExistenceView view;
    view.install("claude");
    view.install("codex");
    view.files.insert("/home/u/.claude.json");
    inputs.provider_view = &view;

    SECTION("never scanned: what the cheap checks know, the rest said unknown") {
        const CheckReport report = run_checks(inputs);
        INFO(render_report(report, false));
        CHECK(row_with(report, "backend: claude")->detail ==
              "claude-cli -- credentials found (~/.claude.json exists); version not asked yet");
        CHECK(row_with(report, "backend: claude")->status == Status::Ok);
        CHECK(row_with(report, "backend: codex")->detail ==
              "codex-cli -- installed (`codex login status` not run yet); version not asked yet");
    }
    SECTION("scanned: the version and the status command's answer, and when") {
        apogee::backends::ProviderStatus codex = found("codex");
        codex.fingerprint = apogee::backends::BinaryFingerprint{"/bin/codex", 1};
        codex.version_probed = true;
        codex.version = "codex-cli 9.9";
        codex.credentials = apogee::backends::CredentialState::Found;
        codex.credential_evidence = "`codex login status` reports a login";
        write_scan(install, {codex});
        const CheckReport report = run_checks(inputs);
        INFO(render_report(report, false));
        CHECK(row_with(report, "backend: codex")->detail ==
              "codex-cli -- credentials found (`codex login status` reports a login); codex-cli "
              "9.9");
        CHECK(row_with(report, "scan")->detail == "last scanned 2026-10-07T12:00:00Z");
    }
    SECTION("verified: the day it last answered a turn") {
        apogee::backends::ProviderCache cache;
        cache.verified["claude"] = {"2026-10-06", "claude"};
        REQUIRE(apogee::backends::store_provider_cache(install.root / "cache" / "providers.json",
                                                       cache));
        const CheckReport report = run_checks(inputs);
        CHECK(row_with(report, "backend: claude")
                  ->detail.starts_with("claude-cli -- verified -- answered a turn on 2026-10-06"));
    }
    const CheckReport report = run_checks(inputs);
    CHECK(render_report(report, false).find("authenticated") == std::string::npos);
}

TEST_CASE("a pure-local install sees no Providers section; a detected provider is mentioned",
          "[commands][check][providers]") {
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", "backends:\n  local:\n    type: mock\n");
    load_into(inputs);
    apogee::testing::FakeExistenceView view;
    view.install("claude");  // installed, but nothing scanned it: not mentioned
    inputs.provider_view = &view;
    CHECK(section_rows(run_checks(inputs), "Providers").empty());

    apogee::backends::ProviderStatus ollama = found("ollama");
    write_scan(install, {found("codex"), ollama});
    const CheckReport report = run_checks(inputs);
    INFO(render_report(report, false));
    const auto* codex = row_with(report, "provider: codex");
    REQUIRE(codex != nullptr);
    CHECK(codex->status == Status::Ok);
    CHECK(codex->detail == "installed, not registered");
    CHECK(codex->remedy == "apogee providers scan --register");
    CHECK(row_with(report, "provider: ollama")->remedy ==
          "apogee config add-backend ollama --type ollama-cli --model <model>");
}

TEST_CASE("an API backend's missing key is the Config row's warning, said once",
          "[commands][check][providers]") {
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml",
                  "backends:\n  cloud:\n    type: anthropic\n  mine:\n    type: openai\n"
                  "    api_key: sk-in-config\n");
    load_into(inputs);
    apogee::testing::FakeExistenceView view;
    inputs.provider_view = &view;
    const CheckReport report = run_checks(inputs);
    INFO(render_report(report, false));
    CHECK(row_with(report, "backend: cloud")->section == "Config");
    for (const auto* row : section_rows(report, "Providers")) {
        CHECK(row->name != "backend: cloud");
    }
    const auto* mine = row_with(report, "backend: mine");
    REQUIRE(mine != nullptr);
    std::vector<std::string> sections;
    for (const auto& row : report.rows) {
        if (row.name == "backend: mine") {
            sections.push_back(row.section);
        }
    }
    CHECK(sections == std::vector<std::string>{"Config", "Providers"});
    CHECK(render_report(report, false).find("openai -- credentials found (key from config)") !=
          std::string::npos);
    CHECK(render_report(report, false).find("sk-in-config") == std::string::npos);
}

TEST_CASE("the doctor says where the code-execution server stands and the line that registers it",
          "[commands][check][mcp][code-exec]") {
    // 47b: the seeded script against the shipped copy, then registered under
    // a name, or the one `mcp create` line with the interpreter it would run
    // under -- said, never guessed. Not registered is a skip, not a defect.
    const Install install;
    const std::string config = "backends:\n  mock:\n    type: mock\n";
    const std::filesystem::path script =
        install.root / apogee::harness::bundled_code_exec_server_relative_path();
    const apogee::harness::BundledScript& shipped = apogee::harness::bundled_mcp_scripts()[0];

    // Not seeded: the doctor's own repair.
    {
        const CheckReport report = run_checks(inputs_with_config(install, config));
        const apogee::commands::CheckRow* row = row_with(report, "code-exec");
        REQUIRE(row != nullptr);
        CHECK(row->section == "MCP");
        CHECK(row->status == Status::Warn);
        CHECK(row->detail.find("code_exec_server.py is missing") != std::string::npos);
        CHECK(row->remedy == "apogee check --fix");
    }

    install.write(apogee::harness::bundled_code_exec_server_relative_path(), shipped.text);
    write_fake_interpreter(install);
    const std::filesystem::path venv =
        apogee::training::PythonEnv{install.root / "training" / "venv"}.interpreter();
    {
        const CheckReport report = run_checks(inputs_with_config(install, config));
        const apogee::commands::CheckRow* row = row_with(report, "code-exec");
        REQUIRE(row != nullptr);
        CHECK(row->status == Status::Skipped);
        CHECK(row->detail ==
              "code_exec_server.py matches the shipped copy; not registered -- it "
              "would run under " +
                  venv.string() + " (the training environment)");
        // The paths as the line quotes them where a shell needs it (a Windows
        // path's backslashes): the words, in order, whatever the quoting.
        CHECK(row->remedy.starts_with("apogee mcp create code --command "));
        CHECK(row->remedy.find(venv.string()) < row->remedy.find(" --args "));
        CHECK(row->remedy.find(" --args ") < row->remedy.find(script.string()));
    }

    // Registered by that line: named, with the tools it brings.
    const std::string registered = config + "mcp_servers:\n  code:\n    command: " + venv.string() +
                                   "\n    args: [" + script.string() + "]\n";
    {
        const CheckReport report = run_checks(inputs_with_config(install, registered));
        const apogee::commands::CheckRow* row = row_with(report, "code-exec");
        REQUIRE(row != nullptr);
        CHECK(row->status == Status::Ok);
        CHECK(row->detail.find("registered as 'code' (its tools: mcp__code__run_python, "
                               "mcp__code__write_input)") != std::string::npos);
    }

    // An edited copy runs, and is said.
    install.write(apogee::harness::bundled_code_exec_server_relative_path(), "# my server\n");
    {
        const CheckReport report = run_checks(inputs_with_config(install, registered));
        const apogee::commands::CheckRow* row = row_with(report, "code-exec");
        REQUIRE(row != nullptr);
        CHECK(row->status == Status::Warn);
        CHECK(row->detail.find("differs from the shipped copy (your edit runs)") !=
              std::string::npos);
    }

    // No interpreter at all: no environment, nothing on PATH -- refused with
    // what would provide one, never a guessed command.
    install.write(apogee::harness::bundled_code_exec_server_relative_path(), shipped.text);
    std::filesystem::remove_all(install.root / "training" / "venv");
    const apogee::testing::EnvGuard path{"PATH", (install.root / "empty-bin").string()};
    {
        const CheckReport report = run_checks(inputs_with_config(install, config));
        const apogee::commands::CheckRow* row = row_with(report, "code-exec");
        REQUIRE(row != nullptr);
        CHECK(row->status == Status::Skipped);
        CHECK(row->detail.find("not registered, and no Python to run it: no training "
                               "environment ('apogee train setup') and no python3 on PATH") !=
              std::string::npos);
        CHECK(row->remedy == "apogee train setup");
    }
}

TEST_CASE("the code-execution server's registration line quotes a path only where a shell needs it",
          "[commands][check][mcp][code-exec]") {
    apogee::operations::CodeExecRegistration registration;
    registration.script = "/home/me/.apogee/training/scripts/code_exec_server.py";
    registration.interpreter = "/opt/my python/bin/python3";
    CHECK(registration.mcp_create_arguments("code") ==
          std::vector<std::string>{"mcp", "create", "code", "--command",
                                   "/opt/my python/bin/python3", "--args",
                                   "/home/me/.apogee/training/scripts/code_exec_server.py"});
    CHECK(registration.mcp_create_line("code") ==
          "apogee mcp create code --command \"/opt/my python/bin/python3\" --args "
          "/home/me/.apogee/training/scripts/code_exec_server.py");
    // CLI-M48: the one renderer's word rule -- 53c's double quotes wherever
    // they read back whole, as every other printed command spells a path.
    registration.interpreter = "/opt/it's/python3";
    CHECK(registration.mcp_create_line("code").find(R"("/opt/it's/python3")") != std::string::npos);
    registration.interpreter = "/opt/$py/python3";
    CHECK(registration.mcp_create_line("code").find("'/opt/$py/python3'") != std::string::npos);
    // No interpreter, no line: never a guessed command.
    registration.interpreter.clear();
    CHECK(registration.mcp_create_arguments("code").empty());
}

TEST_CASE(
    "ffmpeg's captions and h264 are read from its own listings, skipped and never passed "
    "when it cannot be asked",
    "[check][video][ffmpeg]") {
    // 52e: a scripted probe for each case -- both abilities, neither, and an
    // ffmpeg that would not answer -- each warning with the command that
    // brings what is missing on that platform.
    const Install install;
    const std::string with_libass =
        " ... subtitles         V->V       Render text subtitles onto input video using the "
        "libass library.\n";
    const std::string with_x264 =
        " V....D libx264              libx264 H.264 / AVC / MPEG-4 AVC / MPEG-4 part 10 (codec "
        "h264)\n V....D mpeg4                MPEG-4 part 2\n";
    const auto report_for = [&install](std::string filters, std::string encoders,
                                       std::string host) {
        CheckInputs inputs = inputs_for(install);
        inputs.host_target = std::move(host);
        inputs.ffmpeg_listing = [filters, encoders](
                                    std::string_view flag,
                                    std::string& error) -> std::optional<std::string> {
            if (filters == "silent") {
                error = "ffmpeg did not answer";
                return std::nullopt;
            }
            return flag == "-filters" ? filters : encoders;
        };
        return apogee::commands::run_checks(inputs);
    };

    const CheckReport both = report_for(with_libass, with_x264, "macos-arm64");
    const apogee::commands::CheckRow* captions = row_in(both, "Video", "ffmpeg captions");
    const apogee::commands::CheckRow* h264 = row_in(both, "Video", "ffmpeg h264");
    REQUIRE(captions != nullptr);
    REQUIRE(h264 != nullptr);
    CHECK(captions->status == Status::Ok);
    CHECK(h264->status == Status::Ok);
    CHECK(captions->remedy.empty());

    const CheckReport neither =
        report_for(" ... scale  V->V  Scale.\n", " V....D mpeg4  MPEG-4 part 2\n", "macos-arm64");
    captions = row_in(neither, "Video", "ffmpeg captions");
    h264 = row_in(neither, "Video", "ffmpeg h264");
    // Optional abilities: skipped with the command, never a warning on a
    // fresh install (M11) and never a pass.
    CHECK(captions->status == Status::Skipped);
    CHECK(captions->detail.find("an SRT") != std::string::npos);
    CHECK(captions->remedy ==
          "brew install ffmpeg-full && brew unlink ffmpeg; brew link --force ffmpeg-full");
    CHECK(h264->status == Status::Skipped);
    CHECK(h264->remedy == "brew install ffmpeg");
    const CheckReport linux_neither = report_for("", "", "linux-x64");
    CHECK(row_in(linux_neither, "Video", "ffmpeg captions")->remedy == "sudo apt install ffmpeg");
    const CheckReport windows_neither = report_for("", "", "windows-x64");
    CHECK(row_in(windows_neither, "Video", "ffmpeg h264")->remedy == "winget install Gyan.FFmpeg");

    // Not answering: skipped, with why -- never a pass.
    const CheckReport silent = report_for("silent", "", "linux-x64");
    for (const std::string_view name : {"ffmpeg captions", "ffmpeg h264"}) {
        const apogee::commands::CheckRow* row = row_in(silent, "Video", name);
        REQUIRE(row != nullptr);
        CHECK(row->status == Status::Skipped);
        CHECK(row->detail.find("ffmpeg did not answer") != std::string::npos);
    }
}

TEST_CASE("an encoder listing is read by its name column alone", "[check][video][ffmpeg]") {
    CHECK(apogee::platform::encoder_listed(" V....D libx264  libx264 H.264\n", "libx264"));
    CHECK_FALSE(apogee::platform::encoder_listed(" V....D libx264rgb  RGB\n", "libx264"));
    // The name in a description is not the encoder.
    CHECK_FALSE(apogee::platform::encoder_listed(" V....D mpeg4  not libx264\n", "libx264"));
    CHECK_FALSE(apogee::platform::encoder_listed("Encoders:\n V..... = Video\n", "libx264"));
}

TEST_CASE("the environment's row names its Python, and voice it cannot take names the rebuild",
          "[commands][check][training][m19]") {
    // The user's environment (2026-10-21): Homebrew's 3.14.5, five sets, its
    // version only in pyvenv.cfg. 'train setup --with voice' could never
    // succeed there, so the row says why and names the remedy that does.
    Install install;
    install.seed();
    REQUIRE(apogee::harness::seed_data_directory(install.root).ok());
    CheckInputs inputs = inputs_for(install);
    write_fake_interpreter(install);
    install.write("training/venv/apogee.json",
                  R"({"base_python": "/opt/homebrew/bin/python3", "created_at": "x",
                      "sets": ["prepare", "mlx", "convert", "mlx-vlm", "video"]})");
    install.write("training/venv/pyvenv.cfg", "home = /x\nversion = 3.14.5\n");

    const CheckReport report = run_checks(inputs);
    const apogee::commands::CheckRow* env = row_with(report, "python env");
    REQUIRE(env != nullptr);
    CHECK(env->detail.find("(Python 3.14.5); sets: prepare, mlx, convert, mlx-vlm, video") !=
          std::string::npos);
    const apogee::commands::CheckRow* voice = row_in(report, "Video", "voice runtime");
    REQUIRE(voice != nullptr);
    CHECK(voice->status == Status::Skipped);
    CHECK(voice->detail ==
          "not set up -- the Python environment is on Python 3.14.5, and the "
          "voice set runs on >=3.10,<3.13");
    CHECK(voice->remedy == "apogee train setup --rebuild --with voice");

    // On a Python it runs on, the row is as it was: install it.
    install.write("training/venv/pyvenv.cfg", "home = /x\nversion = 3.12.13\n");
    const CheckReport fits = run_checks(inputs);
    const apogee::commands::CheckRow* installable = row_in(fits, "Video", "voice runtime");
    REQUIRE(installable != nullptr);
    CHECK(installable->remedy == "apogee train setup --with voice");
}

// ---------------------------------------------------------------------------
// The adapter rows (53c): every registered adapter's state, read through
// 53a's one implementation, each failure's doors run as printed.
// ---------------------------------------------------------------------------

namespace {

/// The Adapters section's rows, in order, as copies.
[[nodiscard]] std::vector<apogee::commands::CheckRow> adapters_section(const CheckReport& report) {
    std::vector<apogee::commands::CheckRow> rows;
    std::ranges::copy_if(report.rows, std::back_inserter(rows),
                         [](const auto& row) { return row.section == "Adapters"; });
    return rows;
}

/// An install whose entry `local` runs a base GGUF and applies adapters --
/// written by the test into its own config, read as the command reads it.
struct AdapterInstall {
    Install install;
    std::filesystem::path base = install.root / "local" / "m-Q4_K_M.gguf";
    std::string base_bytes = apogee::testing::minimal_gguf("llama");
    std::string pin = apogee::models::sha256_hex(base_bytes);
    std::filesystem::path loras = install.root / "loras";

    AdapterInstall() {
        install.seed();
        install.write("local/m-Q4_K_M.gguf", base_bytes);
        install.write("loras/style.gguf", "a style");
        install.write("loras/tone.gguf", "a tone");
    }

    /// `adapters` -- a flow list's items -- on the entry, and the inputs that
    /// read it.
    [[nodiscard]] CheckInputs with(const std::string& adapters) const {
        CheckInputs inputs = inputs_for(install);
        install.write("config/config.yaml",
                      "backends:\n  local:\n    type: llamacpp\n    model_path: " + base.string() +
                          "\n    adapters: [" + adapters + "]\n");
        load_into(inputs);
        REQUIRE(inputs.config_error.empty());
        return inputs;
    }

    [[nodiscard]] std::string item(const std::string& file, const std::string& extra = {}) const {
        return "{path: " + (loras / file).string() + extra + ", base_sha256: " + pin + "}";
    }
};

}  // namespace

TEST_CASE("the doctor names every adapter's state: applied, missing, the wrong kind, unpinned",
          "[commands][check][adapters]") {
    const AdapterInstall fixture;
    std::filesystem::create_directories(fixture.loras / "a-directory");
    const CheckInputs inputs = fixture.with(
        fixture.item("style.gguf", ", scale: 0.5") + ", " + fixture.item("gone.gguf") + ", " +
        fixture.item("a-directory") + ", {path: " + (fixture.loras / "tone.gguf").string() + "}");
    const CheckReport report = run_checks(inputs);
    const std::vector<apogee::commands::CheckRow> rows = adapters_section(report);
    REQUIRE(rows.size() == 4);
    const std::string all = (fixture.loras / "style.gguf").string() + ":0.5," +
                            (fixture.loras / "gone.gguf").string() + "," +
                            (fixture.loras / "a-directory").string() + "," +
                            (fixture.loras / "tone.gguf").string();

    // Applied: over the base it was pinned to, at its scale.
    CHECK(rows[0].name == "local: style.gguf");
    CHECK(rows[0].status == Status::Ok);
    CHECK(rows[0].detail ==
          "applies over m-Q4_K_M.gguf at scale 0.5, pinned to its weights "
          "(sha256 " +
              fixture.pin.substr(0, 12) + ")");
    // Missing: named, and the set without it is the door that takes it off.
    CHECK(rows[1].name == "local: gone.gguf");
    CHECK(rows[1].status == Status::Fail);
    CHECK(rows[1].detail == "not there: " + (fixture.loras / "gone.gguf").string());
    CHECK(rows[1].remedy == "apogee config set-backend local --adapters " +
                                printed((fixture.loras / "style.gguf").string() + ":0.5," +
                                        (fixture.loras / "a-directory").string() + "," +
                                        (fixture.loras / "tone.gguf").string()) +
                                " to take it off");
    // A directory where llama.cpp reads a GGUF LoRA file.
    CHECK(rows[2].name == "local: a-directory");
    CHECK(rows[2].status == Status::Fail);
    CHECK(rows[2].detail.starts_with("not a file -- a llamacpp entry applies a GGUF LoRA file"));
    // Written by hand, pinned to nothing: the whole set pinned is its door.
    CHECK(rows[3].name == "local: tone.gguf");
    CHECK(rows[3].status == Status::Fail);
    CHECK(rows[3].detail.starts_with("pinned to no base"));
    CHECK(rows[3].remedy == "apogee config set-backend local --adapters " + printed(all) +
                                " to pin the set to the weights model_path names");

    // The doctor writes nothing: not even the hash memo a load keeps.
    CHECK_FALSE(std::filesystem::exists(fixture.install.root / "cache" / "weight-hashes.json"));
    // And with no adapter anywhere, no section at all.
    CheckInputs plain = inputs_for(fixture.install);
    fixture.install.write(
        "config/config.yaml",
        "backends:\n  local:\n    type: llamacpp\n    model_path: " + fixture.base.string() + "\n");
    load_into(plain);
    CHECK(adapters_section(run_checks(plain)).empty());
}

TEST_CASE(
    "the doctor's pin row: the base changed under it is a failure naming the base, and one it "
    "cannot read is skipped, never passed",
    "[commands][check][adapters]") {
    const AdapterInstall fixture;
    // The weights the adapter was pinned to, kept in the store under their id.
    fixture.install.write("models/m/gguf/" + fixture.pin.substr(0, 12) + "/m-F16.gguf",
                          fixture.base_bytes);
    const std::filesystem::path stored =
        fixture.install.root / "models" / "m" / "gguf" / fixture.pin.substr(0, 12) / "m-F16.gguf";
    // The entry's base now holds other weights.
    const std::string other = apogee::testing::minimal_gguf("qwen2");
    fixture.install.write("local/m-Q4_K_M.gguf", other);
    const CheckInputs inputs = fixture.with(fixture.item("style.gguf"));
    const CheckReport report = run_checks(inputs);
    const std::vector<apogee::commands::CheckRow> rows = adapters_section(report);
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].status == Status::Fail);
    CHECK(rows[0].detail == "pinned to other weights (sha256 " + fixture.pin.substr(0, 12) +
                                ") than the base " + fixture.base.string() + " holds now (" +
                                apogee::models::sha256_hex(other).substr(0, 12) +
                                ") -- an adapter applies only over the weights it was trained "
                                "on, so a load refuses it");
    // Its doors: back to the weights it was made for, or -- these being them
    // -- the set pinned again.
    CHECK(rows[0].remedy == "apogee config set-backend local --model-path " +
                                printed(stored.string()) +
                                " to run it over the weights it was pinned to, or apogee config "
                                "set-backend local --adapters " +
                                printed((fixture.loras / "style.gguf").string()) +
                                " to pin the set to these weights, if they are the ones it was "
                                "made for");

    // The memo a load keeps is read, never written: a base it holds is not
    // read again -- the doctor's hash is 53a's own.
    const std::filesystem::path memo = fixture.install.root / "cache" / "weight-hashes.json";
    apogee::backends::WeightHashing remembered{.memo = memo};
    REQUIRE(apogee::backends::weights_sha256(fixture.base, remembered) ==
            apogee::models::sha256_hex(other));
    nlohmann::json held = nlohmann::json::parse(std::ifstream{memo});
    const std::string key = std::filesystem::absolute(fixture.base).lexically_normal().string();
    held["files"][key]["sha256"] = fixture.pin;  // a memo that says it is the pinned base
    std::ofstream{memo, std::ios::binary} << held.dump(2);
    const std::string written = held.dump(2);
    const CheckReport trusted = run_checks(inputs);
    CHECK(adapters_section(trusted).front().status == Status::Ok);
    std::ifstream after{memo, std::ios::binary};
    CHECK(std::string{std::istreambuf_iterator<char>{after}, {}} == written);

    // A base that cannot be read: the pin cannot be checked -- skipped, with
    // the door back to the stored weights, never a pass.
    std::filesystem::remove(fixture.base);
    const CheckReport unread = run_checks(inputs);
    const std::vector<apogee::commands::CheckRow> skipped = adapters_section(unread);
    REQUIRE(skipped.size() == 1);
    CHECK(skipped[0].status == Status::Skipped);
    CHECK(skipped[0].detail.starts_with("its pin cannot be checked: the base weights at " +
                                        fixture.base.string() + " could not be read"));
    CHECK(skipped[0].remedy.starts_with("apogee config set-backend local --model-path " +
                                        printed(stored.string())));
    // The scale is the loader's to refuse; asked again of a config read any
    // other way, out of range is a failure with the set at scale 1 its door.
    CheckInputs scaled = fixture.with(fixture.item("style.gguf"));
    scaled.config.backends.at("local").adapters.front().scale = 3.0;
    const CheckReport strong = run_checks(scaled);
    const std::vector<apogee::commands::CheckRow> out_of_range = adapters_section(strong);
    REQUIRE(out_of_range.size() == 1);
    CHECK(out_of_range[0].status == Status::Fail);
    CHECK(out_of_range[0].detail == "applied at scale 3 -- a scale is above 0 and at most 2");
    CHECK(out_of_range[0].remedy == "apogee config set-backend local --adapters " +
                                        printed((fixture.loras / "style.gguf").string()) +
                                        " to apply it at scale 1");
}

TEST_CASE(
    "an adapter row's scale and point-back doors on a backend the editors refuse rename first",
    "[commands][check][adapters][M50]") {
    // CLI-M50: the two doors no replayed scenario reaches -- the scale a
    // config read another way holds, and the weights the store keeps apart
    // from the base -- on an entry renamed by hand to `my local`.
    const AdapterInstall fixture;
    fixture.install.write("models/m/gguf/" + fixture.pin.substr(0, 12) + "/m-F16.gguf",
                          fixture.base_bytes);
    const std::filesystem::path stored =
        fixture.install.root / "models" / "m" / "gguf" / fixture.pin.substr(0, 12) / "m-F16.gguf";
    const auto renamed = [](CheckInputs inputs) {
        auto node = inputs.config.backends.extract("local");
        node.key() = "my local";
        inputs.config.backends.insert(std::move(node));
        return inputs;
    };
    const std::string rename =
        "apogee config rename-backend \"my local\" <new name> && apogee "
        "config set-backend <new name> ";
    CheckInputs scaled = renamed(fixture.with(fixture.item("style.gguf")));
    scaled.config.backends.at("my local").adapters.front().scale = 3.0;
    const std::vector<apogee::commands::CheckRow> strong = adapters_section(run_checks(scaled));
    REQUIRE(strong.size() == 1);
    CHECK(strong[0].remedy == rename + "--adapters " +
                                  printed((fixture.loras / "style.gguf").string()) +
                                  " to apply it at scale 1");
    fixture.install.write("local/m-Q4_K_M.gguf", apogee::testing::minimal_gguf("qwen2"));
    const std::vector<apogee::commands::CheckRow> moved =
        adapters_section(run_checks(renamed(fixture.with(fixture.item("style.gguf")))));
    REQUIRE(moved.size() == 1);
    CHECK(moved[0].remedy == rename + "--model-path " + printed(stored.string()) +
                                 " to run it over the weights it was pinned to, or " + rename +
                                 "--adapters " + printed((fixture.loras / "style.gguf").string()) +
                                 " to pin the set to these weights, if they are the ones it was "
                                 "made for");
}

TEST_CASE("an mlx entry's adapter is a directory, pinned to the model directory's weights",
          "[commands][check][adapters][mlx]") {
    Install install;
    install.seed();
    // A stored MLX model, named by its handle; its adapter as mlx-lm writes one.
    install.write("models/m/mlx/0123456789ab/config.json", R"({"model_type": "llama"})");
    install.write("models/m/mlx/0123456789ab/model.safetensors", "the shard");
    install.write("loras/tone/adapter_config.json", "{}");
    install.write("loras/tone/adapters.safetensors", "the delta");
    install.write("loras/flat.safetensors", "not a directory");
    // 55e: a directory short of the weights mlx-lm applies.
    install.write("loras/half/adapter_config.json", "{}");
    const std::filesystem::path model = install.root / "models" / "m" / "mlx" / "0123456789ab";
    const std::string pin = apogee::backends::weights_sha256(model);
    CheckInputs inputs = inputs_for(install);
    const auto entry = [&](const std::string& name, const std::string& adapter) {
        return "  " + name + ":\n    type: mlx\n    model_path: " + model.string() +
               "\n    adapters: [{path: " + (install.root / "loras" / adapter).string() +
               ", base_sha256: " + pin + "}]\n";
    };
    install.write("config/config.yaml", "backends:\n" + entry("fast", "tone") +
                                            entry("flat", "flat.safetensors") +
                                            entry("half", "half"));
    load_into(inputs);
    REQUIRE(inputs.config_error.empty());
    const CheckReport report = run_checks(inputs);
    const std::vector<apogee::commands::CheckRow> rows = adapters_section(report);
    REQUIRE(rows.size() == 3);
    CHECK(rows[0].name == "fast: tone");
    CHECK(rows[0].status == Status::Ok);
    CHECK(rows[0].detail ==
          "applies over m/mlx/0123456789ab at scale 1, pinned to its weights "
          "(sha256 " +
              pin.substr(0, 12) + ")");
    CHECK(rows[1].name == "flat: flat.safetensors");
    CHECK(rows[1].status == Status::Fail);
    CHECK(
        rows[1].detail.starts_with("not an mlx-lm adapter directory (it is a file, not a "
                                   "directory)"));
    CHECK(rows[1].remedy == "apogee config set-backend flat --adapters \"\" to take it off");
    // Never an ok row for a directory a load would fail to read whole.
    CHECK(rows[2].name == "half: half");
    CHECK(rows[2].status == Status::Fail);
    CHECK(rows[2].detail == "not an mlx-lm adapter directory (it holds no adapters.safetensors): " +
                                (install.root / "loras" / "half").string());
}

namespace {

/// Each door a remedy names -- `<command> to <what it does>`, joined by
/// `, or `, both read outside quotes (CLI-M48) -- as the words a person
/// types after `apogee`.
[[nodiscard]] std::vector<std::vector<std::string>> doors_of(const std::string& remedy) {
    std::vector<std::vector<std::string>> doors;
    for (const std::string& door : apogee::testing::remedy_doors(remedy)) {
        apogee::commands::LineTokens tokens = apogee::commands::line_tokens(door);
        REQUIRE(tokens.error.empty());
        REQUIRE_FALSE(tokens.words.empty());
        REQUIRE(tokens.words.front() == "apogee");
        tokens.words.erase(tokens.words.begin());
        doors.push_back(std::move(tokens.words));
    }
    return doors;
}

/// The Adapters rows `check --output-format json` prints for `home`.
[[nodiscard]] nlohmann::json adapter_rows(const apogee::testing::CliHome& home) {
    std::string out;
    std::string err;
    (void)home.run({"check", "--output-format", "json"}, &out, &err);
    const nlohmann::json document = nlohmann::json::parse(out);
    nlohmann::json rows = nlohmann::json::array();
    for (const nlohmann::json& row : document.at("rows")) {
        if (row.at("section") == "Adapters") {
            rows.push_back(row);
        }
    }
    return rows;
}

/// A home whose entry `local` runs a base GGUF and applies `adapters` (a
/// flow list's items, `{loras}` standing for the adapters' directory and
/// `{pin}` for the base's hash), with the files a scenario breaks.
struct DoorHome {
    apogee::testing::CliHome home{""};
    std::filesystem::path base = home.home() / "local" / "m-Q4_K_M.gguf";
    std::string base_bytes = apogee::testing::minimal_gguf("llama");
    std::string pin = apogee::models::sha256_hex(base_bytes);
    std::filesystem::path loras = home.home() / "loras";

    explicit DoorHome(std::string adapters) {
        std::filesystem::create_directories(base.parent_path());
        std::ofstream{base, std::ios::binary} << base_bytes;
        std::filesystem::create_directories(loras / "a-directory");
        std::ofstream{loras / "style.gguf", std::ios::binary} << "a style";
        std::ofstream{loras / "tone.gguf", std::ios::binary} << "a tone";
        for (const auto& [mark, value] :
             {std::pair<std::string, std::string>{"{loras}", loras.string()}, {"{pin}", pin}}) {
            for (std::size_t at = adapters.find(mark); at != std::string::npos;
                 at = adapters.find(mark)) {
                adapters.replace(at, mark.size(), value);
            }
        }
        std::ofstream{home.config_path(), std::ios::binary}
            << "backends:\n  local:\n    type: llamacpp\n    model_path: " + base.string() +
                   "\n    adapters: [" + adapters + "]\n";
    }
};

}  // namespace

TEST_CASE("every door an adapter row names runs as printed, and the row then passes",
          "[commands][check][adapters][doors]") {
    // M14's bar for 53c's rows: each door run against the state it was
    // named for -- a fresh copy of it per door -- and the doctor asked again.
    const std::string style = "{path: {loras}/style.gguf, base_sha256: {pin}}";
    const std::vector<std::pair<std::string, std::string>> scenarios{
        {"missing", style + ", {path: {loras}/gone.gguf, base_sha256: {pin}}"},
        {"the wrong kind", style + ", {path: {loras}/a-directory, base_sha256: {pin}}"},
        {"unpinned", style + ", {path: {loras}/tone.gguf}"},
        {"base changed", style},
    };
    for (const auto& [scenario, adapters] : scenarios) {
        INFO(scenario);
        // Init-captures: AppleClang 15 takes no structured binding as itself.
        const auto broken = [&kind = scenario, &items = adapters] {
            auto made = std::make_unique<DoorHome>(items);
            if (kind == "base changed") {
                // The weights it was pinned to kept in the store, and the
                // entry's base rewritten under it.
                const std::filesystem::path kept =
                    made->home.models() / "m" / "gguf" / made->pin.substr(0, 12) / "m-F16.gguf";
                std::filesystem::create_directories(kept.parent_path());
                std::ofstream{kept, std::ios::binary} << made->base_bytes;
                std::ofstream{made->base, std::ios::binary}
                    << apogee::testing::minimal_gguf("qwen2");
            }
            return made;
        };
        const auto failing = [](const nlohmann::json& rows) {
            std::vector<nlohmann::json> out;
            std::ranges::copy_if(rows, std::back_inserter(out),
                                 [](const nlohmann::json& row) { return row["status"] != "ok"; });
            return out;
        };
        const std::unique_ptr<DoorHome> named = broken();
        const std::vector<nlohmann::json> before = failing(adapter_rows(named->home));
        REQUIRE(before.size() == 1U);
        REQUIRE(before.front()["status"] == "fail");
        const std::vector<std::vector<std::string>> doors =
            doors_of(before.front()["remedy"].get<std::string>());
        CHECK(doors.size() == (scenario == "base changed" ? 2U : 1U));
        for (const std::vector<std::string>& door : doors) {
            const std::unique_ptr<DoorHome> state = broken();
            std::string out;
            INFO(nlohmann::json(door).dump());
            REQUIRE(state->home.run(door, &out) == 0);
            const nlohmann::json after = adapter_rows(state->home);
            CHECK_FALSE(after.empty());
            CHECK(failing(after).empty());
        }
    }
}

TEST_CASE("an MLX embedding entry is checked as one: its width, mlx-embeddings, its own driver",
          "[commands][check][mlx][embedding]") {
    // 53h: the doctor asks the same ladder construction does -- for an
    // embedding directory, mlx-embeddings and the embedding driver -- and
    // says what the entry is for. mlx-embeddings is reported from its files,
    // as mlx-vlm is, and a warning only where an entry needs it.
    const Install install;
    install.seed();
    write_fake_mlx_runtime(install);
    (void)apogee::harness::seed_data_directory(install.root);
    install.write("mlx-model/config.json", R"({"model_type": "gemma3_text", "hidden_size": 768})");
    install.write("mlx-model/apogee-snapshot.json",
                  R"({"source": "convert", "transform": "mlx_embeddings.convert 4bit", )"
                  R"("files": [], "kind": "embedding"})");
    CheckInputs inputs = inputs_for(install);
    inputs.host_target = "macos-arm64";
    {
        // Nothing needs it yet: skipped, its fix named.
        const CheckReport report = run_checks(inputs);
        const apogee::commands::CheckRow* embeddings = row_in(report, "MLX", "embeddings");
        REQUIRE(embeddings != nullptr);
        CHECK(embeddings->status == Status::Skipped);
        CHECK(embeddings->remedy == "apogee train setup --with mlx-embeddings");
    }
    install.write("config/config.yaml", mlx_entry(install));
    load_into(inputs);
    {
        // An entry that needs it, without it: the entry and the row warn.
        const CheckReport report = run_checks(inputs);
        INFO(render_report(report, false));
        const apogee::commands::CheckRow* entry = row_with(report, "backend: local");
        REQUIRE(entry != nullptr);
        CHECK(entry->status == Status::Warn);
        CHECK(entry->detail.find("is an embedding model mlx-embeddings built") !=
              std::string::npos);
        CHECK(entry->remedy == "apogee train setup --with mlx-embeddings");
        const apogee::commands::CheckRow* embeddings = row_in(report, "MLX", "embeddings");
        REQUIRE(embeddings != nullptr);
        CHECK(embeddings->status == Status::Warn);
        CHECK(embeddings->detail.find("so local cannot embed") != std::string::npos);
    }
    install.write("training/venv/lib/python3.14/site-packages/mlx_embeddings/__init__.py", "");
    install.write(
        "training/venv/lib/python3.14/site-packages/mlx_embeddings-0.1.0.dist-info/RECORD", "");
    {
        // Installed: the entry says what it is and how wide, and the seeded
        // embedding driver is held to the shipped copy.
        const CheckReport report = run_checks(inputs);
        INFO(render_report(report, false));
        const apogee::commands::CheckRow* entry = row_with(report, "backend: local");
        REQUIRE(entry != nullptr);
        CHECK(entry->status == Status::Ok);
        CHECK(entry->detail.find("an embedding model directory (gemma3_text)") !=
              std::string::npos);
        CHECK(entry->detail.find("vectors 768 wide (its hidden_size)") != std::string::npos);
        CHECK(entry->detail.find("answers no chat") != std::string::npos);
        const apogee::commands::CheckRow* embeddings = row_in(report, "MLX", "embeddings");
        REQUIRE(embeddings != nullptr);
        CHECK(embeddings->status == Status::Ok);
        CHECK(embeddings->detail.find("mlx-embeddings 0.1.0 is present") != std::string::npos);
        const apogee::commands::CheckRow* driver = row_in(report, "MLX", "embedding driver");
        REQUIRE(driver != nullptr);
        CHECK(driver->status == Status::Ok);
        CHECK(driver->detail == "mlx_embed.py matches the shipped copy");
    }
    std::filesystem::remove(install.root / "training" / "scripts" / "mlx_embed.py");
    {
        // Its own driver gone: the entry's rung names it, never the chat one's.
        const CheckReport report = run_checks(inputs);
        const apogee::commands::CheckRow* entry = row_with(report, "backend: local");
        REQUIRE(entry != nullptr);
        CHECK(entry->status == Status::Warn);
        CHECK(entry->detail.find("mlx_embed.py") != std::string::npos);
        CHECK(entry->remedy == "apogee check --fix");
    }
}

// ---------------------------------------------------------------------------
// Every MLX set's version (M23): each row says what the environment's
// distribution records state -- `*.dist-info/METADATA`'s `Version`, and for
// mlx-video PEP 610's `direct_url.json` -- against the set's floor or pin.
// The environments are files the test writes, and nothing is run.
// ---------------------------------------------------------------------------

namespace {

/// The environment's site-packages, as the fake runtime lays it out.
[[nodiscard]] std::filesystem::path site_of(const Install& install) {
    return install.root / "training" / "venv" / "lib" / "python3.14" / "site-packages";
}

[[nodiscard]] std::filesystem::path venv_of(const Install& install) {
    return install.root / "training" / "venv";
}

/// `module`'s package and the distribution record pip writes beside it:
/// `<module>-<version>.dist-info/METADATA` naming `name` at `version` (a
/// header left out when `version` is empty) and, for a VCS install, a
/// `direct_url.json` naming `commit` -- files only.
void install_distribution(const Install& install, const std::string& module,
                          const std::string& name, const std::string& version,
                          const std::string& commit = {}) {
    const std::filesystem::path site = site_of(install);
    std::error_code code;
    for (const auto& entry : std::filesystem::directory_iterator(site, code)) {
        if (entry.path().filename().string().starts_with(module + "-")) {
            std::filesystem::remove_all(entry.path(), code);  // one record, as pip leaves it
        }
    }
    install.write(site_of(install).lexically_relative(install.root) / module / "__init__.py", "");
    const std::filesystem::path record =
        site_of(install).lexically_relative(install.root) /
        (module + "-" + (version.empty() ? std::string{"0"} : version) + ".dist-info");
    install.write(record / "METADATA",
                  "Metadata-Version: 2.1\nName: " + name + "\n" +
                      (version.empty() ? std::string{} : "Version: " + version + "\n") +
                      "Summary: a stub\n\nIts long description.\nVersion: 9.9.9\n");
    if (!commit.empty()) {
        install.write(record / "direct_url.json",
                      R"({"url": "https://github.com/Blaizzy/mlx-video.git", )"
                      R"("vcs_info": {"vcs": "git", "commit_id": ")" +
                          commit + R"(", "requested_revision": ")" + commit + R"("}})");
    }
}

constexpr std::string_view kPinnedCommit = "87db56a51758fefb748a359b90a5283bb8ba4837";

}  // namespace

TEST_CASE(
    "each MLX set's row says its version against its floor: current passes, below it warns "
    "naming the setup, a record that states none is held to nothing",
    "[commands][check][mlx][m23]") {
    const Install install;
    install.seed();
    write_fake_mlx_runtime(install);
    (void)apogee::harness::seed_data_directory(install.root);
    CheckInputs inputs = inputs_for(install);
    inputs.host_target = "macos-arm64";
    const std::string venv = venv_of(install).string();
    const std::string files = " is present in " + venv + " (its files, not imported by check)";
    const auto mlx_row = [&inputs](std::string_view name) {
        const CheckReport report = run_checks(inputs);
        INFO(render_report(report, false));
        CHECK(report.passed());  // a warning, never a failure
        const apogee::commands::CheckRow* row = row_in(report, "MLX", name);
        REQUIRE(row != nullptr);
        return *row;
    };

    // mlx-lm's own files, no record (the fake runtime's, and the e2e stubs'):
    // its declared version said, and held to nothing.
    apogee::commands::CheckRow runtime = mlx_row("runtime");
    CHECK(runtime.status == Status::Ok);
    CHECK(runtime.detail == "mlx-lm 0.32.0" + files +
                                "; no distribution record of it is there, so it is not held to "
                                "its floor, >=0.21");

    // Present and current, by its record.
    install_distribution(install, "mlx_lm", "mlx-lm", "0.32.0");
    runtime = mlx_row("runtime");
    CHECK(runtime.status == Status::Ok);
    CHECK(runtime.detail == "mlx-lm 0.32.0" + files + ", at or above its floor, >=0.21");
    CHECK(runtime.remedy.empty());
    // Below its floor: a warning naming the setup that brings it up.
    install_distribution(install, "mlx_lm", "mlx-lm", "0.20.5");
    runtime = mlx_row("runtime");
    CHECK(runtime.status == Status::Warn);
    CHECK(runtime.detail == "mlx-lm 0.20.5" + files +
                                ", below its floor, >=0.21 -- kept from an earlier setup until "
                                "the 'mlx' set is installed again");
    CHECK(runtime.remedy == "apogee train setup --with mlx");
    install_distribution(install, "mlx_lm", "mlx-lm", "0.32.0");

    // mlx-vlm set up before 53f raised its floor: 0.3.x warns.
    install_distribution(install, "mlx_vlm", "mlx-vlm", "0.3.9");
    apogee::commands::CheckRow vision = mlx_row("vision");
    CHECK(vision.status == Status::Warn);
    CHECK(vision.detail == "mlx-vlm 0.3.9" + files +
                               ", below its floor, >=0.6.1 -- kept from an earlier setup until "
                               "the 'mlx-vlm' set is installed again");
    CHECK(vision.remedy == "apogee train setup --with mlx-vlm");
    // A candidate of the floor is below it; the floor and a post release meet it.
    install_distribution(install, "mlx_vlm", "mlx-vlm", "0.6.1rc1");
    CHECK(mlx_row("vision").status == Status::Warn);
    install_distribution(install, "mlx_vlm", "mlx-vlm", "0.6.1");
    vision = mlx_row("vision");
    CHECK(vision.status == Status::Ok);
    CHECK(vision.detail == "mlx-vlm 0.6.1" + files +
                               ", at or above its floor, >=0.6.1 -- an MLX vision model reads "
                               "images as they are");
    install_distribution(install, "mlx_vlm", "mlx-vlm", "0.6.1.post1");
    CHECK(mlx_row("vision").status == Status::Ok);
    // A record that states no version, or none that is a release number:
    // said, and compared with nothing.
    install_distribution(install, "mlx_vlm", "mlx-vlm", "");
    vision = mlx_row("vision");
    CHECK(vision.status == Status::Ok);
    CHECK(vision.detail.find("; its distribution record states no version, so it is not held to "
                             "its floor, >=0.6.1") != std::string::npos);
    install_distribution(install, "mlx_vlm", "mlx-vlm", "0.0-vlm-stub");
    vision = mlx_row("vision");
    CHECK(vision.status == Status::Ok);
    CHECK(vision.detail == "mlx-vlm 0.0-vlm-stub" + files +
                               "; its distribution record's version, '0.0-vlm-stub', is not a "
                               "release number, so it is not held to its floor, >=0.6.1 -- an "
                               "MLX vision model reads images as they are");

    // mlx-embeddings, bootstrapped on Apple silicon: absent reads as before.
    apogee::commands::CheckRow embeddings = mlx_row("embeddings");
    CHECK(embeddings.status == Status::Skipped);
    CHECK(embeddings.detail.starts_with("not set up -- only an MLX embedding model needs it"));
    install_distribution(install, "mlx_embeddings", "mlx-embeddings", "0.0.5");
    embeddings = mlx_row("embeddings");
    CHECK(embeddings.status == Status::Warn);
    CHECK(embeddings.detail.find(", below its floor, >=0.1.0") != std::string::npos);
    CHECK(embeddings.remedy == "apogee train setup --with mlx-embeddings");
    install_distribution(install, "mlx_embeddings", "mlx-embeddings", "0.1.0");
    embeddings = mlx_row("embeddings");
    CHECK(embeddings.status == Status::Ok);
    CHECK(embeddings.detail == "mlx-embeddings 0.1.0" + files +
                                   ", at or above its floor, >=0.1.0 -- an MLX embedding model "
                                   "embeds through it");
}

TEST_CASE(
    "mlx-video's row holds its commit to the pin: on it passes, another commit or none warns, "
    "and absent it is a skip, opt-in",
    "[commands][check][mlx][mlx_video][m23]") {
    const Install install;
    install.seed();
    (void)apogee::harness::seed_data_directory(install.root);
    CheckInputs inputs = inputs_for(install);
    inputs.host_target = "macos-arm64";
    const auto video_row = [&inputs] {
        const CheckReport report = run_checks(inputs);
        INFO(render_report(report, false));
        CHECK(report.passed());
        const apogee::commands::CheckRow* row = row_in(report, "MLX", "video");
        REQUIRE(row != nullptr);
        return *row;
    };
    constexpr std::string_view kAbsent =
        "not installed (opt-in) -- only 'models convert --mlx' of a Wan set and 'video generate' "
        "on MLX need it; pip builds mlx-video from GitHub at its pin, commit 87db56a51758 "
        "(2026-05-13)";
    // No environment at all, then one without it: nobody asked, so a skip.
    apogee::commands::CheckRow video = video_row();
    CHECK(video.status == Status::Skipped);
    CHECK(video.detail == kAbsent);
    CHECK(video.remedy == "apogee train setup --with mlx-video");
    write_fake_mlx_runtime(install);
    video = video_row();
    CHECK(video.status == Status::Skipped);
    CHECK(video.detail == kAbsent);

    const std::string files =
        " is present in " + venv_of(install).string() + " (its files, not imported by check)";
    constexpr std::string_view kUse =
        " -- 'models convert --mlx' of a Wan set and 'video generate' on MLX run through it";
    // Built from the pinned commit, as pip records it.
    install_distribution(install, "mlx_video", "mlx-video", "0.1.0", std::string{kPinnedCommit});
    video = video_row();
    CHECK(video.status == Status::Ok);
    CHECK(video.detail == "mlx-video 0.1.0 at commit 87db56a51758" + files +
                              ", the commit Apogee pins (2026-05-13)" + std::string{kUse});
    // Another commit: off its pin, a warning naming the setup.
    install_distribution(install, "mlx_video", "mlx-video", "0.1.0",
                         "0123456789abcdef0123456789abcdef01234567");
    video = video_row();
    CHECK(video.status == Status::Warn);
    CHECK(video.detail == "mlx-video 0.1.0 at commit 0123456789ab" + files +
                              ", off its pin, commit 87db56a51758 (2026-05-13) -- the one commit "
                              "this Apogee trusts");
    CHECK(video.remedy == "apogee train setup --with mlx-video");
    // A record naming no commit -- not a VCS install -- is not the pin either.
    install_distribution(install, "mlx_video", "mlx-video", "0.1.0");
    video = video_row();
    CHECK(video.status == Status::Warn);
    CHECK(video.detail == "mlx-video 0.1.0" + files +
                              ", but its record names no commit it was built from, so it is not "
                              "its pin, commit 87db56a51758 (2026-05-13) -- the one commit this "
                              "Apogee trusts");
    // The package with no record at all (the e2e stubs'): held to nothing.
    std::filesystem::remove_all(site_of(install) / "mlx_video-0.1.0.dist-info");
    video = video_row();
    CHECK(video.status == Status::Ok);
    CHECK(video.detail == "mlx-video (version unstated)" + files +
                              "; no distribution record of it is there, so it is not held to its "
                              "pin, commit 87db56a51758 (2026-05-13)" +
                              std::string{kUse});
}

TEST_CASE("check's off-pin remedy for mlx-video, followed, passes the row it named",
          "[commands][check][mlx][mlx_video][m23]") {
    // 57i, finding 4: the remedy is `train setup --with mlx-video`, whose
    // install is `PythonEnv::install` -- here over a runner standing for pip
    // as probe 2 measured it: the set's own pip keeps the commit there, and
    // only a forced reinstall of the pinned requirement builds the pin.
    if (apogee::platform::host_target().starts_with("windows")) {
        SKIP("the scripted git is a POSIX file on a POSIX PATH");
    }
    const Install install;
    install.seed();
    (void)apogee::harness::seed_data_directory(install.root);
    write_fake_mlx_runtime(install);
    CheckInputs inputs = inputs_for(install);
    inputs.host_target = "macos-arm64";
    const auto video_row = [&inputs] {
        const CheckReport report = run_checks(inputs);
        const apogee::commands::CheckRow* row = row_in(report, "MLX", "video");
        REQUIRE(row != nullptr);
        return *row;
    };
    install_distribution(install, "mlx_video", "mlx-video", "0.1.0",
                         "1111111111111111111111111111111111111111");
    apogee::commands::CheckRow video = video_row();
    REQUIRE(video.status == Status::Warn);
    REQUIRE(video.remedy == "apogee train setup --with mlx-video");

    const apogee::testing::TempDir bin{"check-git-" + std::to_string(std::random_device{}())};
    std::ofstream{bin.path() / "git"} << "#!/bin/sh\n";
    std::filesystem::permissions(bin.path() / "git", std::filesystem::perms::owner_all);
    const apogee::testing::EnvGuard path{"PATH", bin.path().string()};
    apogee::training::PythonEnv env{
        venv_of(install), [&install](const apogee::platform::ChildCommand& command,
                                     const apogee::harness::CancellationToken& /*token*/) {
            if (std::ranges::find(command.arguments, "--force-reinstall") !=
                command.arguments.end()) {
                install_distribution(install, "mlx_video", "mlx-video", "0.1.0",
                                     std::string{kPinnedCommit});
            }
            apogee::training::CommandResult result;
            result.exit_code = 0;
            return result;
        }};
    REQUIRE(env.install(apogee::training::RequirementSet::MlxVideo).empty());
    video = video_row();
    CHECK(video.status == Status::Ok);
    CHECK(video.detail.find("at commit 87db56a51758") != std::string::npos);
    CHECK(video.detail.find("the commit Apogee pins") != std::string::npos);
}

TEST_CASE(
    "mlx-audio's row holds it to its floor, and absent it is a skip that names the rebuild where "
    "the environment's Python cannot take it",
    "[commands][check][mlx][mlx_audio][m23]") {
    const Install install;
    install.seed();
    write_fake_mlx_runtime(install);
    (void)apogee::harness::seed_data_directory(install.root);
    CheckInputs inputs = inputs_for(install);
    inputs.host_target = "macos-arm64";
    const auto voice_row = [&inputs] {
        const CheckReport report = run_checks(inputs);
        INFO(render_report(report, false));
        CHECK(report.passed());
        const apogee::commands::CheckRow* row = row_in(report, "MLX", "voice");
        REQUIRE(row != nullptr);
        return *row;
    };
    constexpr std::string_view kAbsent =
        "not installed (opt-in) -- only 'models convert --mlx' of a voice model and 'voice say' "
        "on MLX need it; mlx-audio's floor is >=0.4.0";
    apogee::commands::CheckRow voice = voice_row();
    CHECK(voice.status == Status::Skipped);
    CHECK(voice.detail == kAbsent);
    CHECK(voice.remedy == "apogee train setup --with mlx-audio");
    // On a Python its set does not run on (M19): the rebuild is the way.
    install.write("training/venv/pyvenv.cfg", "home = /x\nversion = 3.14.5\n");
    install.write("training/venv/apogee.json", R"({"base_python": "/x", "sets": ["mlx"]})");
    voice = voice_row();
    CHECK(voice.status == Status::Skipped);
    CHECK(voice.detail == std::string{kAbsent} +
                              "; the Python environment is on Python 3.14.5, and the 'mlx-audio' "
                              "set runs on >=3.10,<3.13");
    CHECK(voice.remedy == "apogee train setup --rebuild --with mlx-audio");
    install.write("training/venv/pyvenv.cfg", "home = /x\nversion = 3.12.13\n");
    CHECK(voice_row().remedy == "apogee train setup --with mlx-audio");

    const std::string files =
        " is present in " + venv_of(install).string() + " (its files, not imported by check)";
    install_distribution(install, "mlx_audio", "mlx-audio", "0.3.1");
    voice = voice_row();
    CHECK(voice.status == Status::Warn);
    CHECK(voice.detail == "mlx-audio 0.3.1" + files +
                              ", below its floor, >=0.4.0 -- kept from an earlier setup until the "
                              "'mlx-audio' set is installed again");
    CHECK(voice.remedy == "apogee train setup --with mlx-audio");
    install_distribution(install, "mlx_audio", "mlx-audio", "0.6.1");
    voice = voice_row();
    CHECK(voice.status == Status::Ok);
    CHECK(voice.detail == "mlx-audio 0.6.1" + files +
                              ", at or above its floor, >=0.4.0 -- 'models convert --mlx' of a "
                              "voice model and 'voice say' on MLX run through it");
}

TEST_CASE(
    "an environment with every bootstrapped MLX set current and no opt-in set warns nothing in "
    "the MLX section",
    "[commands][check][mlx][m23][m11]") {
    // M11's rule for what this item adds: the install's bootstrap brings
    // mlx-lm, mlx-vlm and mlx-embeddings and never an opt-in set, so their
    // rows pass and the opt-in rows skip.
    const Install install;
    install.seed();
    write_fake_mlx_runtime(install);
    (void)apogee::harness::seed_data_directory(install.root);
    install_distribution(install, "mlx_lm", "mlx-lm", "0.32.0");
    install_distribution(install, "mlx_vlm", "mlx-vlm", "0.6.1");
    install_distribution(install, "mlx_embeddings", "mlx-embeddings", "0.1.0");
    CheckInputs inputs = inputs_for(install);
    inputs.host_target = "macos-arm64";
    const CheckReport report = run_checks(inputs);
    INFO(render_report(report, false));
    std::size_t mlx_rows = 0;
    for (const apogee::commands::CheckRow& row : report.rows) {
        if (row.section == "MLX") {
            ++mlx_rows;
            INFO(row.name << ": " << row.detail);
            CHECK(row.status != Status::Warn);
            CHECK(row.status != Status::Fail);
        }
    }
    CHECK(mlx_rows == 8);  // runtime, vision, embeddings, video, voice, three drivers
    const apogee::commands::CheckRow* video = row_in(report, "MLX", "video");
    const apogee::commands::CheckRow* voice = row_in(report, "MLX", "voice");
    REQUIRE(video != nullptr);
    REQUIRE(voice != nullptr);
    CHECK(video->status == Status::Skipped);
    CHECK(voice->status == Status::Skipped);
    // Off Apple silicon the section is the one skip, as before.
    inputs.host_target = "linux-x64";
    const CheckReport elsewhere = run_checks(inputs);
    CHECK(row_in(elsewhere, "MLX", "video") == nullptr);
    CHECK(row_in(elsewhere, "MLX", "voice") == nullptr);
}

TEST_CASE(
    "an mlx entry's hearing is said beside its sight, and a transcription role on one hears as "
    "its provider's rungs say",
    "[commands][check][mlx][audio][m23]") {
    // 53g: an omni model mlx-vlm built hears through it; M23 says so where
    // its sight is said, by the same file facts `accepts_audio` reads.
    const Install install;
    install.seed();
    write_fake_mlx_runtime(install);
    (void)apogee::harness::seed_data_directory(install.root);
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml",
                  "models:\n  default: chat\n  default_transcription: local\n" +
                      mlx_entry(install) + "  chat:\n    type: mock\n");
    load_into(inputs);
    inputs.host_target = "macos-arm64";
    install.write("mlx-model/config.json", apogee::testing::kGemma4Config);
    install.write("mlx-model/processor_config.json", "{}");
    install.write("mlx-model/apogee-snapshot.json",
                  R"({"source": "convert", "transform": "mlx_vlm.convert 4bit", "files": [], )"
                  R"("kind": "vision"})");
    install_distribution(install, "mlx_vlm", "mlx-vlm", "0.6.1");
    const auto rows = [&inputs] {
        const CheckReport report = run_checks(inputs);
        INFO(render_report(report, false));
        const apogee::commands::CheckRow* entry = row_with(report, "backend: local");
        const apogee::commands::CheckRow* pointer =
            row_in(report, "Config", "default_transcription");
        const apogee::commands::CheckRow* audio = row_in(report, "Attachments", "audio");
        REQUIRE(entry != nullptr);
        REQUIRE(pointer != nullptr);
        REQUIRE(audio != nullptr);
        return std::tuple{*entry, *pointer, *audio};
    };
    {
        // An mlx-vlm without its type's module: the tower said, and why not.
        const auto [entry, pointer, audio] = rows();
        CHECK(entry.status == Status::Ok);
        CHECK(entry.detail.find("; a vision model, reading images through mlx-vlm; it has an "
                                "audio tower, but does not hear recordings as they are -- no "
                                "mlx-vlm module for its type: the installed mlx-vlm 0.6.1 has no "
                                "module for its type, gemma4, so it cannot build the model to "
                                "hear with -- apogee train setup --with mlx-vlm; its runtime is "
                                "present") != std::string::npos);
        CHECK(pointer.status == Status::Warn);
        CHECK(pointer.detail.starts_with("local -- no mlx-vlm module for its type: "));
        CHECK(pointer.remedy == "apogee train setup --with mlx-vlm");
        CHECK(audio.detail.find("transcribed by local") == std::string::npos);
    }
    install.write(site_of(install).lexically_relative(install.root) / "mlx_vlm" / "models" /
                      "gemma4" / "__init__.py",
                  "");
    {
        const auto [entry, pointer, audio] = rows();
        CHECK(entry.detail.find("; it hears recordings as they are, through mlx-vlm; its runtime "
                                "is present") != std::string::npos);
        CHECK(pointer.status == Status::Ok);
        CHECK(pointer.detail == "local");
        CHECK(audio.detail.starts_with("transcribed by local"));
    }
    // mlx-vlm's build of a set that only sees: no tower, so no hearing said.
    install.write("mlx-model/config.json", apogee::testing::kQwen3VlConfig);
    install.write(site_of(install).lexically_relative(install.root) / "mlx_vlm" / "models" /
                      "qwen3_vl" / "__init__.py",
                  "");
    {
        const auto [entry, pointer, audio] = rows();
        CHECK(entry.detail.find("hear") == std::string::npos);
        CHECK(pointer.status == Status::Warn);
        CHECK(pointer.detail.starts_with("local -- no audio tower: its config.json declares none"));
    }
}

#if !defined(_WIN32)
TEST_CASE("the MLX rows read files and start no Python: neither the environment's nor PATH's",
          "[commands][check][mlx][m23]") {
    // The rows' one rule (27a, M23): what is installed, and at what version
    // or commit, is read from files. Here every interpreter that could be
    // asked leaves a mark if it runs at all.
    const Install install;
    install.seed();
    write_fake_mlx_runtime(install);
    (void)apogee::harness::seed_data_directory(install.root);
    const std::filesystem::path mark = install.root / "a-python-ran";
    const std::string marker = "#!/bin/sh\n/usr/bin/touch '" + mark.string() + "'\n";
    const apogee::testing::TempDir path{"check-python-" + std::to_string(std::random_device{}())};
    for (const std::filesystem::path& python :
         {venv_of(install) / "bin" / "python", path.path() / "python3", path.path() / "python"}) {
        std::filesystem::create_directories(python.parent_path());
        std::ofstream{python, std::ios::binary} << marker;
        std::filesystem::permissions(python, std::filesystem::perms::owner_all);
    }
    const apogee::testing::EnvGuard on_path{"PATH", path.path().string()};
    install.write("training/venv/pyvenv.cfg", "home = /x\nversion = 3.12.13\n");
    install_distribution(install, "mlx_lm", "mlx-lm", "0.32.0");
    install_distribution(install, "mlx_vlm", "mlx-vlm", "0.3.9");
    install_distribution(install, "mlx_embeddings", "mlx-embeddings", "0.1.0");
    install_distribution(install, "mlx_video", "mlx-video", "0.1.0", std::string{kPinnedCommit});
    install_distribution(install, "mlx_audio", "mlx-audio", "0.6.1");
    CheckInputs inputs = inputs_for(install);
    install.write(
        "config/config.yaml",
        "models:\n  default: local\n  default_transcription: local\n" + mlx_entry(install));
    load_into(inputs);
    inputs.host_target = "macos-arm64";
    const CheckReport report = run_checks(inputs);
    INFO(render_report(report, false));
    // Every row there, each read: the warning and the versions prove it.
    const apogee::commands::CheckRow* vision = row_in(report, "MLX", "vision");
    const apogee::commands::CheckRow* video = row_in(report, "MLX", "video");
    const apogee::commands::CheckRow* voice = row_in(report, "MLX", "voice");
    const apogee::commands::CheckRow* entry = row_with(report, "backend: local");
    REQUIRE(vision != nullptr);
    REQUIRE(video != nullptr);
    REQUIRE(voice != nullptr);
    REQUIRE(entry != nullptr);
    CHECK(vision->status == Status::Warn);
    CHECK(video->status == Status::Ok);
    CHECK(voice->detail.starts_with("mlx-audio 0.6.1 is present"));
    CHECK(entry->status == Status::Ok);
    CHECK_FALSE(std::filesystem::exists(mark));
    // The marker is live: the interpreter it was written into does run.
    const std::string run = "'" + (venv_of(install) / "bin" / "python").string() + "'";
    REQUIRE(std::system(run.c_str()) == 0);  // NOLINT(cert-env33-c)
    CHECK(std::filesystem::exists(mark));
}
#endif

TEST_CASE("a backend's unknown key is a named warning with the key it meant, and it still loads",
          "[commands][check][unknown-keys]") {
    // 55g's typo matrix: `check` said `parses cleanly` and nothing else over
    // each of these, and the entry ran as if they were not there. Now each
    // is a row of its own, the nearest known key suggested -- and only a
    // warning, since an older binary reading a newer release's key must load.
    const std::vector<std::pair<std::string, std::string>> formats{{"config.yaml", R"(backends:
  m:
    type: mock
    model: m
    adaptors: [{path: /a}]
    drafter: /models/drafter
    colour_scheme: dark
  api:
    type: mock
    sever_tools: [web_search]
    temprature: 0.2
  clean:
    type: mock
    model: m
)"},
                                                                   {"config.json", R"({
  "backends": {
    "m": {"type": "mock", "model": "m", "adaptors": [{"path": "/a"}],
          "drafter": "/models/drafter", "colour_scheme": "dark"},
    "api": {"type": "mock", "sever_tools": ["web_search"], "temprature": 0.2},
    "clean": {"type": "mock", "model": "m"}
  }
}
)"}};
    for (const auto& [file, text] : formats) {
        INFO(file);
        Install install;
        install.seed();
        CheckInputs inputs = inputs_for(install);
        inputs.config_path = install.root / "config" / file;
        install.write("config/" + file, text);
        load_into(inputs);
        REQUIRE(inputs.config_error.empty());

        const CheckReport report = run_checks(inputs);
        const auto unknown = [&report](std::string_view backend, std::string_view key) {
            const std::string name = "backend: " + std::string{backend};
            const std::string said = "unknown key '" + std::string{key} + "'";
            const auto found = std::ranges::find_if(report.rows, [&](const auto& row) {
                return row.name == name && row.detail.find(said) != std::string::npos;
            });
            return found == report.rows.end() ? nullptr : &*found;
        };
        for (const auto& [backend, key, meant] :
             std::vector<std::tuple<std::string, std::string, std::string>>{
                 {"m", "adaptors", "adapters"},
                 {"m", "drafter", "draft"},
                 {"api", "sever_tools", "server_tools"},
                 {"api", "temprature", "temperature"}}) {
            INFO(key);
            const apogee::commands::CheckRow* row = unknown(backend, key);
            REQUIRE(row != nullptr);
            CHECK(row->status == Status::Warn);
            CHECK(row->section == "Config");
            CHECK(row->detail == "unknown key '" + key +
                                     "' -- no backend reads it, so it does nothing; did you "
                                     "mean '" +
                                     meant + "'?");
            CHECK(row->remedy == "rename it '" + meant + "' in " + file);
        }
        // A key near nothing known is named with no guess.
        const apogee::commands::CheckRow* stranger = unknown("m", "colour_scheme");
        REQUIRE(stranger != nullptr);
        CHECK(stranger->status == Status::Warn);
        CHECK(stranger->detail.find("did you mean") == std::string::npos);
        CHECK(stranger->remedy == "remove it from " + file +
                                      " ('apogee config set-backend --help' lists a backend's "
                                      "fields)");
        // An entry with none has no such row; nothing fails over them.
        CHECK(std::ranges::none_of(report.rows, [](const auto& row) {
            return row.name == "backend: clean" && row.detail.starts_with("unknown key");
        }));
        CHECK(report.count(Status::Fail) == 0);
        CHECK(std::ranges::count_if(report.rows, [](const auto& row) {
                  return row.detail.starts_with("unknown key");
              }) == 5);
    }
}

TEST_CASE("an unknown key whose twin the entry already sets is removed, never renamed into it",
          "[commands][check][unknown-keys]") {
    // 57f, finding 3: a stray `Model` beside the entry's own `model` was told
    // `rename it 'model'`, and following that wrote `model` twice -- which
    // the JSONC loader refuses, so no command loaded the config. Now the row
    // says the entry already sets it and the remedy removes the stray key; a
    // lone `Model` keeps the rename; and two typos of one key are not both
    // renamed into it.
    const std::string text = R"({
  "backends": {
    "twin": {
      "type": "mock",
      "model": "x",
      "Model": "y"
    },
    "lone": {
      "type": "mock",
      "Model": "y"
    },
    "pair": {
      "type": "mock",
      "Model": "y",
      "modle": "z"
    }
  }
}
)";
    const std::string file = "config.json";
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    inputs.config_path = install.root / "config" / file;
    install.write("config/" + file, text);
    load_into(inputs);
    REQUIRE(inputs.config_error.empty());
    const CheckReport report = run_checks(inputs);
    const auto rows_of = [&report](std::string_view backend) {
        std::vector<apogee::commands::CheckRow> rows;
        for (const auto& row : report.rows) {
            if (row.name == "backend: " + std::string{backend} &&
                row.detail.starts_with("unknown key")) {
                rows.push_back(row);
            }
        }
        return rows;
    };

    const std::vector<apogee::commands::CheckRow> twin = rows_of("twin");
    REQUIRE(twin.size() == 1);
    CHECK(twin.front().status == Status::Warn);
    CHECK(twin.front().detail ==
          "unknown key 'Model' -- no backend reads it, so it does nothing; the entry already "
          "sets 'model'");
    CHECK(twin.front().remedy == "remove 'Model' from config.json");

    const std::vector<apogee::commands::CheckRow> lone = rows_of("lone");
    REQUIRE(lone.size() == 1);
    CHECK(lone.front().detail ==
          "unknown key 'Model' -- no backend reads it, so it does nothing; did you mean "
          "'model'?");
    CHECK(lone.front().remedy == "rename it 'model' in config.json");

    const std::vector<apogee::commands::CheckRow> pair = rows_of("pair");
    REQUIRE(pair.size() == 2);
    for (const auto& row : pair) {
        INFO(row.detail);
        CHECK(row.detail.ends_with("did you mean 'model'?"));
        CHECK(row.remedy ==
              "rename one of 'Model' and 'modle' to 'model' in config.json, and remove the other");
    }
    // No row anywhere renames a key into one its entry already writes.
    CHECK(std::ranges::none_of(report.rows, [](const auto& row) {
        return row.name == "backend: twin" && row.remedy.starts_with("rename");
    }));

    // Followed, each remedy leaves a config that loads; the old rename did
    // not.
    const auto without_line = [&text](std::string_view from, std::string_view line) {
        std::string out = text;
        const std::size_t entry = out.find(from);
        const std::size_t at = out.find(line, entry);
        REQUIRE(at != std::string::npos);
        out.erase(at, line.size());
        return out;
    };
    std::string followed = without_line("\"twin\"", ",\n      \"Model\": \"y\"");
    {
        const std::size_t lone_at = followed.find("\"Model\"", followed.find("\"lone\""));
        followed.replace(lone_at, 7, "\"model\"");
        const std::size_t pair_at = followed.find("\"Model\"", followed.find("\"pair\""));
        followed.replace(pair_at, 7, "\"model\"");
        const std::string modle = ",\n      \"modle\": \"z\"";
        followed.erase(followed.find(modle), modle.size());
    }
    const apogee::harness::Config loaded = apogee::harness::parse_config(followed, file);
    for (const char* name : {"twin", "lone", "pair"}) {
        INFO(name);
        CHECK(loaded.find_backend(name)->unknown_keys.empty());
    }
    CHECK(loaded.find_backend("twin")->model == "x");
    std::string renamed = text;
    renamed.replace(renamed.find("\"Model\"", renamed.find("\"twin\"")), 7, "\"model\"");
    CHECK_THROWS_WITH(apogee::harness::parse_config(renamed, file),
                      Catch::Matchers::ContainsSubstring("appears twice"));
}

// ---------------------------------------------------------------------------
// The Xcode section (56d): the two routes joining Apogee and Xcode, read from
// Xcode's own command-line tools -- every case Ok or Skipped, never a warning,
// so a Mac with no Xcode stays green (M11).
// ---------------------------------------------------------------------------

namespace {

using apogee::testing::FakeXcode;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::StartsWith;

/// The Xcode section's rows, in order, as copies.
[[nodiscard]] std::vector<apogee::commands::CheckRow> xcode_section(const CheckReport& report) {
    std::vector<apogee::commands::CheckRow> rows;
    for (const apogee::commands::CheckRow& row : report.rows) {
        if (row.section == "Xcode") {
            rows.push_back(row);
        }
    }
    return rows;
}

/// The Xcode section a scripted probe gives on macOS.
[[nodiscard]] std::vector<apogee::commands::CheckRow> xcode_rows(
    const Install& install, std::optional<apogee::platform::XcodeFacts> facts, std::string why = {},
    apogee::harness::Config config = {}) {
    CheckInputs inputs = inputs_for(install);
    inputs.host_target = "macos-arm64";
    if (!config.mcp_servers.empty()) {
        inputs.config = std::move(config);
        inputs.config_missing = false;
    }
    inputs.xcode_probe = [facts,
                          why](std::string& error) -> std::optional<apogee::platform::XcodeFacts> {
        if (!facts.has_value()) {
            error = why;
        }
        return facts;
    };
    return xcode_section(run_checks(inputs));
}

[[nodiscard]] apogee::platform::XcodeFacts an_xcode(std::string version, std::string build,
                                                    bool bridge) {
    apogee::platform::XcodeFacts facts;
    facts.install = apogee::platform::XcodeInstall::Xcode;
    facts.developer_dir = "/Applications/Xcode.app/Contents/Developer";
    facts.version = std::move(version);
    facts.build = std::move(build);
    if (bridge) {
        facts.mcpbridge = "/Applications/Xcode.app/Contents/Developer/usr/bin/mcpbridge";
    }
    return facts;
}

[[nodiscard]] std::vector<std::string> names_of(
    const std::vector<apogee::commands::CheckRow>& rows) {
    std::vector<std::string> names;
    for (const apogee::commands::CheckRow& row : rows) {
        names.push_back(row.name);
    }
    return names;
}

/// No row warns or fails: Xcode is optional.
void never_warns(const std::vector<apogee::commands::CheckRow>& rows) {
    for (const apogee::commands::CheckRow& row : rows) {
        INFO(row.name << ": " << row.detail);
        CHECK((row.status == Status::Ok || row.status == Status::Skipped));
    }
}

}  // namespace

TEST_CASE("Xcode 27.1 gives the bridge, the agents and the approval", "[commands][check][xcode]") {
    const Install install;
    const std::vector<apogee::commands::CheckRow> rows =
        xcode_rows(install, an_xcode("27.1", "27A9275", true));
    REQUIRE(names_of(rows) ==
            std::vector<std::string>{"xcode", "mcpbridge", "acp agents", "approval"});
    never_warns(rows);
    CHECK(rows[0].status == Status::Ok);
    CHECK(rows[0].detail == "Xcode 27.1 (27A9275), /Applications/Xcode.app/Contents/Developer");
    CHECK(rows[1].status == Status::Ok);
    CHECK_THAT(rows[1].detail, ContainsSubstring("apogee mcp create xcode --from xcode"));
    // What check cannot see, said in words.
    CHECK_THAT(rows[1].detail,
               ContainsSubstring("\"Allow External Agents to Use Xcode Tools\" is on, which "
                                 "check cannot see"));
    CHECK(rows[2].status == Status::Ok);
    CHECK_THAT(rows[2].detail, ContainsSubstring("Xcode 27.1 hosts ACP agents"));
    CHECK_THAT(rows[2].detail,
               ContainsSubstring("Settings › Intelligence › Agents › Add an Agent"));
    CHECK_THAT(rows[2].detail, ContainsSubstring("apogee acp registration"));
    CHECK(rows[3].status == Status::Ok);
    CHECK(rows[3].detail == apogee::operations::kXcodeApproval);
}

TEST_CASE("an older Xcode skips what it cannot do, and a bridge registered is named",
          "[commands][check][xcode]") {
    const Install install;
    // 26.4: the bridge, no agents.
    std::vector<apogee::commands::CheckRow> rows =
        xcode_rows(install, an_xcode("26.4", "17E192", true));
    REQUIRE(names_of(rows) ==
            std::vector<std::string>{"xcode", "mcpbridge", "acp agents", "approval"});
    never_warns(rows);
    CHECK(rows[1].status == Status::Ok);
    CHECK(rows[2].status == Status::Skipped);
    CHECK_THAT(rows[2].detail, ContainsSubstring("needs Xcode 26.6 or later"));

    // 26.2: neither, so no approval to speak of.
    rows = xcode_rows(install, an_xcode("26.2", "17C52", false));
    REQUIRE(names_of(rows) == std::vector<std::string>{"xcode", "mcpbridge", "acp agents"});
    never_warns(rows);
    CHECK(rows[0].status == Status::Ok);
    CHECK(rows[1].status == Status::Skipped);
    CHECK_THAT(rows[1].detail, ContainsSubstring("Xcode 26.2 (17C52) has no mcpbridge"));
    CHECK_THAT(rows[1].detail, ContainsSubstring("need Xcode 26.3 or later"));
    CHECK(rows[2].status == Status::Skipped);

    // A server already running the bridge is named, not offered again.
    apogee::harness::Config config;
    config.mcp_servers["tools"] = apogee::harness::McpServerConfig{
        .command = "/usr/bin/xcrun", .args = {"mcpbridge"}, .env = {}, .enabled = true};
    rows = xcode_rows(install, an_xcode("27.1", "27A9275", true), {}, config);
    CHECK_THAT(rows[1].detail, ContainsSubstring("registered as 'tools'"));
    CHECK_THAT(rows[1].detail, !ContainsSubstring("mcp create"));
}

TEST_CASE("no Xcode, the Command Line Tools or a probe that would not answer is one skipped row",
          "[commands][check][xcode]") {
    const Install install;
    // Not installed: what it is for, nothing to do.
    std::vector<apogee::commands::CheckRow> rows =
        xcode_rows(install, apogee::platform::XcodeFacts{});
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].name == "xcode");
    CHECK(rows[0].status == Status::Skipped);
    CHECK(rows[0].detail ==
          "not installed -- needed only to use Apogee from Xcode, or Xcode's tools from Apogee");
    CHECK(rows[0].remedy.empty());

    // The Command Line Tools: the remedy names Xcode only when it is there.
    apogee::platform::XcodeFacts tools;
    tools.install = apogee::platform::XcodeInstall::CommandLineTools;
    tools.developer_dir = "/Library/Developer/CommandLineTools";
    rows = xcode_rows(install, tools);
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].status == Status::Skipped);
    CHECK_THAT(rows[0].detail, ContainsSubstring("only the Command Line Tools are selected "
                                                 "(/Library/Developer/CommandLineTools)"));
    CHECK(rows[0].remedy.empty());
    tools.xcode_app = "/Applications/Xcode.app";
    rows = xcode_rows(install, tools);
    CHECK(rows[0].remedy == "sudo xcode-select -s /Applications/Xcode.app");

    // An Xcode deleted while selected.
    apogee::platform::XcodeFacts gone;
    gone.install = apogee::platform::XcodeInstall::Missing;
    gone.developer_dir = "/Applications/Old.app/Contents/Developer";
    rows = xcode_rows(install, gone);
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].status == Status::Skipped);
    CHECK_THAT(rows[0].detail, ContainsSubstring("/Applications/Old.app/Contents/Developer, is "
                                                 "not there"));

    // A probe that would not answer: skipped with why, never a pass.
    rows = xcode_rows(install, std::nullopt, "xcrun took longer than 5 seconds");
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].status == Status::Skipped);
    CHECK(rows[0].detail ==
          "could not ask Xcode's command-line tools -- xcrun took longer than 5 seconds");
}

TEST_CASE("off macOS the Xcode section is one skipped row and nothing is asked",
          "[commands][check][xcode]") {
    const Install install;
    CheckInputs inputs = inputs_for(install);
    inputs.host_target = "linux-x64";
    bool asked = false;
    inputs.xcode_probe = [&asked](std::string&) -> std::optional<apogee::platform::XcodeFacts> {
        asked = true;
        return std::nullopt;
    };
    const CheckReport report = run_checks(inputs);
    const std::vector<apogee::commands::CheckRow> rows = xcode_section(report);
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].name == "xcode");
    CHECK(rows[0].status == Status::Skipped);
    CHECK_THAT(rows[0].detail, ContainsSubstring("Xcode runs on macOS only"));
    CHECK_FALSE(asked);
}

TEST_CASE("a fresh install on a Mac with no Xcode still ends green", "[commands][check][xcode]") {
    // M11: Xcode is optional. Seeded as an install leaves it, the one row
    // the section has is a skip, and the report passes.
    Install install;
    install.seed();
    REQUIRE(apogee::harness::seed_data_directory(install.root).ok());
    CheckInputs inputs = inputs_for(install);
    inputs.host_target = "macos-arm64";
    const CheckReport report = run_checks(inputs);
    const std::vector<apogee::commands::CheckRow> rows = xcode_section(report);
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].status == Status::Skipped);
    INFO(render_report(report, false));
    CHECK(report.count(Status::Fail) == 0);
}

TEST_CASE("the Xcode rows through the real probe, stub tools on a PATH without /usr/bin",
          "[commands][check][xcode][child]") {
    if (!apogee::platform::supports_child_processes()) {
        SKIP("no child processes on this platform");
    }
    const Install install;
    const auto real = [&install](std::chrono::milliseconds bound = std::chrono::seconds{5}) {
        CheckInputs inputs = inputs_for(install);
        inputs.host_target = "macos-arm64";
        if (bound == std::chrono::seconds{5}) {
            inputs.xcode_probe = nullptr;  // the probe check runs
        } else {
            inputs.xcode_probe = [bound](std::string& error) {
                return apogee::platform::xcode_facts(
                    apogee::platform::CapturedLimits{.timeout = bound}, error);
            };
        }
        return xcode_section(run_checks(inputs));
    };
    {
        const FakeXcode fake;
        fake.xcode("27.1", "27A9275", true);
        const std::vector<apogee::commands::CheckRow> rows = real();
        REQUIRE(names_of(rows) ==
                std::vector<std::string>{"xcode", "mcpbridge", "acp agents", "approval"});
        CHECK(rows[0].detail == "Xcode 27.1 (27A9275), " + fake.developer_dir().string());
        never_warns(rows);
    }
    {
        const FakeXcode fake;
        fake.xcode("26.2", "17C52", false);
        const std::vector<apogee::commands::CheckRow> rows = real();
        REQUIRE(names_of(rows) == std::vector<std::string>{"xcode", "mcpbridge", "acp agents"});
        CHECK(rows[1].status == Status::Skipped);
        CHECK(rows[2].status == Status::Skipped);
    }
    {
        // Absent: xcode-select fails, and xcrun is never run.
        const FakeXcode fake;
        const std::vector<apogee::commands::CheckRow> rows = real();
        REQUIRE(rows.size() == 1);
        CHECK_THAT(rows[0].detail, StartsWith("not installed"));
        CHECK(fake.logged() == "xcode-select -p\n");
    }
    {
        const FakeXcode fake;
        fake.command_line_tools();
        const std::vector<apogee::commands::CheckRow> rows = real();
        REQUIRE(rows.size() == 1);
        CHECK_THAT(rows[0].detail, StartsWith("only the Command Line Tools are selected"));
        CHECK(fake.logged() == "xcode-select -p\n");
    }
    {
        // A tool that never answers: a skipped row inside the bound.
        const FakeXcode fake;
        fake.xcode("27.1", "27A9275", true);
        fake.slow("xcrun");
        const auto started = std::chrono::steady_clock::now();
        const std::vector<apogee::commands::CheckRow> rows = real(std::chrono::seconds{1});
        CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds{4});
        REQUIRE(rows.size() == 1);
        CHECK(rows[0].status == Status::Skipped);
        CHECK_THAT(rows[0].detail, ContainsSubstring("xcrun took longer than 1 seconds"));
    }
}

TEST_CASE("check's Xcode rows reach its document, and a stub's stderr reaches neither stream",
          "[commands][check][xcode][child]") {
    if (!apogee::platform::supports_child_processes()) {
        SKIP("no child processes on this platform");
    }
    const apogee::testing::CliHome home{"backends:\n  local:\n    type: mock\n"};
    const FakeXcode fake;
    fake.xcode("27.1", "27A9275", true);
    std::string out;
    std::string err;
    // Below the run's own capture: a stub that inherited descriptor 2 would
    // write there, never into `err`, so the descriptors are read too.
    std::string terminal =
        apogee::testing::terminal_output([&] { (void)home.run({"check", "--quiet"}, &out, &err); });
    CHECK_THAT(terminal, !ContainsSubstring("noise nobody should see"));
    CHECK_THAT(out + err, !ContainsSubstring("noise nobody should see"));
    terminal = apogee::testing::terminal_output(
        [&] { (void)home.run({"check", "--output-format", "json"}, &out, &err); });
    CHECK_THAT(terminal, !ContainsSubstring("noise nobody should see"));
    CHECK_THAT(out + err, !ContainsSubstring("noise nobody should see"));
    const nlohmann::json document = nlohmann::json::parse(out);
    std::vector<std::string> names;
    for (const nlohmann::json& row : document["rows"]) {
        if (row["section"] == "Xcode") {
            names.push_back(row["name"].get<std::string>());
            CHECK((row["status"] == "ok" || row["status"] == "skipped"));
        }
    }
    if (apogee::platform::host_target().starts_with("macos")) {
        CHECK(names == std::vector<std::string>{"xcode", "mcpbridge", "acp agents", "approval"});
        CHECK_THAT(out, ContainsSubstring("Xcode 27.1 (27A9275)"));
        // The stubs ran, so their silence above is the probe's doing.
        CHECK_THAT(fake.logged(), ContainsSubstring("xcrun xcodebuild -version\n"));
    } else {
        CHECK(names == std::vector<std::string>{"xcode"});
        CHECK(fake.logged().empty());
    }
}

TEST_CASE("check says Windows' code page on Windows alone, warning when it is not UTF-8",
          "[commands][check][utf8][57j]") {
    // 57j: the manifest names UTF-8 the process's code page; a Windows older
    // than 10 version 1903 ignores it, and a non-ASCII argument may not
    // survive there. Said as a warning, never refused -- and on macOS and
    // Linux, with no code page to get wrong, no row at all.
    const Install install;
    install.seed();
    const auto code_page = [&install](std::string target, std::string gap) {
        CheckInputs inputs = inputs_for(install);
        inputs.host_target = std::move(target);
        inputs.encoding_probe = [gap] { return gap; };
        const CheckReport report = run_checks(inputs);
        const apogee::commands::CheckRow* row = row_with(report, "code page");
        return row == nullptr ? std::optional<apogee::commands::CheckRow>{}
                              : std::optional<apogee::commands::CheckRow>{*row};
    };

    const std::optional<apogee::commands::CheckRow> utf8 = code_page("windows-x64", "");
    REQUIRE(utf8.has_value());
    CHECK(utf8->section == "Version");
    CHECK(utf8->status == Status::Ok);
    CHECK(utf8->detail.starts_with("UTF-8"));

    const std::string why = "Windows reads this process's text in code page 1252, not UTF-8";
    const std::optional<apogee::commands::CheckRow> old = code_page("windows-arm64", why);
    REQUIRE(old.has_value());
    CHECK(old->status == Status::Warn);
    CHECK(old->detail == why);
    CHECK(old->remedy.empty());

    CHECK_FALSE(code_page("macos-arm64", why).has_value());
    CHECK_FALSE(code_page("linux-x64", why).has_value());
}

TEST_CASE("the doctor's git row is skipped, saying why, where no program can be started",
          "[commands][check][tools][57k]") {
    // Where this build cannot start a program (Windows, today) the git tools
    // are not offered: "found on PATH" would read as working tools, and
    // "install git" would change nothing. A check that cannot run is skipped.
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", apogee::harness::config_template());
    load_into(inputs);

    inputs.child_processes = false;
    const CheckReport without = run_checks(inputs);
    const apogee::commands::CheckRow* skipped = row_in(without, "Tools", "git");
    REQUIRE(skipped != nullptr);
    CHECK(skipped->status == Status::Skipped);
    CHECK(skipped->detail ==
          "not offered -- this build cannot start other programs on Windows yet, so there are no "
          "git or shell tools");
    CHECK(skipped->remedy.empty());

    inputs.child_processes = true;
    const CheckReport with = run_checks(inputs);
    const apogee::commands::CheckRow* asked = row_in(with, "Tools", "git");
    REQUIRE(asked != nullptr);
    CHECK(asked->status != Status::Skipped);
    CHECK(asked->detail.find("PATH") != std::string::npos);

    // The default is this build's own answer.
    CHECK(CheckInputs{}.child_processes == apogee::platform::supports_child_processes());
}

// --- a backend the editors refuse: every door leads with the rename (CLI-M50) ----------

namespace {

/// A JSONC config -- the format `config init` writes -- holding `backends`
/// as a hand edit leaves them.
[[nodiscard]] std::string jsonc_with(const nlohmann::ordered_json& backends) {
    return "// my config\n" + nlohmann::ordered_json{{"backends", backends}}.dump(2) + "\n";
}

/// The rows `check --output-format json` prints for `home`.
[[nodiscard]] nlohmann::json check_rows(const apogee::testing::CliHome& home) {
    std::string out;
    std::string err;
    (void)home.run({"check", "--output-format", "json"}, &out, &err);
    return nlohmann::json::parse(out).at("rows");
}

/// The row named `name` in `rows`, or null.
[[nodiscard]] nlohmann::json row_named(const nlohmann::json& rows, const std::string& name) {
    for (const nlohmann::json& row : rows) {
        if (row.at("name") == name) {
            return row;
        }
    }
    return nullptr;
}

/// `text` with every `mark` replaced by `value`.
[[nodiscard]] std::string filled(std::string text, const std::string& mark,
                                 const std::string& value) {
    for (std::size_t at = text.find(mark); at != std::string::npos; at = text.find(mark)) {
        text.replace(at, mark.size(), value);
    }
    return text;
}

/// Runs `door` -- one door of a remedy, the commands it chains with ` && `
/// in order -- against `home`: each as the exec line reads it, and
/// `/bin/sh` where this host has one, which must agree, its program word
/// dropped. Every step must exit 0.
void run_door(const apogee::testing::CliHome& home, const std::string& door) {
    for (const std::string& step : apogee::testing::door_steps(door)) {
        INFO("step: " << step);
        apogee::commands::LineTokens tokens = apogee::commands::line_tokens(step);
        REQUIRE(tokens.error.empty());
        if (const std::optional<std::vector<std::string>> sh = apogee::testing::sh_words(step)) {
            CHECK(*sh == tokens.words);
        }
        REQUIRE_FALSE(tokens.words.empty());
        REQUIRE(tokens.words.front() == "apogee");
        tokens.words.erase(tokens.words.begin());
        std::string out;
        std::string err;
        const int code = home.run(tokens.words, &out, &err);
        INFO(out << err);
        CHECK(code == 0);
    }
}

/// The bug as a fixture: hand-written llamacpp backends `-gone` and `a b`
/// whose models are gone, `-bare` naming none, and a plain `gone` beside
/// them, in the JSONC config whose editor never finds a quoted key.
[[nodiscard]] std::unique_ptr<apogee::testing::CliHome> refused_home() {
    return std::make_unique<apogee::testing::CliHome>(
        jsonc_with({{"-gone", {{"type", "llamacpp"}, {"model_path", "/nonexistent-m50/x.gguf"}}},
                    {"a b", {{"type", "llamacpp"}, {"model_path", "/nonexistent-m50/y.gguf"}}},
                    {"-bare", {{"type", "llamacpp"}}},
                    {"gone", {{"type", "llamacpp"}, {"model_path", "/nonexistent-m50/z.gguf"}}}}),
        "config.json");
}

}  // namespace

TEST_CASE("check's doors for a backend the editors refuse rename it first, and each runs",
          "[commands][check][M50]") {
    const std::unique_ptr<apogee::testing::CliHome> home = refused_home();
    const nlohmann::json rows = check_rows(*home);
    const std::vector<std::pair<std::string, std::string>> expected{
        {"-gone",
         "apogee config rename-backend -- -gone <new name> && apogee config set-backend <new name> "
         "--model-path <an existing .gguf> to repoint it, or apogee config rename-backend -- -gone "
         "<new name> && apogee config delete-backend <new name> to remove it"},
        {"a b",
         "apogee config rename-backend \"a b\" <new name> && apogee config set-backend <new name> "
         "--model-path <an existing .gguf> to repoint it, or apogee config rename-backend \"a b\" "
         "<new name> && apogee config delete-backend <new name> to remove it"},
        {"-bare",
         "apogee config rename-backend -- -bare <new name> && apogee config set-backend <new name> "
         "--model-path <file.gguf>"},
        // A plain name's doors beside them, byte for byte.
        {"gone",
         "apogee config set-backend gone --model-path <an existing .gguf> to repoint it, or "
         "apogee config delete-backend gone to remove it"},
    };
    std::string text;
    std::string err;
    (void)home->run({"check", "--no-color"}, &text, &err);
    for (const auto& [name, remedy] : expected) {
        INFO("backend [" << name << "]");
        const nlohmann::json row = row_named(rows, "backend: " + name);
        REQUIRE(row.is_object());
        CHECK(row.value("remedy", "") == remedy);
        // The text report's `run:` line says the same words.
        CHECK(text.find("run: " + remedy + "\n") != std::string::npos);
        if (name == "gone") {
            continue;
        }
        // Each door run alone on the state it was named for, its blanks
        // filled: every step exits 0, and the doctor then fails no row of it.
        for (const std::string& door : apogee::testing::remedy_doors(remedy)) {
            INFO("door: " << door);
            const std::unique_ptr<apogee::testing::CliHome> state = refused_home();
            const std::filesystem::path gguf = state->home() / "models dir" / "m.gguf";
            std::filesystem::create_directories(gguf.parent_path());
            std::ofstream{gguf, std::ios::binary} << apogee::testing::minimal_gguf("llama");
            std::string step = filled(door, "<new name>", "renamed2");
            for (const std::string mark : {"<an existing .gguf>", "<file.gguf>"}) {
                step = filled(step, mark, apogee::harness::shell_word(gguf.string()));
            }
            run_door(*state, step);
            const nlohmann::json after = check_rows(*state);
            CHECK(row_named(after, "backend: " + name).is_null());
            const nlohmann::json renamed = row_named(after, "backend: renamed2");
            CHECK((renamed.is_null() || renamed.at("status") != "fail"));
        }
    }
}

TEST_CASE("in a YAML config a backend outside the name rule is still renamed first",
          "[commands][check][M50]") {
    // One rule, by name, in both formats: the YAML line editor finds a
    // hand-written `qwen@home`, but the door reads neither the config nor
    // its format, and every step it names still runs.
    const auto make = [] {
        return std::make_unique<apogee::testing::CliHome>(
            "backends:\n  qwen@home:\n    type: llamacpp\n    model_path: "
            "/nonexistent-m50/q.gguf\n");
    };
    const std::unique_ptr<apogee::testing::CliHome> home = make();
    const std::string remedy =
        row_named(check_rows(*home), "backend: qwen@home").value("remedy", "");
    CHECK(remedy ==
          "apogee config rename-backend qwen@home <new name> && apogee config set-backend <new "
          "name> --model-path <an existing .gguf> to repoint it, or apogee config rename-backend "
          "qwen@home <new name> && apogee config delete-backend <new name> to remove it");
    const std::vector<std::string> doors = apogee::testing::remedy_doors(remedy);
    REQUIRE(doors.size() == 2U);
    const std::unique_ptr<apogee::testing::CliHome> state = make();
    const std::filesystem::path gguf = state->home() / "m.gguf";
    std::ofstream{gguf, std::ios::binary} << apogee::testing::minimal_gguf("llama");
    run_door(*state, filled(filled(doors.front(), "<new name>", "qwen-home"), "<an existing .gguf>",
                            apogee::harness::shell_word(gguf.string())));
    const apogee::harness::Config after = apogee::harness::load_config(state->config_path());
    CHECK(after.backends.contains("qwen-home"));
    CHECK_FALSE(after.backends.contains("qwen@home"));
}

namespace {

/// DoorHome's scenario in JSONC, its entry named `my local` -- a name the
/// editors refuse -- applying `adapters` (`{loras}` and `{pin}` as there).
struct RefusedDoorHome {
    apogee::testing::CliHome home{"", "config.json"};
    std::filesystem::path base = home.home() / "local" / "m-Q4_K_M.gguf";
    std::string pin = apogee::models::sha256_hex(apogee::testing::minimal_gguf("llama"));
    std::filesystem::path loras = home.home() / "loras";

    explicit RefusedDoorHome(const std::vector<std::pair<std::string, bool>>& adapters) {
        std::filesystem::create_directories(base.parent_path());
        std::ofstream{base, std::ios::binary} << apogee::testing::minimal_gguf("llama");
        std::filesystem::create_directories(loras);
        std::ofstream{loras / "style.gguf", std::ios::binary} << "a style";
        std::ofstream{loras / "tone.gguf", std::ios::binary} << "a tone";
        nlohmann::ordered_json list = nlohmann::ordered_json::array();
        for (const auto& [file, pinned] : adapters) {
            nlohmann::ordered_json adapter{{"path", (loras / file).string()}};
            if (pinned) {
                adapter["base_sha256"] = pin;
            }
            list.push_back(adapter);
        }
        std::ofstream{home.config_path(), std::ios::binary} << jsonc_with(
            {{"my local",
              {{"type", "llamacpp"}, {"model_path", base.string()}, {"adapters", list}}}});
    }
};

}  // namespace

TEST_CASE("an adapter row's doors on a backend the editors refuse rename it first, and each runs",
          "[commands][check][adapters][doors][M50]") {
    const std::vector<std::pair<std::string, std::vector<std::pair<std::string, bool>>>> scenarios{
        {"missing", {{"style.gguf", true}, {"gone.gguf", true}}},
        {"unpinned", {{"style.gguf", true}, {"tone.gguf", false}}},
    };
    for (const auto& [scenario, adapters] : scenarios) {
        INFO(scenario);
        const RefusedDoorHome named{adapters};
        std::vector<nlohmann::json> failing;
        for (const nlohmann::json& row : check_rows(named.home)) {
            if (row.at("section") == "Adapters" && row.at("status") != "ok") {
                failing.push_back(row);
            }
        }
        REQUIRE(failing.size() == 1U);
        const std::string remedy = failing.front().value("remedy", "");
        const std::vector<std::string> doors = apogee::testing::remedy_doors(remedy);
        REQUIRE(doors.size() == 1U);
        CHECK(
            doors.front().starts_with("apogee config rename-backend \"my local\" <new name> && "
                                      "apogee config set-backend <new name> --adapters "));
        const RefusedDoorHome state{adapters};
        run_door(state.home, filled(doors.front(), "<new name>", "my-local"));
        std::size_t passing = 0;
        for (const nlohmann::json& row : check_rows(state.home)) {
            if (row.at("section") == "Adapters") {
                CHECK(row.at("status") == "ok");
                CHECK(row.at("name").get<std::string>().starts_with("my-local: "));
                ++passing;
            }
        }
        CHECK(passing >= 1U);
    }
}

TEST_CASE(
    "the doctor reports the device registry and the TLS key: absent is fine, present "
    "must be private",
    "[commands][check][secrets][devices]") {
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", "backends:\n  mock:\n    type: mock\n");
    load_into(inputs);

    const auto row = [&](std::string_view name) {
        const CheckReport report = run_checks(inputs);
        const auto* found = row_with(report, std::string{name});
        REQUIRE(found != nullptr);
        return *found;
    };
    // Neither exists on a fresh install, and that is an Ok row each.
    CHECK(row("Device registry").status == Status::Ok);
    CHECK(row("Device registry").detail.find("not generated yet") != std::string::npos);
    CHECK(row("TLS key").status == Status::Ok);
    CHECK(row("TLS key").detail.find("not generated yet") != std::string::npos);

    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(inputs.config_path)};
    (void)registry.add("phone", "phone", "apd_check");
    (void)apogee::tls::load_or_create_self_signed(inputs.config_path, "host");
    if (!apogee::harness::supports_private_modes()) {
        CHECK(row("Device registry").status == Status::Skipped);
        CHECK(row("TLS key").status == Status::Skipped);
        return;
    }
    CHECK(row("Device registry").status == Status::Ok);
    CHECK(row("Device registry").detail.find("0600") != std::string::npos);
    CHECK(row("Device registry").detail.find("1 device") != std::string::npos);
    CHECK(row("TLS key").status == Status::Ok);
    CHECK(row("TLS key").detail.find("0600") != std::string::npos);

    const std::filesystem::path devices = apogee::secrets::devices_path(inputs.config_path);
    const std::filesystem::path key = apogee::tls::identity_key_path(inputs.config_path);
    for (const std::filesystem::path& file : {devices, key}) {
        std::filesystem::permissions(file, std::filesystem::perms::group_read,
                                     std::filesystem::perm_options::add);
    }
    CHECK(row("Device registry").status == Status::Fail);
    CHECK(row("TLS key").status == Status::Fail);
    CHECK(row("TLS key").remedy.find("chmod 600") != std::string::npos);

    std::size_t tightened = 0;
    for (const std::string& line : apogee::commands::apply_fixes(inputs)) {
        if ((line.find("devices.json") != std::string::npos ||
             line.find("identity-key.pem") != std::string::npos) &&
            line.find("0600") != std::string::npos) {
            ++tightened;
        }
    }
    CHECK(tightened == 2);
    CHECK(row("Device registry").status == Status::Ok);
    CHECK(row("TLS key").status == Status::Ok);
    // The report never carries a hash or a key.
    const std::string rendered = render_report(run_checks(inputs), false);
    CHECK(rendered.find("PRIVATE KEY") == std::string::npos);
    CHECK(rendered.find(apogee::models::sha256_hex("apd_check")) == std::string::npos);
}

TEST_CASE("the doctor reports the people registry, the owner, and a row bound to an unknown person",
          "[commands][check][secrets][people][63a]") {
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", "backends:\n  mock:\n    type: mock\n");
    load_into(inputs);

    const auto find = [&](std::string_view name) -> std::optional<apogee::commands::CheckRow> {
        const CheckReport report = run_checks(inputs);
        if (const auto* found = row_with(report, std::string{name})) {
            return *found;
        }
        return std::nullopt;
    };
    // Not created until the first add: an Ok row, and no owner row yet.
    REQUIRE(find("People registry").has_value());
    CHECK(find("People registry")->status == Status::Ok);
    CHECK(find("People registry")->detail.find("not created yet") != std::string::npos);
    CHECK_FALSE(find("Server owner").has_value());

    apogee::secrets::PeopleRegistry people{apogee::secrets::people_path(inputs.config_path)};
    const apogee::secrets::Person bob =
        people.add("bob", "family", apogee::secrets::AppScope{.backends = {"mock"}}, true);
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(inputs.config_path)};
    (void)registry.add("Bob's phone", "phone", "apd_bob", bob.id);
    (void)registry.add("stray", "phone", "apd_stray", "p_0123456789abcdef");
    if (!apogee::harness::supports_private_modes()) {
        CHECK(find("People registry")->status == Status::Skipped);
        return;
    }
    CHECK(find("People registry")->status == Status::Ok);
    CHECK(find("People registry")->detail.find("1 member") != std::string::npos);
    REQUIRE(find("Server owner").has_value());
    CHECK(find("Server owner")->status == Status::Ok);
    REQUIRE(find("Unknown person").has_value());
    CHECK(find("Unknown person")->status == Status::Warn);
    CHECK(find("Unknown person")->detail.find("stray") != std::string::npos);
    CHECK(find("Unknown person")->detail.find("Bob's phone") == std::string::npos);

    // Readable by others: a Fail, and --fix tightens it.
    std::filesystem::permissions(people.path(), std::filesystem::perms::group_read,
                                 std::filesystem::perm_options::add);
    CHECK(find("People registry")->status == Status::Fail);
    bool tightened = false;
    for (const std::string& line : apogee::commands::apply_fixes(inputs)) {
        tightened = tightened || (line.find("people.json") != std::string::npos &&
                                  line.find("0600") != std::string::npos);
    }
    CHECK(tightened);
    CHECK(find("People registry")->status == Status::Ok);
}

TEST_CASE("the doctor warns when members are held and tasks.member_slots is 0",
          "[commands][check][people][63e]") {
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml",
                  "backends:\n  mock:\n    type: mock\ntasks:\n  member_slots: 0\n");
    load_into(inputs);
    // No members: nothing to say.
    const CheckReport none = run_checks(inputs);
    CHECK(row_with(none, "Task slots") == nullptr);

    apogee::secrets::PeopleRegistry people{apogee::secrets::people_path(inputs.config_path)};
    (void)people.add("bob", "family", apogee::secrets::AppScope{.backends = {"mock"}}, true);
    const CheckReport report = run_checks(inputs);
    const auto* slots = row_with(report, "Task slots");
    REQUIRE(slots != nullptr);
    CHECK(slots->status == Status::Warn);
    CHECK(slots->detail == "tasks.member_slots is 0 -- every task a member starts is refused");
    CHECK(slots->remedy.find("config set tasks.member_slots 1") != std::string::npos);

    // A pool of one: no row.
    install.write("config/config.yaml", "backends:\n  mock:\n    type: mock\n");
    load_into(inputs);
    const CheckReport pooled = run_checks(inputs);
    CHECK(row_with(pooled, "Task slots") == nullptr);
}

namespace {

/// The Server rows (62a), by detail -- the server's own, not 62g's remote
/// administering row beside them.
std::vector<const apogee::commands::CheckRow*> server_rows(const CheckReport& report) {
    std::vector<const apogee::commands::CheckRow*> rows;
    for (const apogee::commands::CheckRow& row : report.rows) {
        if (row.section == "Server" && row.name != "Remote administering") {
            rows.push_back(&row);
        }
    }
    return rows;
}

apogee::runtime::ServeRecord check_record(long pid, const std::filesystem::path& config) {
    apogee::runtime::ServeRecord record;
    record.pid = pid;
    record.instance = "inst-" + std::to_string(pid);
    record.started = "2026-12-05T10:00:00Z";
    record.address.url = "http://127.0.0.1:" + std::to_string(50000 + pid);
    record.address.port = static_cast<int>(50000 + pid);
    record.admin.token_file = (config.parent_path() / "admin-token").string();
    return record;
}

}  // namespace

TEST_CASE("the Server section: not running on a fresh install, running, and stale",
          "[commands][check][server][62a]") {
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", "backends:\n  local:\n    type: mock\n");
    load_into(inputs);

    {
        const CheckReport report = run_checks(inputs);
        const auto rows = server_rows(report);
        REQUIRE(rows.size() == 1);
        CHECK(rows.front()->status == Status::Ok);
        CHECK(rows.front()->detail.starts_with("not running"));
        CHECK(report.passed());
        // A read makes nothing.
        CHECK_FALSE(std::filesystem::exists(apogee::runtime::records_dir(inputs.config_path)));
    }

    (void)apogee::runtime::write_record(inputs.config_path, check_record(31, inputs.config_path));
    (void)apogee::runtime::write_record(inputs.config_path, check_record(32, inputs.config_path));
    inputs.server_running = [](long pid) { return pid == 31; };
    {
        const CheckReport report = run_checks(inputs);
        const auto rows = server_rows(report);
        REQUIRE(rows.size() == 2);
        CHECK(rows.at(0)->status == Status::Ok);
        CHECK(rows.at(0)->detail ==
              "running, pid 31, http://127.0.0.1:50031, since 2026-12-05T10:00:00Z");
        CHECK(rows.at(1)->status == Status::Warn);
        CHECK(rows.at(1)->detail.starts_with("pid 32 is not running"));
        CHECK(rows.at(1)->remedy.ends_with("check --fix"));
        // check reads; it never deletes.
        CHECK(std::filesystem::exists(apogee::runtime::record_path(inputs.config_path, 32)));
    }

    const std::vector<std::string> fixed = apply_fixes(inputs);
    const bool said = std::ranges::any_of(fixed, [](const std::string& line) {
        return line.starts_with("removed the stale runtime record");
    });
    CHECK(said);
    CHECK_FALSE(std::filesystem::exists(apogee::runtime::record_path(inputs.config_path, 32)));
    CHECK(std::filesystem::exists(apogee::runtime::record_path(inputs.config_path, 31)));
}

TEST_CASE("a runtime record readable beyond its owner warns, and --fix tightens it",
          "[commands][check][server][62a]") {
    if (!apogee::harness::supports_private_modes()) {
        SKIP("no POSIX file modes on this platform");
    }
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", "backends:\n  local:\n    type: mock\n");
    load_into(inputs);
    const std::filesystem::path file =
        apogee::runtime::write_record(inputs.config_path, check_record(41, inputs.config_path));
    const std::filesystem::path dir = apogee::runtime::records_dir(inputs.config_path);
    CHECK((std::filesystem::status(dir).permissions() & std::filesystem::perms::mask) ==
          std::filesystem::perms::owner_all);
    std::filesystem::permissions(file, std::filesystem::perms::group_read,
                                 std::filesystem::perm_options::add);
    std::filesystem::permissions(dir, std::filesystem::perms::others_exec,
                                 std::filesystem::perm_options::add);
    inputs.server_running = [](long) { return true; };
    {
        const CheckReport report = run_checks(inputs);
        const apogee::commands::CheckRow* row = row_with(report, "Runtime records");
        REQUIRE(row != nullptr);
        CHECK(row->status == Status::Warn);
        CHECK(row->remedy.ends_with("check --fix"));
    }
    (void)apply_fixes(inputs);
    CHECK((std::filesystem::status(file).permissions() & std::filesystem::perms::mask) ==
          (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));
    CHECK((std::filesystem::status(dir).permissions() & std::filesystem::perms::mask) ==
          std::filesystem::perms::owner_all);
    const CheckReport after = run_checks(inputs);
    CHECK(row_with(after, "Runtime records") == nullptr);
}

TEST_CASE("check's serve row: defaults, what the file sets, an exposed bind, each bad key",
          "[commands][check][serve][62c]") {
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", "backends:\n  local:\n    type: mock\n");
    load_into(inputs);
    {
        const CheckReport report = run_checks(inputs);
        const auto* row = row_with(report, "serve");
        REQUIRE(row != nullptr);
        CHECK(row->status == Status::Ok);
        CHECK(row->detail == "defaults -- a bare serve listens on 127.0.0.1:8080");
    }

    install.write("config/config.yaml",
                  "backends:\n  local:\n    type: mock\nserve:\n  port: 0\n  tools: true\n"
                  "  bind: 0.0.0.0\n");
    load_into(inputs);
    {
        const CheckReport report = run_checks(inputs);
        const auto* row = row_with(report, "serve");
        REQUIRE(row != nullptr);
        CHECK(row->status == Status::Warn);
        CHECK(row->detail.find("bind 0.0.0.0, port 0, tools") != std::string::npos);
        CHECK(row->detail.find("refuses to start") != std::string::npos);
        CHECK(row->remedy == "apogee config set serve.allow_remote true");
        CHECK(report.passed());
    }

    install.write("config/config.yaml",
                  "backends:\n  local:\n    type: mock\nserve:\n  port: abc\n  frobnicate: 1\n");
    load_into(inputs);
    REQUIRE(inputs.config_error.empty());
    const CheckReport report = run_checks(inputs);
    std::vector<std::string> warned;
    for (const apogee::commands::CheckRow& row : report.rows) {
        if (row.name == "serve" && row.status == Status::Warn) {
            warned.push_back(row.detail);
        }
    }
    REQUIRE(warned.size() == 2);
    CHECK(warned[0].starts_with("serve.port: "));
    CHECK(warned[1].starts_with("serve.frobnicate: "));
    CHECK(report.count(Status::Fail) == 0);
}

TEST_CASE("check's serve row stands on a config with no backends yet",
          "[commands][check][serve][62c]") {
    // A fresh install sets serve before it has a backend: the row is said
    // all the same, and a bad stored value is still named.
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", "serve:\n  port: abc\n");
    load_into(inputs);
    REQUIRE(inputs.config_error.empty());
    const CheckReport report = run_checks(inputs);
    REQUIRE(row_with(report, "serve") != nullptr);
    std::vector<std::string> warned;
    for (const apogee::commands::CheckRow& row : report.rows) {
        if (row.name == "serve" && row.status == Status::Warn) {
            warned.push_back(row.detail);
        }
    }
    REQUIRE(warned.size() == 1);
    CHECK(warned[0].starts_with("serve.port: "));
}

TEST_CASE("the Background service row: not installed, stopped, running, stale -- no launchctl",
          "[commands][check][server][serve_service]") {
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", "backends:\n  local:\n    type: mock\n");
    load_into(inputs);
    const auto service_row = [](const CheckReport& report) -> const apogee::commands::CheckRow* {
        for (const apogee::commands::CheckRow& row : report.rows) {
            if (row.name == "Background service") {
                return &row;
            }
        }
        return nullptr;
    };
    // Unset, as on Linux and Windows: no row.
    CHECK(service_row(run_checks(inputs)) == nullptr);

    inputs.service_agents_dir = install.root / "LaunchAgents";
    {
        const CheckReport report = run_checks(inputs);
        const auto* row = service_row(report);
        REQUIRE(row != nullptr);
        CHECK(row->status == Status::Ok);
        CHECK(row->detail.starts_with("not installed"));
    }

    const std::string label = apogee::operations::service_label(apogee::harness::baked_channel());
    const std::filesystem::path binary = install.root / "apogee-binary";
    std::ofstream{binary} << "x";
    apogee::platform::LaunchAgent agent;
    agent.label = label;
    agent.program_arguments = {binary.string(), "serve"};
    agent.working_directory = install.root;
    std::filesystem::create_directories(inputs.service_agents_dir);
    std::ofstream{inputs.service_agents_dir / (label + ".plist")}
        << apogee::platform::render_plist(agent);
    inputs.server_running = [](long pid) { return pid == 51; };
    {
        const CheckReport report = run_checks(inputs);
        const auto* row = service_row(report);
        REQUIRE(row != nullptr);
        CHECK(row->status == Status::Ok);
        CHECK(row->detail.starts_with("installed, not running"));
    }
    apogee::runtime::ServeRecord record = check_record(51, inputs.config_path);
    record.managed_by = label;
    (void)apogee::runtime::write_record(inputs.config_path, record);
    {
        const CheckReport report = run_checks(inputs);
        const auto* row = service_row(report);
        REQUIRE(row != nullptr);
        CHECK(row->detail.starts_with("running, " + label + ", pid 51"));
    }
    std::filesystem::remove(binary);
    {
        const CheckReport report = run_checks(inputs);
        const auto* row = service_row(report);
        REQUIRE(row != nullptr);
        CHECK(row->status == Status::Warn);
        CHECK(row->detail.find("binary that is gone") != std::string::npos);
        CHECK(row->remedy.ends_with("serve service install --replace"));
    }
}

TEST_CASE("check's Audit row: nothing yet, private days, a loose file --fix tightens",
          "[commands][check][audit][62f]") {
    if (!apogee::harness::supports_private_modes()) {
        SKIP("no POSIX file modes on this platform");
    }
    Install install;
    install.seed();
    const apogee::testing::EnvGuard home{"APOGEE_HOME", install.root.string()};
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml",
                  "backends:\n  local:\n    type: mock\naudit:\n  keep_days: 30\n");
    load_into(inputs);
    const std::filesystem::path dir = apogee::harness::audit_dir();
    {
        const CheckReport report = run_checks(inputs);
        const apogee::commands::CheckRow* row = row_with(report, "Audit");
        REQUIRE(row != nullptr);
        CHECK(row->status == Status::Ok);
        INFO(row->detail);
        CHECK(row->detail.starts_with("nothing recorded yet -- kept 30 days"));
    }
    std::filesystem::create_directories(dir);
    std::filesystem::permissions(dir, std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace);
    for (const char* day : {"2026-12-01", "2026-12-05"}) {
        const std::filesystem::path file = dir / apogee::audit::day_file_name(day);
        std::ofstream(file) << "{}\n";
        std::filesystem::permissions(
            file, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
            std::filesystem::perm_options::replace);
    }
    {
        const CheckReport report = run_checks(inputs);
        const apogee::commands::CheckRow* row = row_with(report, "Audit");
        REQUIRE(row != nullptr);
        CHECK(row->status == Status::Ok);
        CHECK(row->detail.starts_with("private, kept 30 days: 2 days, 2026-12-01 to 2026-12-05"));
    }
    const std::filesystem::path loose = dir / apogee::audit::day_file_name("2026-12-05");
    std::filesystem::permissions(loose, std::filesystem::perms::others_read,
                                 std::filesystem::perm_options::add);
    std::filesystem::permissions(dir, std::filesystem::perms::group_exec,
                                 std::filesystem::perm_options::add);
    {
        const CheckReport report = run_checks(inputs);
        const apogee::commands::CheckRow* row = row_with(report, "Audit");
        REQUIRE(row != nullptr);
        CHECK(row->status == Status::Warn);
        CHECK(row->remedy.ends_with("check --fix"));
    }
    (void)apply_fixes(inputs);
    CHECK((std::filesystem::status(loose).permissions() & std::filesystem::perms::mask) ==
          (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));
    CHECK((std::filesystem::status(dir).permissions() & std::filesystem::perms::mask) ==
          std::filesystem::perms::owner_all);
    const CheckReport fixed = run_checks(inputs);
    REQUIRE(row_with(fixed, "Audit") != nullptr);
    CHECK(row_with(fixed, "Audit")->status == Status::Ok);
}

TEST_CASE("the Remote administering row: local only, then the marked devices by name, Ok both",
          "[commands][check][server][62g]") {
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", "backends:\n  local:\n    type: mock\n");
    load_into(inputs);
    const auto admin_row = [&inputs]() {
        const CheckReport report = run_checks(inputs);
        for (const apogee::commands::CheckRow& row : report.rows) {
            if (row.name == "Remote administering") {
                return row;
            }
        }
        FAIL("no Remote administering row");
        return apogee::commands::CheckRow{};
    };
    // No registry at all: local only, and nothing is made.
    const std::filesystem::path devices = apogee::secrets::devices_path(inputs.config_path);
    CHECK(admin_row().status == Status::Ok);
    CHECK(admin_row().section == "Server");
    CHECK(admin_row().detail.starts_with("local only"));
    CHECK_FALSE(std::filesystem::exists(devices));

    apogee::secrets::DeviceRegistry registry{devices};
    (void)registry.add("dev", "desktop", "apd_check-62g-dev");
    (void)registry.add("phone", "phone", "apd_check-62g-phone");
    CHECK(admin_row().detail.starts_with("local only"));
    REQUIRE(registry.set_admin("dev", true).changed);
    CHECK(admin_row().status == Status::Ok);
    CHECK(admin_row().detail == "allowed from 1 device (dev)");
    REQUIRE(registry.set_admin("phone", true).changed);
    CHECK(admin_row().detail == "allowed from 2 devices (dev, phone)");
    CHECK(run_checks(inputs).passed());
    CHECK(render_report(run_checks(inputs), false).find("apd_check") == std::string::npos);
}

TEST_CASE("the doctor has one row per member whose root is kept, owner-only, and --fix tightens it",
          "[commands][check][people][63b]") {
    Install install;
    install.seed();
    CheckInputs inputs = inputs_for(install);
    install.write("config/config.yaml", "backends:\n  mock:\n    type: mock\n");
    load_into(inputs);
    const auto find = [&](std::string_view name) -> std::optional<apogee::commands::CheckRow> {
        const CheckReport report = run_checks(inputs);
        if (const auto* found = row_with(report, std::string{name})) {
            return *found;
        }
        return std::nullopt;
    };
    apogee::secrets::PeopleRegistry people{apogee::secrets::people_path(inputs.config_path)};
    const apogee::secrets::Person alice =
        people.add("alice", "family", apogee::secrets::AppScope{.backends = {"mock"}}, true);
    // Nothing kept yet: a row saying so.
    REQUIRE(find("Person alice").has_value());
    CHECK(find("Person alice")->status == Status::Ok);
    CHECK(find("Person alice")->detail.find("nothing kept yet") != std::string::npos);

    const std::filesystem::path root = inputs.home / "people" / alice.id;
    for (const apogee::harness::LayoutEntry& row : apogee::harness::personal_rows()) {
        std::filesystem::create_directories(root / row.relative_path);
        std::filesystem::permissions(root / row.relative_path, std::filesystem::perms::owner_all,
                                     std::filesystem::perm_options::replace);
    }
    std::filesystem::permissions(root, std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace);
    std::filesystem::permissions(root.parent_path(), std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace);
    if (!apogee::harness::supports_private_modes()) {
        CHECK(find("Person alice")->status == Status::Skipped);
        return;
    }
    CHECK(find("Person alice")->status == Status::Ok);
    CHECK(find("Person alice")->detail.find("0700") != std::string::npos);

    // A row readable by others: a Fail, and --fix tightens it.
    std::filesystem::permissions(root / "sessions", std::filesystem::perms::group_read,
                                 std::filesystem::perm_options::add);
    CHECK(find("Person alice")->status == Status::Fail);
    CHECK(find("Person alice")->detail.find("sessions") != std::string::npos);
    bool tightened = false;
    for (const std::string& line : apogee::commands::apply_fixes(inputs)) {
        tightened = tightened || line.find((root / "sessions").string()) != std::string::npos;
    }
    CHECK(tightened);
    CHECK(find("Person alice")->status == Status::Ok);
}
