#include "cli/capabilities_cmd.h"

#include <CLI/CLI.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <iostream>
#include <string>
#include <system_error>
#include <vector>

#include "backends/factory.h"
#include "cli/helpers.h"
#include "cli/remote_parity.h"
#include "contracts/config.h"
#include "contracts/paths.h"
#include "harness/harness.h"
#include "httpserver/capabilities_route.h"
#include "operations/capabilities.h"
#include "version/version.h"

namespace apogee::commands {

std::string_view CapabilitiesCommand::name() const noexcept {
    return "__capabilities";
}

std::string_view CapabilitiesCommand::summary() const noexcept {
    return "Print what a local caller may use, as JSON";
}

void CapabilitiesCommand::bind(CLI::App& root, const RootContext& context) {
    CLI::App* cmd = root.add_subcommand(std::string{name()}, std::string{summary()});
    cmd->group("");  // hidden from --help: it is a protocol, not a feature
    cmd->callback([&context]() {
        const std::filesystem::path config_path = harness::resolve_config_path(context.config_path);
        harness::Config config;
        try {
            config = harness::load_config(config_path);
        } catch (const harness::ConfigError& e) {
            std::cerr << "apogee __capabilities: " << e.what() << "\n";
            throw CLI::RuntimeError(kUserError);
        }
        // The providers as every verb builds them: constructed, never
        // loaded -- the capability probes answer from configured state.
        harness::Harness harness{config};
        backends::BuildOptions build_options;
        build_options.config_path = config_path;
        (void)backends::build_providers(harness, build_options);

        operations::CapabilityInputs inputs;
        inputs.config = &config;
        inputs.harness = &harness;
        inputs.version = std::string{version::semantic()};
        // The tools a `--tools` run offers from this config: the native
        // registry, no server dialled (`make_native_tools` starts no child).
        // Their descriptions say the folders they act in as placeholders.
        std::error_code code;
        inputs.tools = httpserver::capability_tools(
            make_native_tools(BuiltInToolOptions{.config = &config, .harness = &harness}),
            httpserver::tool_folders(config, std::filesystem::current_path(code)));
        // Every family a local caller can type: the network door's rows
        // name every leaf, refusals and all, since nothing here is a door.
        for (const RemoteRow& row : remote_rows()) {
            if (!row.words.starts_with("__")) {
                inputs.commands.emplace_back(row.words);
            }
        }
        std::cout << operations::capability_document(inputs).dump(2) << "\n";
    });
}

}  // namespace apogee::commands
