#include "httpserver/admin_people.h"

#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <utility>

#include "contracts/layout.h"
#include "logger/operational.h"
#include "operations/person_meta.h"
#include "operations/read_views.h"
#include "secrets/grants.h"
#include "tasks/ledger.h"
#include "tasks/recipe.h"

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
    // Every one that runs (63e: several may).
    const std::filesystem::path root = harness::tasks_dir_of(person.id);
    for (const tasks::Task& task : tasks::list_tasks(root)) {
        if (tasks::task_running(root, task.id)) {
            (void)tasks::write_request(root, task.id, tasks::Request::Halt);
        }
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

/// A member's access and allowance in plain words over their view, as
/// `people access` says them -- after its write, or for its dry run (63h).
PeopleAct described(const secrets::Person& person, const PeopleContext& context) {
    PeopleAct act;
    act.person = person;
    act.words = scope::describe_access(person.name, person.access, person.keeps,
                                       scope::files_root_of(person.id, person.allowance).string());
    const std::string currency =
        context.config != nullptr ? context.config->usage.currency : std::string{"USD"};
    act.words += "\n" + scope::describe_allowance(person.name, person.access, person.allowance,
                                                  scope::files_root_of(person.id, person.allowance),
                                                  harness::notes_dir_of(person.id), currency);
    act.body = view_of(person, nullptr);
    act.body["words"] = act.words;
    return act;
}

/// An optional boolean field: false when absent, `ok` false when not a
/// boolean.
bool flag_in(const nlohmann::json& body, std::string_view key, bool& ok) {
    const auto it = body.find(key);
    if (it == body.end()) {
        return false;
    }
    if (!it->is_boolean()) {
        ok = false;
        return false;
    }
    return it->get<bool>();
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
    const std::function<void(const std::string& words, const std::string& name)>& before_write,
    bool dry_run) {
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
    if (dry_run) {
        // The person the write would add (63h): no id is minted, so nothing
        // that an id names -- their folders -- is said but in words.
        const secrets::Person would{.name = cleaned,
                                    .preset = chosen,
                                    .edited = !(access == expanded),
                                    .access = access,
                                    .keeps = keeps};
        PeopleAct act;
        act.person = would;
        act.words = scope::describe_access(cleaned, access, keeps, "their own files folder");
        // `person_json`'s keys, built here: its folders are named by an id.
        act.body = nlohmann::json{{"object", "person"},
                                  {"id", nullptr},
                                  {"name", would.name},
                                  {"owner", false},
                                  {"preset", would.preset},
                                  {"edited", would.edited},
                                  {"access", secrets::app_scope_to_json(would.access)},
                                  {"keeps", would.keeps},
                                  {"added_at", nullptr},
                                  {"devices", nlohmann::json::array()},
                                  {"apps", nlohmann::json::array()},
                                  {"kept", operations::to_json(operations::KeptMeta{})},
                                  {"cloud", nlohmann::json::array()},
                                  {"limit", nullptr},
                                  {"files_root", nullptr},
                                  {"notes_root", nullptr},
                                  {"shell_from_write", false}};
        act.body["words"] = act.words;
        act.body["disk"] = your_disk_sentence(cleaned);
        act.body["dry_run"] = true;
        return act;
    }
    if (before_write) {
        // A member's file tools work in their own files root (63f, 63c), which
        // the id names once written: said plainly until then.
        before_write(scope::describe_access(cleaned, access, keeps, "their own files folder"),
                     cleaned);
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
    act.words = scope::describe_access(added.name, added.access, added.keeps,
                                       scope::files_root_of(added.id, added.allowance).string());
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
                        const std::vector<std::string>& allow, const std::vector<std::string>& deny,
                        const AllowanceEdit& allowance, bool dry_run) {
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
    // The allowance (63c), checked whole before anything is written.
    secrets::Allowance spend = found->allowance;
    if (allowance.no_cloud) {
        if (!allowance.cloud.empty() || !allowance.limit.empty()) {
            return refused(400, "--no-cloud takes the grant away whole: give it alone",
                           kInvalidType);
        }
        spend.cloud.clear();
        spend.limit.reset();
    }
    for (const std::string& backend : allowance.cloud) {
        if (std::ranges::find(spend.cloud, backend) == spend.cloud.end()) {
            spend.cloud.push_back(backend);
        }
    }
    if (!allowance.limit.empty()) {
        std::string error;
        const std::optional<secrets::AllowanceLimit> limit =
            scope::parse_limit(allowance.limit, error);
        if (!limit.has_value()) {
            return refused(400, "--limit " + allowance.limit + " -- " + error, kInvalidType);
        }
        if (spend.cloud.empty()) {
            return refused(400,
                           "--limit holds a cloud grant, and " + found->name +
                               " has none: name a metered backend with --cloud",
                           kInvalidType);
        }
        spend.limit = *limit;
    }
    if (!allowance.files_root.empty()) {
        if (allowance.files_root == "default") {
            spend.files_root.clear();
        } else {
            if (context.config == nullptr) {
                return refused(400, "the config could not be read", kInvalidType);
            }
            if (std::string why =
                    scope::files_root_refusal(std::filesystem::path{allowance.files_root},
                                              found->id, people.list(), *context.config);
                !why.empty()) {
                return refused(400, std::move(why), kInvalidType);
            }
            std::error_code code;
            const std::filesystem::path real =
                std::filesystem::weakly_canonical(allowance.files_root, code);
            spend.files_root = code ? allowance.files_root : real.string();
        }
    }
    if (allowance.any()) {
        if (context.config == nullptr) {
            return refused(400, "the config could not be read", kInvalidType);
        }
        if (std::string why = scope::allowance_refusal(spend, *context.config, context.metered);
            !why.empty()) {
            return refused(400, "cannot grant " + why, kInvalidType);
        }
    }
    const bool edited = !(access == expand_preset(chosen, context));
    // Limited keeps nothing; a preset given decides it, else the row's own.
    const bool keeps = preset.empty() ? found->keeps : scope::preset_keeps(chosen);
    if (dry_run) {
        // The person as the write would leave them (63h), judged as
        // `set_access` and `set_allowance` judge a change; nothing written,
        // no task halted.
        secrets::Person would = *found;
        would.preset = chosen;
        would.access = access;
        would.edited = edited;
        would.keeps = keeps;
        if (std::ranges::find(access.tools, "shell") == access.tools.end()) {
            would.shell_from_write = false;
        }
        if (allowance.any()) {
            would.allowance = spend;
        }
        const bool changed = !(would.access == found->access) || would.preset != found->preset ||
                             would.edited != found->edited || would.keeps != found->keeps ||
                             !(would.allowance == found->allowance);
        PeopleAct act = described(would, context);
        act.body["changed"] = changed;
        act.body["dry_run"] = true;
        return act;
    }
    secrets::PeopleResult result;
    bool allowance_changed = false;
    try {
        result = people.set_access(found->name, chosen, access, edited, keeps);
        if (result.outcome != secrets::PeopleOutcome::NotFound && allowance.any() &&
            !(spend == found->allowance)) {
            const secrets::PeopleResult spent = people.set_allowance(found->name, spend);
            if (spent.outcome == secrets::PeopleOutcome::Done) {
                allowance_changed = true;
                result.person = spent.person;
            }
        }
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
    PeopleAct act = described(result.person, context);
    act.body["changed"] = result.outcome == secrets::PeopleOutcome::Done || allowance_changed;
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
    // And their standing answers (63d), kept beside the registry (whose
    // path, a sibling of the config, names the same folder).
    secrets::remove_person_grants(people.path(), result.person.id);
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
    bool dry_run = false;
    if (ok) {
        name = text_in(body, "name", ok);
        preset = text_in(body, "preset", ok);
        allow = strings_in(body, "allow", ok);
        deny = strings_in(body, "deny", ok);
        dry_run = flag_in(body, "dry_run", ok);
    }
    if (!ok || name.empty()) {
        return error_response(400,
                              "the body must be {\"name\": \"…\", \"preset\": \"full|family|"
                              "limited\", \"allow\": [\"KIND:NAME\"], \"deny\": [\"KIND:NAME\"], "
                              "\"dry_run\": true}",
                              kInvalidType);
    }
    return answer(add_person(people, context, name, preset, allow, deny, {}, dry_run));
}

HttpResponse admin_patch_person(secrets::PeopleRegistry& people, const PeopleContext& context,
                                std::string_view name, const HttpRequest& request) {
    const nlohmann::json body = nlohmann::json::parse(request.body, nullptr, false);
    bool ok = !body.is_discarded() && body.is_object();
    std::string to;
    std::string preset;
    std::vector<std::string> allow;
    std::vector<std::string> deny;
    AllowanceEdit spend;
    bool dry_run = false;
    if (ok) {
        to = text_in(body, "name", ok);
        preset = text_in(body, "preset", ok);
        allow = strings_in(body, "allow", ok);
        deny = strings_in(body, "deny", ok);
        spend.cloud = strings_in(body, "cloud", ok);
        spend.limit = text_in(body, "limit", ok);
        spend.files_root = text_in(body, "files_root", ok);
        spend.no_cloud = flag_in(body, "no_cloud", ok);
        dry_run = flag_in(body, "dry_run", ok);
    }
    if (!ok) {
        return error_response(400,
                              "the body must be {\"name\": NEW, \"preset\": …, \"allow\": […], "
                              "\"deny\": […], \"cloud\": […], \"limit\": …, \"no_cloud\": "
                              "true, \"files_root\": …, \"dry_run\": true}, each optional",
                              kInvalidType);
    }
    if (dry_run && !to.empty()) {
        return error_response(400,
                              "dry_run previews an access change alone -- give the rename "
                              "without it",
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
    if (!preset.empty() || !allow.empty() || !deny.empty() || spend.any() ||
        (to.empty() && !secrets::is_owner_word(name))) {
        const PeopleAct changed =
            change_access(people, context, current, preset, allow, deny, spend, dry_run);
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
