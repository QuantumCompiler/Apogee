#include "cli/audit_scope.h"

#include <CLI/CLI.hpp>

#include <iostream>
#include <vector>

#include "cli/app_view.h"
#include "contracts/config.h"
#include "contracts/config_edit.h"
#include "contracts/layout.h"
#include "contracts/paths.h"
#include "logger/operational.h"
#include "platform/platform.h"
#include "secrets/devices.h"
#include "secrets/people.h"

namespace apogee::commands {
namespace {

/// Whether `option`, given, asks for the machine's face rather than text.
[[nodiscard]] bool machine_format(const CLI::App& app, const char* name) {
    const CLI::Option* option = app.get_option_no_throw(name);
    if (option == nullptr || option->count() == 0) {
        return false;
    }
    for (const std::string& value : option->results()) {
        if (value != "text") {
            return true;
        }
    }
    return false;
}

}  // namespace

std::string command_words(const CLI::App& root) {
    std::string out;
    const CLI::App* at = &root;
    while (true) {
        const std::vector<CLI::App*> chosen = at->get_subcommands();
        if (chosen.empty()) {
            break;
        }
        at = chosen.front();
        out += (out.empty() ? "" : " ") + at->get_name();
    }
    return out;
}

std::string local_via(const CLI::App& root) {
    const CLI::App* at = &root;
    while (true) {
        if (machine_format(*at, "--output-format") || machine_format(*at, "--input-format")) {
            return "machine";
        }
        const std::vector<CLI::App*> chosen = at->get_subcommands();
        if (chosen.empty()) {
            break;
        }
        at = chosen.front();
    }
    if (platform::is_terminal(platform::StandardStream::In) &&
        platform::is_terminal(platform::StandardStream::Out)) {
        return "terminal";
    }
    return "pipe";
}

audit::Actor process_actor(const CLI::App& root) {
    if (const httpserver::ScopeGrant* caller = scope_caller()) {
        // The person the credential is bound to (63a): the owner's when the
        // grant names none.
        const std::string person =
            caller->person.empty() ? std::string{secrets::kOwnerWord} : caller->person;
        if (caller->is_app()) {
            return audit::Actor{.kind = std::string{audit::kApp},
                                .name = caller->app,
                                .device = caller->device,
                                .person = person};
        }
        return audit::Actor{
            .kind = std::string{audit::kDevice}, .name = caller->device, .person = person};
    }
    // The account that owns this home is the owner (63a); its name is not
    // looked up, so a standalone run never reads the people registry.
    return audit::Actor{.kind = std::string{audit::kLocal},
                        .user = platform::current_user().name,
                        .via = local_via(root),
                        .person = std::string{secrets::kOwnerWord}};
}

void open_process_audit(const CLI::App& root, const std::string& config_path) {
    std::string door{audit::kDoorCli};
    if (const httpserver::ScopeGrant* caller = scope_caller()) {
        door = caller->door;
    }
    audit::set_process_scope(
        audit::Scope{.actor = process_actor(root), .door = door, .action = command_words(root)});

    std::filesystem::path dir;
    try {
        dir = harness::audit_dir();
    } catch (const std::exception&) {
        audit::close();
        return;
    }
    audit::open(audit::RecorderOptions{
        .dir = dir,
        .keep_days = harness::kAuditKeepDaysDefault,
        .keep_source =
            [config_path]() {
                return harness::load_config(harness::resolve_config_path(config_path))
                    .audit.keep_days;
            },
        .clock = {},
        .report =
            [](const std::string& why) {
                std::cerr << "apogee: " << why << "\n";
                logger::log(logger::Level::Warn, "audit", why);
            },
    });
    (void)harness::set_config_edit_observer([](const harness::ConfigEditEvent& event) {
        audit::record_config_edit(event.before, event.after, event.landed, event.reason);
    });
    // The device and app registry's writes (59a, 59f): by name and kind,
    // never a code or a token. A renamed row or a cancelled pairing carries
    // its id (62h), so one row's history reads through its renames.
    (void)secrets::set_registry_observer([](const secrets::RegistryChange& change) {
        audit::AuditEntry entry;
        entry.target = change.names;
        entry.detail["registry"] = change.act;
        entry.detail["kind"] = change.kind;
        if (!change.id.empty()) {
            entry.detail["id"] = change.id;
        }
        // Whom a `--for` pairing binds the row to (63a), by id.
        if (!change.person.empty()) {
            entry.detail["person"] = change.person;
        }
        if (!change.ok) {
            entry.outcome = std::string{audit::kRefused};
            entry.reason = change.reason;
        }
        audit::record_in_scope(std::move(entry));
    });
    // The people registry's writes (63a): by id and name, the access never
    // spelled here (`people list` shows it).
    (void)secrets::set_people_observer([](const secrets::PeopleChange& change) {
        audit::AuditEntry entry;
        entry.target = change.names;
        entry.detail["people"] = change.act;
        entry.detail["id"] = change.id;
        audit::record_in_scope(std::move(entry));
    });
}

void close_process_audit() noexcept {
    audit::close();
    // The observers go with the recorder: an in-process run (a test, the
    // TUI's runner) leaves no one listening behind it.
    try {
        (void)harness::set_config_edit_observer({});
        (void)secrets::set_registry_observer({});
        (void)secrets::set_people_observer({});
    } catch (...) {  // NOLINT(bugprone-empty-catch): closing never throws
    }
}

}  // namespace apogee::commands
