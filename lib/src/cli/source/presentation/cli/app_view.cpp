#include "cli/app_view.h"

#include <utility>

#include "contracts/config.h"
#include "contracts/layout.h"
#include "contracts/paths.h"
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
    harness::set_process_person({});
    if (path.empty()) {
        return {};
    }
    std::string error;
    std::optional<httpserver::ScopeGrant> grant = httpserver::read_scope_file(path, error);
    if (!grant.has_value()) {
        return error;
    }
    held_caller() = grant;
    // Whose process this is (63b): a member's, set once, here -- never from
    // argv or the environment. Their personal rows are theirs from now on: a
    // kept member's root is made private before anything is written to it,
    // and a guest's never made at all (nothing of theirs is kept).
    if (!grant->person.empty()) {
        harness::set_process_person(grant->person);
        if (grant->keeps) {
            if (const harness::SeedResult seeded = harness::seed_person(grant->person);
                !seeded.ok()) {
                return seeded.error;
            }
        }
    }
    if (!grant->is_held()) {
        // An owner's device's caller file (62f): named, held to nothing. A
        // member's device is held to their access like an app (63a).
        return {};
    }
    held() = std::move(grant);
    const secrets::AppScope scope = held()->scope;
    // A kept member's own device recalls from their own index (63b), which
    // their person's root now is; an app never recalls (59f), nor a guest.
    const bool own_recall = !held()->is_app() && !held()->person.empty() && held()->keeps;
    harness::set_config_view([scope, own_recall](harness::Config config) {
        const bool recall = config.memory.recall;
        harness::Config narrowed = scope::narrow_config(config, scope);
        if (own_recall) {
            narrowed.memory.recall = recall;
        }
        return narrowed;
    });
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
