#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "agent/fetch_url.h"
#include "agent/tool.h"
#include "agentloop/budget.h"
#include "agentloop/rag.h"
#include "agentloop/tool_selection.h"
#include "backends/factory.h"
#include "contracts/cancellation.h"
#include "contracts/config.h"
#include "contracts/types.h"
#include "harness/harness.h"
#include "harness/roles.h"
#include "machine/json_reporter.h"
#include "mcp/registry.h"
#include "operations/backend_names.h"
#include "operations/retrieval.h"
#include "operations/run_settings.h"
#include "operations/suites.h"
#include "tools/toolsets.h"
#include "transport/http_client.h"
#include "views/status_line.h"

/// Shared plumbing for the CLI commands.
///
/// Command files stay thin — flag parsing and rendering over library calls —
/// which is the split that makes exec-style testing and (later) HTTP parity
/// possible. Anything a second command would also need lands here rather than
/// in the first command that happened to want it.
namespace CLI {
class App;
}  // namespace CLI

namespace apogee::commands {

/// Process exit codes.
///
/// Distinguished so a script can react: a user error is worth fixing and
/// retrying, a backend error may be worth retrying unchanged, and cancellation
/// is neither. Collapsing them into 1 makes `apogee` unusable in a pipeline
/// that needs to tell "your prompt was wrong" from "the API was down".
enum ExitCode : int {
    kSuccess = 0,
    /// Bad flags, a missing file, no usable backend, an unroutable model.
    kUserError = 1,
    /// The provider failed: transport, API rejection, malformed response.
    kBackendError = 2,
    /// Interrupted. 130 is the shell convention for SIGINT.
    kCancelled = 130,
    /// Stopped by SIGTERM (57g) -- a scheduler's stop, launchd unloading a
    /// job: 128 + 15, as a shell reports a process SIGTERM ended, and the
    /// full-screen shell's convention. A command cancels on it as on Ctrl-C.
    kTerminated = 143,
};

/// The built-in tool set behind `--tools` on every surface.
///
/// `fetch_url`; `web_search` where `tools.search` names an instance (25e);
/// every native toolset `tools.disabled` leaves on (files under
/// `tools.fs_root`, shell, git, notes, rag, graph -- shell and git only where
/// this build can start programs, 57k); then every enabled MCP server,
/// dialled and namespaced; all under the agent's tool policy. A surface adds
/// its own beside them (the session todo, `delegate`). **One function, three
/// callers**: `complete`, `chat`, and `serve` build the same registry, so a
/// tool added here reaches every surface at once rather than the one someone
/// remembered to edit -- and `serve` says the registry it built on startup
/// (57n), never a narrower set.
/// What the built-in registry is built from.
struct BuiltInToolOptions {
    /// `permissions:` and `tools:`; null means every default.
    const harness::Config* config = nullptr;
    /// For the RAG tools' embedder; null means lexical-only searches.
    const harness::Harness* harness = nullptr;
    /// The review defaults `git_diff` and `git_log` fall back to, set by flags.
    tools::ReviewDefaults review{};
    /// A live review the git tools read at call time instead (chat's
    /// `/branch`); see `tools::GitOptions::live_review`.
    std::shared_ptr<const tools::ReviewDefaults> live_review{};

    /// **The agent's permission model.** `ReadOnly` keeps only tools that
    /// declare no `writes` -- MCP tools included, which are read-only exactly
    /// when their server said so. An `outbound` tool stays, gated per
    /// website: with nobody to ask it reaches only `tools.allowed_hosts`, so a
    /// non-interactive run still never blocks -- as do the git tools, whose
    /// review fetch asks about the website it would reach (57x). `None` builds nothing and
    /// dials no server. `All` is every tool, under the gate, as `chat` has it.
    harness::AgentToolPolicy policy = harness::AgentToolPolicy::All;
    /// Which `mcp_servers:` entries to connect: null means every enabled one
    /// (the interactive surfaces), a list means only those (an agent names
    /// what it needs). A name that matches no entry is reported through
    /// `mcp_status` and skipped.
    std::optional<std::vector<std::string>> mcp_servers{};

    /// When set, every enabled `mcp_servers:` entry is connected on this
    /// registry and its tools registered as `mcp__<server>__<tool>`. The
    /// caller owns it: the connections live as long as this object does.
    std::shared_ptr<mcp::Registry> mcp{};
    /// Where `[mcp] connecting: …` and the connection results go.
    std::function<void(std::string_view)> mcp_status{};
    /// Where a server's raw stderr goes; null discards it (the bounded tail
    /// is kept either way). `--verbose` points it at the terminal, `serve`
    /// at its own stderr.
    mcp::StderrTail::Sink mcp_server_log{};
    /// How a server's transport is made; null means a real child. A test
    /// hands in the scripted fleet.
    std::function<std::unique_ptr<mcp::Transport>(const mcp::ServerSpec&, mcp::StderrTail::Sink,
                                                  std::string&)>
        mcp_spawn{};

