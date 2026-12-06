#pragma once

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "backends/provider_status.h"
#include "cli/command.h"
#include "contracts/assets.h"
#include "contracts/config.h"
#include "contracts/paths.h"
#include "operations/suites.h"
#include "platform/child_process.h"
#include "platform/xcode.h"
#include "runtime/serve_record.h"
#include "views/status_line.h"

/// `apogee check` — the install doctor.
///
/// It answers one question: *is this installation in a state where the things
/// you ask of it will work?* The reason for having it is silent install drift —
/// a fresh install missing a directory, a config naming a model that moved, a
/// backend with no key — every one of which surfaces later as a confusing
/// failure in some unrelated command rather than as an install problem.
///
/// Two rules shape the whole file:
///
/// **A fresh, empty install passes.** No API keys and no models is a *valid*
/// state — Apogee runs fully local and bundles nothing — so "you have not
/// configured a cloud backend" is information, never a failure. A doctor that
/// cries wolf on a correct install teaches its user to ignore it.
///
/// **check never edits your config.** It prints the exact command that fixes
/// what it found. `--fix` is allowed to repair the *local install* (a missing
/// directory, a wrong mode); it is not allowed to touch config, because
/// guessing what a dangling `model_path` was meant to point at is not a repair.
namespace apogee::commands {

/// How one check came out.
///
/// `Skipped` exists so a check that cannot run on this platform says so
/// instead of passing. Windows has no `0700`, and reporting "modes OK" there
/// would be a lie that reads exactly like a pass — which is the failure mode
/// this whole command exists to prevent, reproduced inside the tool itself.
enum class Status : std::uint8_t { Ok, Warn, Fail, Skipped };

[[nodiscard]] std::string_view to_string(Status status) noexcept;

struct CheckRow {
    Status status = Status::Ok;
    std::string section;
    std::string name;
    std::string detail;
    /// The exact command that fixes this, when one exists. Printed verbatim so
    /// it can be copied; never run automatically.
    std::string remedy;
};

struct CheckReport {
    std::vector<CheckRow> rows;

    [[nodiscard]] std::size_t count(Status status) const noexcept;

    [[nodiscard]] bool passed() const noexcept {
        return count(Status::Fail) == 0;
    }
};

/// Inputs the checks read, injected so the whole doctor is testable without
/// touching the developer's real installation.
struct CheckInputs {
    /// Root of the data directory to inspect.
    std::filesystem::path home;

    /// How the chain chose `home`, and this build's channel (M10): the
    /// Version section names both, so a doctor run against another root than
    /// meant says so on its first lines.
    harness::RootResolution root;

    /// Config file path, and the load outcome. `config_error` non-empty means
    /// the file did not parse; `config_missing` distinguishes "not there yet"
    /// (a fresh install, a warning) from "broken" (a failure).
    std::filesystem::path config_path;
    harness::Config config;
    std::string config_error;
    bool config_missing = false;
    /// The file is the older YAML the compat read serves (28i): the Config
    /// row names `config migrate`.
    bool config_legacy = false;
    /// Why `config migrate` would refuse that YAML file, in its own words --
    /// the line, or the encoding -- found by running the migration on the
    /// text read, writing nothing (CLI-M47). Empty when it would migrate.
    std::string config_migrate_refusal;
    /// The options this release's starter config has that the file does not
    /// mention, as dotted paths (28i): the Config row counts them and names
    /// `config upgrade`. Empty when the file is current, or YAML.
    std::vector<std::string> config_missing_options;

    /// Path of the running binary, for the version and quarantine rows. Empty
    /// skips those.
    std::filesystem::path executable;

    /// Environment lookup, injected so a test can present a backend as having
    /// a key without setting one in the process.
    std::function<std::string(std::string_view)> env;

    /// Hears each section as it starts, and each model header as it is read
    /// -- numbered where a section reads several (M1). Null: nothing is said.
    BusyProgress progress;

