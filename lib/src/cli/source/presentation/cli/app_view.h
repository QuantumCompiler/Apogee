#pragma once

#include <filesystem>
#include <optional>
#include <string>

#include "agent/tool.h"
#include "httpserver/scope_file.h"

/// What this process may do when `serve` started it on a paired app's
/// behalf (59f): the grant read from `--scope-file`, held for the run.
///
/// Set once, by the root, before any command runs; read by the few places
/// a scope reaches inside a child -- every `load_config` returns the config
/// narrowed to it (`harness::set_config_view`), every tool registry is
/// narrowed to its classes and every permission checker made a standing
/// grant of them, and a task's verbs reach only the tasks the app started.
/// Unset -- every standalone run, and every child `serve` starts for a
/// device -- nothing here does anything, and nothing reads a registry.
namespace apogee::commands {

/// The grant this process runs under, or null.
[[nodiscard]] const httpserver::ScopeGrant* app_grant() noexcept;

/// Who `serve` started this process for (62f): the app's grant or a
/// device's caller file read from `--scope-file`, or null on a standalone
/// run. Its kind, name and door are the audit's actor for every act here.
[[nodiscard]] const httpserver::ScopeGrant* scope_caller() noexcept;

/// Reads `path` and holds the process to it, or returns why not (nothing
/// held). An empty path lets go of any grant held, so an in-process run
/// after it starts clean.
[[nodiscard]] std::string adopt_scope_file(const std::filesystem::path& path);

/// `registry` narrowed to the grant's classes, or itself when there is none.
[[nodiscard]] agent::ToolRegistry narrowed_for_app(agent::ToolRegistry registry);

/// `checker` as the grant's standing grant, or itself when there is none; a
/// member's own device's (63d) offered only, its asks left to the person.
[[nodiscard]] agent::PermissionChecker scoped_for_app(agent::PermissionChecker checker);

/// Who a task started in this process is recorded as started by: `app:<name>`
/// under a grant, else empty (the person).
[[nodiscard]] std::string task_starter();

}  // namespace apogee::commands
