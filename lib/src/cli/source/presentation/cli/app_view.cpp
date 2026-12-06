#include "cli/app_view.h"

#include <utility>

#include "contracts/config.h"
#include "scope/scope.h"

namespace apogee::commands {
namespace {

std::optional<httpserver::ScopeGrant>& held() {
    static std::optional<httpserver::ScopeGrant> grant;
    return grant;
}

std::optional<httpserver::ScopeGrant>& held_caller() {
    static std::optional<httpserver::ScopeGrant> caller;
    return caller;
}

}  // namespace

const httpserver::ScopeGrant* scope_caller() noexcept {
    const std::optional<httpserver::ScopeGrant>& caller = held_caller();
    return caller.has_value() ? &*caller : nullptr;
}

const httpserver::ScopeGrant* app_grant() noexcept {
    const std::optional<httpserver::ScopeGrant>& grant = held();
    return grant.has_value() ? &*grant : nullptr;
}

std::string adopt_scope_file(const std::filesystem::path& path) {
    held().reset();
    held_caller().reset();
    harness::set_config_view({});
    if (path.empty()) {
        return {};
    }
    std::string error;
    std::optional<httpserver::ScopeGrant> grant = httpserver::read_scope_file(path, error);
    if (!grant.has_value()) {
        return error;
    }
    held_caller() = grant;
    if (!grant->is_held()) {
        // An owner's device's caller file (62f): named, held to nothing. A
        // member's device is held to their access like an app (63a).
        return {};
    }
    held() = std::move(grant);
    const secrets::AppScope scope = held()->scope;
    harness::set_config_view(
        [scope](harness::Config config) { return scope::narrow_config(config, scope); });
    return {};
}

agent::ToolRegistry narrowed_for_app(agent::ToolRegistry registry) {
    if (const httpserver::ScopeGrant* grant = app_grant()) {
        return scope::narrow_tools(registry, grant->scope);
    }
    return registry;
}

agent::PermissionChecker scoped_for_app(agent::PermissionChecker checker) {
    if (const httpserver::ScopeGrant* grant = app_grant()) {
        return scope::scoped_permission(std::move(checker), grant->scope);
    }
    return checker;
}

std::string task_starter() {
    const httpserver::ScopeGrant* grant = app_grant();
    return grant == nullptr ? std::string{} : secrets::record_owner(httpserver::grant_row(*grant));
}

}  // namespace apogee::commands
