#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "cli/chat_completer.h"
#include "cli/command.h"
#include "cli/suite_residency.h"
#include "contracts/config.h"
#include "machine/json_reporter.h"

namespace CLI {
class App;
class Option;
}  // namespace CLI

/// The session core (27s): what `apogee chat` is, and `apogee execute` with
/// it -- one session machinery, parameterized by mode, never a copied loop.
///
/// **Chat is the first consumer of its own generalization.** Everything a
/// chat session does -- its flags, the suite chosen, priced and held, the
/// providers built once so `/model` is instant, resume, recall, the tools and
/// their gate, the permission presets, the busy line, the REPL with its one
/// command table and completion, machine mode, the per-turn save, the title,
/// capture -- is written here once, and `ChatCommand` is a thin face over it.
/// `ExecuteCommand` is the other: the same session opened with a suite, which
/// it insists on, and whose symphonies are playable (`/play`, `/symphonies`).
/// A fix in chat's core is a fix in execute by construction.
///
/// **The mode changes exactly what execute is, and nothing else**: the
/// command's name in what it says; a suite required -- named, resumed or the
/// config's default, never `off` -- with the way to configure one when there
/// is none; the banner's symphony count; the table's execute rows; in
/// machine mode a `user` line that is a `/play` command played as one; and
/// since 27t the Orchestrator -- `--orchestrate`, or the suite's
/// `orchestrate: true`, offering the root model the symphonies as tools
/// (`symphony/tools`). Chat's whole surface is held byte for byte to what it
/// was before the core was shared (`chat_session_test`'s golden).
namespace apogee::commands {

class SessionOutput;

/// The command a `mode` session is: `chat` or `execute`.
[[nodiscard]] std::string_view session_command(SessionMode mode) noexcept;

/// What a slash command asked the REPL to do.
enum class SlashOutcome : std::uint8_t {
    /// Not a slash command; treat the line as a prompt.
    NotACommand,
    /// Handled; carry on.
    Handled,
    /// Handled; leave the REPL.
    Exit,
};

/// One parsed slash command.
struct SlashCommand {
    std::string name;      ///< without the leading '/'
    std::string argument;  ///< everything after the first space, trimmed
};

/// Parses a line as a slash command, or nullopt when it is a prompt.
///
/// A line is a command only when it starts with `/` AND the word after it
/// contains no whitespace — so `/help` is a command and `/usr/bin/env is a
/// path` is a question about a path.
[[nodiscard]] std::optional<SlashCommand> parse_slash(std::string_view line);

/// A session's flags -- chat's, every one; execute takes the same set.
struct SessionFlags {
    std::string model;
    std::string system_prompt;
    std::vector<std::string> images;
    /// Files, folders and globs attached from the start (26d).
    std::vector<std::string> attach;
    /// The method those attaches take (27p): `code` or `off`; empty leaves
    /// it to the config's `attachments.graph`, else the built-in.
    std::string graph;
    /// Whether those attaches read a folder's images too (APG-29); by
    /// default a folder's images are listed, not read.
    bool attach_images = false;
    std::string rag;
    int rag_limit = 4;
    /// Kept so an explicit `--rag ""` can be told from no flag at all.
    CLI::Option* rag_option = nullptr;
    std::string retriever;
    std::string rerank;
    CLI::Option* retriever_option = nullptr;
    CLI::Option* rerank_option = nullptr;
    double temperature = 0.0;
    std::int64_t max_tokens = 0;
    /// Whether the model thinks first, and for how long (26i).
    std::string think;
    /// How hard it thinks, as a level (39a): `low` to `max`, never with
    /// `--think-budget`.
    std::string effort;
    /// Recall no earlier chats in this run (26l).
    bool no_recall = false;
    /// Write nothing of this chat (52d): no transcript, no recall, its
    /// attachments indexed in a place gone with the run.
    bool private_chat = false;
    /// Answer every model call through the model channel `serve` started
    /// this session with (59c): hidden, `serve`'s own, refused without one.
    bool model_channel = false;
    /// Announce that a connected device may offer its own tools (60b):
    /// hidden, `serve`'s own, set on a network session's child. A local
    /// driver's `tools` line works without it, unannounced.
    bool device_tools = false;
    /// The session's answers, given at launch (26o).
    std::vector<std::string> allow;
    std::vector<std::string> deny;
    std::vector<std::string> allow_hosts;
    /// The mode the session starts in (39b), and whether bypass may be
    /// chosen in it.
    std::string permission_mode;
    bool allow_bypass = false;
    std::int64_t think_budget = 0;
    bool tools = false;
    bool search = false;
    bool no_color = false;
    bool raw = false;
    OutputFormat output_format = OutputFormat::Text;
    std::optional<InputFormat> input_format;
    bool verbose = false;
    std::string resume;
    bool cont = false;
    /// The suite the session runs under (27d), or `off` (chat only); empty
    /// leaves it to what the session last had, else the config's default
    /// suite.
    std::string suite;
    /// Load the suite's members up front, on the busy line (27e).
    bool warm = false;
    /// Run the suite even when its footprint is over the machine's budget.
    bool force = false;
    /// Execute only (27t): offer the suite's root model the symphonies as
    /// tools for this session, as a suite's `orchestrate: true` does.
    bool orchestrate = false;
    /// Execute only, hidden (56b): the handover of the MCP servers an ACP
    /// host named for this session (`acp/host_servers.h`), written by `apogee
    /// acp` -- read and removed as the session opens, its servers connected
    /// beside the config's for this session alone.
    std::string host_servers;
    /// Execute only, hidden (56c): who began this chat -- an ACP host's
    /// `clientInfo.name`, `acp` for one that gave none -- and the folder its
    /// `session/new` named, both written by `apogee acp` for a new session.
    /// Saved as the chat's `origin` and `cwd` with its first answered turn
    /// (M28); a resume ignores them, so a chat's origin is never rewritten.
    std::string acp_origin;
    std::string acp_cwd;
    /// No busy line while the members load.
    bool quiet = false;
    /// The arbitrary-branch review: the git tools' defaults and a system
    /// note, from flags -- and re-pointed by `/branch` mid-session.
    std::string branch;
    std::string base;
    std::string remote = "origin";
    bool fetch = false;
    bool no_fetch = false;

