#pragma once

#include <array>
#include <functional>
#include <memory>
#include <string>

#include "cli/command.h"
#include "cli/registry.h"
#include "cli/tui_cmd.h"

namespace CLI {
class Option;
}  // namespace CLI

namespace apogee::harness {
class RootFlagScope;
}  // namespace apogee::harness

namespace apogee::releases {
class ReleaseHost;
}  // namespace apogee::releases

namespace apogee::commands {

/// Every command under `app` whose `--output-format` takes `json` -- the
/// reads (27j, 28h) -- by its full name, comma-separated: what the refusal of
/// a JSON face asked of a command without one names.
[[nodiscard]] std::string json_readers(const CLI::App& app);

/// The `apogee` root command: persistent flags, the registered subcommands,
/// and argv -> exit code.
///
/// Constructible with an arbitrary registry so tests can drive the real
/// parsing path over a command set they control, without linking the CLI
/// executable (see cmake/ApogeeLinkPolicy.cmake for why that matters).
class RootCommand {
public:
    /// Builds the root over `registry`, binding every command in it. `shell`
    /// is how a bare `apogee` reaches the full-screen shell (32b).
    explicit RootCommand(CommandRegistry registry = default_registry(),
                         ShellEntry shell = default_shell_entry());
    ~RootCommand();

    RootCommand(const RootCommand&) = delete;
    RootCommand& operator=(const RootCommand&) = delete;
    RootCommand(RootCommand&&) = delete;
    RootCommand& operator=(RootCommand&&) = delete;

    /// The configured CLI11 app -- help text, subcommands, flags.
    [[nodiscard]] CLI::App& app() noexcept;
    [[nodiscard]] const CLI::App& app() const noexcept;

    /// Root-level flag values. Meaningful only after run() has parsed.
    [[nodiscard]] const RootContext& context() const noexcept;

    /// Parses `argv` and runs the selected command.
    /// Returns the process exit code. A bare `apogee` opens the full-screen
    /// shell at an interactive terminal (32b); anywhere else it prints help
    /// and returns 0, exactly as it always has. On Windows the console is set
    /// up for UTF-8 and escape sequences for the run and put back after it
    /// (`platform::ConsoleScope`, 57j).
    [[nodiscard]] int run(int argc, const char* const* argv);

    /// The host the update notifier looks the latest release up on, once
    /// every gate after a command is open (64a): GitHub's (`notice_host`) by
    /// default; a test's stand-in proves none is ever made under the suite.
    void set_update_host(std::function<std::unique_ptr<releases::ReleaseHost>()> host);

private:
    /// Runs once parsing completes and before any command: puts the root flag
    /// in force for this run -- or refuses one that disagrees with
    /// `APOGEE_HOME` or `--config` -- then answers `--version`, which names
    /// the root and so must come after it.
    void apply_root_flags();

    /// The compat read's one line (28i): a run reading the older
    /// `config.yaml` by default says so on stderr, naming `config migrate`.
    /// Not when `--config` or `--custom` named the file, not for a hidden
    /// protocol, and not for `check` (its Config row says it) or the config
    /// verbs that are the answer.
    void notice_legacy_config() const;
    /// Hashes the config before the command (62b), for `served_notice`.
    void take_notice_baseline() const;

    // Declaration order is destruction order reversed: app_ holds callbacks
    // that reference context_, custom_config_ and the commands owned by
    // registry_, so it must be declared last and therefore destroyed first.
    RootContext context_;
    /// `--custom`'s file as parsed (M10).
    std::string custom_config_;
    /// The hidden `--scope-file` (59f): the grant `serve` hands a child
    /// started on a paired app's behalf.
    std::string scope_file_;
    /// The root flag this run put in force, until the root is destroyed.
    std::unique_ptr<harness::RootFlagScope> root_scope_;
    CommandRegistry registry_;
    ShellEntry shell_;
    /// The update notifier's host (64a), `notice_host` unless a test sets one.
    std::function<std::unique_ptr<releases::ReleaseHost>()> update_host_;
    std::unique_ptr<CLI::App> app_;
    /// Owned by `app_`, and read for what THIS parse was given: a bound value
    /// keeps an earlier parse's answer when a later one omits the flag.
    CLI::Option* version_option_ = nullptr;
    CLI::Option* config_option_ = nullptr;
    /// `--release`, `--dev`, `--test`, in `harness::kChannels` order.
    std::array<CLI::Option*, 3> channel_options_{};
    CLI::Option* custom_option_ = nullptr;
    CLI::Option* scope_file_option_ = nullptr;
};

}  // namespace apogee::commands
