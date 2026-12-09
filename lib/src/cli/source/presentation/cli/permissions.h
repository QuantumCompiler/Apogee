#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <istream>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "agent/tool.h"
#include "ansi/ansi.h"
#include "contracts/config.h"
#include "machine/json_reporter.h"
#include "platform/child_process.h"
#include "secrets/grants.h"
#include "views/status_line.h"

/// The permission gate's two halves, as every surface wires them.
///
/// The gate itself lives in `agent/tool.h` and knows nothing about config
/// files or terminals: it asks a `PermissionChecker` for a level and, on
/// `Ask`, a `ConfirmFn` for a yes or no. This file is where those two are
/// made -- from the `permissions:` config, the answers remembered for the
/// session, and whichever prompt the surface has: the terminal's
/// `[y]es / [n]o / [a]lways / [s]ession`, machine mode's `question` event, or
/// nothing at all (`serve`, a pipe), which the gate resolves to deny.
namespace apogee::commands {

class DriverInput;

/// How much a session may do without asking (39b): Claude Code's permission
/// modes, one layer over the gate. A config `deny` and a session `/deny`
/// refuse in every mode.
enum class PermissionMode : std::uint8_t {
    /// The gate as configured: the config's level, the session's answers,
    /// else ask.
    Manual,
    /// A tool that edits a file or a note (`Tool::edits`) runs without
    /// asking; a command, an MCP tool and a website still ask.
    AcceptEdits,
    /// Nothing that writes runs, and the model is told to plan.
    Plan,
    /// Whatever would ask is refused. Never in the Shift+Tab cycle.
    DontAsk,
    /// Nothing asks. Reachable only when the session was started allowing it.
    Bypass,
};

/// Every mode, in the order `/permission-mode` offers them.
inline constexpr std::array kPermissionModes{PermissionMode::Manual, PermissionMode::AcceptEdits,
                                             PermissionMode::Plan, PermissionMode::DontAsk,
                                             PermissionMode::Bypass};

/// `manual`, `accept-edits`, `plan`, `dont-ask`, `bypass`.
[[nodiscard]] std::string_view to_string(PermissionMode mode) noexcept;
/// The mode a word names, or unset.
[[nodiscard]] std::optional<PermissionMode> permission_mode_from_string(
    std::string_view text) noexcept;
/// The modes' words, in order: what `--permission-mode` accepts.
[[nodiscard]] std::vector<std::string> permission_mode_words();
/// What a mode does, in a phrase: `/permission-mode`'s reply and completion.
[[nodiscard]] std::string_view permission_mode_description(PermissionMode mode) noexcept;
/// Claude Code's status words for a mode -- `⏵⏵ accept edits on`, `⏸ plan
/// mode on` -- coloured by `style`; empty for manual, which shows nothing.
[[nodiscard]] std::string permission_mode_label(PermissionMode mode, const ansi::Style& style);
/// Shift+Tab's next: manual → accept-edits → plan → (bypass, when allowed) →
/// manual; from dont-ask, outside the cycle, manual.
[[nodiscard]] PermissionMode next_permission_mode(PermissionMode mode,
                                                  bool bypass_allowed) noexcept;

/// What the user answered `session` for. Shared between the checker and the
/// prompt so an answer given once holds for the run and not the next.
struct SessionApprovals {
    /// Tools, for the ones that write.
    std::set<std::string, std::less<>> tools;
    /// Canonical hosts (`harness/host.h`), for the ones that reach out:
    /// allowing one website is not allowing the next.
    std::set<std::string, std::less<>> hosts;
    /// Said no to for the session, ahead of the prompt (26o): never asked and
    /// never allowed -- over the config's own allow too, since the person at
    /// the keyboard saying no in advance is the safest answer the gate gets.
    std::set<std::string, std::less<>> denied_tools;
    std::set<std::string, std::less<>> denied_hosts;
    /// The session's permission mode (39b). Atomic: the shell's Shift+Tab
    /// moves it from its own thread while a turn may be running, and the
    /// checker reads it at each call.
    std::atomic<PermissionMode> mode{PermissionMode::Manual};
    /// Whether bypass is in the session's Shift+Tab cycle: set at launch by
    /// `--allow-bypass` or `--permission-mode bypass`, or by a yes to
    /// `/permission-mode bypass`'s question. Atomic for the same reason as
    /// the mode: the shell's Shift+Tab reads it on its own thread.
    std::atomic<bool> bypass_allowed{false};
};

/// What a run was started with (26o): `--allow` and `--deny` take a gated
/// tool's name -- `--deny` a website's too -- and `--allow-host` a website.
/// Each is the `session` answer, given before the prompt would ask.
struct PermissionPresets {
    std::vector<std::string> allow{};
    std::vector<std::string> deny{};
    std::vector<std::string> allow_hosts{};