    CLI::Option* temperature_option = nullptr;
    CLI::Option* max_tokens_option = nullptr;
    CLI::Option* think_budget_option = nullptr;
};

/// Declares a session's flags on `command`, in chat's order, into `flags`.
/// Under execute `--suite` says what it is for there: never `off`.
void bind_session_flags(CLI::App& command, const std::shared_ptr<SessionFlags>& flags,
                        SessionMode mode);

/// Runs a `mode` session with `flags` -- the whole of `apogee chat`, and of
/// `apogee execute`. `machine` is where a suite's admission reads the
/// machine's budget (27e). Fails by throwing `CLI::RuntimeError` with the
/// exit code, the reason said on stderr first.
///
/// `front`, when given, is where the session's REPL writes and reads instead
/// of the terminal -- the full-screen shell's session view (32c): its lines,
/// its prompts, its turns' Ctrl-C. Everything else is the same session.
void run_session(const RootContext& context, const SessionFlags& flags,
                 const MachineBudgetSource& machine, SessionMode mode,
                 SessionOutput* front = nullptr);

/// Why an execute session cannot open under `config` as it stands (27s):
/// no suite was named, the session had none and the config has no default --
/// and since 41a nothing to open it bare on either: no `-m` and no
/// `models.default`. With the ways in: the suites there are and `config
/// set-default-suite`, or, with none configured, `config add-suite`; then
/// the bare door, `-m <backend>` or a default backend.
[[nodiscard]] std::string execute_suite_refusal(const harness::Config& config);

/// Why `--orchestrate` cannot run in an execute session with no suite (41a):
/// the Orchestrator offers a suite's symphonies to its chat model, so the
/// way in is a suite -- named, or the default.
[[nodiscard]] std::string execute_orchestrate_refusal(const harness::Config& config);

/// The line a session opens with on a terminal, after its tag: the model --
/// `· base model` when it is one (26r) -- the suite (27d, 27e), under execute
/// how many symphonies it can play (27s) and, when it orchestrates, how many
/// of them its model is offered as tools (`orchestrated`, 27t; nullopt when
/// it does not), the chat's id, and where the commands are.
[[nodiscard]] std::string session_banner(SessionMode mode, std::string_view model, bool base_model,
                                         std::string_view suite, bool forced,
                                         std::size_t symphonies,
                                         std::optional<std::size_t> orchestrated,
                                         std::string_view chat_id);

/// The banner's word for what an orchestrating session offers its model
/// (27t): `orchestrating 2`, or `orchestrating none`.
[[nodiscard]] std::string orchestration_count(std::size_t offered);

/// What a private chat's folder in the system's temporary directory is named
/// by (52d): `apogee-private-<pid>-<n>` since 57a, the process that owns it
/// first, then the count of the private chats it has opened.
inline constexpr std::string_view kPrivateFolderPrefix = "apogee-private-";

/// Removes every private chat's folder in `temporary` that no running chat
/// holds (57a): what a run killed outright -- SIGKILL, a power cut -- could
/// not remove itself, its attachments' text in plain sight until the system
/// swept its temporary directory. One whose owner is no longer running goes;
/// so does one named for this very process that no private chat of this
/// process holds -- a killed run's, whose id this process was given again
/// (a restarted container's apogee is always the same pid). A folder whose
/// other owner runs is left, as is anything not named `<prefix><pid>-<n>` --
/// an older run's folder, named by a random number, says nothing of whether
/// that run still goes -- and anything another user owns. Run as a private
/// chat opens.
void sweep_private_folders(const std::filesystem::path& temporary);

/// A private chat's own folder (52d), in the system's temporary directory and
/// removed with the run: where its attachments are indexed, so nothing of the
/// conversation lands in the data directory. Inert when not `used`.
///
/// Claimed, never found (57a): named for the process that owns it,
/// `apogee-private-<pid>-<n>`, it is made by this run -- created where
/// nothing was, 0700 from its first instant -- after the opening's sweep
/// (`sweep_private_folders`) removed what a killed run left. A name something
/// still holds -- another user's folder, which the sweep never touches -- is
/// passed over for the next. A folder that cannot be made is an error: the
/// chat never indexes into one it did not make.
class PrivateFolder {
public:
    explicit PrivateFolder(bool used);
    ~PrivateFolder();

    PrivateFolder(const PrivateFolder&) = delete;
    PrivateFolder& operator=(const PrivateFolder&) = delete;
    PrivateFolder(PrivateFolder&&) = delete;
    PrivateFolder& operator=(PrivateFolder&&) = delete;

    /// The folder, or empty when not used.
    [[nodiscard]] const std::filesystem::path& path() const noexcept {
        return path_;
    }

private:
    std::filesystem::path path_;
};

/// Removes this process's own private folders from the system's temporary
/// directory (57a): what a run ended by a signal must not leave, when its
/// session could not close in time to remove its own -- the full-screen
/// shell's, whose conversation runs on a thread of its own.
void remove_own_private_folders();

/// How long a session asked to end by a signal has to close on its own
/// before what it holds is forced (57a): under the two seconds the macOS app
/// gives a child between SIGTERM and SIGKILL.
inline constexpr std::chrono::milliseconds kSignalGrace{1000};

}  // namespace apogee::commands