    /// The release target the MLX rows judge (27a); empty is this build's
    /// own. Set by a test, so the off-platform answer is checked on any host.
    std::string host_target;

    /// Whether this build can start other programs (57k). Without it the git
    /// and shell tools are not offered, and the Tools section's `git` row is
    /// skipped, saying why, rather than "found on PATH" or a remedy that
    /// cannot help. This build's answer, unless a test names its own.
    bool child_processes = platform::supports_child_processes();

    /// The drivers' earlier versions the script rows know (27c): this
    /// build's list, unless a test names its own, so a stale copy is
    /// checked without one in the repository.
    std::span<const std::string_view> retired_scripts = harness::bundled_scripts_retired();

    /// Asks whether a suite's consultable member bills per call (27f). Null
    /// asks a provider built from the config (`provider_metered_probe`).
    MeteredProbe metered;

    /// What ffmpeg says of itself (52e): its `-filters` and `-encoders`
    /// listings, as `platform::ffmpeg_listing` reads them -- nullopt with
    /// the reason when it could not be asked. Null asks the ffmpeg on PATH,
    /// and a missing one is said as such; a test scripts its own.
    std::function<std::optional<std::string>(std::string_view flag, std::string& error)>
        ffmpeg_listing;

    /// Why this process may read a non-ASCII argument, path or environment
    /// value wrongly (57j): `platform::text_encoding_gap`'s answer, empty when
    /// Windows reads its text as UTF-8. Null asks this process; a test hands
    /// its own. Asked on Windows only (`host_target`) -- the one platform with
    /// a code page to get wrong -- so macOS and Linux show no row for it.
    std::function<std::string()> encoding_probe;

    /// What Xcode's command-line tools say of the Xcode on this Mac (56d):
    /// `platform::xcode_facts`' answer -- nullopt with the reason when Xcode
    /// could not be asked. Null asks the real one, bounded; a test scripts
    /// its own. Asked on macOS only (`host_target`).
    std::function<std::optional<platform::XcodeFacts>(std::string& error)> xcode_probe;

    /// What the Providers section sees of the filesystem (28c): whether a
    /// vendor CLI is on PATH and its evidence files exist -- never a read,
    /// never a spawn. Null is this machine's; a test hands its own.
    const backends::ExistenceView* provider_view = nullptr;

    /// Whether a running server's pid runs (62a): the Server rows read the
    /// runtime records and this alone -- never a socket. Null is
    /// `platform::process_running`; a test names the dead.
    runtime::ProcessProbe server_running{};