    [[nodiscard]] bool empty() const noexcept {
        return allow.empty() && deny.empty() && allow_hosts.empty();
    }
};

/// The tools a session can be asked about: those in `registry` that write.
[[nodiscard]] std::vector<std::string> gated_tools(const agent::ToolRegistry& registry);
/// Those of them that edit a file or a note (`Tool::edits`, 39b).
[[nodiscard]] std::vector<std::string> edit_tools(const agent::ToolRegistry& registry);

/// A name a preset or a slash verb was given: a gated tool, or a website by
/// its canonical host. `error` names the gated set when it is neither -- a
/// typo must not quietly grant nothing.
struct GatedName {
    std::string key;
    bool host = false;
    std::string error{};
    /// A native tool this build never offers (57k: a shell or git tool where
    /// no program can be started); `error` says so rather than naming the set.
    bool unoffered = false;
    /// A website no list knows whose canonical name is a toolset's word
    /// (`shell`, `web`, `mcp`) or a gated tool's (`run_command.`): that word,
    /// so the surface says the name was taken as a website and what refuses
    /// the tool (CLI-M39). Empty for any other name, and for a known host.
    std::string shares{};
};

/// Whether a name that is no gated tool reads as a website (57o): dotted,
/// bracketed, holding a `:` (an IPv6 literal), or a single label with no `_`
/// -- `localhost`, an intranet name. A dotless name with a `_` is shaped like
/// a tool, so a mistyped one is refused as a typo. `canonical_host` still
/// has to accept it.
[[nodiscard]] bool website_shaped(std::string_view name) noexcept;

/// **The one function every no path reads a name through** (`--deny`,
/// `/deny`, `/allow`, `/revoke`, and the offers of each). In order: a gated
/// tool is that tool; a native tool this build never offers is refused
/// saying why (57k); then, unless `websites` is false (`--allow`, 26o), a
/// name whose canonical host `known` holds (`host_listed`) is that website
/// whatever its shape, so a listed or answered `my_host` is deniable
/// (CLI-M39); a website-shaped name is a website (57o), `shares` set when it
/// is named like a toolset or a gated tool; anything else is the typo, its
/// refusal naming `<name>.` when that spelling is a website. `known` is the
/// run's known hosts (`known_hosts`). `child_processes` is the platform's
/// answer by default; a test sets it to see either side on any host.
/// `unstarted` ends the listing of `gated` in a refusal decided before the
/// MCP servers were started (`unstarted_servers_clause`, CLI-M38).
[[nodiscard]] GatedName name_gated(std::string_view name, const std::vector<std::string>& gated,
                                   const std::vector<std::string>& known, bool websites = true,
                                   bool child_processes = platform::supports_child_processes(),
                                   std::string_view unstarted = {});

/// The hosts a run already knows (CLI-M39), which `name_gated` takes as
/// websites whatever their shape: `listed` -- the gate's own list,
/// `listed_hosts` -- then those the session allowed and denied.
[[nodiscard]] std::vector<std::string> known_hosts(const std::vector<std::string>& listed,
                                                   const SessionApprovals& approvals);

/// Which verb a pointer is said for (CLI-M39).
enum class PointerVerb : std::uint8_t {
    /// `--deny`, at launch.
    LaunchDeny,
    /// `/deny`, in chat.
    ChatDeny,
    /// `/allow`, in chat.
    ChatAllow,
};

/// What a website named like a toolset or a gated tool (`GatedName::shares`)
/// points to instead, in `verb`'s words (CLI-M39): the deny or allow of the
/// set's writers and, to refuse, `tools.disabled` -- `to refuse the shell's
/// tool, --deny run_command, or leave the toolset out with tools.disabled:
/// [shell]`; that a set's tools only read; `web`'s per-website ask; `mcp`'s
/// per-tool names; or the tool itself for a tool's name. Empty for an empty
/// `shares`.
[[nodiscard]] std::string shared_name_pointer(std::string_view shares, PointerVerb verb);

/// The launch's note for a deny taken as such a website (CLI-M39): `'<given>'
/// is taken as a website` (`as the website <key>` when the canonical name
/// differs), then the pointer -- what stderr says in text and a `notice` in
/// machine mode. Empty when `name.shares` is.
[[nodiscard]] std::string shared_name_note(std::string_view given, const GatedName& name);

/// What a refusal's listing of the tools that ask ends with when it was
/// decided before `servers` -- the MCP servers the run would dial -- were
/// started (CLI-M38): each server's tools by their prefix, said not started
/// -- `; and mcp__a__* and mcp__b__*, whose servers a refused run does not
/// start` -- or empty for none. Chat's listing and a task's both end with it.
[[nodiscard]] std::string unstarted_servers_clause(const std::vector<std::string>& servers);

/// `--allow`, `--allow-host` and `/allow`: allowed for the session, a
/// denial of it lifted. `--deny` and `/deny`: denied, an allowance lifted.
void allow_for_session(SessionApprovals& approvals, const GatedName& name);
void deny_for_session(SessionApprovals& approvals, const GatedName& name);
/// `/revoke`: the session's own answer forgotten; false when it had none.
bool revoke_for_session(SessionApprovals& approvals, const GatedName& name);

/// What seeding a run's answers said (CLI-M39).
struct SeededPresets {
    /// The first refusal, or empty.
    std::string refused{};
    /// A note for each `--deny` taken as a website named like a toolset or a
    /// gated tool (`shared_name_note`), in the flags' order.
    std::vector<std::string> notes{};
};

/// Seeds a run's answers from its flags: `--allow`, then `--allow-host`,
/// then `--deny`, each name read by `name_gated` with the run's known hosts
/// -- `listed` (`listed_hosts` of the run's config) and what the session
/// holds by then, the `--allow-host` hosts among them. `unstarted` as
/// `name_gated` takes it.
[[nodiscard]] SeededPresets seed_approvals(SessionApprovals& approvals,
                                           const PermissionPresets& presets,
                                           const std::vector<std::string>& gated,
                                           const std::vector<std::string>& listed,
                                           std::string_view unstarted = {});

/// **The flags' verdict before any MCP server starts** (CLI-M38):
/// `seed_approvals` into answers thrown away, over every `--allow-host` and
/// each `--allow` and `--deny` name that is no MCP tool's
/// (`mcp::is_namespaced`), against `gated_native` -- the tools that ask in
/// the registry built without dialling (`make_native_tools`). Such a name's
/// verdict cannot depend on a server, so this is the seed's own refusal in
/// its own words, the listing ending with `servers` by prefix; empty, and
/// the full seed after the dial judges the MCP names, exactly as before.
/// `listed` as `seed_approvals` takes it; the notes are the full seed's to
/// say.
[[nodiscard]] std::string preflight_presets(const PermissionPresets& presets,
                                            const std::vector<std::string>& gated_native,
                                            const std::vector<std::string>& servers,
                                            const std::vector<std::string>& listed);

/// `/permissions`: each gated tool's effective answer and where it comes
/// from -- the config, this session, the mode, or the default -- then the
/// websites the session answered and the ones the config lists. Outside
/// manual the mode leads (39b); `edits` are the gated tools that edit.
/// `grants`, when given, are the person's own (63d), said `yours, always`.
[[nodiscard]] std::vector<std::string> describe_permissions(
    const harness::Config& config, const SessionApprovals& approvals,
    const std::vector<std::string>& gated, const std::vector<std::string>& edits = {},
    const secrets::PersonGrants* grants = nullptr);

/// The hosts the gate lets through without asking: `tools.allowed_hosts` as
/// written, then the host of the search instance `tools.search` names when
/// it names a usable one (25e) -- the user named it, which is the consent.
/// The checker judges by this list, and `--deny`'s and `/deny`'s completion
/// offers from it (CLI-M36), each entry as `name_gated` reads it.
[[nodiscard]] std::vector<std::string> listed_hosts(const harness::Config& config);

/// Where an `always` lands (63d).
enum class ConsentPlace : std::uint8_t {
    /// The config, through the one editor: the owner's own answer at the
    /// server Mac's terminal or over its pipes -- today's, unchanged.
    Config,
    /// The answering person's own grants (`secrets/grants.h`): any answer
    /// over the network, the owner's included. Never the config.
    Grants,
    /// Nowhere past the session: a person whose access keeps nothing (a
    /// guest), whose `always` is held as `session`.
    Session,
};

/// Whose consent a session's answers are, and where its `always` lands.
struct ConsentHome {
    ConsentPlace place = ConsentPlace::Config;
    std::filesystem::path config_path{};
    /// The person's grants file, for `Grants`.
    std::filesystem::path grants_path{};
    /// The person's id (`owner` for the owner's devices), for a served one.
    std::string person{};
    /// True in a child `serve` started for a device: each answer is then
    /// audited with the person and the device (62f's entries).
    bool served = false;
};

/// The owner's local home: the config.
[[nodiscard]] ConsentHome config_consent_home(std::filesystem::path config_path);
/// A person's: their grants under `config_path`'s folder, or the session
/// alone when they keep nothing (`keeps` false).
[[nodiscard]] ConsentHome person_consent_home(const std::filesystem::path& config_path,
                                              std::string_view person, bool keeps);
/// This process's: in a child `serve` started for a device (`--scope-file`),
/// its person's -- the owner's own `owner` grants for an owner's device, a
/// member's theirs -- else the config. A standalone run reads nothing new.
[[nodiscard]] ConsentHome process_consent_home(const std::filesystem::path& config_path);

/// The checker. For a tool that writes: the config's level for the tool, then
/// the session's answers, then the session's mode (39b: plan refuses every
/// writer, accept-edits allows an edit, bypass allows, dont-ask refuses),
/// then `Ask`. For an outbound one: the host in
/// `tools.allowed_hosts`, then the session's hosts, then `Ask` -- so a
/// surface with nobody to ask reaches only the listed hosts. `approvals` may
/// be null (nothing is remembered).
[[nodiscard]] agent::PermissionChecker make_permission_checker(
    const harness::Config& config, std::shared_ptr<SessionApprovals> approvals);

/// The same, with the person's grants as one layer (63d) when `home` is a
/// person's: after the config's `deny`, a session's `/deny`, plan mode and
/// the config's `allow`, and before the session's answers and the mode --
/// a grant only answers an ask in advance. Read fresh at each check, so an
/// `always` given in another session reaches this one. The config's home
/// adds nothing: the owner's local checker is today's.
[[nodiscard]] agent::PermissionChecker make_permission_checker(
    const harness::Config& config, std::shared_ptr<SessionApprovals> approvals,
    const ConsentHome& home);

/// The permission prompt's first line: the tag, the tool, and `-> <target>`
/// when there is one -- for a file writer the file the call writes (57o).
/// The tool and the target are drawn as lines, shown and never obeyed (57p).
[[nodiscard]] std::string permission_prompt_line(const agent::GateRequest& request,
                                                 const ansi::Style& style);

/// Every line the prompt draws above its question (57p), which the terminal
/// and the full-screen shell both print: the first line, then the detail --
/// a file writer's change by its counts (52a), any other detail whole, as
/// text, each of its lines indented under the prompt, so nothing in it starts
/// at column 0 where a prompt line starts. A detail that is the target
/// itself is not said twice.
[[nodiscard]] std::vector<std::string> permission_prompt_lines(const agent::GateRequest& request,
                                                               const ansi::Style& style);

/// The terminal prompt, or null when there is no terminal to prompt on -- and
/// a null ConfirmFn is exactly what makes `ask` deny on a pipe.
///
/// `always` is written through the config editor (one mutation path) and
/// remembered for the session too -- `permissions.<tool>: allow` for a tool
/// that writes, the host added to `tools.allowed_hosts` for an outbound one;
/// `session` is remembered only; `yes` allows this once; anything else denies.
[[nodiscard]] agent::ConfirmFn terminal_confirm_fn(StatusLine& status, ansi::Style style,
                                                   std::filesystem::path config_path,
                                                   std::shared_ptr<SessionApprovals> approvals);

/// The answer `text` gives a permission prompt, applied: `yes`/`y` allows
/// once, `session`/`s` remembers it for the run, `always`/`a` remembers it
/// and writes it to the config through the one editor (`permissions.<tool>:
/// allow`, or the host into `tools.allowed_hosts`); anything else denies.
/// Returns whether the call may run; `note` says what was written, or why
/// writing failed. The one path every prompt -- the terminal's, machine
/// mode's, the full-screen shell's (32c) -- answers through.
[[nodiscard]] bool answer_permission(std::string_view text, const agent::GateRequest& request,
                                     const std::filesystem::path& config_path,
                                     const std::shared_ptr<SessionApprovals>& approvals,
                                     std::string& note);

/// The same answer, landing at `home` (63d): `always` writes the config for
/// `Config`, the person's grants for `Grants` (`<tool>: always allowed for
/// you on this server`), and nothing past the session for `Session`. A
/// served home's answer is audited: the person, the device, the tool and
/// the answer word, never the target.
[[nodiscard]] bool answer_permission(std::string_view text, const agent::GateRequest& request,
                                     const ConsentHome& home,
                                     const std::shared_ptr<SessionApprovals>& approvals,
                                     std::string& note);

/// Machine mode's prompt: a `question` event with `"kind": "permission"`,
/// answered by an ordinary `answer` line -- `yes`, `no`, `always`, `session`.
/// A driver that closes stdin with the prompt outstanding fails the turn,
/// the way an unanswered question does.
/// An `always`'s note -- where it landed -- is said as a `notice` (63d).
[[nodiscard]] agent::ConfirmFn make_driver_confirm_fn(JsonReporter& reporter, DriverInput& input,
                                                      std::filesystem::path config_path,
                                                      std::shared_ptr<SessionApprovals> approvals);
/// The same, landing at `home`; the question's `always` option says where.
[[nodiscard]] agent::ConfirmFn make_driver_confirm_fn(JsonReporter& reporter, DriverInput& input,
                                                      ConsentHome home,
                                                      std::shared_ptr<SessionApprovals> approvals);

/// Plan mode's note for a turn's system prompt (39b), or empty in any other
/// mode: it rides the turn, never the transcript.
[[nodiscard]] std::string plan_note(const SessionApprovals& approvals);

/// The refusal's reason a mode gives the model (39b): plan mode's and
/// dont-ask's, read from the mode at the call; empty otherwise.
[[nodiscard]] agent::RefusalNote mode_refusal(std::shared_ptr<const SessionApprovals> approvals);

/// Both halves, so a surface hands them to the loop as one thing.
struct ToolGate {
    agent::PermissionChecker permission;
    agent::ConfirmFn confirm;
    /// The session's answers and mode (39b), for plan mode's note and a
    /// refusal's reason; null where no session holds any.
    std::shared_ptr<const SessionApprovals> approvals{};
};

}  // namespace apogee::commands
