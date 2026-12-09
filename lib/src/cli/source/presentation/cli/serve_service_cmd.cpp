#include "cli/serve_service_cmd.h"

#include <CLI/CLI.hpp>
#include <nlohmann/json.hpp>

#include <exception>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "cli/helpers.h"
#include "cli/notes.h"
#include "cli/serve_build.h"
#include "contracts/config.h"
#include "contracts/paths.h"
#include "contracts/suggested_command.h"
#include "httpserver/serve.h"
#include "httpserver/served.h"
#include "platform/platform.h"
#include "version/version.h"

namespace apogee::commands {
namespace {

std::string env_or_empty(std::string_view name) {
    return platform::utf8_environment(name).value_or(std::string{});
}

std::string verb_name(operations::ServiceVerb verb) {
    return "serve service " + std::string{operations::to_string(verb)};
}

}  // namespace

operations::ServiceContext service_context(const RootContext& context,
                                           platform::LaunchControl& control) {
    operations::ServiceInputs inputs;
    inputs.channel = harness::baked_channel();
    try {
        std::error_code code;
        const std::filesystem::path resolved = harness::resolve_config_path(context.config_path);
        inputs.config_path = std::filesystem::absolute(resolved, code);
        if (code) {
            inputs.config_path = resolved;
        }
    } catch (const std::exception&) {
        // An unresolvable root: the plan says so.
    }
    inputs.executable = platform::executable_path();
    inputs.path = env_or_empty("PATH");
    inputs.apogee_home = env_or_empty(harness::kHomeEnvVar);
    if (const std::optional<std::string> home = platform::home_directory();
        home.has_value() && !home->empty()) {
        inputs.agents_dir = platform::path_from_utf8(*home) / "Library" / "LaunchAgents";
    }

    operations::ServiceContext out;
    out.plan = operations::plan_service(inputs);
    if (out.plan.error.empty() && inputs.config_path.empty()) {
        out.plan.error = "this run's root cannot be resolved";
    }
    out.control = &control;
    out.env = secrets::EnvSnapshot::process();
    out.version = std::string{version::semantic()};
    out.checks.bind = [](const std::string& host, int port, bool allow_remote,
                         const std::string& bind_from_config) {
        return httpserver::bind_refusal(
            httpserver::BindOptions{.host = host,
                                    .port = port,
                                    .allow_remote = allow_remote,
                                    .bind_from_config = bind_from_config});
    };
    // The one builder serve calls, without the tools: preflight dials no MCP
    // server and loads no model.
    out.checks.served = [](const harness::Config& config, const std::filesystem::path& path) {
        ServeBuildInput input;
        input.config_path = path;
        input.say = [](std::string_view) {};
        input.mcp_server_log = [](std::string_view) {};
        try {
            (void)build_served(input, config, nullptr);
        } catch (const httpserver::ReloadRefused& e) {
            return std::string{e.what()};
        } catch (const std::exception& e) {
            return std::string{e.what()};
        }
        return std::string{};
    };
    return out;
}

int run_service_command(operations::ServiceVerb verb, operations::ServiceContext& service,
                        bool replace, ReadFormat format, std::ostream& out, std::ostream& err) {
    const std::string name = verb_name(verb);
    if (verb == operations::ServiceVerb::Status) {
        if (!service.supported) {
            err << house_voice(name) << operations::service_unsupported_words() << "\n";
            return kUserError;
        }
        const nlohmann::json document = operations::service_status(service);
        if (format == ReadFormat::Json) {
            out << document.dump(2) << "\n";
        } else {
            out << operations::render_service_status(document);
        }
        return kSuccess;
    }
    const operations::ServiceOutcome outcome = operations::run_service_verb(verb, service, replace);
    for (const std::string& warning : outcome.warnings) {
        err << house_voice(name) << "warning: " << warning << "\n";
    }
    for (const std::string& note : outcome.notes) {
        err << house_voice(name) << note << "\n";
    }
    if (format == ReadFormat::Json) {
        nlohmann::json document = service.supported && service.plan.error.empty()
                                      ? operations::service_status(service)
                                      : nlohmann::json{{"object", "serve.service"},
                                                       {"schema", 1},
                                                       {"label", service.plan.label},
                                                       {"channel", service.plan.channel},
                                                       {"supported", service.supported}};
        document["act"] = {{"verb", std::string{operations::to_string(verb)}},
                           {"changed", outcome.changed},
                           {"exit", outcome.exit},
                           {"said", outcome.line},
                           {"warnings", outcome.warnings}};
        out << document.dump(2) << "\n";
        if (outcome.exit != 0) {
            err << house_voice(name) << outcome.line << "\n";
        }
        return outcome.exit;
    }
    if (outcome.exit != 0) {
        err << house_voice(name) << outcome.line << "\n";
        return outcome.exit;
    }
    out << outcome.line << "\n";
    return kSuccess;
}

void add_serve_service(CLI::App& serve, const RootContext& context) {
    CLI::App* group = serve.add_subcommand(
        "service",
        "Run the server as a background service on this Mac (a launchd user agent): install, "
        "start, stop, restart, status, uninstall");
    group->require_subcommand(1);
    group->footer(
        "The service runs a bare 'serve' with the config's serve section (" +
        harness::printed_program() +
        " config get serve): a settings change is a config edit, then a restart. It starts when "
        "you log in, not at boot -- a Mac that must serve after a power cut needs automatic "
        "login -- keeps running when the window quits, and logs to <root>/logs/serve.log. Each "
        "install channel has its own label (com.quantumcompiler.<program>.serve). macOS only; "
        "elsewhere, run 'serve' under your own service manager.");

    struct Leaf {
        operations::ServiceVerb verb;
        const char* help;
    };

    const Leaf leaves[] = {
        {operations::ServiceVerb::Install,
         "Check that serve would start, write the agent's plist under ~/Library/LaunchAgents and "
         "hand it to launchd: it runs at once and at each login"},
        {operations::ServiceVerb::Start,
         "Start the installed service (and let it start at login again)"},
        {operations::ServiceVerb::Stop,
         "Stop the service; it stays stopped, through the next login too, until start"},
        {operations::ServiceVerb::Restart,
         "Restart the service with a new process: what applies a change a reload cannot"},
        {operations::ServiceVerb::Status,
         "Whether the service is installed, enabled and running, with its pid, last exit, "
         "address and log"},
        {operations::ServiceVerb::Uninstall,
         "Stop the service and remove its plist; serve.log stays with the data directory"},
    };
    for (const Leaf& leaf : leaves) {
        CLI::App* command =
            group->add_subcommand(std::string{operations::to_string(leaf.verb)}, leaf.help);
        auto format = std::make_shared<ReadFormat>(ReadFormat::Text);
        add_read_format(command, format);
        auto replace = std::make_shared<bool>(false);
        if (leaf.verb == operations::ServiceVerb::Install) {
            command->add_flag("--replace", *replace,
                              "Replace a service installed for another root with this one");
        }
        const operations::ServiceVerb verb = leaf.verb;
        command->callback([&context, verb, format, replace]() {
            platform::LaunchctlRunner control{platform::launchctl_program(),
                                              platform::user_domain()};
            operations::ServiceContext service = service_context(context, control);
            if (const int status =
                    run_service_command(verb, service, *replace, *format, std::cout, std::cerr);
                status != kSuccess) {
                throw CLI::RuntimeError(status);
            }
        });
    }
}

}  // namespace apogee::commands
