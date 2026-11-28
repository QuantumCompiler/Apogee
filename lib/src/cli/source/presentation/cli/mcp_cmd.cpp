#include "cli/mcp_cmd.h"

#include <CLI/CLI.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <exception>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "cli/helpers.h"
#include "cli/mcp_serve.h"
#include "contracts/config.h"
#include "contracts/config_edit.h"
#include "contracts/paths.h"
#include "contracts/suggested_command.h"
#include "machine/json_reporter.h"
#include "mcp/registry.h"
#include "operations/mcp_presets.h"
#include "operations/read_views.h"
#include "scaffold/mcp_server.h"
#include "version/version.h"

namespace apogee::commands {
namespace {

/// `mcp test <server> <tool> <arguments>`: one call a person can try, each
/// word by the one renderer (CLI-M61) -- the arguments, a JSON object, one
/// word quoted by its rule.
[[nodiscard]] std::string mcp_test_command(const std::string& server, const std::string& tool,
                                           const std::string& arguments) {
    return harness::render(
        {.verbs = {"mcp", "test"},
         .parts = {harness::operand(server), harness::operand(tool), harness::operand(arguments)}});
}

[[noreturn]] void fail(const std::string& message) {
    std::cerr << "apogee mcp: " << message << "\n";
    throw CLI::RuntimeError(1);
}

std::filesystem::path config_path_for(const RootContext& context) {
    return harness::resolve_config_path(context.config_path);
}

harness::Config load(const std::filesystem::path& path) {
    try {
        return harness::load_config(path);
    } catch (const harness::ConfigError& e) {
        fail(e.what());
    }
}

std::vector<mcp::ServerSpec> specs_of(const harness::Config& config) {
    std::vector<mcp::ServerSpec> specs;
    for (const auto& [name, server] : config.mcp_servers) {
        specs.push_back(
            mcp::ServerSpec{name, server.command, server.args, server.env, server.enabled});
    }
    return specs;
}

mcp::RegistryOptions quiet_registry_options() {
    mcp::RegistryOptions options;
    options.client_version = std::string{version::semantic()};
    return options;
}

std::string pad(std::string text, std::size_t width) {
    while (text.size() < width) {
        text += ' ';
    }
    return text;
}

void bind_create(CLI::App& parent, const RootContext& context) {
    auto name = std::make_shared<std::string>();
    auto command = std::make_shared<std::string>();
    auto args = std::make_shared<std::vector<std::string>>();
    auto from = std::make_shared<std::string>();
    auto force = std::make_shared<bool>(false);
    CLI::App* cmd = parent.add_subcommand(
        "create",
        "Scaffold a runnable Python MCP server, register an existing executable, or register a "
        "shipped preset");
    cmd->add_option("name", *name, "The server's name (letters, digits, _ and -)")->required();
    CLI::Option* command_option =
        cmd->add_option("--command", *command,
                        "Register this executable instead of scaffolding a server")
            ->type_name(kPathValue);
    cmd->add_option("--args", *args, "Arguments for --command")->needs("--command");
    cmd->add_option("--from", *from,
                    "Register a preset Apogee ships, as its command and arguments resolve here "
                    "(see: apogee mcp presets)")
        ->type_name(words_value(operations::mcp_preset_names()))
        ->excludes(command_option);
    cmd->add_flag("--force", *force, "Replace an existing server of the same name");
    cmd->callback([&context, name, command, args, from, force]() {
        const std::filesystem::path path = config_path_for(context);
        scaffold::McpServerSpec spec;
        spec.name = *name;
        spec.command = *command;
        spec.args = *args;
        spec.force = *force;
        const operations::McpPreset* preset = nullptr;
        if (!from->empty()) {
            // The preset's command and arguments, through the one create
            // core: the config byte for byte as the typed registration.
            try {
                const operations::McpPresetResolution resolution =
                    operations::resolve_preset_for_create(*from, operations::mcp_preset_host(path));
                spec.command = resolution.command;
                spec.args = resolution.args;
            } catch (const std::exception& e) {
                fail(e.what());
            }
            preset = operations::find_mcp_preset(*from);
        }
        scaffold::McpServerResult result;
        try {
            result = scaffold::create_mcp_server(path, spec);
        } catch (const std::exception& e) {
            fail(e.what());
        }
        std::cout << (result.directory.empty() ? "registered" : "created") << " MCP server '"
                  << result.name << "'\n";
        if (!result.directory.empty()) {
            std::cout << "  dir:     " << result.directory.string() << "\n";
        }
        std::cout << "  command: " << result.command << "\n"
                  << "  config:  " << result.config_path.string() << "\n\n";
        if (preset != nullptr) {
            std::cout << "Test it:  "
                      << mcp_test_command(result.name, std::string{preset->try_tool},
                                          std::string{preset->try_arguments})
                      << "\n";
            if (!preset->note.empty()) {
                std::cout << preset->note << "\n";
            }
        } else {
            std::cout << "Test it:  " << mcp_test_command(result.name, "echo", R"({"text":"hi"})")
                      << "\n";
        }
        std::cout << "It connects at the start of the next tool-using run.\n";
    });
}

/// Every configured server connected to, each as the control plane serves
/// its entry, with what connecting found (28h; the MCP view's rows, 37g).
[[nodiscard]] nlohmann::json connected_servers_document(const harness::Config& config) {
    if (config.mcp_servers.empty()) {
        return operations::mcp_servers_document(config);
    }
    mcp::Registry registry;
    registry.connect_all(specs_of(config), quiet_registry_options());
    nlohmann::json data = nlohmann::json::array();
    for (const mcp::ServerStatus& status : registry.status()) {
        const harness::McpServerConfig* entry = config.find_mcp_server(status.name);
        nlohmann::json row = entry != nullptr ? operations::mcp_server_view(status.name, *entry)
                                              : nlohmann::json{{"name", status.name}};
        row["state"] = !status.enabled    ? "disabled"
                       : status.connected ? "connected"
                                          : "not connected";
        row["protocol_version"] = status.protocol_version;
        row["tools"] = status.tools;
        if (!status.connected && status.enabled && !status.error.empty()) {
            row["error"] = status.error;
        }
        data.push_back(std::move(row));
    }
    return nlohmann::json{{"object", "list"}, {"data", std::move(data)}};
}

void bind_list(CLI::App& parent, const RootContext& context) {
    CLI::App* cmd =
        parent.add_subcommand("list", "List configured MCP servers and connect to each");
    auto format = std::make_shared<ReadFormat>(ReadFormat::Text);
    add_read_format(cmd, format);
    cmd->callback([&context, format]() {
        const harness::Config config = load(config_path_for(context));
        const bool json = *format == ReadFormat::Json;
        if (config.mcp_servers.empty()) {
            if (json) {
                write_document(std::cout, operations::mcp_servers_document(config));
                return;
            }
            std::cout << operations::no_mcp_servers() << "\n";
            return;
        }
        if (json) {
            // Each entry as `GET /v1/admin/mcp-servers` serves it, and what
            // connecting found -- the table's facts (28h).
            write_document(std::cout, connected_servers_document(config));
            return;
        }
        mcp::Registry registry;
        registry.connect_all(specs_of(config), quiet_registry_options());
        std::cout << pad("NAME", 20) << pad("STATE", 16) << pad("PROTOCOL", 12) << "TOOLS\n";
        for (const mcp::ServerStatus& status : registry.status()) {
            std::string state = !status.enabled    ? "disabled"
                                : status.connected ? "connected"
                                                   : "not connected";
            std::string tools;
            for (const std::string& tool : status.tools) {
                tools += tools.empty() ? "" : ", ";
                tools += tool;
            }
            std::cout << pad(status.name, 20) << pad(state, 16)
                      << pad(status.protocol_version.empty() ? "-" : status.protocol_version, 12)
                      << (tools.empty() ? "-" : tools) << "\n";
            if (!status.connected && status.enabled && !status.error.empty()) {
                std::cout << "  " << status.error << "\n";
            }
        }
    });
}

void bind_presets(CLI::App& parent, const RootContext& context) {
    CLI::App* cmd = parent.add_subcommand(
        "presets", "List the MCP servers Apogee ships, ready to register with create --from");
    auto format = std::make_shared<ReadFormat>(ReadFormat::Text);
    add_read_format(cmd, format);
    cmd->callback([&context, format]() {
        const operations::McpPresetHost host =
            operations::mcp_preset_host(config_path_for(context));
        if (*format == ReadFormat::Json) {
            write_document(std::cout, operations::mcp_presets_document(host));
            return;
        }
        bool first = true;
        for (const operations::McpPreset& preset : operations::mcp_presets()) {
            const operations::McpPresetResolution resolution =
                operations::resolve_mcp_preset(preset, host);
            std::cout << (first ? "" : "\n") << pad(std::string{preset.name}, 11)
                      << preset.description << "\n";
            first = false;
            const std::string indent(11, ' ');
            std::cout << indent << "provides: " << preset.provides << "\n";
            std::string runs = resolution.command;
            for (const std::string& argument : resolution.args) {
                runs += " " + argument;
            }
            if (preset.refusal.empty()) {
                std::cout << indent << "register: "
                          << harness::render(
                                 {.verbs = {"mcp", "create"},
                                  .parts = {harness::operand(std::string{preset.server_name}),
                                            harness::option("--from", std::string{preset.name})}})
                          << "\n";
                if (resolution.runnable()) {
                    std::cout << indent << "runs:     " << runs << "\n";
                }
            } else {
                std::cout << indent << "for another MCP host: \"" << preset.server_name
                          << "\": " << operations::mcp_host_entry(resolution).dump() << "\n";
                // 58c: both entries, the full one and the coding host's.
                if (const nlohmann::json coding =
                        operations::mcp_coding_host_entry(preset, resolution);
                    !coding.is_null()) {
                    std::cout << indent
                              << "for a coding host, without the file and git tools it has: \""
                              << preset.server_name << "\": " << coding.dump() << "\n";
                }
                std::cout << indent
                          << "not registered into Apogee: it already has these tools natively\n";
            }
            if (!resolution.runnable()) {
                std::cout << indent << "not runnable here: " << resolution.missing
                          << (resolution.remedy.empty() ? "" : " -- " + resolution.remedy) << "\n";
            }
            if (!preset.note.empty()) {
                std::cout << indent << "note:     " << preset.note << "\n";
            }
        }
    });
}

void bind_test(CLI::App& parent, const RootContext& context) {
    auto server = std::make_shared<std::string>();
    auto tool = std::make_shared<std::string>();
    auto arguments = std::make_shared<std::string>("{}");
    CLI::App* cmd =
        parent.add_subcommand("test", "Invoke one tool on one server, as the loop would");
    cmd->add_option("server", *server, "The server's name")->type_name(kServerValue)->required();
    cmd->add_option("tool", *tool, "The tool's name, un-namespaced")->required();
    cmd->add_option("arguments", *arguments, "JSON arguments (default {})");
    cmd->callback([&context, server, tool, arguments]() {
        const nlohmann::json parsed = nlohmann::json::parse(*arguments, nullptr, false);
        if (parsed.is_discarded() || !parsed.is_object()) {
            fail("arguments must be a JSON object");
        }
        const harness::Config config = load(config_path_for(context));
        const harness::McpServerConfig* entry = config.find_mcp_server(*server);
        if (entry == nullptr) {
            fail("no MCP server named '" + *server + "' (see: " + harness::printed_program() +
                 " mcp list)");
        }
        // Only the named server, force-enabled: a disabled one is testable.
        mcp::ServerSpec spec{*server, entry->command, entry->args, entry->env, true};
        mcp::Registry registry;
        mcp::RegistryOptions options = quiet_registry_options();
        options.status = [](std::string_view line) { std::cerr << line << "\n"; };
        registry.connect_all({spec}, options);
        if (registry.connected_count() == 0) {
            fail("could not connect to '" + *server + "'");
        }
        std::string error;
        const mcp::ToolCallResult result =
            registry.call(mcp::namespaced_name(*server, *tool), *arguments, error);
        if (!error.empty()) {
            fail(error);
        }
        std::cout << result.text << "\n";
        if (result.is_error) {
            throw CLI::RuntimeError(1);
        }
    });
}

void bind_enable(CLI::App& parent, const RootContext& context, bool enabled) {
    auto name = std::make_shared<std::string>();
    CLI::App* cmd = parent.add_subcommand(
        enabled ? "enable" : "disable",
        enabled ? "Connect to this server on the next run" : "Stop connecting to this server");
    cmd->add_option("name", *name, "The server's name")->type_name(kServerValue)->required();
    cmd->callback([&context, name, enabled]() {
        const std::filesystem::path path = config_path_for(context);
        try {
            harness::edit_config_file(path, [name, enabled](std::string_view content) {
                return harness::set_mcp_server_enabled(content, *name, enabled);
            });
        } catch (const std::exception& e) {
            fail(e.what());
        }
        std::cout << "MCP server '" << *name << "' " << (enabled ? "enabled" : "disabled")
                  << ". It takes effect at the start of the next tool-using run.\n";
    });
}

/// One server behind both spellings: `mcp serve` and its alias.
void serve_or_fail(const RootContext& context,
                   const ServeProfile& profile = serve_profiles().front()) {
    const int status = serve_mcp(context, std::cin, std::cout, std::cerr, profile);
    if (status != 0) {
        throw CLI::RuntimeError(status);
    }
}

void bind_serve(CLI::App& parent, const RootContext& context) {
    CLI::App* cmd = parent.add_subcommand(
        "serve",
        "Serve Apogee's read-only tools and status reads as an MCP server on stdio, for another "
        "MCP host to spawn");
    cmd->footer(
        "Speaks MCP's JSON-RPC on stdin and stdout until stdin ends: the read-only native tools "
        "(files, git, notes, document search, graph navigation), the status reads "
        "(models_list, models_status, train_status, train_versions, check) and the graph and "
        "knowledge reads (list_graphs, graph_stats, graph_report, knowledge_list, "
        "knowledge_info, knowledge_query), each answering with the command's own "
        "--output-format json document -- graph_report with its Markdown. No port is opened, and "
        "nothing writes but the refreshes the config lists, each over what Apogee already "
        "records: graph_update where a named graph lists update under its mcp_serve (its source "
        "trees re-parsed, no model; apogee graph build <name> --mcp-serve update), and "
        "collection_refresh where a collection lists ingest (the files it records re-ingested "
        "through its embedder, which must be local and unmetered; apogee embed ingest <name> "
        "<path> --mcp-serve ingest). A model generates only where the config lists complete under "
        "a "
        "backend's mcp_serve -- one local and unmetered by its own provider's word, its calls "
        "bounded (apogee config set-backend <name> --mcp-serve complete). search_documents may "
        "embed the query through the collection's embedder: one small call per search, which a "
        "paid embedder bills, as a chat's search does; so may knowledge_query, through the "
        "records' embedder, and never a rerank judge. "
        "With --profile knowledge, for a coding host such as Claude Code, it serves the same "
        "tools without the file and git reads that host already has: notes, document search, "
        "graph navigation, every read above, and complete where listed. "
        "The entry a host takes: apogee mcp presets.");
    // 58c: the profiles are one table (`serve_profiles`); the help, the
    // check and the completion all read it.
    std::string profiles;
    for (const ServeProfile& each : serve_profiles()) {
        profiles += std::string{profiles.empty() ? "" : ", or "} + std::string{each.name} + " (" +
                    std::string{each.summary} + ")";
    }
    auto profile = std::make_shared<std::string>(kServeProfileAll);
    cmd->add_option("--profile", *profile, "Which tools to serve: " + profiles)
        ->check(CLI::IsMember(serve_profile_names()))
        ->capture_default_str();
    cmd->callback([&context, profile]() {
        // The check above took only a profile's word.
        serve_or_fail(context, *find_serve_profile(*profile));
    });
}

}  // namespace

nlohmann::json mcp_list_document(const RootContext& context) {
    return connected_servers_document(harness::load_config(config_path_for(context)));
}

std::string_view McpCommand::name() const noexcept {
    return "mcp";
}

std::string_view McpCommand::summary() const noexcept {
    return "Manage MCP tool servers";
}

void McpCommand::bind(CLI::App& root, const RootContext& context) {
    CLI::App* cmd = root.add_subcommand(std::string{name()}, std::string{summary()});
    cmd->require_subcommand(1);
    bind_create(*cmd, context);
    bind_list(*cmd, context);
    bind_presets(*cmd, context);
    bind_test(*cmd, context);
    bind_enable(*cmd, context, true);
    bind_enable(*cmd, context, false);
    bind_serve(*cmd, context);
}

std::string_view McpToolsServerCommand::name() const noexcept {
    return "__mcp-tools";
}

std::string_view McpToolsServerCommand::summary() const noexcept {
    return "The hidden alias of 'mcp serve', kept for hosts registered with it";
}

void McpToolsServerCommand::bind(CLI::App& root, const RootContext& context) {
    CLI::App* cmd = root.add_subcommand(std::string{name()}, std::string{summary()});
    // Hidden from --help and completion: `mcp serve` is the public spelling
    // (54a), and this one is kept, indefinitely, for the hosts registered
    // with it before.
    cmd->group("");
    cmd->callback([&context]() { serve_or_fail(context); });
}

}  // namespace apogee::commands
