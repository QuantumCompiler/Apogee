#include "cli/people_cmd.h"

#include <CLI/CLI.hpp>

#include <cstdint>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>

#include "cli/app_view.h"
#include "cli/apps_cmd.h"
#include "cli/helpers.h"
#include "cli/notes.h"
#include "cli/uninstall.h"
#include "contracts/paths.h"
#include "contracts/suggested_command.h"
#include "httpserver/admin_people.h"
#include "machine/json_reporter.h"
#include "operations/read_views.h"

namespace apogee::commands {
namespace {

constexpr std::string_view kVerb = "people";

[[noreturn]] void fail(const std::string& message) {
    say_note(kVerb, message);
    throw CLI::RuntimeError(kUserError);
}

std::filesystem::path config_path_for(const RootContext& context) {
    try {
        return harness::resolve_config_path(context.config_path);
    } catch (const std::exception& e) {
        fail(e.what());
    }
}

harness::Config load_or_fail(const std::filesystem::path& config_path) {
    try {
        return harness::load_config(config_path);
    } catch (const harness::ConfigError& e) {
        fail(e.what());
    }
}

std::string column(std::string text, std::size_t width) {
    if (text.size() < width) {
        text.append(width - text.size(), ' ');
    }
    return text;
}

std::string joined(const nlohmann::json& names) {
    std::string out;
    if (names.is_array()) {
        for (const nlohmann::json& name : names) {
            if (name.is_string()) {
                out += (out.empty() ? "" : ", ") + name.get<std::string>();
            }
        }
    }
    return out.empty() ? std::string{"-"} : out;
}

std::string capitalised(std::string word) {
    if (!word.empty()) {
        word[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(word[0])));
    }
    return word;
}

/// A verb's outcome said the way every people verb says it: the body as
/// JSON, or the refusal on stderr.
void check(const httpserver::PeopleAct& act) {
    if (act.status != 200) {
        fail(act.error);
    }
}

std::string list_line() {
    return harness::render(harness::SuggestedCommand{.verbs = {"people", "list"}});
}

}  // namespace

std::optional<std::string> person_for(const std::filesystem::path& config_path,
                                      std::string_view name, std::string& error) {
    if (name.empty() || secrets::is_owner_word(name)) {
        return std::string{};
    }
    const secrets::PeopleRegistry people{secrets::people_path(config_path)};
    if (const std::optional<secrets::Person> person = people.by_name(name)) {
        return person->id;
    }
    error = "no person named '" + secrets::clean_person_name(name) + "' -- '" +
            harness::render(harness::SuggestedCommand{.verbs = {"people", "add"},
                                                      .parts = {harness::operand(name)}}) +
            "' adds them first";
    if (!people.ok()) {
        error = people.warning();
    }
    return std::nullopt;
}

std::string render_people(const nlohmann::json& document) {
    const nlohmann::json data = document.value("data", nlohmann::json::array());
    std::size_t name_width = 4;
    for (const nlohmann::json& row : data) {
        name_width = std::max(name_width, row.value("name", std::string{}).size());
    }
    std::ostringstream out;
    out << column("NAME", name_width + 2) << column("ACCESS", 18) << column("KEPT", 6)
        << column("DEVICES", 24) << "APPS\n";
    std::string drift;
    std::string kept;
    std::string spend;
    for (const nlohmann::json& row : data) {
        // What a member may spend (63c), and a shell kept from a pre-63c
        // `write`.
        if (const auto cloud = row.find("cloud");
            cloud != row.end() && cloud->is_array() && !cloud->empty()) {
            const auto limit = row.find("limit");
            spend += row.value("name", std::string{}) + " may use " + joined(*cloud) +
                     (limit != row.end() && limit->is_object()
                          ? " up to " + limit->value("text", std::string{})
                          : std::string{}) +
                     "\n";
        }
        if (row.value("shell_from_write", false)) {
            spend += row.value("name", std::string{}) +
                     " has shell, from write (granted before shell was its own class -- "
                     "'" +
                     harness::render(harness::SuggestedCommand{
                         .verbs = {"people", "access"},
                         .parts = {harness::operand(row.value("name", std::string{})),
                                   harness::option("--deny", "tools:shell")}}) +
                     "' takes it away)\n";
        }
        // What a member keeps of their own (63f): counts and a size, never a
        // name.
        if (const auto own = row.find("kept"); own != row.end() && own->is_object()) {
            const auto notes = own->value("notes", std::uint64_t{0});
            const auto collections = own->value("collections", std::uint64_t{0});
            if (notes + collections > 0) {
                kept += row.value("name", std::string{}) + " keeps " + std::to_string(notes) +
                        (notes == 1 ? " note" : " notes") + " and " + std::to_string(collections) +
                        (collections == 1 ? " collection" : " collections") + " of their own (" +
                        std::to_string(own->value("collections_bytes", std::uint64_t{0})) +
                        " bytes)\n";
            }
        }
        const bool owner = row.value("owner", false);
        std::string access = "owner";
        if (!owner) {
            access = capitalised(row.value("preset", std::string{}));
            if (row.value("edited", false)) {
                access += ", edited";
            }
        }
        out << column(row.value("name", std::string{}), name_width + 2) << column(access, 18)
            << column(row.value("keeps", true) ? "yes" : "no", 6)
            << column(joined(row.value("devices", nlohmann::json::array())), 24)
            << joined(row.value("apps", nlohmann::json::array())) << "\n";
        if (const auto adds = row.find("preset_adds"); adds != row.end() && adds->is_object()) {
            const std::string items = scope_items(secrets::app_scope_from_json(*adds));
            if (items != "none") {
                const std::string name = row.value("name", std::string{});
                const std::string preset = row.value("preset", std::string{});
                drift +=
                    capitalised(preset) + " now also covers " + items + " -- '" +
                    harness::render(harness::SuggestedCommand{
                        .verbs = {"people", "access"},
                        .parts = {harness::operand(name), harness::option("--preset", preset)}}) +
                    "' applies it\n";
            }
        }
    }
    return out.str() + kept + spend + drift;
}

