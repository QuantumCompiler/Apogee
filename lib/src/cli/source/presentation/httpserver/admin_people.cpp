#include "httpserver/admin_people.h"

#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <utility>

#include "contracts/layout.h"
#include "logger/operational.h"
#include "operations/read_views.h"
#include "tasks/ledger.h"
#include "tasks/recipe.h"
#include "tools/toolsets.h"

namespace apogee::httpserver {
namespace {

constexpr std::string_view kNotFoundType = "not_found";
constexpr std::string_view kInvalidType = "invalid_request_error";
constexpr std::string_view kConflictType = "conflict";

/// A narrowed access (63a, through 59f's narrowed-scope path): the running
/// task one of the person's devices or apps started halts at its next round
/// boundary, resumable within the new access. Their live sessions are shut
/// out at their next event by the gate, which composes the access fresh.
void halt_narrowed(const secrets::Person& person) {
    // A person's tasks are the ledgers in their own folder (63b): the
    // running task is theirs when its ledger is there.
    const std::filesystem::path root = harness::tasks_dir_of(person.id);
    const std::optional<std::string> running = tasks::running_task(root);
    if (!running.has_value()) {
        return;
    }
    std::string error;
    if (tasks::load_task(root, *running, error).has_value()) {
        (void)tasks::write_request(root, *running, tasks::Request::Halt);
    }
}

PeopleAct refused(int status, std::string error, std::string_view type) {
    return PeopleAct{.status = status, .error = std::move(error), .type = std::string{type}};
}

bool known_preset(std::string_view preset) {
    const std::vector<std::string>& names = secrets::preset_names();
    return std::find(names.begin(), names.end(), preset) != names.end();
}

std::string presets_said() {
    return "full, family or limited";
}

nlohmann::json view_of(const secrets::Person& person, const secrets::DeviceRegistry* devices) {
    return operations::person_json(
        person, devices == nullptr ? std::vector<secrets::DeviceView>{} : devices->list());
}

/// The person's access checked as a member's (`scope::access_refusal`), or
/// a refusal.
std::string checked(const secrets::AppScope& access, const PeopleContext& context) {
    if (context.config == nullptr) {
        return "the config could not be read";
    }
    return scope::access_refusal(access, *context.config, context.metered, context.approve);
}

std::vector<std::string> strings_in(const nlohmann::json& body, std::string_view key, bool& ok) {
    std::vector<std::string> out;
    const auto it = body.find(key);
    if (it == body.end()) {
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

std::string text_in(const nlohmann::json& body, std::string_view key, bool& ok) {
    const auto it = body.find(key);
    if (it == body.end()) {
        return {};
    }
    if (!it->is_string()) {
        ok = false;
        return {};
    }
    return it->get<std::string>();
}

HttpResponse answer(const PeopleAct& act) {
    if (act.status != 200) {
        return error_response(act.status, act.error, act.type);
    }
    return json_response(200, act.body);
}

}  // namespace

PeopleContext people_context(const harness::Config& config, const commands::MeteredProbe& probe,
                             scope::ApproveContext approve) {
    PeopleContext context;
    context.config = &config;
    context.metered = [&config, probe](std::string_view backend) {
        if (!probe) {
            return true;  // unknown is metered
        }
        const commands::MeteredAnswer answer = probe(config, backend);
        return answer.metered || !answer.unknown.empty();
    };
    for (const tasks::RecipeEntry& entry : tasks::recipe_book(harness::recipes_dir()).recipes) {
        context.recipes.push_back(entry.recipe.name);
    }
    approve.config = &config;
    context.approve = std::move(approve);
    context.folder =
        tools::effective_fs_root(harness::expand_env(config.tools.fs_root)).path.string();
    return context;
}

std::string your_disk_sentence(std::string_view person) {
    return "Apogee never shows you " + std::string{person} +
           "'s chats, but whoever controls this Mac can still read its disk -- including "
           "whatever is kept here of theirs.";
}

secrets::AppScope expand_preset(std::string_view preset, const PeopleContext& context) {
    if (context.config == nullptr) {
        return {};
    }
    return scope::preset_access(preset, *context.config, context.metered, context.recipes);
}

PeopleAct add_person(
    secrets::PeopleRegistry& people, const PeopleContext& context, std::string_view name,
    std::string_view preset, const std::vector<std::string>& allow,
    const std::vector<std::string>& deny,
    const std::function<void(const std::string& words, const std::string& name)>& before_write) {
    const std::string chosen =
        preset.empty() ? std::string{secrets::kPresetFamily} : std::string{preset};
    if (!known_preset(chosen)) {
        return refused(400, "'" + chosen + "' is not a preset -- " + presets_said(), kInvalidType);
    }
    const std::string cleaned = secrets::clean_person_name(name);
    if (cleaned.empty()) {
        return refused(400, "a person needs a name", kInvalidType);
    }
    if (secrets::is_owner_word(cleaned)) {
        return refused(400,
                       "'" + cleaned +
                           "' names the owner -- the owner is never added; give the member "
                           "another name",
                       kInvalidType);
    }
    const auto folded = [](std::string text) {
        std::transform(text.begin(), text.end(), text.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return text;
    };
    if (people.by_name(cleaned).has_value() || folded(people.owner_name()) == folded(cleaned)) {
        return refused(409, "'" + cleaned + "' is already a person here", kConflictType);
    }
    secrets::AppScope access = expand_preset(chosen, context);
    const secrets::AppScope expanded = access;
    if (std::string error = scope::apply_scope_items(access, allow, deny); !error.empty()) {
        return refused(400, std::move(error), kInvalidType);
    }
    if (std::string why = checked(access, context); !why.empty()) {
        return refused(400, "cannot grant " + why, kInvalidType);
    }
    const bool keeps = scope::preset_keeps(chosen);
    if (before_write) {
        before_write(scope::describe_access(cleaned, access, keeps, context.folder), cleaned);
    }
    secrets::Person added;
    try {
        // Allowed or denied past the preset at once: edited from the start.
        added = people.add(cleaned, chosen, access, keeps, !(access == expanded));
    } catch (const std::runtime_error& e) {
        const std::string what = e.what();
        const bool taken = what.find("already") != std::string::npos ||
                           what.find("names the owner") != std::string::npos;
        return refused(taken ? 409 : 500, what, taken ? kConflictType : "server_error");
    }
    PeopleAct act;
    act.person = added;
    act.words = scope::describe_access(added.name, added.access, added.keeps, context.folder);
    act.body = view_of(added, nullptr);
    act.body["words"] = act.words;
    act.body["disk"] = your_disk_sentence(added.name);
    return act;
}

PeopleAct rename_person(secrets::PeopleRegistry& people, std::string_view from,
                        std::string_view to) {
    secrets::PeopleResult result;
    try {
        result = people.rename(from, to);
    } catch (const std::runtime_error& e) {
        return refused(500, e.what(), "server_error");
    }
    switch (result.outcome) {
        case secrets::PeopleOutcome::NotFound:
            return refused(404, "no person named '" + secrets::clean_person_name(from) + "'",
                           kNotFoundType);
        case secrets::PeopleOutcome::Invalid:
            return refused(400,
                           "'" + secrets::clean_person_name(to) +
                               "' cannot be a person's name -- give a name that is not empty, and "
                               "not 'owner'",
                           kInvalidType);
        case secrets::PeopleOutcome::Taken:
            return refused(409, "'" + result.holder + "' already holds that name", kConflictType);
        case secrets::PeopleOutcome::Done:
        case secrets::PeopleOutcome::Unchanged:
            break;
    }
    PeopleAct act;
    act.person = result.person;
    const bool owner = secrets::is_owner_word(from);
    act.body = owner ? nlohmann::json{{"object", "person"},
                                      {"id", std::string{secrets::kOwnerWord}},
                                      {"name", result.person.name.empty() ? people.owner_name()
                                                                          : result.person.name},
                                      {"owner", true}}
                     : view_of(result.person, nullptr);
    act.body["renamed_from"] = result.from;
    act.body["changed"] = result.outcome == secrets::PeopleOutcome::Done;
    return act;
}

PeopleAct change_access(secrets::PeopleRegistry& people, const PeopleContext& context,
                        std::string_view name, std::string_view preset,
                        const std::vector<std::string>& allow,
                        const std::vector<std::string>& deny) {
    if (secrets::is_owner_word(name)) {
        return refused(400,
                       "the owner has no access to set: the owner's devices and apps keep the "
                       "whole server",
                       kInvalidType);
    }
    const std::optional<secrets::Person> found = people.by_name(name);
    if (!found.has_value()) {
        return refused(404, "no person named '" + secrets::clean_person_name(name) + "'",
                       kNotFoundType);
    }
    if (!preset.empty() && !known_preset(preset)) {
        return refused(400, "'" + std::string{preset} + "' is not a preset -- " + presets_said(),
                       kInvalidType);
    }
    const std::string chosen = preset.empty() ? found->preset : std::string{preset};
    secrets::AppScope access = preset.empty() ? found->access : expand_preset(chosen, context);
    if (std::string error = scope::apply_scope_items(access, allow, deny); !error.empty()) {
        return refused(400, std::move(error), kInvalidType);
    }
    if (std::string why = checked(access, context); !why.empty()) {
        return refused(400, "cannot grant " + why, kInvalidType);
    }
    const bool edited = !(access == expand_preset(chosen, context));
    // Limited keeps nothing; a preset given decides it, else the row's own.
    const bool keeps = preset.empty() ? found->keeps : scope::preset_keeps(chosen);
    secrets::PeopleResult result;
    try {
        result = people.set_access(found->name, chosen, access, edited, keeps);
    } catch (const std::runtime_error& e) {
        return refused(500, e.what(), "server_error");
    }
    if (result.outcome == secrets::PeopleOutcome::NotFound) {
        return refused(404, "no person named '" + found->name + "'", kNotFoundType);
    }
    if (result.outcome == secrets::PeopleOutcome::Done &&
        !scope::still_covers(result.person.access, found->access)) {
        halt_narrowed(result.person);
    }
    PeopleAct act;
    act.person = result.person;
    act.words = scope::describe_access(result.person.name, result.person.access,
                                       result.person.keeps, context.folder);
    act.body = view_of(result.person, nullptr);
    act.body["words"] = act.words;
    act.body["changed"] = result.outcome == secrets::PeopleOutcome::Done;
    return act;
}

std::vector<std::string> bound_rows(const secrets::PeopleRegistry& people,
                                    const secrets::DeviceRegistry& devices, std::string_view name) {
    const std::optional<secrets::Person> found = people.by_name(name);
    std::vector<std::string> out;
    if (!found.has_value()) {
        return out;
    }
    const std::vector<secrets::DeviceView> rows = devices.list();
    for (const bool apps : {false, true}) {
        for (const secrets::DeviceView& row : rows) {
            if (row.person == found->id && row.is_app() == apps) {
                out.push_back(row.name);
            }
        }
    }
    return out;
}

PeopleAct remove_person(secrets::PeopleRegistry& people, secrets::DeviceRegistry& devices,
                        std::string_view name) {
    if (secrets::is_owner_word(name)) {
        return refused(400, "the owner is never removed", kInvalidType);
    }
    std::vector<std::string> revoked;
    secrets::PeopleResult result;
    try {
        // People, then devices: the revocations land under both locks.
        result = people.remove(name, [&](const secrets::Person& person) {
            revoked = devices.revoke_person(person.id);
        });
    } catch (const std::runtime_error& e) {
        return refused(500, e.what(), "server_error");
    }
    if (result.outcome == secrets::PeopleOutcome::NotFound) {
        return refused(404, "no person named '" + secrets::clean_person_name(name) + "'",
                       kNotFoundType);
    }
    // Their data goes whole with them (63b): every personal row of their
    // root, enumerated from the layout, then the root.
    if (const std::string left = harness::remove_person_home(result.person.id); !left.empty()) {
        logger::log(logger::Level::Warn, "people",
                    "removed " + result.person.name + " but not all of their folder: " + left);
    }
    PeopleAct act;
    act.person = result.person;
    act.revoked = revoked;
    act.body = nlohmann::json{{"object", "person.removed"},
                              {"id", result.person.id},
                              {"name", result.person.name},
                              {"revoked", revoked}};
    return act;
}

HttpResponse admin_list_people(const secrets::PeopleRegistry& people,
                               const secrets::DeviceRegistry& devices,
                               const PeopleContext& context) {
    return json_response(200,
                         operations::people_document(people, devices, [&](std::string_view preset) {
                             return expand_preset(preset, context);
                         }));
}

HttpResponse admin_add_person(secrets::PeopleRegistry& people, const PeopleContext& context,
                              const HttpRequest& request) {
    const nlohmann::json body = nlohmann::json::parse(request.body, nullptr, false);
    bool ok = !body.is_discarded() && body.is_object();
    std::string name;
    std::string preset;
    std::vector<std::string> allow;
    std::vector<std::string> deny;
    if (ok) {
        name = text_in(body, "name", ok);
        preset = text_in(body, "preset", ok);
        allow = strings_in(body, "allow", ok);
        deny = strings_in(body, "deny", ok);
    }
    if (!ok || name.empty()) {
        return error_response(400,
                              "the body must be {\"name\": \"…\", \"preset\": \"full|family|"
                              "limited\", \"allow\": [\"KIND:NAME\"], \"deny\": [\"KIND:NAME\"]}",
                              kInvalidType);
    }
    return answer(add_person(people, context, name, preset, allow, deny));
}

HttpResponse admin_patch_person(secrets::PeopleRegistry& people, const PeopleContext& context,
                                std::string_view name, const HttpRequest& request) {
    const nlohmann::json body = nlohmann::json::parse(request.body, nullptr, false);
    bool ok = !body.is_discarded() && body.is_object();
    std::string to;
    std::string preset;
    std::vector<std::string> allow;
    std::vector<std::string> deny;
    if (ok) {
        to = text_in(body, "name", ok);
        preset = text_in(body, "preset", ok);
        allow = strings_in(body, "allow", ok);
        deny = strings_in(body, "deny", ok);
    }
    if (!ok) {
        return error_response(400,
                              "the body must be {\"name\": NEW, \"preset\": …, \"allow\": […], "
                              "\"deny\": […]}, each optional",
                              kInvalidType);
    }
    std::string current{name};
    nlohmann::json out;
    if (!to.empty()) {
        const PeopleAct renamed = rename_person(people, name, to);
        if (renamed.status != 200) {
            return answer(renamed);
        }
        out = renamed.body;
        current = renamed.body.value("name", current);
    }
    if (!preset.empty() || !allow.empty() || !deny.empty() ||
        (to.empty() && !secrets::is_owner_word(name))) {
        const PeopleAct changed = change_access(people, context, current, preset, allow, deny);
        if (changed.status != 200) {
            return answer(changed);
        }
        nlohmann::json body_out = changed.body;
        if (out.contains("renamed_from")) {
            body_out["renamed_from"] = out["renamed_from"];
        }
        out = std::move(body_out);
    }
    return json_response(200, out);
}

HttpResponse admin_delete_person(secrets::PeopleRegistry& people, secrets::DeviceRegistry& devices,
                                 std::string_view name) {
    return answer(remove_person(people, devices, name));
}

}  // namespace apogee::httpserver
