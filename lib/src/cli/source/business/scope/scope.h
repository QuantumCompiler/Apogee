#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "agent/tool.h"
#include "contracts/config.h"
#include "secrets/app_scope.h"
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
/// replace or stop the server: never an app's, whatever its scope --
/// `administer_families()` and then `reset`, `uninstall` and `serve`.
[[nodiscard]] const std::vector<std::string>& never_an_apps_families();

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
};

/// Why `scope` cannot be approved, or empty: a backend, agent or recipe the
/// config lacks (a collection may not exist yet), a vendor-CLI backend,
/// an unknown class or family, or a family never an app's.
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

/// The config the app sees: only the scope's backends (the default
/// re-pointed to the first of them when outside; a helper role outside
/// cleared), its collections and the graphs over them alone, no `auto_rag`
/// outside them, only the agents its task kinds name, no suite reaching a
/// backend outside it, no symphony, and recall off.
[[nodiscard]] harness::Config narrow_config(const harness::Config& config, const AppScope& scope);

/// A tool's permission class: `outbound`, `edit`, `write` or `read`,
/// from `outbound`, `edits` and `writes` -- 60a's derivation, until its
/// `permission` field replaces it.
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
[[nodiscard]] std::string command_refusal(const std::vector<std::string>& words,
                                          const AppScope& scope, std::string_view app = {});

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
                                       std::string_view app = {});

/// The scope in plain words, for the person approving it: `<app> on
/// <device> may use … It may not …`. `folder` is where served tools act.
[[nodiscard]] std::string describe_scope(std::string_view app, std::string_view device,
                                         const AppScope& scope, std::string_view folder);

}  // namespace apogee::scope
