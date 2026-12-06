#include "cli/apps_cmd.h"

#include <CLI/CLI.hpp>

#include <algorithm>
#include <cctype>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>

#include "cli/devices_cmd.h"
#include "cli/helpers.h"
#include "cli/notes.h"
#include "cli/remote_parity.h"
#include "contracts/layout.h"
#include "contracts/paths.h"
#include "contracts/suggested_command.h"
#include "httpserver/admin_devices.h"
#include "httpserver/device_auth.h"
#include "machine/json_reporter.h"
#include "operations/read_views.h"
#include "platform/network.h"
#include "platform/platform.h"
#include "tasks/recipe.h"
#include "tools/toolsets.h"

namespace apogee::commands {
namespace {

constexpr std::string_view kVerb = "apps";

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

std::string lower(std::string_view text) {
    std::string out{text};
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

/// The folder served tools act in, as the approval line names it.
std::string tools_folder(const harness::Config& config) {
    return tools::effective_fs_root(harness::expand_env(config.tools.fs_root)).path.string();
}

std::vector<std::string> words_of(std::string_view text) {
    std::vector<std::string> out;
    std::istringstream in{std::string{text}};
    std::string word;
    while (in >> word) {
        out.push_back(word);
    }
    return out;
}

std::string column(std::string text, std::size_t width) {
    if (text.size() < width) {
        text.append(width - text.size(), ' ');
    }
    return text;
}

/// The device an app is said to run on: `this machine`, or a paired
/// device's own name.
std::string device_for(const secrets::DeviceRegistry& registry, std::string_view on) {
    const std::string wanted = secrets::clean_device_name(on);
    if (wanted.empty() || lower(wanted) == secrets::kThisMachine) {
        return std::string{secrets::kThisMachine};
    }
    for (const secrets::DeviceView& device : registry.list()) {
        if (!device.is_app() && lower(device.name) == lower(wanted)) {
            return device.name;
        }
    }
    fail("no paired device named '" + wanted + "' -- '" +
         harness::render(harness::SuggestedCommand{.verbs = {"devices", "list"}}) +
         "' shows them, or say --on \"this machine\"");
}

/// The scope a new app is approved with: the default, widened by its flags,
/// approved against the config.
secrets::AppScope approved_scope(const harness::Config& config,
                                 const std::vector<std::string>& allow) {
    secrets::AppScope scope = scope::default_scope(config);
    if (std::string error = scope::apply_scope_items(scope, allow, {}); !error.empty()) {
        fail(error);
    }
    if (std::string refused = scope::scope_refusal_on_approve(scope, approve_context(config));
        !refused.empty()) {
        fail("cannot grant " + refused);
    }
    return scope;
}

/// A name the config no longer holds, said as missing (it reaches nothing).
std::string missing_note(const secrets::AppScope& scope, const harness::Config& config) {
    std::vector<std::string> missing;
    for (const std::string& backend : scope.backends) {
        if (config.find_backend(backend) == nullptr) {
            missing.push_back("backend:" + backend);
        }
    }
    for (const std::string& task : scope.tasks) {
        if (task.starts_with("agent:") && !config.agents.contains(task.substr(6))) {
            missing.push_back("task:" + task);
        }
    }
    std::string out;
    for (const std::string& item : missing) {
        out += (out.empty() ? "" : " ") + item;
    }
    return out;
}

}  // namespace

bool is_command_family(std::string_view words) {
    const std::vector<std::string> wanted = words_of(words);
    if (wanted.empty()) {
        return false;
    }
    for (const RemoteRow& row : remote_rows()) {
        const std::vector<std::string> row_words = words_of(row.words);
        if (row_words.size() >= wanted.size() &&
            std::equal(wanted.begin(), wanted.end(), row_words.begin())) {
            return true;
        }
    }
    return false;
}

scope::ApproveContext approve_context(const harness::Config& config) {
    return scope::ApproveContext{
        .config = &config,
        .is_command = [](std::string_view words) { return is_command_family(words); },
        .recipe_exists =
            [](std::string_view name) {
                return tasks::recipe_book(harness::recipes_dir()).find(name) != nullptr;
            }};
}

std::string scope_items(const secrets::AppScope& scope) {
    std::string out;
    const auto add = [&](std::string_view kind, const std::vector<std::string>& names) {
        for (const std::string& name : names) {
            out += (out.empty() ? "" : " ") + std::string{kind} + ":" + name;
        }
    };
    add("backend", scope.backends);
    add("collection", scope.collections);
    add("tools", scope.tools);
    add("command", scope.commands);
    add("task", scope.tasks);
    return out.empty() ? std::string{"none"} : out;
}

std::string render_app_list(const std::vector<secrets::DeviceView>& apps,
                            const harness::Config& config) {
    if (apps.empty()) {
        return "no paired apps -- '" +
               harness::render(harness::SuggestedCommand{
                   .verbs = {"apps", "pair"},
                   .parts = {harness::option_placeholder("--name", "NAME")}}) +
               "' pairs one\n";
    }
    std::size_t name_width = 4;
    std::size_t device_width = 6;
    for (const secrets::DeviceView& app : apps) {
        name_width = std::max(name_width, app.name.size());
        device_width = std::max(device_width, app.device.size());
    }
    std::ostringstream out;
    out << column("NAME", name_width + 2) << column("DEVICE", device_width + 2) << "SCOPE\n";
    for (const secrets::DeviceView& app : apps) {
        const secrets::AppScope scope = app.scope.value_or(secrets::AppScope{});
        out << column(app.name, name_width + 2) << column(app.device, device_width + 2)
            << scope_items(scope) << "\n";
        if (const std::string missing = missing_note(scope, config); !missing.empty()) {
            out << column("", name_width + 2) << column("", device_width + 2)
                << "missing from the config, reaching nothing: " << missing << "\n";
        }
        if (app.requested.has_value()) {
            out << column("", name_width + 2) << column("", device_width + 2)
                << "asks for: " << scope_items(*app.requested) << "\n";
        }
    }
    return out.str();
}

std::string_view AppsCommand::name() const noexcept {
    return "apps";
}

std::string_view AppsCommand::summary() const noexcept {
    return "Pair, list, scope, rename and revoke the apps the server admits";
}

void AppsCommand::bind(CLI::App& root, const RootContext& context) {
    CLI::App* cmd = root.add_subcommand(std::string{name()}, std::string{summary()});
    cmd->require_subcommand(1);

    const std::string item_help =
        "backend:NAME, collection:NAME, tools:CLASS (read, edit, write, outbound, listed), "
        "command:WORDS or task:goal|recipe:NAME|agent:NAME; repeatable";

    // --- pair --------------------------------------------------------------
    struct PairFlags {
        std::string name;
        std::string on;
        std::vector<std::string> allow;
        std::vector<std::string> addresses;
        int port = 8080;
        bool no_qr = false;
        bool json = false;
        bool print_token = false;
    };

    auto pair_flags = std::make_shared<PairFlags>();
    auto pair_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* pair = cmd->add_subcommand(
        "pair",
        "Begin pairing an app: say its scope in plain words, then a one-time code (or, with "
        "--print-token, its token)");
    pair->add_option("--name", pair_flags->name,
                     "The app's name, as list, scope and revoke take it")
        ->required();
    pair->add_option("--on", pair_flags->on,
                     "The paired device the app runs on, or \"this machine\" (the default)")
        ->type_name(kDeviceValue);
    pair->add_option("--allow", pair_flags->allow,
                     "Widen the default scope (the default backend alone): " + item_help)
        ->type_name(kScopeItemValue);
    pair->add_option("--address", pair_flags->addresses,
                     "An address the app reaches this server at; repeatable")
        ->type_name("HOST");
    pair->add_option("--port", pair_flags->port,
                     "The port serve listens on (default 8080, serve's own)");
    pair->add_flag("--no-qr", pair_flags->no_qr,
                   "Print the code and the address lines only; no QR secret is minted");
    pair->add_flag("--json", pair_flags->json,
                   "Print the offer (or, with --print-token, the app and its token) as JSON (as "
                   "--output-format json)");
    add_read_format(pair, pair_format);
    pair->add_flag("--print-token", pair_flags->print_token,
                   "Pair an app on the server itself: store it and print its token once, with "
                   "no code");
    pair->callback([&context, pair_flags, pair_format]() {
        const bool json = pair_flags->json || *pair_format == ReadFormat::Json;
        const std::filesystem::path config_path = config_path_for(context);
        const harness::Config config = load_or_fail(config_path);
        secrets::DeviceRegistry registry{secrets::devices_path(config_path)};
        const std::string app_name = secrets::clean_device_name(pair_flags->name);
        if (app_name.empty()) {
            fail("--name needs a name: list, scope and revoke take it");
        }
        const std::string device = device_for(registry, pair_flags->on);
        const secrets::AppScope scope = approved_scope(config, pair_flags->allow);
        const std::string words =
            scope::describe_scope(app_name, device, scope, tools_folder(config));

        if (pair_flags->print_token) {
            const std::string token = httpserver::mint_app_token();
            secrets::DeviceView app;
            try {
                app = registry.add_app(app_name, device, scope, token);
            } catch (const std::runtime_error& e) {
                fail(e.what());
            }
            if (json) {
                nlohmann::json document = httpserver::app_json(app);
                document["object"] = "app.pairing";
                document["scope_words"] = words;
                // Said once, here; the registry keeps its hash alone.
                document["token"] = token;
                write_document(std::cout, document);
                return;
            }
            say_note(kVerb, words);
            say_note(kVerb, "paired '" + app.name +
                                "': its token follows, said once -- the server keeps only its "
                                "hash");
            std::cout << token << "\n";
            return;
        }

        if (pair_flags->port < 1 || pair_flags->port > 65535) {
            fail("--port must be between 1 and 65535");
        }
        std::optional<tls::Identity> identity;
        try {
            identity = server_identity(config_path, supplied_tls(config, {}, {}), /*create=*/true);
        } catch (const std::exception& e) {
            fail(e.what());
        }
        if (identity->generated) {
            say_note(kVerb, "made this server's TLS identity in " +
                                tls::tls_dir(config_path).string() +
                                " -- serve presents it, and apps and devices pin it");
        }
        // A QR secret only for a QR that will be drawn (62h), as devices'.
        const bool draw_qr =
            !json && !pair_flags->no_qr && platform::is_terminal(platform::StandardStream::Out);
        PairingOffer offer;
        offer.code = new_pairing_code();
        offer.secret = (draw_qr || (json && !pair_flags->no_qr)) ? new_pairing_secret() : "";
        offer.addresses =
            pair_flags->addresses.empty() ? platform::local_addresses() : pair_flags->addresses;
        offer.port = pair_flags->port;
        offer.pin = identity->pin;
        offer.name = app_name;
        try {
            offer.pending =
                registry.begin_app_pairing(offer.code, offer.secret, app_name, device, scope);
        } catch (const std::runtime_error& e) {
            fail(e.what());
        }
        offer.expires_at = offer.pending->expires_at;
        if (json) {
            nlohmann::json document = pairing_document(offer);
            document["object"] = "app.pairing_offer";
            document["kind"] = std::string{secrets::kAppKind};
            document["device"] = device;
            document["scope"] = secrets::app_scope_to_json(scope);
            document["scope_words"] = words;
            write_document(std::cout, document);
            return;
        }
        // The scope first, in plain words: what the person approves.
        std::cout << words << "\n\n" << render_pairing(offer, draw_qr);
    });

    // --- list --------------------------------------------------------------
    auto list_json = std::make_shared<bool>(false);
    auto list_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* list = cmd->add_subcommand(
        "list", "Show the paired apps: name, device, scope, what each asks for");
    list->add_flag("--json", *list_json,
                   "Print the list as JSON, as GET /v1/admin/apps does (as --output-format json)");
    add_read_format(list, list_format);
    list->callback([&context, list_json, list_format]() {
        const std::filesystem::path config_path = config_path_for(context);
        const secrets::DeviceRegistry registry{secrets::devices_path(config_path)};
        std::vector<secrets::DeviceView> apps;
        for (secrets::DeviceView& view : registry.list()) {
            if (view.is_app()) {
                apps.push_back(std::move(view));
            }
        }
        if (const std::string warning = registry.warning(); !warning.empty()) {
            say_note(kVerb, warning);
        }
        if (*list_json || *list_format == ReadFormat::Json) {
            // The route's very body (62h): requested and asks_for, and the
            // app-kind pending rows beside `data`.
            write_document(std::cout, operations::apps_document(registry));
            return;
        }
        harness::Config config;
        try {
            config = harness::load_config(config_path);
        } catch (const harness::ConfigError& e) {
            say_note(kVerb, e.what());
        }
        std::cout << render_app_list(apps, config);
    });

    // --- scope -------------------------------------------------------------
    struct ScopeFlags {
        std::string name;
        std::vector<std::string> allow;
        std::vector<std::string> deny;
        bool grant_requested = false;
        bool json = false;
    };

    auto scope_flags = std::make_shared<ScopeFlags>();
    auto scope_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* scope_cmd = cmd->add_subcommand(
        "scope", "Show an app's scope, or widen or narrow it: applied at its next request");
    scope_cmd->add_option("name", scope_flags->name, "The app's name, as list shows it")
        ->type_name(kAppValue)
        ->required();
    scope_cmd->add_option("--allow", scope_flags->allow, "Grant " + item_help)
        ->type_name(kScopeItemValue);
    scope_cmd->add_option("--deny", scope_flags->deny, "Take away " + item_help)
        ->type_name(kScopeItemValue);
    scope_cmd->add_flag("--grant-requested", scope_flags->grant_requested,
                        "Grant what the app asked for at its pairing");
    scope_cmd->add_flag("--json", scope_flags->json,
                        "Print the app's view as JSON, as POST /v1/admin/apps/scope answers (as "
                        "--output-format json)");
    add_read_format(scope_cmd, scope_format);
    scope_cmd->callback([&context, scope_flags, scope_format]() {
        const std::filesystem::path config_path = config_path_for(context);
        const harness::Config config = load_or_fail(config_path);
        secrets::DeviceRegistry registry{secrets::devices_path(config_path)};
        const std::string wanted = secrets::clean_device_name(scope_flags->name);
        std::optional<secrets::DeviceView> app;
        if (scope_flags->allow.empty() && scope_flags->deny.empty() &&
            !scope_flags->grant_requested) {
            app = httpserver::find_app(registry, wanted);
            if (!app.has_value()) {
                fail("no paired app named '" + wanted + "' -- '" +
                     harness::render(harness::SuggestedCommand{.verbs = {"apps", "list"}}) +
                     "' shows them");
            }
        } else {
            httpserver::ScopeChangeResult result;
            try {
                result = httpserver::change_app_scope(
                    registry, wanted,
                    httpserver::ScopeChange{.allow = scope_flags->allow,
                                            .deny = scope_flags->deny,
                                            .grant_requested = scope_flags->grant_requested},
                    approve_context(config));
            } catch (const std::runtime_error& e) {
                fail(e.what());
            }
            if (result.status == 404) {
                fail(result.error + " -- '" +
                     harness::render(harness::SuggestedCommand{.verbs = {"apps", "list"}}) +
                     "' shows them");
            }
            if (result.status != 200) {
                fail(result.error);
            }
            app = result.app;
        }
        if (scope_flags->json || *scope_format == ReadFormat::Json) {
            write_document(std::cout, httpserver::app_json(*app));
            return;
        }
        const secrets::AppScope scope = app->scope.value_or(secrets::AppScope{});
        std::cout << scope::describe_scope(app->name, app->device, scope, tools_folder(config))
                  << "\n";
        if (app->requested.has_value()) {
            std::cout << "asks for: " << scope_items(*app->requested) << "\n";
        }
    });

    // --- rename (62h) --------------------------------------------------------
    struct RenameFlags {
        std::string from;
        std::string to;
    };

    auto rename_flags = std::make_shared<RenameFlags>();
    auto rename_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* rename = cmd->add_subcommand(
        "rename", "Rename a paired app: from its next request, its token and scope unchanged");
    rename->add_option("name", rename_flags->from, "The app's name, as list shows it")
        ->type_name(kAppValue)
        ->required();
    rename->add_option("new_name", rename_flags->to, "Its new name: unique, ignoring case")
        ->required();
    add_read_format(rename, rename_format);
    rename->callback([&context, rename_flags, rename_format]() {
        secrets::DeviceRegistry registry{secrets::devices_path(config_path_for(context))};
        const httpserver::RegistryAct act = httpserver::rename_row(
            registry, rename_flags->from, rename_flags->to, secrets::kAppKind);
        if (act.status != 200) {
            fail(act.error);
        }
        if (*rename_format == ReadFormat::Json) {
            write_document(std::cout, act.body);
            return;
        }
        const std::string from = act.body["renamed_from"].get<std::string>();
        if (!act.body["changed"].get<bool>()) {
            std::cout << from << " is already named so\n";
            return;
        }
        std::cout << "renamed " << from << " to " << act.body["name"].get<std::string>()
                  << " -- from its next request; its token and scope are unchanged\n";
    });

    // --- revoke ------------------------------------------------------------
    auto revoke_name = std::make_shared<std::string>();
    CLI::App* revoke = cmd->add_subcommand(
        "revoke", "Revoke a paired app: its token opens nothing from its next request");
    revoke->add_option("name", *revoke_name, "The app's name, as list shows it (case ignored)")
        ->type_name(kAppValue)
        ->required();
    revoke->callback([&context, revoke_name]() {
        secrets::DeviceRegistry registry{secrets::devices_path(config_path_for(context))};
        const std::string wanted = secrets::clean_device_name(*revoke_name);
        const std::optional<secrets::DeviceView> app = httpserver::find_app(registry, wanted);
        if (!app.has_value()) {
            fail("no paired app named '" + wanted + "' -- '" +
                 harness::render(harness::SuggestedCommand{.verbs = {"apps", "list"}}) +
                 "' shows them");
        }
        try {
            (void)registry.revoke_named(app->name);
        } catch (const std::runtime_error& e) {
            fail(e.what());
        }
        std::cout << "revoked " << app->name
                  << " -- its token opens nothing from its next request\n";
    });
}

}  // namespace apogee::commands