std::vector<operations::PersonRef> people_for_metadata(const RootContext& context,
                                                       std::string_view word) {
    // The owner's view of whose data is whose: never a member's, nor an
    // app's -- through the door it is an administering flag besides (62g).
    if (!harness::process_person().empty() ||
        (scope_caller() != nullptr && scope_caller()->is_held())) {
        fail(
            "--person is the owner's: it reads other people's chats and tasks as metadata, at "
            "the server's own prompt");
    }
    std::string error;
    const secrets::PeopleRegistry people{secrets::people_path(config_path_for(context))};
    std::vector<operations::PersonRef> named = operations::people_named(people, word, error);
    if (!error.empty()) {
        fail(error + " -- '" + list_line() + "' shows them");
    }
    return named;
}

std::string_view PeopleCommand::name() const noexcept {
    return "people";
}

std::string_view PeopleCommand::summary() const noexcept {
    return "Add, list, rename and remove the people this server serves, and set each one's "
           "access";
}

void PeopleCommand::bind(CLI::App& root, const RootContext& context) {
    CLI::App* cmd = root.add_subcommand(std::string{name()}, std::string{summary()});
    cmd->require_subcommand(1);

    const std::string item_help =
        "backend:NAME, collection:NAME, tools:CLASS, command:WORDS or "
        "task:goal|recipe:NAME|agent:NAME; repeatable";
    const std::string preset_type = words_value(secrets::preset_names());

    // --- add ---------------------------------------------------------------
    struct AccessFlags {
        std::string name;
        std::string preset;
        std::vector<std::string> allow;
        std::vector<std::string> deny;
        bool json = false;
    };

    auto add_flags = std::make_shared<AccessFlags>();
    auto add_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* add = cmd->add_subcommand(
        "add", "Add a member by name: their access is said in plain words, then written");
    add->add_option("name", add_flags->name, "The member's name: unique, ignoring case")
        ->required();
    add->add_option("--preset", add_flags->preset,
                    "What their access starts from: full, family (the default) or limited, a "
                    "guest of whom nothing is kept")
        ->type_name(preset_type);
    add->add_option("--allow", add_flags->allow, "Widen the preset: " + item_help)
        ->type_name(kScopeItemValue);
    add->add_option("--deny", add_flags->deny, "Narrow the preset: " + item_help)
        ->type_name(kScopeItemValue);
    add->add_flag("--json", add_flags->json,
                  "Print the person as JSON, as POST /v1/admin/people answers (as "
                  "--output-format json)");
    add_read_format(add, add_format);
    add->callback([&context, add_flags, add_format]() {
        const std::filesystem::path config_path = config_path_for(context);
        const harness::Config config = load_or_fail(config_path);
        const httpserver::PeopleContext people_context = httpserver::people_context(
            config, provider_metered_probe(config_path), approve_context(config));
        secrets::PeopleRegistry people{secrets::people_path(config_path)};
        const bool json = add_flags->json || *add_format == ReadFormat::Json;
        // The access in plain words once it is valid, before the row is
        // written.
        const auto announce = [json](const std::string& words, const std::string& shown) {
            if (!json) {
                std::cout << words << "\n" << httpserver::your_disk_sentence(shown) << "\n";
            }
        };
        const httpserver::PeopleAct act =
            httpserver::add_person(people, people_context, add_flags->name, add_flags->preset,
                                   add_flags->allow, add_flags->deny, announce);
        check(act);
        if (json) {
            write_document(std::cout, act.body);
            return;
        }
        std::cout << "added " << act.person.name << " (" << capitalised(act.person.preset)
                  << ") -- '"
                  << harness::render(harness::SuggestedCommand{
                         .verbs = {"devices", "pair"},
                         .parts = {harness::option("--for", act.person.name)}})
                  << "' pairs a device of theirs\n";
    });

    // --- list --------------------------------------------------------------
    auto list_json = std::make_shared<bool>(false);
    auto list_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* list = cmd->add_subcommand(
        "list", "Show the owner and each member: access, what is kept, devices and apps");
    list->add_flag("--json", *list_json,
                   "Print the list as JSON, as GET /v1/admin/people does (as --output-format "
                   "json)");
    add_read_format(list, list_format);
    list->callback([&context, list_json, list_format]() {
        const std::filesystem::path config_path = config_path_for(context);
        harness::Config config;
        try {
            config = harness::load_config(config_path);
        } catch (const harness::ConfigError& e) {
            say_note(kVerb, e.what());
        }
        const httpserver::PeopleContext people_context = httpserver::people_context(
            config, provider_metered_probe(config_path), approve_context(config));
        const secrets::PeopleRegistry people{secrets::people_path(config_path)};
        const secrets::DeviceRegistry devices{secrets::devices_path(config_path)};
        if (const std::string warning = people.warning(); !warning.empty()) {
            say_note(kVerb, warning);
        }
        const nlohmann::json document =
            operations::people_document(people, devices, [&](std::string_view preset) {
                return httpserver::expand_preset(preset, people_context);
            });
        if (*list_json || *list_format == ReadFormat::Json) {
            write_document(std::cout, document);
            return;
        }
        std::cout << render_people(document);
    });

    // --- rename ------------------------------------------------------------
    struct RenameFlags {
        std::string from;
        std::string to;
    };

    auto rename_flags = std::make_shared<RenameFlags>();
    auto rename_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* rename = cmd->add_subcommand(
        "rename", "Rename a member (or, with 'owner', name the owner): every binding is kept");
    rename->add_option("name", rename_flags->from, "The person's name, or owner")
        ->type_name(kPersonValue)
        ->required();
    rename->add_option("new_name", rename_flags->to, "Their new name: unique, ignoring case")
        ->required();
    add_read_format(rename, rename_format);
    rename->callback([&context, rename_flags, rename_format]() {
        secrets::PeopleRegistry people{secrets::people_path(config_path_for(context))};
        const httpserver::PeopleAct act =
            httpserver::rename_person(people, rename_flags->from, rename_flags->to);
        check(act);
        if (*rename_format == ReadFormat::Json) {
            write_document(std::cout, act.body);
            return;
        }
        const std::string from = act.body.value("renamed_from", std::string{});
        if (!act.body.value("changed", false)) {
            std::cout << from << " is already named so\n";
            return;
        }
        std::cout << "renamed " << from << " to " << act.body.value("name", std::string{})
                  << " -- every device and app stays theirs\n";
    });

    // --- remove ------------------------------------------------------------
    struct RemoveFlags {
        std::string name;
        bool yes = false;
    };

    auto remove_flags = std::make_shared<RemoveFlags>();
    auto remove_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* remove = cmd->add_subcommand(
        "remove",
        "Remove a member: their devices and apps are revoked, and everything kept of theirs "
        "deleted, with them");
    remove->add_option("name", remove_flags->name, "The member's name, as list shows it")
        ->type_name(kPersonValue)
        ->required();
    remove->add_flag("-y,--yes", remove_flags->yes,
                     "Do not ask: their devices and apps ARE revoked, and their data deleted");
    add_read_format(remove, remove_format);
    remove->callback([&context, remove_flags, remove_format]() {
        const std::filesystem::path config_path = config_path_for(context);
        secrets::PeopleRegistry people{secrets::people_path(config_path)};
        secrets::DeviceRegistry devices{secrets::devices_path(config_path)};
        if (secrets::is_owner_word(remove_flags->name)) {
            fail("the owner is never removed");
        }
        const std::optional<secrets::Person> found = people.by_name(remove_flags->name);
        if (!found.has_value()) {
            fail("no person named '" + secrets::clean_person_name(remove_flags->name) + "' -- '" +
                 list_line() + "' shows them");
        }
        const std::vector<std::string> rows = httpserver::bound_rows(people, devices, found->name);
        const bool json = *remove_format == ReadFormat::Json;
        if (!json || !remove_flags->yes) {
            std::cerr << "removing " << found->name << " revokes "
                      << (rows.empty() ? std::string{"nothing: they have no device or app"}
                                       : joined(nlohmann::json(rows)))
                      << ", and deletes everything kept of theirs on this server -- their chats, "
                         "recall and tasks\n";
        }
        switch (confirm_removal("people remove", remove_flags->yes, !stdin_is_piped(), std::cin,
                                std::cerr, std::cerr)) {
            case Confirmation::Refused:
                throw CLI::RuntimeError(kUserError);
            case Confirmation::Cancelled:
                return;
            case Confirmation::Proceed:
                break;
        }
        const httpserver::PeopleAct act = httpserver::remove_person(people, devices, found->name);
        check(act);
        if (json) {
            write_document(std::cout, act.body);
            return;
        }
        std::cout << "removed " << act.person.name;
        if (!act.revoked.empty()) {
            std::cout << " and revoked " << joined(nlohmann::json(act.revoked))
                      << " -- their tokens open nothing from their next request";
        }
        std::cout << "\n";
    });

    // --- access ------------------------------------------------------------
    auto access_flags = std::make_shared<AccessFlags>();
    auto access_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* access = cmd->add_subcommand(
        "access",
        "Show a member's access, or set it from a preset or widen or narrow it: "
        "applied at their next request");
    access->add_option("name", access_flags->name, "The member's name, as list shows it")
        ->type_name(kPersonValue)
        ->required();
    access
        ->add_option("--preset", access_flags->preset,
                     "Start again from a preset: full, family or limited")
        ->type_name(preset_type);
    access->add_option("--allow", access_flags->allow, "Grant " + item_help)
        ->type_name(kScopeItemValue);
    access->add_option("--deny", access_flags->deny, "Take away " + item_help)
        ->type_name(kScopeItemValue);
    auto spend = std::make_shared<httpserver::AllowanceEdit>();
    access
        ->add_option("--cloud", spend->cloud,
                     "Grant a metered backend, on the key its entry resolves, held to --limit; "
                     "repeatable")
        ->type_name(kBackendValue);
    access
        ->add_option("--limit", spend->limit,
                     "The ceiling on their cloud use, every granted backend together: "
                     "tokens:N/PERIOD or cost:N/PERIOD (PERIOD day, week or month)")
        ->type_name("LIMIT");
    access->add_flag("--no-cloud", spend->no_cloud,
                     "Take the cloud grant and its limit away: local models only");
    access
        ->add_option("--files-root", spend->files_root,
                     "Where their served file tools, git walk and shell work: an absolute "
                     "folder, or default (people/<id>/files/)")
        ->type_name(kPathValue);
    access->add_flag("--json", access_flags->json,
                     "Print the person as JSON, as PATCH /v1/admin/people/{id} answers (as "
                     "--output-format json)");
    add_read_format(access, access_format);
    access->callback([&context, access_flags, access_format, spend]() {
        const std::filesystem::path config_path = config_path_for(context);
        const harness::Config config = load_or_fail(config_path);
        const httpserver::PeopleContext people_context = httpserver::people_context(
            config, provider_metered_probe(config_path), approve_context(config));
        secrets::PeopleRegistry people{secrets::people_path(config_path)};
        const httpserver::PeopleAct act = httpserver::change_access(
            people, people_context, access_flags->name, access_flags->preset, access_flags->allow,
            access_flags->deny, *spend);
        check(act);
        if (access_flags->json || *access_format == ReadFormat::Json) {
            write_document(std::cout, act.body);
            return;
        }
        std::cout << act.words << "\n";
        if (act.body.value("changed", false)) {
            std::cout << "applies now: from each of " << act.person.name
                      << "'s devices' and apps' next request\n";
        }
    });
}

}  // namespace apogee::commands
