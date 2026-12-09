#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "agent/tool.h"
#include "contracts/config.h"
#include "contracts/layout.h"
#include "secrets/app_scope.h"
#include "secrets/grants.h"
#include "secrets/people.h"
#include "tasks/policy.h"

/// The one narrowing (59f): what a paired app's scope means.
///
/// An app's scope (`secrets::AppScope`, approved by the person at pairing)
/// is held at every door -- the OpenAI plane, the harness plane's sessions,
/// the command door, served tasks and the tool registry each offers -- and
/// every one of them asks here, so no door keeps its own idea of a scope.
///
/// **A scope never widens past the config.** `narrow_config` keeps only what
/// the config holds and the scope names; a name the config lacks reaches
/// nothing. A tool class the scope grants still meets the config's
/// `permissions:`, where `deny` wins.
///
/// Standalone Apogee never reads any of this: a scope is the server's
/// concept, handed to a child only by `serve` (`--scope-file`).
namespace apogee::scope {

using secrets::AppScope;

/// The tool permission classes a scope may grant (60a's derivation).
[[nodiscard]] const std::vector<std::string>& tool_classes();

/// The families whose purpose is the server's settings and who may reach it
/// (62g): `apps`, `audit`, `auth`, `config`, `devices` -- every leaf of them
/// is administering or a read the owner keeps, so none is ever an app's. The
/// one list: the network door's classification law (`cli/remote_parity`)
/// reads it for the families it holds every leaf of, and
/// `never_an_apps_families` is built from it.
[[nodiscard]] const std::vector<std::string>& administer_families();

/// The command families that decide who may do what, and the ones that
/// replace or stop the server or spend on it: never an app's, whatever its
/// scope -- `administer_families()` (with `people` since 63a) and then
/// `reset`, `uninstall`, `serve` and `train`.
[[nodiscard]] const std::vector<std::string>& never_an_apps_families();

/// The families never a member's (63a), whatever their access: the same
/// list as an app's -- a member who could edit the config or the registry
/// could widen their own access.
[[nodiscard]] const std::vector<std::string>& never_a_members_families();

/// A member's own acts (63g): commands that change only the member's own
/// root -- `datasets consent`, their say over whether the owner may read
/// their chats into a dataset, and (63d) `people grants`, their own standing
/// answers read and forgotten -- which a member's device runs whatever their
/// access. Never an app's: an app is held to its scope.
[[nodiscard]] const std::vector<std::string>& own_acts();

/// The scope a new app gets: the backend `models.default` names now,
/// written out, and nothing else.
[[nodiscard]] AppScope default_scope(const harness::Config& config);

/// `--allow` and `--deny` items -- `backend:NAME`, `collection:NAME`,
/// `tools:CLASS`, `command:WORDS`, `task:goal|recipe:NAME|agent:NAME` --
/// applied to `scope`: allows first (each once), then denies. Returns why an
/// item is malformed, or empty (then `scope` is changed).
[[nodiscard]] std::string apply_scope_items(AppScope& scope, const std::vector<std::string>& allow,
                                            const std::vector<std::string>& deny);

/// What approval reads beyond the config: whether words name a command
/// family the network door classifies, and whether a recipe exists.
struct ApproveContext {
    const harness::Config* config = nullptr;
    std::function<bool(std::string_view words)> is_command{};
    std::function<bool(std::string_view name)> recipe_exists{};
    /// The person's access (63a): an app of a member's is approved within
    /// it, and nothing beyond. Null for the owner's apps, held to the config
    /// alone.
    const AppScope* ceiling = nullptr;
    /// The member's name, for the `people access` line a refusal names.
    std::string person{};
};

/// Why `scope` cannot be approved, or empty: a backend, agent or recipe the
/// config lacks (a collection may not exist yet), a vendor-CLI backend,
/// an unknown class or family, a family never an app's, or (63a) anything
/// beyond `context.ceiling`, naming the `people access` line that widens it.
[[nodiscard]] std::string scope_refusal_on_approve(const AppScope& scope,
                                                   const ApproveContext& context);

/// Whether the scope names `key` (case ignored).
[[nodiscard]] bool has_backend(const AppScope& scope, std::string_view key);
[[nodiscard]] bool has_collection(const AppScope& scope, std::string_view name);
[[nodiscard]] bool has_tool_class(const AppScope& scope, std::string_view tool_class);

/// Whether `now` still grants all `granted` did, case ignored: a scope that
/// lost any part of it is narrowed (59f), which shuts an app out of a live
/// session and halts its running task.
[[nodiscard]] bool still_covers(const AppScope& now, const AppScope& granted);

/// What `requested` asks for beyond `scope` (62h): each part's items the
/// scope does not hold (case ignored, as `still_covers` reads them), in the
/// asked order -- empty when nothing more is asked. Every surface computes
/// an app's "asks for" here, so `apps list` and `GET /v1/admin/apps` agree.
[[nodiscard]] AppScope asks_for(const AppScope& requested, const AppScope& scope);

/// Whether generation on a backend of the config is billed per call: the
/// provider's own word (`Harness::generation_is_metered`'s, asked of a
/// provider built from the entry), unknown read as metered.
using MeteredCheck = std::function<bool(std::string_view backend)>;

/// What a member's access starts from (63a): `preset` (`full`, `family`,
/// `limited`) expanded against `config` now and written out by name, so a
/// config that later gains a backend never widens anyone. A backend is
/// local when it is not a vendor CLI and `metered` says it costs nothing.
/// `recipes` are the recipe names Full's tasks cover. An unknown preset is
/// empty.
[[nodiscard]] AppScope preset_access(std::string_view preset, const harness::Config& config,
                                     const MeteredCheck& metered,
                                     const std::vector<std::string>& recipes = {});

/// Whether `preset` keeps anything of its person's: false for Limited.
[[nodiscard]] bool preset_keeps(std::string_view preset);

/// Why `access` cannot be a member's, or empty: a family never a member's,
/// a metered backend (a member uses this server's local models, until a
/// household key), or anything 59f's approval refuses (`context`, whose
/// ceiling is ignored here).
[[nodiscard]] std::string access_refusal(const AppScope& access, const harness::Config& config,
                                         const MeteredCheck& metered,
                                         const ApproveContext& context);

/// The one composition (63a): what a member's app may use is its scope
/// within its person's access -- each part the items both name, a command
/// family the narrower of two that nest. `client` (an app offering its own
/// tools, which reach nothing of the server's) is the scope's alone. A
/// member's device composes its access with nothing: its access.
[[nodiscard]] AppScope compose(const AppScope& access, const AppScope& scope);

/// The config a caller sees (63a): narrowed by its person's access, then by
/// its app's scope -- `narrow_config` applied twice, each null to skip. The
/// owner's credentials pass both null and see the config whole.
[[nodiscard]] harness::Config effective(const harness::Config& config, const AppScope* access,
                                        const AppScope* scope);

/// What `scope` holds that `access` no longer allows (63a), for `apps list`:
/// each part's items outside it, in the scope's order.
[[nodiscard]] AppScope beyond(const AppScope& scope, const AppScope& access);

/// Whether any part of `scope` is non-empty.
[[nodiscard]] bool any(const AppScope& scope);

/// The `people access` line that would grant `item` to `person`, rendered.
[[nodiscard]] std::string access_line(std::string_view person, std::string_view item);

/// A member's access in plain words, for the owner adding or changing it:
/// `<person> may use … They may not …`, and, when `keeps` is false, that
/// nothing of theirs is kept.
[[nodiscard]] std::string describe_access(std::string_view person, const AppScope& access,
                                          bool keeps, std::string_view folder);

/// The config the app sees: only the scope's backends (the default
/// re-pointed to the first of them when outside; a helper role outside
/// cleared), its collections and the graphs over them alone, no `auto_rag`
/// outside them -- or outside `own`, a member's own collections (63f), which
/// are never config entries -- only the agents its task kinds name, no suite
/// reaching a backend outside it, no symphony, and recall off.
[[nodiscard]] harness::Config narrow_config(const harness::Config& config, const AppScope& scope,
                                            const std::vector<std::string>& own = {});

/// What one person's retrieval reaches (63f).
struct VisibleCollections {
    /// The install's shared collections and named graphs handed out: every
    /// one for the owner; for a member those their access names, and a named
    /// graph only when every collection it spans is.
    std::vector<std::string> shared{};
    /// The person's own collections on disk (a member's; the owner's own are
    /// the shared ones).
    std::vector<std::string> own{};
};

/// **The one visibility rule** (63f): what `person` (empty: the owner)
/// reaches under `access` (null: the owner's, whole). `rag_query`,
/// `auto_rag`, `--rag`, the recalled decisions, the graph tools, graph
/// expansion and discovery all read through it -- by the reach it makes
/// (`reach_for`), which the layout's store resolution reads. A member never
/// reaches another member's own collection, and nor does the owner.
[[nodiscard]] VisibleCollections visible_collections(std::string_view person,
                                                     const harness::Config& config,
                                                     const AppScope* access);

/// The reach a member's request or child runs under: their person, the
/// shared names `visible_collections` hands them, and whether anything of
/// theirs is kept.
[[nodiscard]] harness::CollectionReach reach_for(std::string_view person,
                                                 const harness::Config& config,
                                                 const AppScope& access, bool keeps);

/// Why a NEW collection named `name` may not be made by `person` (empty: the
/// owner), or empty (63f): a collection's name is one between the install's
/// shared collections and a person's own. A member's may not take a shared
/// name (a store on disk or a config entry); the owner's may not take a
/// member's own name -- said without the member or anything of theirs.
[[nodiscard]] std::string collection_name_clash(std::string_view name, std::string_view person,
                                                const harness::Config& config);

/// A tool's permission class: `outbound`, `shell`, `edit`, `write` or
/// `read`, from `outbound`, its ACP kind, `edits` and `writes` -- 60a's
/// derivation, until its `permission` field replaces it. Since 63c a tool
/// that starts a process (ACP kind `execute`: `run_command`) is `shell`, a
/// class of its own held apart from `write`, which keeps file writes and
/// notes: no preset grants it, and the owner grants it by name.
[[nodiscard]] std::string tool_class(const agent::Tool& tool);

/// `registry` with every tool whose class the scope does not grant
/// removed, as `apply_tool_policy` filters: a tool that is not registered
/// is not offered, whatever the model asks.
[[nodiscard]] agent::ToolRegistry narrow_tools(const agent::ToolRegistry& registry,
                                               const AppScope& scope);

/// The gate for an app's calls: a granted class is a standing grant -- its
/// tools run without asking -- unless `base` (the config's checker) denies;
/// a website is reached only where `outbound` is granted and the config
/// already allows the host, since no prompt can reach anyone.
[[nodiscard]] agent::PermissionChecker scoped_permission(agent::PermissionChecker base,
                                                         const AppScope& scope);

/// The gate for a member's own device or request (63d): their access
/// *offers* tools -- the registry is narrowed to its classes -- and never
/// answers for them. `base` (the config, the person's grants, the session's
/// answers) decides as it would for the owner, an ask staying an ask for the
/// person to answer; a website is reached only where `outbound` is offered.
[[nodiscard]] agent::PermissionChecker offered_permission(agent::PermissionChecker base,
                                                          const AppScope& access);

/// `base` with a person's grants (63d) answering its asks: a tool or a
/// website they answered `always` for turns `Ask` into `Allow`, and nothing
/// else changes -- every no `base` says stands. For a served request, where
/// no session holds answers and no mode runs, this is the gate's order.
[[nodiscard]] agent::PermissionChecker with_grants(
    agent::PermissionChecker base, std::shared_ptr<const secrets::GrantsStore> grants);

/// The `apps scope` line that would grant `item` to `app`, rendered.
[[nodiscard]] std::string grant_line(std::string_view app, std::string_view item);

/// `<what> is outside this app's scope -- the person grants it on the
/// server: <grant line>`. The same whether or not the thing exists. The app
/// is named by the caller's line, never here, so a door with no name yet
/// says the item alone.
[[nodiscard]] std::string scope_refused(std::string_view what, std::string_view app,
                                        std::string_view item);

/// Why `words` (a command's argv, root flags aside) is outside `scope`, or
/// empty. Matched by word prefix, as the network door's classifier is; a
/// family never an app's is refused whatever the scope.
///
/// For a member's device (63a) pass `person` and no `app`: the refusal then
/// names the person's access and the `people access` line that widens it.
[[nodiscard]] std::string command_refusal(const std::vector<std::string>& words,
                                          const AppScope& scope, std::string_view app = {},
                                          std::string_view person = {});

/// `<what> is outside <person>'s access -- the owner grants it on the
/// server: <access line>` (63a), the words a member's device is refused in.
[[nodiscard]] std::string access_refused(std::string_view what, std::string_view person,
                                         std::string_view item);

/// What a task asks for, as `task_refusal` reads it.
struct TaskAsk {
    std::string model{};
    std::string agent{};
    std::string recipe{};
    std::vector<std::string> grants{};
};

/// Why a task `asked` is outside `scope`, or empty: its kind (`goal`, or the
/// recipe's or the agent's), its backend, and each grant's class; then, when
/// `ceiling` is given, the grants held to the config by `grant_refusal`.
[[nodiscard]] std::string task_refusal(const TaskAsk& asked, const AppScope& scope,
                                       const tasks::GrantScope* ceiling = nullptr,
                                       std::string_view app = {}, std::string_view person = {});

/// The scope in plain words, for the person approving it: `<app> on
/// <device> may use … It may not …`. `folder` is where served tools act.
[[nodiscard]] std::string describe_scope(std::string_view app, std::string_view device,
                                         const AppScope& scope, std::string_view folder);

// ---------------------------------------------------------------------------
// What each person may spend (63c)
// ---------------------------------------------------------------------------

using secrets::Allowance;
using secrets::AllowanceLimit;

/// `tokens:N/PERIOD` or `cost:N/PERIOD` (PERIOD `day`, `week`, `month`;
/// N more than 0, `,` and `_` allowed as separators), or nullopt with
/// `error` saying what is wrong.
[[nodiscard]] std::optional<AllowanceLimit> parse_limit(std::string_view text, std::string& error);

/// The limit as `--limit` spells it: `tokens:1000/day`.
[[nodiscard]] std::string limit_text(const AllowanceLimit& limit);

/// The limit in plain words: `1,000 tokens a day`, `5.00 USD of estimated
/// cost a month`.
[[nodiscard]] std::string limit_words(const AllowanceLimit& limit, std::string_view currency);

/// What a member's credentials may route to: their access's backends, then
/// their cloud grant's -- the metered ones the meter holds to the limit.
[[nodiscard]] AppScope usable_access(const AppScope& access, const Allowance& allowance);

/// Why `allowance` cannot be a member's, or empty (63c): a cloud grant
/// naming a backend the config lacks, a vendor CLI, or one that is not
/// metered (a local model needs no grant: `--allow backend:NAME`); a grant
/// without a limit; a cost limit while any granted backend has no `price`.
[[nodiscard]] std::string allowance_refusal(const Allowance& allowance,
                                            const harness::Config& config,
                                            const MeteredCheck& metered);

/// Why `root` cannot be `person`'s files root, or empty (63c): not an
/// absolute, existing folder; or it overlaps the install's root (it holds
/// it, or lies in it outside the person's own root), another member's files
/// root or personal root, or the owner's `tools.fs_root`.
[[nodiscard]] std::string files_root_refusal(const std::filesystem::path& root,
                                             std::string_view person,
                                             const std::vector<secrets::Person>& people,
                                             const harness::Config& config);

/// Where a member's served file tools, git walk and shell work: their
/// `files_root`, else `people/<id>/files/`.
[[nodiscard]] std::filesystem::path files_root_of(std::string_view person,
                                                  const Allowance& allowance);

/// The allowance in plain words, for the owner granting it: the cloud line
/// ("Bob may use 'household' up to 1,000 tokens a day, on the key that entry
/// resolves; their local models are unlimited."), the files and notes roots,
/// and -- when `shell` is granted -- what it means.
[[nodiscard]] std::string describe_allowance(std::string_view person, const AppScope& access,
                                             const Allowance& allowance,
                                             const std::filesystem::path& files_root,
                                             const std::filesystem::path& notes_root,
                                             std::string_view currency);

/// `people access <person> --cloud <backend> --limit tokens:N/day`, rendered:
/// the line a refusal names.
[[nodiscard]] std::string cloud_line(std::string_view person, std::string_view backend);

}  // namespace apogee::scope
