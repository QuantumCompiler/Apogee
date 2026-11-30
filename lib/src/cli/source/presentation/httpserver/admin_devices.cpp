#include "httpserver/admin_devices.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <string>

#include "contracts/layout.h"
#include "httpserver/device_auth.h"
#include "tasks/ledger.h"

namespace apogee::httpserver {

HttpResponse admin_list_devices(const secrets::DeviceRegistry& registry) {
    nlohmann::json data = nlohmann::json::array();
    for (const secrets::DeviceView& device : registry.list()) {
        data.push_back(device_json(device));
    }
    nlohmann::json body{{"object", "list"}, {"data", data}};
    if (const std::string warning = registry.warning(); !warning.empty()) {
        body["warning"] = warning;
    }
    return json_response(200, body);
}

HttpResponse admin_revoke_device(secrets::DeviceRegistry& registry, const HttpRequest& request) {
    const nlohmann::json body = nlohmann::json::parse(request.body, nullptr, false);
    const auto name = body.is_object() ? body.find("name") : body.end();
    if (body.is_discarded() || !body.is_object() || name == body.end() || !name->is_string() ||
        name->get<std::string>().empty()) {
        return error_response(400, "the body must name the device: {\"name\": \"…\"}");
    }
    const std::string wanted = secrets::clean_device_name(name->get<std::string>());
    secrets::RevokeResult revoked;
    try {
        revoked = registry.revoke_named(wanted);
    } catch (const std::runtime_error& e) {
        return error_response(500, e.what(), kServerError);
    }
    if (!revoked.removed) {
        return error_response(404, "no paired device named '" + wanted + "'", kNotFoundError);
    }
    nlohmann::json out{{"object", "device.revoked"}, {"name", wanted}};
    if (!revoked.apps.empty()) {
        out["apps"] = revoked.apps;
    }
    return json_response(200, out);
}

namespace {

std::string lower(std::string_view text) {
    std::string out{text};
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

std::vector<std::string> string_list(const nlohmann::json& body, std::string_view key, bool& ok) {
    std::vector<std::string> out;
    const auto it = body.find(key);
    if (it == body.end() || it->is_null()) {
        return out;
    }
    if (!it->is_array()) {
        ok = false;
        return out;
    }
    for (const nlohmann::json& entry : *it) {
        if (!entry.is_string()) {
            ok = false;
            return out;
        }
        out.push_back(entry.get<std::string>());
    }
    return out;
}

std::string named_in(const nlohmann::json& body) {
    const auto name = body.is_object() ? body.find("name") : body.end();
    if (name == body.end() || !name->is_string()) {
        return {};
    }
    return secrets::clean_device_name(name->get<std::string>());
}

}  // namespace

std::optional<secrets::DeviceView> find_app(const secrets::DeviceRegistry& registry,
                                            std::string_view name) {
    for (secrets::DeviceView& view : registry.list()) {
        if (view.is_app() && lower(view.name) == lower(name)) {
            return view;
        }
    }
    return std::nullopt;
}

HttpResponse admin_list_apps(const secrets::DeviceRegistry& registry) {
    nlohmann::json data = nlohmann::json::array();
    for (const secrets::DeviceView& view : registry.list()) {
        if (view.is_app()) {
            data.push_back(app_json(view));
        }
    }
    nlohmann::json body{{"object", "list"}, {"data", data}};
    if (const std::string warning = registry.warning(); !warning.empty()) {
        body["warning"] = warning;
    }
    return json_response(200, body);
}

ScopeChangeResult change_app_scope(secrets::DeviceRegistry& registry, std::string_view name,
                                   const ScopeChange& change,
                                   const scope::ApproveContext& approve) {
    std::optional<secrets::DeviceView> app = find_app(registry, name);
    if (!app.has_value()) {
        return ScopeChangeResult{.status = 404,
                                 .error = "no paired app named '" + std::string{name} + "'"};
    }
    secrets::AppScope next = app->scope.value_or(secrets::AppScope{});
    std::vector<std::string> allow = change.allow;
    if (change.grant_requested && app->requested.has_value()) {
        // What it asked for, piece by piece, through the same approval.
        const secrets::AppScope& asked = *app->requested;
        for (const std::string& item : asked.backends) {
            allow.push_back("backend:" + item);
        }
        for (const std::string& item : asked.collections) {
            allow.push_back("collection:" + item);
        }
        for (const std::string& item : asked.tools) {
            allow.push_back("tools:" + item);
        }
        for (const std::string& item : asked.commands) {
            allow.push_back("command:" + item);
        }
        for (const std::string& item : asked.tasks) {
            allow.push_back("task:" + item);
        }
    }
    if (std::string error = scope::apply_scope_items(next, allow, change.deny); !error.empty()) {
        return ScopeChangeResult{.status = 400, .error = std::move(error)};
    }
    if (std::string refused = scope::scope_refusal_on_approve(next, approve); !refused.empty()) {
        return ScopeChangeResult{.status = 400, .error = "cannot grant " + refused};
    }
    if (!registry.set_scope(app->name, next)) {
        return ScopeChangeResult{.status = 404,
                                 .error = "no paired app named '" + std::string{name} + "'"};
    }
    // Narrowed (59f): the app's running task halts at its next round
    // boundary, resumable within the new scope; its sessions are shut out at
    // their next event. A widened scope applies to what it starts next.
    const secrets::AppScope before = app->scope.value_or(secrets::AppScope{});
    if (!scope::still_covers(next, before)) {
        const std::filesystem::path root = harness::tasks_dir();
        if (const std::optional<std::string> running = tasks::running_task(root)) {
            std::string error;
            if (const std::optional<tasks::Task> task = tasks::load_task(root, *running, error);
                task.has_value() && task->policy.started_by == "app:" + app->name) {
                (void)tasks::write_request(root, *running, tasks::Request::Halt);
            }
        }
    }
    app->scope = next;
    return ScopeChangeResult{.app = *app};
}

HttpResponse admin_scope_app(secrets::DeviceRegistry& registry,
                             const scope::ApproveContext& approve, const HttpRequest& request) {
    const nlohmann::json body = nlohmann::json::parse(request.body, nullptr, false);
    const std::string name = named_in(body);
    bool ok = !body.is_discarded() && body.is_object() && !name.empty();
    ScopeChange change;
    if (ok) {
        change.allow = string_list(body, "allow", ok);
        change.deny = string_list(body, "deny", ok);
        if (const auto grant = body.find("grant_requested"); grant != body.end()) {
            ok = ok && grant->is_boolean();
            change.grant_requested = ok && grant->get<bool>();
        }
    }
    if (!ok) {
        return error_response(400,
                              "the body must be {\"name\": \"…\", \"allow\": [\"KIND:NAME\"], "
                              "\"deny\": [\"KIND:NAME\"], \"grant_requested\": false}");
    }
    ScopeChangeResult result;
    try {
        result = change_app_scope(registry, name, change, approve);
    } catch (const std::runtime_error& e) {
        return error_response(500, e.what(), kServerError);
    }
    if (result.status != 200) {
        return error_response(result.status, result.error,
                              result.status == 404 ? kNotFoundError : kInvalidRequestError);
    }
    return json_response(200, app_json(result.app));
}

HttpResponse admin_revoke_app(secrets::DeviceRegistry& registry, const HttpRequest& request) {
    const nlohmann::json body = nlohmann::json::parse(request.body, nullptr, false);
    const std::string name = named_in(body);
    if (body.is_discarded() || name.empty()) {
        return error_response(400, "the body must name the app: {\"name\": \"…\"}");
    }
    const std::optional<secrets::DeviceView> app = find_app(registry, name);
    if (!app.has_value()) {
        return error_response(404, "no paired app named '" + name + "'", kNotFoundError);
    }
    try {
        (void)registry.revoke_named(app->name);
    } catch (const std::runtime_error& e) {
        return error_response(500, e.what(), kServerError);
    }
    return json_response(200, {{"object", "app.revoked"}, {"name", app->name}});
}

}  // namespace apogee::httpserver
