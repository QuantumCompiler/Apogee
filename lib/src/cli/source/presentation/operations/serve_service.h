#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "contracts/config.h"
#include "contracts/paths.h"
#include "platform/launchd.h"
#include "runtime/serve_record.h"
#include "secrets/resolve.h"

/// `apogee serve service` (62d): the server as a launchd user agent on the
/// Mac that serves -- planned, checked, acted on and reported here, over an
/// injected `platform::LaunchControl`, so the command line and a test run
/// the same code and a test never reaches the person's launchd.
///
/// **The plist runs a bare `serve`.** Its arguments are the running binary
/// (absolute), `--custom <the root's config file>` and `serve`; how the server
/// connects is the config's `serve` section (62c), so a settings change is a
/// config edit and a restart (or a reload), never a rewritten plist.
///
/// **Nothing secret reaches it.** The environment is a fixed list -- `PATH`
/// as the installer had it, `APOGEE_HOME` when set, and `APOGEE_SERVICE`, the
/// label the started server writes into its runtime record as `managed_by`.
/// A key a backend would read from the shell's environment is a warning
/// naming the variable and `auth add`, never copied.
///
/// **Preflight before launchd.** `install`, `start` and `restart` run serve's
/// own start checks first -- the config loads, its `serve` settings resolve,
/// the bind is allowed, the served set builds -- and a refusal calls nothing,
/// so a server that would exit 1 at once is never handed to keep-alive.
///
/// **One label per channel**, from the baked channel alone:
/// `com.quantumcompiler.apogee.serve`, `...apogee-dev.serve`,
/// `...apogee-test.serve`, so `apogee-dev` never touches the release service.
namespace apogee::operations {

/// The app's bundle identifier: the labels' stem, and the plist's
/// `AssociatedBundleIdentifiers`.
inline constexpr std::string_view kServiceBundle = "com.quantumcompiler.apogee";

/// The variable the plist sets to the label: the started server's
/// `managed_by`.
inline constexpr std::string_view kServiceVariable = "APOGEE_SERVICE";

/// `serve.log` rolls to `serve.log.1` past this, at install, start and
/// restart.
inline constexpr std::uintmax_t kServeLogRollBytes = std::uintmax_t{10} * 1024 * 1024;

/// `com.quantumcompiler.<channel program>.serve`.
[[nodiscard]] std::string service_label(harness::Channel channel);

/// The six verbs.
enum class ServiceVerb : std::uint8_t { Install, Start, Stop, Restart, Status, Uninstall };

[[nodiscard]] std::string_view to_string(ServiceVerb verb) noexcept;

/// The words, in help's order.
[[nodiscard]] const std::vector<std::string>& service_verbs();

/// Why the verbs refuse where there is no launchd: names macOS and the
/// person's own service manager.
[[nodiscard]] std::string service_unsupported_words();

/// What a plan is built from: this process's facts, gathered by the command.
struct ServiceInputs {
    harness::Channel channel = harness::Channel::Release;
    /// The config file this run resolved: its position names the root.
    std::filesystem::path config_path{};
    /// The running binary (`platform::executable_path()`).
    std::filesystem::path executable{};
    /// `PATH` as this process has it; empty when unset.
    std::string path{};
    /// `APOGEE_HOME` as this process has it; empty when unset.
    std::string apogee_home{};
    /// Where user agents' plists live: `<home>/Library/LaunchAgents`.
    std::filesystem::path agents_dir{};
};

/// The label, the plist and the paths.
struct ServicePlan {
    std::string label{};
    std::string channel{};
    std::filesystem::path root{};
    std::filesystem::path config{};
    std::filesystem::path binary{};
    std::filesystem::path plist{};
    std::filesystem::path log{};
    platform::LaunchAgent agent{};
    /// Non-empty when no plan can be made, saying why.
    std::string error{};
};

/// The plan for `inputs`: pure.
[[nodiscard]] ServicePlan plan_service(const ServiceInputs& inputs);

/// The checks only the command line can run (they live beside `serve`):
/// each answers a refusal in serve's own words, or empty.
struct ServiceChecks {
    /// `httpserver::bind_refusal` over the resolved settings.
    std::function<std::string(const std::string& host, int port, bool allow_remote,
                              const std::string& bind_from_config)>
        bind{};
    /// Whether the served set builds from `config`.
    std::function<std::string(const harness::Config& config, const std::filesystem::path& path)>
        served{};
};

/// What preflight found.
struct ServicePreflight {
    /// Each refusal, in order; any one refuses.
    std::vector<std::string> refusals{};
    /// A backend whose key would come only from the shell's environment, one
    /// line each, naming the variable and `auth add` -- never a value.
    std::vector<std::string> warnings{};
};

/// serve's start checks, in-process, writing nothing.
[[nodiscard]] ServicePreflight preflight_service(const std::filesystem::path& config_path,
                                                 const ServiceChecks& checks,
                                                 const secrets::EnvSnapshot& env);

/// Everything a verb acts through.
struct ServiceContext {
    ServicePlan plan{};
    /// Non-owning; never null when a verb runs.
    platform::LaunchControl* control = nullptr;
    ServiceChecks checks{};
    /// The environment the key warnings read.
    secrets::EnvSnapshot env{};
    /// Whether a pid runs; null is `platform::process_running`.
    runtime::ProcessProbe running{};
    /// This binary's version, against the version the running server says.
    std::string version{};
    /// Whether this platform has launchd (`platform::launchd_supported`); a
    /// test sets it to drive the verbs on any host, or to see the refusal.
    bool supported = platform::launchd_supported();
};

/// What a verb did.
struct ServiceOutcome {
    /// 0 done, or already done; 1 refused or failed.
    int exit = 0;
    /// Whether launchd or the plist changed.
    bool changed = false;
    /// The one line it says.
    std::string line{};
    /// Said before the line, on stderr: preflight's other refusals.
    std::vector<std::string> notes{};
    /// The key warnings.
    std::vector<std::string> warnings{};
};

/// Runs `verb` (not `Status`). `replace` is `install --replace`: a plist
/// naming another root is replaced rather than refused.
[[nodiscard]] ServiceOutcome run_service_verb(ServiceVerb verb, ServiceContext& context,
                                              bool replace = false);

/// The `serve.service` document: the label, channel, root, binary, plist and
/// log; whether it is installed, enabled, loaded and running, with its pid
/// and last exit; from the runtime record, the address, the start time and
/// the version running against this binary's; `problems`; and the log's
/// last lines when the last run failed.
[[nodiscard]] nlohmann::json service_status(ServiceContext& context);

/// The text form of the document.
[[nodiscard]] std::string render_service_status(const nlohmann::json& document);

/// Whether this channel's service is installed under `agents_dir`: its
/// plist exists. Reads nothing else.
[[nodiscard]] bool service_installed(const std::filesystem::path& agents_dir,
                                     harness::Channel channel);

/// What `check`'s "Background service" row says, from the plist and the
/// runtime records alone -- never launchctl.
struct ServiceCheck {
    /// `not installed`, `running`, `stopped` or `stale`.
    std::string state{};
    std::string detail{};
};

[[nodiscard]] ServiceCheck check_service(const std::filesystem::path& agents_dir,
                                         harness::Channel channel,
                                         const std::filesystem::path& config_path,
                                         const runtime::ProcessProbe& running);

}  // namespace apogee::operations