    /// The stdio servers an ACP host handed this session (56b), as the host
    /// named them: this session's alone, never written to the config. They
    /// join the config's entries in the one `connect_all` -- after them, on
    /// `mcp`, under the same bound -- through `session_mcp_specs`'s rules,
    /// so a host's server connects even when the config lists none.
    std::vector<mcp::ServerSpec> session_mcp_servers{};
    /// The bound on each server's connect and handshake; unset, the
    /// registry's own (20 s).
    std::optional<std::chrono::milliseconds> mcp_connect_timeout{};
    /// The folder the tools act in: where the shell runs, the git walk
    /// starts and, unless `tools.fs_root` is set, the file tools' root.
    /// Empty, the process's working folder -- a served task's (59e) is its own.
    std::filesystem::path working_directory{};
};

/// The servers a session connects (56b): `configured` -- the config's
/// entries, as the agent's list chose them -- then `hosted`, the ACP host's.
///
/// - **Names.** Each host name is made a server name by `mcp create`'s rule
///   (`scaffold::sanitize_server_name`: `.` and `:` become `-`; anything but
///   letters, digits, `_` and `-`, or a `__`, refused): one it refuses is
///   skipped, and so is a second host server of one name.
/// - **Displacement.** A host server displaces, for this session only, every
///   config entry that shares its name (case-insensitively, as config
///   compares names) or its command and arguments -- a bare command found on
///   PATH by `find_on_path` first, and both commands compared in one form
///   (`lexically_normal`, generic separators): the host's copy carries the
///   session's own binding (Xcode's `MCP_XCODE_SESSION_ID`), and two of one
///   server would offer the model every tool twice.
///
/// So no two servers share a name, and no tool is registered twice. What it
/// skipped or displaced goes to `said`, one `[mcp] warning:` line each --
/// naming servers, never an env value.
[[nodiscard]] std::vector<mcp::ServerSpec> session_mcp_specs(
    std::vector<mcp::ServerSpec> configured, const std::vector<mcp::ServerSpec>& hosted,
    const std::function<std::string(std::string_view)>& find_on_path,
    std::vector<std::string>& said);

/// The status callback for an interactive surface: progress repaints the one
/// transient line, a warning stays -- a server that failed to connect is
/// something the user should still be able to read once the prompt is up.
[[nodiscard]] std::function<void(std::string_view)> mcp_status_line(StatusLine& status);

/// Whether `model` is a base model (26r): its file ships no chat template.
[[nodiscard]] bool is_base_model(const harness::Harness& harness, std::string_view model);

/// The one line a surface started with `--tools` says when its model is a
/// base model, whose turns run without tools (the loop withholds them).
[[nodiscard]] std::string base_model_tools_note(std::string_view model);

/// The most of a response `fetch_url` reads: past it the fetch is refused,
/// naming the size, rather than holding an unbounded body in memory to keep
/// its first 8 KB (5 MB, the reader item's recorded default, 2026-09-25).
inline constexpr std::size_t kFetchMaxBodyBytes = std::size_t{5} * 1024 * 1024;

/// `fetch_url`'s fetcher over `client`: one GET, redirects NOT followed (their
/// `Location` is handed back for the tool to gate), the body capped at
/// kFetchMaxBodyBytes. `make_built_in_tools` wires it to a real transport.
[[nodiscard]] agent::UrlFetcher make_http_fetcher(std::shared_ptr<backends::HttpClient> client);

/// `fetch_url` plus the native toolsets, honouring `tools.disabled`. The one
/// place that decides which tools a `--tools` run has: `make_native_tools`,
/// then `connect_mcp_tools` -- what `serve` and `analyze`, which take no grant
/// flags, build in one call.
[[nodiscard]] agent::ToolRegistry make_built_in_tools(const BuiltInToolOptions& options);

/// The built-in registry's first phase (CLI-M38): `fetch_url`, `web_search`
/// and the native toolsets, under the policy -- and no child process, ever:
/// `options`' MCP fields are not read. A run judges every flag that names no
/// MCP tool (`mcp::is_namespaced`) over it before any server starts, since
/// such a name's verdict cannot depend on one; then `connect_mcp_tools`.
[[nodiscard]] agent::ToolRegistry make_native_tools(const BuiltInToolOptions& options);

/// The second phase: every server `options` names (`mcp_servers_dialled`)
/// dialled on `options.mcp`, its tools registered into `registry` as
/// `mcp__<server>__<tool>`, gated by a config `deny` or `ask` whatever their
/// hint says (57o), and then the policy over the whole registry. Nothing is
/// dialled without `options.mcp`, or under `None`.
void connect_mcp_tools(agent::ToolRegistry& registry, const BuiltInToolOptions& options);

/// The servers `connect_mcp_tools` would dial for `options` given a registry,
/// by name, in dial order: the config's enabled entries -- the agent's list
/// when it names one -- then an ACP host's, as `session_mcp_specs` takes
/// them. Empty under `None`. What a refusal decided before the dial names,
/// by prefix, as not started (`unstarted_servers_clause`). Says nothing.
[[nodiscard]] std::vector<std::string> mcp_servers_dialled(const BuiltInToolOptions& options);

/// Whether a run on `backend` reaches MCP tools under the active suite's pin
/// (27d): no pin, or one whose toolset keeps `mcp`. A fixed pin that leaves
/// it out is why `task run` and `complete` start no server (CLI-M38); chat
/// dials regardless, since `/suite` and `/model` can move the pin.
[[nodiscard]] bool pin_keeps_mcp(const harness::Config& config, std::string_view backend);

/// What a surface ranks its tools with (26g): the embedding role's vectors
/// when it resolves to an embedder that costs nothing to call, cached in
/// `cache_file`, and words otherwise. The spend rule: ranking is one embed
/// call per turn, and Apogee never pays for a call on its own initiative.
/// `ranked_by` says which, and why, for `--verbose`.
[[nodiscard]] std::shared_ptr<const agentloop::ToolRanker> make_tool_ranker(
    const harness::Harness& harness, const harness::Config& config,
    const agent::ToolRegistry& registry, const std::filesystem::path& cache_file,
    std::string& ranked_by);

/// The selection a conversation over `registry` offers its tools through
/// (26g): null when the registry is small enough to offer whole, so nothing
/// changes for it. A chat keeps it for every turn.
[[nodiscard]] std::unique_ptr<agentloop::ToolSelection> make_tool_selection(
    const harness::Harness& harness, const harness::Config& config,
    const agent::ToolRegistry& registry, const std::filesystem::path& config_path,
    std::string& ranked_by);

/// `registry` filtered by `policy`: `ReadOnly` drops every tool that
/// declares `writes`, `None` drops everything, `All` keeps it whole. The
/// filter is over the REGISTRY, which is what makes the policy structural:
/// a tool that is not registered is not advertised, whatever the model asks.
[[nodiscard]] agent::ToolRegistry apply_tool_policy(const agent::ToolRegistry& registry,
                                                    harness::AgentToolPolicy policy);

/// Makes `suite` the active suite of `config` -- this run's view of it, never
/// the file (27d): a `suites:` name, matched as names are, or `off` for none.
/// Returns why it cannot -- no suite of that name, with the ones there are --
/// or empty, leaving `config` untouched on a refusal.
[[nodiscard]] std::string select_suite(harness::Config& config, std::string_view suite);

/// Makes `suite` ("" for none) the active suite of a running session (27d):
/// the session's `config` and `harness`'s view of it agree on it, and every
/// backend whose window the switch re-pins is built again at its new one --
/// a window is a construction parameter, so it cannot follow any other way.
/// Every other provider is left as it is, model loaded and all. Returns what
/// to say about a backend that could not be rebuilt: it keeps its old
/// provider. Shared by `chat --suite`, `/suite` and, later, `execute`.
[[nodiscard]] std::vector<std::string> activate_suite(harness::Harness& harness,
                                                      harness::Config& config,
                                                      const std::string& suite,
                                                      const backends::BuildOptions& options);

/// The suites `config` has, joined for a message: "a, b", or a pointer to
/// `config add-suite` when it has none.
[[nodiscard]] std::string known_suites(const harness::Config& config);

/// `registry` narrowed to the tools of `toolset` -- words of
/// `harness::suite_toolset_names()` (27d). An empty list keeps none.
[[nodiscard]] agent::ToolRegistry apply_toolset(const agent::ToolRegistry& registry,
                                                const std::vector<std::string>& toolset);

/// The tools a conversation on `backend` is offered under the active suite
/// (27d): `registry` narrowed to the toolset the suite pins on that backend,
/// or `registry` whole when it pins none -- so with no suite nothing changes.
/// Every surface that builds a tool offer for a backend applies it, after
/// `tools.disabled` and an agent's policy, so a pin only ever narrows.
[[nodiscard]] agent::ToolRegistry pin_toolset(const agent::ToolRegistry& registry,
                                              const harness::Config& config,
                                              std::string_view backend);

/// Whether generation on a backend of `config` is billed per call, asked of a
/// provider built from its entry (`backends::make_provider`, a lazy load:
/// nothing is loaded and nothing is sent) -- the probe the suite verbs, their
/// admin twins and `check` hold a consultable member to (27f). A backend that
/// cannot be built here is unknown, with the factory's reason.
[[nodiscard]] MeteredProbe provider_metered_probe(std::filesystem::path config_path);

/// Reads all of standard input. Used when no prompt argument was given.
[[nodiscard]] std::string read_stdin();

/// Whether stdin has piped or redirected content waiting.
///
/// False on a terminal: `apogee complete` with no argument at an interactive
/// prompt must print usage, not silently block reading the user's keystrokes
/// until they work out that Ctrl-D is what it wants. True whenever std::cin's
/// buffer has been replaced, since that is where the input is read from.
[[nodiscard]] bool stdin_is_piped();

/// `--output-format text|json` on a read (the 27j convention, shared since
/// 28h): one JSON document of the same facts as the human view, a turn's
/// `stream-json` refused by name.
void add_read_format(CLI::App* command, const std::shared_ptr<ReadFormat>& format);

/// Reads `path` and returns it as an image content part carrying a `data:` URI.
///
/// Throws std::runtime_error when the file cannot be read or its type is not a
/// recognised image format -- guessed at from the extension, since the wire
/// format needs an explicit media type and there is nowhere to put "unknown".
[[nodiscard]] harness::ContentPart load_image_part(const std::filesystem::path& path);

/// Base64, for the `data:` URIs image parts are carried in.
[[nodiscard]] std::string base64_encode(std::string_view bytes);

/// The image media type implied by `path`'s extension, or empty when the
/// extension is not a format the cloud vendors accept.
[[nodiscard]] std::string image_media_type(const std::filesystem::path& path);

/// Why nothing configured can read `medium` for a conversation on `model`, or
/// empty when something can: the chat model natively, or the helper role that
/// reads it into text -- `vision` for an image or a video's frames,
/// `transcription` for audio (26e).
///
/// **One helper, reached by every surface that takes media.** It exists
/// because the check was originally written inline in `complete.cpp` and simply
/// never written in `chat.cpp`, so `apogee chat --image` handed pictures to a
/// provider that had just said it could not read them. A capability check
/// present on one surface and absent on another is precisely what "parity is
/// the product" forbids, and the fix that lasts is one function rather than a
/// second copy. Since 26e every surface's `--image`, `--attach` and `@path`
/// reach it through `ChatAttachments`.
///
/// It returns a message rather than printing or throwing, so each surface can
/// deliver it in its own idiom: prose on a terminal, a notice in machine mode
/// where stdout carries only JSONL.
///
/// The probes go through `Harness::can_read()`, never a `dynamic_cast` -- so
/// this stays correct the day a backend gains a medium without this file
/// learning that it exists.
[[nodiscard]] std::string attachment_refusal(const harness::Harness& harness,
                                             const std::string& model, harness::Medium medium);

/// The message `attachment_refusal` gives, for `model` and `medium`: what
/// cannot read it, and the helper role that would -- naming `helper`, the
/// model that role is set to, when it is set and cannot either.
///
/// Exposed separately so its content can be asserted directly. It has to be:
/// in a build without llama.cpp no provider ever answers "no", so a test that
/// waits for a real refusal to inspect its wording never runs its own
/// assertions -- which is exactly what the first version of that test did.
[[nodiscard]] std::string media_refusal_message(const std::string& model, harness::Medium medium,
                                                std::string_view helper = {});

/// A model's answer as a command prints it to stdout (57p): at a terminal,
/// drawn as text -- an escape sequence in it shown, never obeyed -- and to a
/// pipe or a file, the bytes as written. `analyze`'s report and `symphonies
/// play`'s output print through it; what a command saves keeps the true
/// bytes either way.
[[nodiscard]] std::string answer_for_stdout(std::string_view answer, bool stdout_is_terminal);

/// Builds the message list for a one-shot turn.
///
/// Order matters and is fixed here so every surface produces the same shape:
/// system prompt, then any extra context, then the user's prompt with its
/// attachments. Context before the prompt because a model weights the last
/// message most, and the prompt is what it should be answering.
///
/// Each text is made UTF-8 (`contracts/utf8.h`) on its way in -- a chat's
/// typed line, `complete`'s prompt, context and system prompt -- since what
/// was read is not always text, and history and requests are strict JSON.
[[nodiscard]] std::vector<harness::ChatMessage> build_messages(
    const std::string& system_prompt, const std::string& context, const std::string& prompt,
    const std::vector<harness::ContentPart>& attachments);

}  // namespace apogee::commands
