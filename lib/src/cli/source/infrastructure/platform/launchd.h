#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

/// launchd's side of the background service (62d): the agent's property
/// list, the `launchctl` verbs, and what `launchctl print` says -- the
/// platform seam a test fakes whole.
///
/// **Never the real one in a test.** Every call goes through `LaunchControl`.
/// The real one runs `/bin/launchctl` as a captured child, or the program
/// `APOGEE_LAUNCHCTL` names -- a variable that exists for tests and probes
/// alone, so a fake records each call and nothing reaches the person's own
/// launchd. Where the plist is written is the caller's (a folder it is
/// handed), so a test's is a temporary directory.
///
/// **A plist never holds a secret.** `LaunchAgent::environment` is what the
/// caller built from a fixed list; nothing here copies the process
/// environment into it.
///
/// **Apple documents `launchctl print`'s output as no API.** `parse_print`
/// reads three fields leniently -- the state, the pid, the last exit code --
/// and a server's own runtime record stays the truth about "serving".
///
/// On every platform but macOS this compiles and `launchd_supported()` is
/// false: the callers refuse before reaching here.
namespace apogee::platform {

/// Whether this platform has launchd: macOS alone.
[[nodiscard]] bool launchd_supported() noexcept;

/// A user agent's property list, as Apogee writes it.
struct LaunchAgent {
    std::string label{};
    std::vector<std::string> program_arguments{};
    /// In the order written. Built from a fixed list by the caller.
    std::vector<std::pair<std::string, std::string>> environment{};
    std::filesystem::path working_directory{};
    /// Both standard streams go here.
    std::filesystem::path log_path{};
    /// `com.quantumcompiler.apogee`: System Settings' Login Items groups the
    /// entry under the app (macOS 13 and later).
    std::string associated_bundle{};
};

/// The XML property list: `Label`, `ProgramArguments`,
/// `EnvironmentVariables`, `WorkingDirectory`, `StandardOutPath` and
/// `StandardErrorPath`, `RunAtLoad` true, `KeepAlive {SuccessfulExit:
/// false}` (a clean stop stays down, a crash comes back), `ThrottleInterval`
/// 10, `ProcessType Interactive` and `AssociatedBundleIdentifiers`. Every
/// string escaped (`&`, `<`, `>`, `"`, `'`); a control character XML cannot
/// hold throws std::invalid_argument naming the field.
[[nodiscard]] std::string render_plist(const LaunchAgent& agent);

/// Reads back the fields `render_plist` writes from a property list's XML --
/// Apogee's own, or one a person edited -- or nullopt when it is not one.
/// Unknown keys are skipped.
[[nodiscard]] std::optional<LaunchAgent> read_plist(std::string_view xml);

/// What one `launchctl` call answered.
struct LaunchResult {
    /// Whether the program ran at all.
    bool ran = false;
    /// Its exit status; -1 when it did not run or did not exit by itself.
    int status = -1;
    std::string out{};
    /// Why it failed, in its own last words, or why it could not run.
    std::string error{};

    [[nodiscard]] bool ok() const noexcept {
        return ran && status == 0;
    }
};

/// The `launchctl` verbs, each in the `gui/<uid>` domain. One virtual call,
/// `run`, takes the argv after the program, so a fake records each call
/// exactly as the real one would make it.
class LaunchControl {
public:
    LaunchControl() = default;
    virtual ~LaunchControl() = default;
    LaunchControl(const LaunchControl&) = delete;
    LaunchControl& operator=(const LaunchControl&) = delete;
    LaunchControl(LaunchControl&&) = delete;
    LaunchControl& operator=(LaunchControl&&) = delete;

    /// `launchctl <arguments...>`.
    [[nodiscard]] virtual LaunchResult run(const std::vector<std::string>& arguments) = 0;

    /// The domain, `gui/<uid>`.
    [[nodiscard]] virtual std::string domain() const = 0;

    /// `bootstrap gui/<uid> <plist>`: loads the agent; RunAtLoad starts it.
    LaunchResult bootstrap(const std::filesystem::path& plist);
    /// `bootout gui/<uid>/<label>`: unloads it, SIGTERM to its process.
    LaunchResult bootout(std::string_view label);
    /// `enable` / `disable gui/<uid>/<label>`: the override that decides
    /// whether it loads at the next login.
    LaunchResult enable(std::string_view label);
    LaunchResult disable(std::string_view label);
    /// `kickstart [-k] gui/<uid>/<label>`: starts it, or with `kill` stops
    /// the running process first.
    LaunchResult kickstart(std::string_view label, bool kill);
    /// `print gui/<uid>/<label>`: read-only.
    LaunchResult print(std::string_view label);
    /// `print-disabled gui/<uid>`: read-only, the overrides.
    LaunchResult print_disabled();

    [[nodiscard]] std::string target(std::string_view label) const;
};

/// The program the real control runs: `APOGEE_LAUNCHCTL` when set and not
/// empty (tests and probes), else `/bin/launchctl`.
[[nodiscard]] std::string launchctl_program();

/// `gui/<uid>` for this process's user; `gui/0` where there are no uids.
[[nodiscard]] std::string user_domain();

/// The real control: `program` run as a captured child, bounded.
class LaunchctlRunner final : public LaunchControl {
public:
    LaunchctlRunner(std::string program, std::string domain)
        : program_{std::move(program)}, domain_{std::move(domain)} {}

    [[nodiscard]] LaunchResult run(const std::vector<std::string>& arguments) override;

    [[nodiscard]] std::string domain() const override {
        return domain_;
    }

private:
    std::string program_;
    std::string domain_;
};

/// What `launchctl print` says of a loaded agent.
struct LaunchState {
    /// `running`, `not running`, `waiting`... as printed; empty when absent.
    std::string state{};
    std::optional<long> pid{};
    /// Absent before its first exit (`(never exited)`).
    std::optional<int> last_exit{};
};

/// Reads `state`, `pid` and `last exit code` from `print`'s output, the
/// first of each; anything else is ignored, and a line that does not parse
/// leaves its field unset.
[[nodiscard]] LaunchState parse_print(std::string_view text);

/// Whether `print-disabled`'s output marks `label` disabled (`=> disabled`,
/// or `=> true` from an older launchctl). Absent is enabled.
[[nodiscard]] bool parse_disabled(std::string_view text, std::string_view label);

}  // namespace apogee::platform
