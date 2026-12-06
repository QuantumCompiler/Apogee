#include "httpserver/admin_devices.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <string>

#include "contracts/layout.h"
#include "contracts/suggested_command.h"
#include "httpserver/device_auth.h"
#include "operations/read_views.h"
#include "tasks/ledger.h"

namespace apogee::httpserver {

HttpResponse admin_list_devices(const secrets::DeviceRegistry& registry,
                                const secrets::PeopleRegistry* people) {
    // One builder with `devices list --output-format json` (62h).
    return json_response(200, operations::devices_document(registry, people));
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

HttpResponse admin_list_apps(const secrets::DeviceRegistry& registry,
                             const secrets::PeopleRegistry* people) {
    // One builder with `apps list --output-format json` (62h).
    return json_response(200, operations::apps_document(registry, people));
}

ScopeChangeResult change_app_scope(secrets::DeviceRegistry& registry, std::string_view name,
                                   const ScopeChange& change, const scope::ApproveContext& approve,
                                   const secrets::PeopleRegistry* people) {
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
    // A member's app (63a): what the change adds is held to the person's
    // access; the rest is approved against the config alone.
    std::optional<secrets::Person> person;
    if (!app->person.empty() && people != nullptr) {
        person = people->by_id(app->person);
        if (!person.has_value()) {
            return ScopeChangeResult{.status = 400,
                                     .error = "'" + app->name +
                                              "' is bound to a person this server no longer "
                                              "holds, and is refused until it is revoked"};
        }
    }
    scope::ApproveContext plain = approve;
    plain.ceiling = nullptr;
    if (std::string refused = scope::scope_refusal_on_approve(next, plain); !refused.empty()) {
        return ScopeChangeResult{.status = 400, .error = "cannot grant " + refused};
    }
    if (person.has_value()) {
        scope::ApproveContext held = plain;
        held.ceiling = &person->access;
        held.person = person->name;
        const secrets::AppScope added =
            scope::beyond(next, app->scope.value_or(secrets::AppScope{}));
        if (std::string refused = scope::scope_refusal_on_approve(added, held); !refused.empty()) {
            return ScopeChangeResult{.status = 400, .error = "cannot grant " + refused};
        }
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
        // The app's person's folder (63b), and the tasks it carried there.
        const std::filesystem::path root = harness::tasks_dir_of(app->person);
        if (const std::optional<std::string> running = tasks::running_task(root)) {
            std::string error;
            if (const std::optional<tasks::Task> task = tasks::load_task(root, *running, error);
                task.has_value() && secrets::owns_record(task->policy.started_via, *app)) {
                (void)tasks::write_request(root, *running, tasks::Request::Halt);
            }
        }
    }
    app->scope = next;
    return ScopeChangeResult{.app = *app};
}

HttpResponse admin_scope_app(secrets::DeviceRegistry& registry,
                             const scope::ApproveContext& approve, const HttpRequest& request,
                             const secrets::PeopleRegistry* people) {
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
        result = change_app_scope(registry, name, change, approve, people);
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

namespace {

constexpr std::string_view kConflict = "conflict";

RegistryAct refused(int status, std::string message, std::string_view type) {
    return RegistryAct{
        .status = status, .body = nullptr, .error = std::move(message), .type = std::string{type}};
}

HttpResponse respond(const RegistryAct& act) {
    if (act.status != 200) {
        return error_response(act.status, act.error, act.type);
    }
    return json_response(200, act.body);
}

}  // namespace

RegistryAct cancel_pairing(secrets::DeviceRegistry& registry, std::string_view id) {
    secrets::CancelResult result;
    try {
        result = registry.cancel_pending(id);
    } catch (const std::runtime_error& e) {
        return refused(500, e.what(), kServerError);
    }
    switch (result.outcome) {
        case secrets::CancelOutcome::Cancelled:
            return RegistryAct{.body = operations::pending_json(result.pairing)};
        case secrets::CancelOutcome::NotFound:
            return refused(404, "no pending pairing '" + std::string{id} + "'", kNotFoundError);
        case secrets::CancelOutcome::Redeemed:
            return refused(
                409,
                "pairing " + result.pairing.id + " was redeemed as '" + result.pairing.paired_as +
                    "' -- what it paired is revoked, never "
                    "cancelled: " +
                    harness::render(harness::SuggestedCommand{
                        .verbs = {result.pairing.kind == secrets::kAppKind ? std::string{"apps"}
                                                                           : std::string{"devices"},
                                  "revoke"},
                        .parts = {harness::operand(result.pairing.paired_as)}}),
                kConflict);
        case secrets::CancelOutcome::Ended:
            break;
    }
    return refused(
        409, "pairing " + result.pairing.id + " has already ended (" + result.pairing.state + ")",
        kConflict);
}

RegistryAct cancel_pairings(secrets::DeviceRegistry& registry) {
    std::vector<secrets::PendingView> cancelled;
    try {
        cancelled = registry.cancel_all_pending();
    } catch (const std::runtime_error& e) {
        return refused(500, e.what(), kServerError);
    }
    nlohmann::json data = nlohmann::json::array();
    for (const secrets::PendingView& row : cancelled) {
        data.push_back(operations::pending_json(row));
    }
    return RegistryAct{.body = {{"object", "list"}, {"data", std::move(data)}}};
}

RegistryAct rename_row(secrets::DeviceRegistry& registry, std::string_view from,
                       std::string_view to, std::string_view kind) {
    const bool app = kind == secrets::kAppKind;
    const std::string what = app ? "app" : "device";
    const std::string wanted = secrets::clean_device_name(from);
    secrets::RenameResult result;
    try {
        result = registry.rename(wanted, to, kind);
    } catch (const std::runtime_error& e) {
        return refused(500, e.what(), kServerError);
    }
    switch (result.outcome) {
        case secrets::RenameOutcome::NotFound:
            return refused(404, "no paired " + what + " named '" + wanted + "'", kNotFoundError);
        case secrets::RenameOutcome::WrongKind:
            return refused(
                400,
                "'" + result.row.name + "' is " +
                    (app ? std::string{"a device"} : std::string{"an app"}) + " -- " +
                    harness::render(harness::SuggestedCommand{
                        .verbs = {app ? std::string{"devices"} : std::string{"apps"}, "rename"},
                        .parts = {harness::operand(result.row.name),
                                  harness::placeholder("NEW")}}) +
                    " renames it",
                kInvalidRequestError);
        case secrets::RenameOutcome::Invalid:
            return refused(400,
                           "'" + std::string{to} + "' cannot be a name: give a name, never '" +
                               std::string{secrets::kThisMachine} + "', which --on reads",
                           kInvalidRequestError);
        case secrets::RenameOutcome::Taken:
            return refused(409,
                           "'" + secrets::clean_device_name(to) + "' is held by '" + result.holder +
                               "' -- names are unique, ignoring case, and a former name stays its "
                               "row's",
                           kConflict);
        case secrets::RenameOutcome::Renamed:
        case secrets::RenameOutcome::Unchanged:
            break;
    }
    nlohmann::json body =
        app ? operations::app_json(result.row) : operations::device_json(result.row);
    body["renamed_from"] = result.from;
    body["changed"] = result.outcome == secrets::RenameOutcome::Renamed;
    if (!app) {
        body["apps"] = result.apps;
    }
    return RegistryAct{.body = std::move(body)};
}

HttpResponse admin_list_pairings(const secrets::DeviceRegistry& registry) {
    // One builder with `devices pending --output-format json` (62h).
    return json_response(200, operations::pairings_document(registry));
}

HttpResponse admin_cancel_pairing(secrets::DeviceRegistry& registry, std::string_view id) {
    return respond(cancel_pairing(registry, id));
}

HttpResponse admin_cancel_pairings(secrets::DeviceRegistry& registry) {
    return respond(cancel_pairings(registry));
}

namespace {

HttpResponse rename_from_body(secrets::DeviceRegistry& registry, const HttpRequest& request,
                              std::string_view kind) {
    const nlohmann::json body = nlohmann::json::parse(request.body, nullptr, false);
    const auto text = [&](std::string_view key) {
        const auto it = body.is_object() ? body.find(key) : body.end();
        return it != body.end() && it->is_string() ? it->get<std::string>() : std::string{};
    };
    const std::string from = text("name");
    const std::string to = text("new_name");
    if (from.empty() || to.empty()) {
        return error_response(400, "the body must be {\"name\": \"…\", \"new_name\": \"…\"}");
    }
    return respond(rename_row(registry, from, to, kind));
}

}  // namespace

HttpResponse admin_rename_device(secrets::DeviceRegistry& registry, const HttpRequest& request) {
    return rename_from_body(registry, request, "device");
}

HttpResponse admin_rename_app(secrets::DeviceRegistry& registry, const HttpRequest& request) {
    return rename_from_body(registry, request, secrets::kAppKind);
}

}  // namespace apogee::httpserver