    /// Where this user's LaunchAgents are (62d): the "Background service"
    /// row reads this channel's plist there and the runtime records -- never
    /// launchctl, and `--fix` never runs it. Empty shows no row: the command
    /// sets it on macOS alone, a test to a folder of its own.
    std::filesystem::path service_agents_dir{};
};

/// Runs every check and returns the report. Pure with respect to the machine
/// apart from reading `inputs.home` — it writes nothing, which is the point.
[[nodiscard]] CheckReport run_checks(const CheckInputs& inputs);

/// Repairs what is safely repairable: creates missing layout directories and
/// corrects private modes. Returns what it did. **Never touches config.**
[[nodiscard]] std::vector<std::string> apply_fixes(const CheckInputs& inputs);

/// The report's verdict in words, the line under the human report (37b: the
/// Check view's heading too): `2 failure(s), 1 warning(s)`, `no failures, 1
/// warning(s)`, or `everything checks out`.
[[nodiscard]] std::string check_verdict(const CheckReport& report);

/// Renders a report for a terminal. `color` gates ANSI.
[[nodiscard]] std::string render_report(const CheckReport& report, bool use_color);

/// The report as one JSON document (28h): `{"rows": [{"section", "name",
/// "status", "detail", "remedy"?}], "ok", "failures", "warnings"}` -- the
/// same rows, `skipped` a status of its own, never folded into a pass --
/// and `fixed`, what `--fix` repaired, when `fixed` is given.
[[nodiscard]] nlohmann::json render_report_document(
    const CheckReport& report, const std::optional<std::vector<std::string>>& fixed);

/// The inputs `apogee check` reads for `context`'s root and config (37b):
/// the config path as the chain resolves it -- both formats side by side is
/// the Config row's to say, the rest of the install still worth a look --
/// the data directory and the rung that chose it. What the command and the
/// shell's Check view both check. Throws std::runtime_error naming why when
/// no root or config directory resolves at all.
[[nodiscard]] CheckInputs check_inputs(const RootContext& context);

/// The report `apogee check` prints for `inputs` (37b): the environment and
/// the running binary defaulted, the config read as it stands, every check
/// run -- the rows the command, its JSON document and the Check view draw.
/// `progress` hears each section, as the command's busy line does.
[[nodiscard]] CheckReport read_check_report(CheckInputs inputs, const BusyProgress& progress = {});

/// `--fix`, said as the command says it (37b): a `fixed: <what>` line per
/// repair -- the created ones one count under `fold_created` -- or `nothing
/// to fix`. The same pass, the same honesty: an existing config is never
/// touched.
[[nodiscard]] std::vector<std::string> fix_install(CheckInputs inputs, bool fold_created = false);

/// How `run_check_pass` runs.
struct CheckPassOptions {
    /// Repair first (`--fix`), saying what was repaired.
    bool fix = false;
    /// No busy line while the checks run.
    bool quiet = false;
    /// No ANSI colour in the report.
    bool no_color = false;
    /// Scan the providers first (`--refresh-providers`, 28c): the explicit
    /// scan `providers scan` runs, its cache then read by the report.
    bool refresh_providers = false;
    /// Print one JSON document instead of the report (`--output-format
    /// json`, 28h): the rows, the counts, `ok`, and what `--fix` repaired --
    /// nothing else on stdout, the exit code as ever.
    bool json = false;
    /// Say the repairs that created something as one count rather than a line
    /// each. Recreating a whole layout -- what a reset does -- creates well
    /// over a hundred directories and bundled files, and a line apiece would
    /// scroll the plan and the removals off the screen. Every other repair is
    /// still said in full.
    bool fold_created = false;
};

/// What `apogee check` does once it knows the root and the config path in
/// `inputs`: reads the config there (loaded, broken, or not there yet), the
/// environment and the running binary; repairs under `fix` and prints what it
/// did; then runs every check and prints the report, all to stdout. Returns
/// whether the install passed.
///
/// `apogee reset` ends with this very pass, `fix` on (M9), so the state a reset
/// leaves is created by the one seeding path and verified by the doctor itself
/// -- never by a second copy of either.
[[nodiscard]] bool run_check_pass(CheckInputs inputs, const CheckPassOptions& options);

/// One command a remedy runs, as typed, and whether the next one runs when
/// it fails: `brew unlink ffmpeg` fails harmlessly where Homebrew's ffmpeg is
/// not installed.
struct RemedyCommand {
    std::vector<std::string> argv;
    bool may_fail = false;
};

/// What brings an ffmpeg that burns captions on macOS (52e): Homebrew's
/// keg-only ffmpeg-full, linked over its ffmpeg. Declared once -- `check`'s
/// `ffmpeg captions` remedy types it as one line, and `apogee bootstrap` runs
/// it (2026-10-21).
[[nodiscard]] std::vector<RemedyCommand> macos_captions_remedy();

/// Commands as the one line a person types: `&&` after one that must
/// succeed, `;` after one that may fail.
[[nodiscard]] std::string remedy_line(const std::vector<RemedyCommand>& commands);

class CheckCommand final : public Command {
public:
    [[nodiscard]] std::string_view name() const noexcept override;
    [[nodiscard]] std::string_view summary() const noexcept override;
    void bind(CLI::App& root, const RootContext& context) override;
};

}  // namespace apogee::commands
