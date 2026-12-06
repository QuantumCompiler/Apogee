#include "cli/serve_cmd.h"

#include <CLI/CLI.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "agent/tool.h"
#include "agentloop/rerank.h"
#include "agentloop/retriever.h"
#include "backends/factory.h"
#include "backends/model_channel_protocol.h"
#include "cli/apps_cmd.h"
#include "cli/devices_cmd.h"
#include "cli/helpers.h"
#include "cli/permissions.h"
#include "cli/remote_parity.h"
#include "cli/serve_status.h"
#include "cli/suite_residency.h"
#include "cli/task_cmd.h"
#include "cli/tool_vectors.h"
#include "cli/tui_child.h"
#include "contracts/config.h"
#include "contracts/errors.h"
#include "contracts/layout.h"
#include "contracts/paths.h"
#include "contracts/suggested_command.h"
#include "devicetools/remote.h"
#include "events/bus.h"
#include "harness/admission.h"
#include "harness/harness.h"
#include "harness/lanes.h"
#include "harness/roles.h"
#include "httpserver/admin.h"
#include "httpserver/admin_auth.h"
#include "httpserver/admin_config.h"
#include "httpserver/capabilities_route.h"
#include "httpserver/command_door.h"
#include "httpserver/device_auth.h"
#include "httpserver/handler.h"
#include "httpserver/jobs.h"
#include "httpserver/machine_sessions.h"
#include "httpserver/model_channel.h"
#include "httpserver/mux.h"
#include "httpserver/serve.h"
#include "httpserver/serve_counters.h"
#include "httpserver/served_tasks.h"
#include "logger/operational.h"
#include "mcp/registry.h"
#include "mcp/types.h"
#include "modelstore/footprint.h"
#include "operations/suites.h"
#include "platform/child_process.h"
#include "platform/platform.h"
#include "runtime/serve_record.h"
#include "secrets/devices.h"
#include "secrets/resolve.h"
#include "tasks/ledger.h"
#include "tasks/recipe.h"
#include "tls/identity.h"
#include "tools/todo.h"
#include "tools/toolsets.h"
#include "version/version.h"

namespace apogee::commands {
namespace {

struct ServeFlags {
    std::string model;
    bool all_backends = false;
    std::string bind = "127.0.0.1";
    int port = 8080;
    bool allow_remote = false;
    std::string rag;
    int rag_limit = 4;
    /// Kept so an explicit `--rag ""` can be told from no flag at all.
    CLI::Option* rag_option = nullptr;
    std::string retriever;
    std::string rerank;
    bool tools = false;
    bool search = false;
    bool preload = false;
    bool ignore_timeout = false;
    int session_ttl = 60;
    bool verbose = false;
    bool print_admin_token = false;
    /// `auto` (TLS on a non-loopback bind), `on`, or `off` (59a).
    std::string tls = "auto";
    std::string tls_cert;
    std::string tls_key;
    bool devices_only = false;
    /// The folders a network machine session may run in (59b); empty, the
    /// folder serve started in.
    std::vector<std::string> workspaces;
    /// How many calls a cloud backend runs at once (59c).
    int cloud_parallel = 4;
    /// How many calls may wait on one lane before the next is turned away.
    int queue_limit = 16;
    /// How many network machine sessions may run at once.
    int max_sessions = 16;
};

/// `loading big beside small` -- what a server's memory check prices, as
/// its arithmetic says it (59c).
std::string load_subject(const models::SuiteFootprint& footprint) {
    std::string beside;
    for (const models::MemberFootprint& member : footprint.members) {
        if (member.local && member.backend != footprint.suite) {
            beside += (beside.empty() ? "" : ", ") + member.backend;
        }
    }
    return "loading " + footprint.suite + (beside.empty() ? "" : " beside " + beside);
}

/// The `--tls` words, in the order help lists them.
const std::vector<std::string>& tls_modes() {
    static const std::vector<std::string> modes{"auto", "on", "off"};
    return modes;
}

[[noreturn]] void fail_user(const std::string& message) {
    std::cerr << "apogee serve: " << message << "\n";
    throw CLI::RuntimeError(kUserError);
}

void note(const std::string& message) {
    std::cerr << "apogee serve: " << message << "\n";
}

std::string join(const std::vector<std::string>& items) {
    std::string out;
    for (const std::string& item : items) {
        out += out.empty() ? "" : ", ";
        out += item;
    }
    return out;
}

/// `tools: <n> (<sets>)`: the registry described, never narrowed -- each
/// native toolset by its word (`files under <root>` for `fs`), the website
/// tools by name, any other tool by name, and the MCP servers last.
std::string describe_tools(const agent::ToolRegistry& tools, const std::filesystem::path& fs_root) {
    std::set<std::string, std::less<>> toolsets;
    std::vector<std::string> web;
    std::vector<std::string> others;
    std::set<std::string, std::less<>> servers;
    for (const std::string& name : tools.names()) {
        const std::string toolset = tools::toolset_of(name);
        if (toolset == "mcp") {
            std::string server;
            std::string tool;
            servers.insert(mcp::split_namespaced(name, server, tool) ? server : name);
        } else if (toolset == "web") {
            web.push_back(name);
        } else if (toolset.empty()) {
            others.push_back(name);
        } else {
            toolsets.insert(toolset);
        }
    }

    std::vector<std::string> parts;
    for (const std::string_view toolset : tools::toolset_names()) {
        if (!toolsets.contains(toolset)) {
            continue;
        }
        parts.push_back(toolset == "fs" ? "files under " + fs_root.string() : std::string{toolset});
    }
    if (!web.empty()) {
        // An outbound tool is asked about by host, and nobody is there to
        // ask: it reaches only what `tools.allowed_hosts` lists.
        parts.push_back(join(web) + " to listed hosts");
    }
    parts.insert(parts.end(), others.begin(), others.end());
    std::string described = join(parts);
    if (!servers.empty()) {
        described += described.empty() ? "MCP: " : ", plus MCP: ";
        described += join(std::vector<std::string>{servers.begin(), servers.end()});
    }
    return "tools: " + std::to_string(tools.size()) + " (" + described + ")";
}

/// The gated tools the checker allows with nobody to ask: those that run on
/// a client's word alone.
std::vector<std::string> unasked_tools(const agent::ToolRegistry& tools,
                                       const agent::PermissionChecker& permission) {
    std::vector<std::string> out;
    if (!permission) {
        return out;
    }
    for (const std::string& name : gated_tools(tools)) {
        const agent::Tool* tool = tools.find(name);
        if (tool == nullptr || tool->outbound) {
            continue;  // decided per website, said beside the tool's name
        }
        const agent::GateRequest request{.tool = name, .target = {}, .edits = tool->edits};
        if (permission(request) == agent::Permission::Allow) {
            out.push_back(name);
        }
    }
    return out;
}

/// The address a local process reaches a server bound to `bind` at: an
/// any-address bind on loopback, an IPv6 literal in brackets.
std::string local_url_host(const std::string& bind) {
    if (bind == "0.0.0.0") {
        return "127.0.0.1";
    }
    if (bind == "::" || bind == "[::]") {
        return "[::1]";
    }
    if (bind.find(':') != std::string::npos && !bind.starts_with("[")) {
        return "[" + bind + "]";
    }
    return bind;
}

/// The effective values of serve's flags (62a) -- what the server runs
/// with, never the raw argv.
nlohmann::json effective_flags(const ServeFlags& flags, int port, const RagChoice& rag,
                               const std::vector<std::string>& served,
                               const std::string& default_backend) {
    return nlohmann::json{
        {"bind", flags.bind},
        {"port_requested", flags.port},
        {"port", port},
        {"allow_remote", flags.allow_remote},
        {"model", flags.model},
        {"all_backends", flags.all_backends},
        {"served", served},
        {"default", default_backend},
        {"tools", flags.tools},
        {"search", flags.search},
        {"rag", rag.active() ? rag.collection : std::string{}},
        {"rag_source", !rag.active()                     ? "off"
                       : rag.source == RagSource::Config ? "auto_rag"
                                                         : "flag"},
        {"rag_limit", flags.rag_limit},
        {"retriever", flags.retriever.empty() ? std::string{"auto"} : flags.retriever},
        {"rerank", flags.rerank},
        {"preload", flags.preload},
        {"ignore_timeout", flags.ignore_timeout},
        {"session_ttl", flags.session_ttl},
        {"verbose", flags.verbose},
        {"tls", flags.tls},
        {"devices_only", flags.devices_only},
        {"workspaces", flags.workspaces},
        {"cloud_parallel", flags.cloud_parallel},
        {"queue_limit", flags.queue_limit},
        {"max_sessions", flags.max_sessions}};
}

}  // namespace

std::string serve_summary(const ServeSummaryInput& input) {
    std::string summary = "serving " + join(input.served);
    if (!input.default_backend.empty()) {
        summary += " (default " + input.default_backend + ")";
    }
    if (input.tools != nullptr && !input.tools->empty()) {
        summary += " -- " + describe_tools(*input.tools, input.fs_root);
        const std::vector<std::string> unasked = unasked_tools(*input.tools, input.permission);
        summary += " -- runs unasked: " + (unasked.empty() ? std::string{"none"} : join(unasked));
    } else {
        summary += " -- tools: none";
    }
    if (input.rag.active()) {
        summary += " -- rag: " + input.rag.collection +
                   (input.rag.source == RagSource::Config ? " (auto_rag)" : "");
    } else {
        summary += " -- rag: off";
    }
    summary +=
        input.session_ttl_minutes > 0
            ? " -- sessions idle out after " + std::to_string(input.session_ttl_minutes) + " min"
            : " -- sessions never idle out";
    return summary;
}

std::string_view ServeCommand::name() const noexcept {
    return "serve";
}

std::string_view ServeCommand::summary() const noexcept {
    return "Serve the OpenAI-compatible HTTP API (server deployments only)";
}

void ServeCommand::bind(CLI::App& root, const RootContext& context) {
    auto flags = std::make_shared<ServeFlags>();

    CLI::App* cmd = root.add_subcommand(std::string{name()}, std::string{summary()});
    cmd->add_option("-m,--model", flags->model,
                    "Serve this backend instead of models.default (a request may name "
                    "only served backends)")
        ->type_name(kBackendValue);
    cmd->add_flag("--all-backends", flags->all_backends,
                  "Serve every configured API-billing and local backend");
    cmd->add_option("--bind", flags->bind,
                    "Host to listen on (default 127.0.0.1; a non-loopback host needs "
                    "--allow-remote)");
    cmd->add_option("--port", flags->port, "Port to listen on (default 8080; 0 picks a free one)");
    cmd->add_flag("--allow-remote", flags->allow_remote,
                  "Permit a non-loopback --bind, and on any bind answer whatever Host a reverse "
                  "proxy forwards (its access control owns the name): this is a server "
                  "deployment");
    flags->rag_option =
        cmd->add_option("--rag", flags->rag,
                        "Retrieve context from this collection on every request (see 'apogee "
                        "embed'); \"\" switches off the config's auto_rag")
            ->type_name(kCollectionValue);
    cmd->add_option("--rag-limit", flags->rag_limit, "How many chunks to inject (default 4)");
    cmd->add_option("--retriever", flags->retriever,
                    "How to search the collection: lexical, vector, hybrid, or auto "
                    "(?retriever= overrides per request)")
        ->type_name(words_value(agentloop::retriever_names()))
        ->check([](const std::string& value) {
            return agentloop::valid_retriever(value)
                       ? std::string{}
                       : agentloop::retriever_values_message("", value);
        });
    cmd->add_option("--rerank", flags->rerank,
                    "Backend that reorders retrieved chunks, on (the utility model), or off "
                    "(?rerank= overrides)")
        ->type_name(kBackendValue);
    cmd->add_flag("--tools", flags->tools,
                  "Let the model call tools server-side, the built-in set as chat has it: files "
                  "under tools.fs_root (the launch folder by default), notes, rag, graph, shell "
                  "and git where this build can start programs, fetch_url to "
                  "tools.allowed_hosts, web_search where tools.search names a SearXNG, the "
                  "session todo, and every enabled MCP server. A tool "
                  "that writes runs only where the config's permissions say allow. Any client "
                  "of the port can ask, and sees only the final answer; the startup line names "
                  "what runs unasked");
    cmd->add_flag("--search", flags->search,
                  "Enable the provider's own server-side web search, where it has one");
    cmd->add_flag("--preload", flags->preload,
                  "Load every served local model now rather than on the first request");
    cmd->add_flag("--ignore-timeout", flags->ignore_timeout,
                  "Keep local models resident: ignore idle_unload_seconds");
    cmd->add_option("--session-ttl", flags->session_ttl,
                    "Minutes a server-side session may sit idle before it is dropped from "
                    "memory (default 60; 0 keeps them)");
    cmd->add_flag("-v,--verbose", flags->verbose, "Log every request to stderr");
    cmd->add_flag("--print-admin-token", flags->print_admin_token,
                  "Print the /v1/admin bearer token (generating it if needed) and exit");
    cmd->add_option("--tls", flags->tls,
                    "TLS on the listener: auto (on a non-loopback bind, plain HTTP on "
                    "loopback), on, or off (plain HTTP for a proxy that terminates TLS in "
                    "front; the harness plane is then not mounted on a remote bind)")
        ->type_name(words_value(tls_modes()))
        ->check([](const std::string& value) {
            // A plain check: CLI::IsMember would append the set its type name
            // already declares, and help and completion would show it twice.
            return std::ranges::find(tls_modes(), value) != tls_modes().end()
                       ? std::string{}
                       : "takes auto, on or off, not '" + value + "'";
        });
    cmd->add_option("--tls-cert", flags->tls_cert,
                    "Present this certificate in place of the self-signed one (with "
                    "--tls-key; default serve.tls_cert)")
        ->type_name(kPathValue);
    cmd->add_option("--tls-key", flags->tls_key,
                    "That certificate's private key, readable by its owner alone (default "
                    "serve.tls_key)")
        ->type_name(kPathValue);
    cmd->add_flag("--devices-only", flags->devices_only,
                  "Put the inference plane behind the device gate too: a client sends a paired "
                  "device's token as its API key");

    cmd->add_option("--workspace", flags->workspaces,
                    "A folder a paired device's machine session may run in, and below it "
                    "(repeatable; default the folder serve starts in, the first being a "
                    "session's own when it names none)")
        ->type_name(kPathValue);

    cmd->add_option("--cloud-parallel", flags->cloud_parallel,
                    "How many calls one cloud backend runs at once (default 4); a local model "
                    "runs one at a time, its sessions taking turns")
        ->check(CLI::Range(1, 256));
    cmd->add_option("--queue-limit", flags->queue_limit,
                    "How many calls may wait on one backend before the next is turned away "
                    "busy (default 16)")
        ->check(CLI::Range(0, 4096));
    cmd->add_option("--max-sessions", flags->max_sessions,
                    "How many paired devices' machine sessions may run at once (default 16)")
        ->check(CLI::Range(1, 1024));

    cmd->footer(
        "'" + harness::printed_program() +
        " serve status' says whether this install serves, where, and what each running server "
        "is doing now; a running serve keeps a private record of itself beside the config "
        "(config/servers/), removed when it stops.");
    // What the running server is doing (62a): a verb of its own, so bare
    // `serve` serves exactly as it always has.
    add_serve_status(*cmd, context);

    cmd->callback([&context, flags, cmd]() {
        if (!cmd->get_subcommands().empty()) {
            return;  // `serve status` answered
        }
        harness::Config config;
        std::filesystem::path config_path;
        try {
            config_path = harness::resolve_config_path(context.config_path);
            config = harness::load_config(config_path);
        } catch (const harness::ConfigError& e) {
            fail_user(e.what());
        }

        // The control plane's token lives beside the config and follows it.
        std::string admin_token;
        try {
            admin_token = httpserver::load_or_create_admin_token(config_path);
        } catch (const std::runtime_error& e) {
            fail_user(e.what());
        }
        if (flags->print_admin_token) {
            std::cout << admin_token << "\n";
            return;
        }

        if (flags->ignore_timeout) {
            // An in-memory override for this process only -- no file is
            // touched. Serve is the one surface allowed to hold a resident
            // model, and a deployment that says so should not lose it to a
            // quiet hour.
            for (auto& [name, entry] : config.backends) {
                entry.idle_unload_seconds.reset();
            }
        }

        if (!flags->model.empty() && !names_a_configured_backend(config, flags->model)) {
            fail_user("no backend named '" + flags->model +
                      "' (configured: " + join(config.backend_names()) + ")");
        }
        if (!agentloop::valid_rerank(flags->rerank, config)) {
            fail_user("--rerank: no backend named '" + flags->rerank + "'");
        }
        // Retrieval is fixed for the server's lifetime: the flag, else the
        // config's auto_rag -- the one shared decision every surface makes.
        // A collection is named, never pathed (CLI-M45): every request would
        // read it, so a path refuses the start, before anything is built.
        const RagChoice rag_choice =
            choose_rag_collection(flags->rag_option->count() > 0, flags->rag, config.auto_rag);
        if (const std::string refused = rag_choice_refusal(rag_choice); !refused.empty()) {
            fail_user(refused);
        }

        // A suite member naming nothing is refused at startup, never routed
        // around per request (27d).
        if (const std::string refused = validate_active_suite(config); !refused.empty()) {
            fail_user(refused);
        }
        harness::Harness harness{config};
        backends::BuildOptions build_options;
        build_options.web_search = flags->search;
        build_options.config_path = config_path;
        const backends::BuildResult built = backends::build_providers(harness, build_options);

        // Which backends this server answers for. The default alone unless
        // told otherwise -- adding an entry to the config must not silently
        // expose it -- and never a vendor-CLI backend, by type.
        const std::string default_key = flags->model.empty()
                                            ? harness::resolve_chat_backend(config, {})
                                            : configured_backend_key(config, flags->model);
        httpserver::HandlerOptions options;
        options.default_backend = default_key;
        std::vector<std::string> skipped_cli;
        for (const backends::BackendStatus& status : built.statuses) {
            const harness::BackendConfig* entry = config.find_backend(status.name);
            const bool wanted = flags->all_backends || status.name == default_key;
            if (!wanted) {
                continue;
            }
            if (entry != nullptr && httpserver::is_vendor_cli(entry->type)) {
                skipped_cli.push_back(status.name);
                continue;
            }
            if (!status.constructed) {
                options.unavailable[status.name] = status.reason;
                continue;
            }
            options.served.push_back(status.name);
        }
        for (const std::string& name : skipped_cli) {
            note("skipping " + name +
                 ": a vendor-CLI backend runs on a personal subscription and is not served "
                 "over HTTP");
        }
        for (const auto& [name, reason] : options.unavailable) {
            note("skipping " + name + ": " + reason);
        }
        // The suite every request resolves under, said once (27d): the
        // config's default -- never a request's, so nothing one client asks
        // for can move another's roles.
        if (harness::active_suite(config) != nullptr) {
            note("resolving roles under suite " + config.models.default_suite);
        }
        if (options.served.empty()) {
            std::string message = "no servable backend";
            if (default_key.empty()) {
                message += " -- set models.default, or pass -m";
            } else if (!skipped_cli.empty() && options.unavailable.empty()) {
                message += " -- '" + default_key +
                           "' is a vendor-CLI backend; serve dispatches to API-billing and "
                           "local backends only (pass -m, or --all-backends)";
            } else if (!built.skipped_summary().empty()) {
                message += " -- " + built.skipped_summary();
            }
            fail_user(message);
        }

        options.rag_collection = rag_choice.collection;
        options.rag_source = rag_choice.source;
        options.rag_limit = flags->rag_limit;
        options.retriever = flags->retriever == "auto" ? std::string{} : flags->retriever;
        options.rerank = flags->rerank;
        options.session_ttl = std::chrono::minutes{flags->session_ttl};

        agent::ToolRegistry registry;
        const auto mcp_registry = std::make_shared<mcp::Registry>();
        if (flags->tools) {
            // A daemon's stderr is its log: a server's stderr goes there too,
            // so one that misbehaves hours in stays diagnosable.
            registry = make_built_in_tools(BuiltInToolOptions{
                .config = &config,
                .harness = &harness,
                .mcp = mcp_registry,
                .mcp_status = [](std::string_view line) { std::cerr << line << "\n"; },
                .mcp_server_log =
                    [](std::string_view bytes) { std::cerr << bytes << std::flush; }});
            // The session todo (41d): each request's board is its own
            // conversation's, set where the request runs.
            tools::register_todo_tool(registry);
            // Nobody is attached to a served request: the config's levels
            // decide, and ask is deny.
            options.permission = make_permission_checker(config, nullptr);
            // Past a dozen and a half tools, each request offers the ones its
            // question needs (26g), ranked once for the server's life.
            if (registry.size() > agentloop::kToolSelectionThreshold) {
                std::string ranked_by;
                options.tool_ranker = make_tool_ranker(
                    harness, config, registry, tool_vector_cache_path(config_path), ranked_by);
                std::cerr << "[tools] " << registry.size()
                          << " registered: each request offers the ones its question needs, "
                             "ranked by "
                          << ranked_by << "\n";
            }
            // A served backend the config's suite pins a toolset on is offered
            // that toolset (27d) -- decided once, as the suite is.
            for (const std::string& name : options.served) {
                if (!harness::suite_pins(config, name).toolset.has_value()) {
                    continue;
                }
                auto pinned = std::make_shared<const agent::ToolRegistry>(
                    pin_toolset(registry, config, name));
                std::shared_ptr<const agentloop::ToolRanker> ranker;
                if (pinned->size() > agentloop::kToolSelectionThreshold) {
                    std::string ranked_by;
                    ranker = make_tool_ranker(harness, config, *pinned,
                                              tool_vector_cache_path(config_path), ranked_by);
                }
                options.pinned_tools[name] = httpserver::HandlerOptions::PinnedTools{
                    .registry = std::move(pinned), .ranker = std::move(ranker)};
            }
        }

        // Many sessions at once (59c): a lane per loaded model, a bounded,
        // fair line, cloud backends side by side, and the memory check
        // before another local model loads. Composed here alone: no
        // standalone surface has anything to schedule.
        harness::Lanes lanes{
            harness::LanesOptions{.queue_limit = static_cast<std::size_t>(flags->queue_limit),
                                  .cloud_width = static_cast<std::size_t>(flags->cloud_parallel)}};
        const harness::Admission admission{harness::AdmissionOptions{
            .price =
                [&config](const std::vector<std::string>& resident, std::string_view candidate) {
                    return models::served_footprint(config, resident, candidate,
                                                    commands::machine_budget());
                },
            .describe =
                [](const models::SuiteFootprint& footprint) {
                    return admission_line(footprint, false, load_subject(footprint));
                },
            .on_log =
                [](std::string_view line) {
                    logger::log(logger::Level::Info, "serve", std::string{line});
                }}};
        harness.set_lanes(&lanes);
        harness.set_admission(&admission, flags->ignore_timeout);

        httpserver::Handler handler{harness, options, flags->tools ? &registry : nullptr};

        // The control plane, on the same listener, behind the bearer. Its
        // startup snapshot is the config the providers were built from, which
        // is what `restart_required` compares the file against.
        httpserver::JobRegistry jobs{events::default_bus()};
        // Who this server is (62a): its instance id tells it from any other
        // process on a reused pid, and its counters are the listener's.
        const std::string instance = runtime::new_instance_id();
        const auto started = std::chrono::system_clock::now();
        httpserver::ServeCounters counters;
        httpserver::AdminOptions admin_options;
        admin_options.server = httpserver::ServerFacts{.instance = instance,
                                                       .started = started,
                                                       .version = std::string{version::semantic()},
                                                       .counters = &counters};
        admin_options.config_path = config_path;
        admin_options.startup = config;
        // A suite's consultable members are held to local, unmetered
        // backends over HTTP as on the command line (27f).
        admin_options.metered = provider_metered_probe(config_path);
        // The device registry and the TLS identity (59a): read here, by
        // serve, and never by a standalone command.
        secrets::DeviceRegistry devices{secrets::devices_path(config_path)};
        admin_options.devices = &devices;
        // An app's scope is approved against the network door's families and
        // the recipe book, as `apps scope` approves it (59f).
        admin_options.is_command = [](std::string_view words) { return is_command_family(words); };
        admin_options.recipe_exists = [](std::string_view name) {
            return tasks::recipe_book(harness::recipes_dir()).find(name) != nullptr;
        };
        httpserver::AdminHandler admin{std::move(admin_options), jobs, events::default_bus()};
        httpserver::Mux mux{handler, admin, admin_token};

        // A refused bind writes nothing: asked before an identity is made.
        if (const std::string refusal = httpserver::bind_refusal(httpserver::BindOptions{
                .host = flags->bind, .port = flags->port, .allow_remote = flags->allow_remote});
            !refusal.empty()) {
            fail_user(refusal);
        }
        const bool loopback = httpserver::is_loopback_host(flags->bind);
        const bool use_tls = flags->tls == "on" || (flags->tls == "auto" && !loopback);
        std::optional<SuppliedTls> supplied;
        try {
            supplied = supplied_tls(config, flags->tls_cert, flags->tls_key);
        } catch (const std::invalid_argument& e) {
            fail_user(e.what());
        }
        if (supplied.has_value() && flags->tls == "off") {
            fail_user(
                "--tls off serves plain HTTP, so it presents no certificate -- drop "
                "--tls off, or the certificate");
        }
        std::optional<tls::Identity> identity;
        try {
            // TLS makes the self-signed identity when there is none; plain
            // HTTP reads one already there, for the pin a pairing binds to.
            identity = server_identity(config_path, supplied, /*create=*/use_tls);
        } catch (const tls::TlsError& e) {
            if (use_tls) {
                fail_user(e.what());
            }
            note("the TLS identity cannot be read, so no device can pair with this server: " +
                 std::string{e.what()});
        }
        // The harness plane rides TLS, or loopback: a device credential
        // never crosses plain HTTP off the machine.
        const bool harness_mounted = use_tls || loopback;
        const httpserver::DeviceGate gate{devices,
                                          identity.has_value() ? identity->pin : std::string{}};
        if (harness_mounted) {
            mux.mount_harness(gate);
        }
        // The machine mode over the network (59b): each session a child of
        // this binary's own chat or execute, under this root, in a folder a
        // --workspace names.
        std::vector<std::filesystem::path> workspaces;
        for (const std::string& folder : flags->workspaces) {
            std::error_code code;
            const std::filesystem::path real = std::filesystem::canonical(folder, code);
            if (code || !std::filesystem::is_directory(real)) {
                fail_user("--workspace " + folder + " is not a folder on this machine");
            }
            workspaces.push_back(real);
        }
        if (workspaces.empty()) {
            workspaces.push_back(std::filesystem::current_path());
        }
        const bool machine_served = harness_mounted && platform::supports_child_processes();
        // An app's own tools for the tasks it started (60c): its connection
        // declares to this hub beside its session, and a served task of that
        // app follows it. Before the sessions and the tasks, so it outlives
        // both.
        devicetools::AppToolHub app_tools;
        httpserver::MachineSessionsOptions machine_options;
        machine_options.child = self_command(context, platform::executable_path(), {});
        machine_options.workspaces = workspaces;
        machine_options.max_sessions = static_cast<std::size_t>(flags->max_sessions);
        // Each session's child answers through this server's providers and
        // lanes over a pipe pair of its own (59c): one copy of each model,
        // no key in the child. Every backend that started is served to it,
        // vendor CLIs aside, as the server itself would call them.
        std::vector<std::string> channel_backends;
        for (const backends::BackendStatus& status : built.statuses) {
            const harness::BackendConfig* entry = config.find_backend(status.name);
            if (status.constructed &&
                (entry == nullptr || !httpserver::is_vendor_cli(entry->type))) {
                channel_backends.push_back(status.name);
            }
        }
        for (const harness::BackendType type :
             {harness::BackendType::Anthropic, harness::BackendType::OpenAI,
              harness::BackendType::Google}) {
            for (const std::string_view variable : secrets::conventional_variables(type)) {
                machine_options.channel_unset.emplace_back(variable);
            }
        }
        machine_options.channel = [&harness, channel_backends](platform::ChildProcess& child,
                                                               const std::string& caller) {
            return std::make_shared<httpserver::ModelChannelHost>(
                harness,
                backends::channel::Pipe{
                    .write =
                        [&child](std::string_view bytes) { return child.write_channel(bytes); },
                    .read =
                        [&child](std::string& out, std::chrono::milliseconds timeout) {
                            return child.read_channel(out, timeout);
                        }},
                caller, channel_backends);
        };
        if (flags->verbose) {
            machine_options.on_log = [](std::string_view line) {
                std::cerr << "apogee serve: " << line << "\n";
            };
        }
        // A task's log followed from a cursor over the network (59e): the
        // local verb's own core, each line as `task attach` prints it.
        // Who started a task (59f), from its ledger: an app follows its own.
        machine_options.task_starter = [](const std::string& task_id) {
            std::string error;
            const std::optional<tasks::Task> task =
                tasks::load_task(harness::tasks_dir(), task_id, error);
            return task.has_value() ? task->policy.started_by : std::string{};
        };
        // The backends a suite's members name (59f), so an app's suite is
        // held to its scope.
        machine_options.suite_backends = [&config](const std::string& suite) {
            std::vector<std::string> backends;
            if (const auto found = config.suites.find(suite); found != config.suites.end()) {
                for (const auto& [role, member] : found->second.members) {
                    backends.push_back(member.backend);
                }
            }
            return backends;
        };
        machine_options.task_attach = [](const std::string& task_id, std::int64_t after,
                                         const std::function<bool(std::string_view)>& emit,
                                         const std::function<bool()>& stop) {
            return attach_task_stream(task_id, after, emit, stop);
        };
        machine_options.app_tools_declare =
            [&app_tools](const std::string& app, const void* connection,
                         std::function<bool(std::string_view)> send, const nlohmann::json& line) {
                app_tools.declare(app, connection, std::move(send), line);
            };
        machine_options.app_tools_deliver = [&app_tools](const std::string& app,
                                                         const nlohmann::json& line) {
            return app_tools.deliver(app, line);
        };
        machine_options.app_tools_drop = [&app_tools](const void* connection) {
            app_tools.drop(connection);
        };
        httpserver::MachineSessions machine{std::move(machine_options)};
        if (machine_served) {
            mux.mount_machine(machine);
        }

        // The command door (59d): a paired device's command run as a child of
        // this binary under this root, in the folder serve started in or one
        // a --workspace names, classified by the network door's one table.
        httpserver::CommandDoorOptions door_options;
        door_options.child = self_command(context, platform::executable_path(), {});
        door_options.classify = [](const std::vector<std::string>& argv) {
            return remote_door(argv);
        };
        door_options.commands = remote_commands_json();
        door_options.workspaces = workspaces;
        door_options.registry = &jobs;
        door_options.restart_required = [config_path, &config]() {
            try {
                return httpserver::config_drifted(config, harness::load_config(config_path));
            } catch (const std::exception&) {
                return false;
            }
        };
        if (flags->verbose) {
            door_options.on_log = [](std::string_view line) {
                std::cerr << "apogee serve: " << line << "\n";
            };
        }
        // The served task (59e): `task run` and `task resume` from a paired
        // device run here, in this process, through the verb's own open
        // function -- on this server's config, Harness and providers, its
        // model calls one more caller on the lanes -- and outlive the
        // device's connection: the server is the driver, the log the stream.
        const ServedTaskServer task_server{.config = &config,
                                           .config_path = config_path,
                                           .harness = &harness,
                                           .built = &built,
                                           .app_tools = &app_tools};
        httpserver::ServedTasksOptions task_options;
        task_options.run = [&context, &task_server](const httpserver::ServedTaskRequest& asked,
                                                    const httpserver::ServedTaskHooks& hooks) {
            return run_served_task(context, machine_budget, task_server, asked, hooks);
        };
        if (flags->verbose) {
            task_options.on_log = [](const std::string& line) {
                std::cerr << "apogee serve: " << line << "\n";
            };
        }
        httpserver::ServedTasks served_tasks{std::move(task_options)};
        door_options.task = [&served_tasks](const httpserver::ServedTaskRequest& asked) {
            return served_tasks.start(asked);
        };
        httpserver::CommandDoor door{std::move(door_options)};
        if (machine_served) {
            mux.mount_door(door);
        }
        // What may I use (59g): the caller's capability document, from this
        // server's own config, Harness, served set and offered tools -- an
        // app's narrowed to its scope at each request -- and the door's
        // families where a door is served.
        std::error_code serve_folder_code;
        const httpserver::CapabilityRoute capabilities{httpserver::CapabilityRouteOptions{
            .config = &config,
            .harness = &harness,
            .served = options.served,
            .default_backend = options.default_backend,
            .tools = flags->tools ? &registry : nullptr,
            .door = machine_served ? &door : nullptr,
            .version = std::string{version::semantic()},
            .folders = httpserver::tool_folders(config,
                                                std::filesystem::current_path(serve_folder_code))}};
        if (harness_mounted) {
            mux.mount_capabilities(capabilities);
        }

        if (flags->devices_only) {
            if (!harness_mounted) {
                fail_user(
                    "--devices-only needs the device gate, and --tls off on a "
                    "non-loopback bind does not mount it -- drop --tls off");
            }
            mux.set_devices_only(true);
        }

        if (flags->preload) {
            for (const std::string& name : options.served) {
                try {
                    const bool loaded =
                        harness.preload_model(name, [&](const harness::StatusEvent& event) {
                            if (event.type == harness::StatusEvent::Type::ModelReady) {
                                note("preloaded " + name);
                            }
                        });
                    if (!loaded && flags->verbose) {
                        note(name + " has nothing to preload");
                    }
                } catch (const harness::HarnessError& e) {
                    note("preload failed for " + name + ": " + e.what());
                }
            }
        }

        httpserver::ServeOptions serve_options;
        serve_options.bind.host = flags->bind;
        serve_options.bind.port = flags->port;
        serve_options.bind.allow_remote = flags->allow_remote;
        serve_options.session_ttl = std::chrono::minutes{flags->session_ttl};
        if (const std::string refusal = httpserver::bind_refusal(serve_options.bind);
            !refusal.empty()) {
            fail_user(refusal);
        }
        if (use_tls) {
            serve_options.tls =
                httpserver::TlsMaterial{.certificate_pem = identity->certificate_pem,
                                        .private_key_pem = identity->private_key_pem};
        }
        const std::string pin = identity.has_value() ? identity->pin : std::string{};
        serve_options.counters = &counters;
        // The runtime record (62a): written once the port is bound, so it
        // holds the real one, and removed on every return from run_server --
        // a normal one or a throw. A refused or failed bind throws before
        // this runs and leaves none.
        std::optional<runtime::ScopedServeRecord> record_held;
        const auto write_runtime_record = [&](std::string_view scheme, int port) {
            runtime::ServeRecord record;
            record.pid = platform::current_process_id();
            record.instance = instance;
            record.version = std::string{version::semantic()};
            record.channel = std::string{harness::channel_name(harness::baked_channel())};
            record.started = platform::utc_time(started, "%Y-%m-%dT%H:%M:%SZ");
            record.address.scheme = std::string{scheme};
            record.address.host = flags->bind;
            record.address.port = port;
            record.address.url = std::string{scheme} + "://" + local_url_host(flags->bind) + ":" +
                                 std::to_string(port);
            record.address.loopback = loopback;
            record.address.pin = scheme == "https" ? pin : std::string{};
            record.admin.url = record.address.url + "/v1/admin";
            record.admin.token_file = httpserver::admin_token_path(config_path).string();
            record.config = config_path.string();
            record.flags = effective_flags(*flags, port, rag_choice, options.served, default_key);
            record.served = options.served;
            record.default_backend = default_key;
            try {
                // The dead go first: a record a killed server left is stale.
                (void)runtime::sweep_stale(config_path, runtime::running_processes());
                record_held.emplace(runtime::write_record(config_path, record));
                if (flags->verbose) {
                    note("runtime record: " + record_held->path().string());
                }
            } catch (const std::exception& e) {
                note(std::string{e.what()} + " -- serve status will not find this server");
            }
        };
        serve_options.on_listening = [pin, harness_mounted, flags, &write_runtime_record](
                                         std::string_view scheme, const std::string& host,
                                         int port) {
            write_runtime_record(scheme, port);
            std::cerr << "apogee serve: listening on " << scheme << "://" << host << ":" << port
                      << "\n";
            if (!harness_mounted) {
                return;
            }
            if (!pin.empty()) {
                note("TLS pin " + pin + " -- a device pins it when it pairs");
            }
            harness::SuggestedCommand pair{.verbs = {"devices", "pair"}};
            if (port != 8080) {
                pair.parts.push_back(harness::option("--port", std::to_string(port)));
            }
            if (!flags->tls_cert.empty()) {
                pair.parts.push_back(harness::option("--tls-cert", flags->tls_cert));
                pair.parts.push_back(harness::option("--tls-key", flags->tls_key));
            }
            note("pair a device: " + harness::render(pair));
        };
        if (flags->verbose) {
            serve_options.on_log = [](std::string_view line) {
                std::cerr << "apogee serve: " << line << "\n";
            };
        }

        // What the operator is told is what a client can make happen (57n):
        // the registry as built, and the checker it is gated by.
        const std::string summary = serve_summary(ServeSummaryInput{
            .served = options.served,
            .default_backend = default_key,
            .tools = flags->tools ? &registry : nullptr,
            .permission = options.permission,
            .fs_root = tools::effective_fs_root(harness::expand_env(config.tools.fs_root)).path,
            .rag = rag_choice,
            .session_ttl_minutes = flags->session_ttl});
        note(summary);
        note(
            "lanes: a local model runs one call at a time, its sessions taking turns; a cloud "
            "backend " +
            std::to_string(flags->cloud_parallel) + " at once (--cloud-parallel); at most " +
            std::to_string(flags->queue_limit) +
            " waiting on each (--queue-limit), the next turned away busy");
        note("/v1/admin enabled -- bearer token required; '" + harness::printed_program() +
             " serve --print-admin-token' prints it");
        if (identity.has_value() && identity->generated) {
            note(devices.list().empty()
                     ? "made this server's TLS identity in " + tls::tls_dir(config_path).string()
                     : "made a new TLS identity in " + tls::tls_dir(config_path).string() +
                           " -- the old one is gone, so every paired device pairs again");
        }
        if (harness_mounted) {
            note(std::string{"/v1/harness enabled -- paired devices only"} +
                 (flags->devices_only ? ", and the inference plane too (--devices-only)" : ""));
            if (machine_served) {
                std::string listed;
                for (const std::filesystem::path& folder : workspaces) {
                    listed += (listed.empty() ? "" : ", ") + folder.string();
                }
                note("machine sessions over /v1/harness/machine, at most " +
                     std::to_string(flags->max_sessions) +
                     " at once, each on this server's models -- in " + listed);
                note(
                    "the command door at /v1/harness/run and /v1/harness/jobs -- a paired "
                    "device runs this server's commands, each classified "
                    "(GET /v1/harness/commands)");
            } else {
                note(
                    "machine sessions and the command door are not served: this platform "
                    "cannot start a session's or a command's child yet");
            }
        } else {
            note(
                "--tls off on a non-loopback bind: plain HTTP, so the harness plane is not "
                "mounted -- a device token never crosses plain HTTP off this machine");
        }
        if (!loopback && !flags->devices_only) {
            note(
                "bound to a non-loopback host: the inference plane is unauthenticated, so "
                "put it behind your own access control (or --devices-only)");
        }
        // The paired apps (59f): counted, and on an open plane their scopes
        // said to bind only the requests that present their tokens.
        std::size_t apps = 0;
        for (const secrets::DeviceView& row : devices.list()) {
            if (row.is_app()) {
                ++apps;
            }
        }
        if (apps > 0 && harness_mounted) {
            const std::string counted =
                std::to_string(apps) + " paired app" + (apps == 1 ? "" : "s");
            note(flags->devices_only
                     ? counted + ", each held to its scope on every plane"
                     : counted +
                           ": a scope binds only the requests that present the app's token -- "
                           "--devices-only makes the inference plane admit paired devices "
                           "and apps alone");
        }
        logger::log(logger::Level::Info, "serve", summary);

        try {
            httpserver::run_server(mux, handler, serve_options);
        } catch (const std::runtime_error& e) {
            served_tasks.stop_all();
            door.stop_all();
            machine.end_all();
            logger::log(logger::Level::Error, "serve", e.what());
            fail_user(e.what());
        }
        // Every network session ends as a closed stdin ends it: a waiting
        // question's turn rolled back, the saved chat resumable.
        // A running task is cancelled through the loop's own cancellation,
        // as SIGTERM cancels one at a terminal: the ledger says so, and any
        // device resumes it once the server is back (59e).
        served_tasks.stop_all();
        door.stop_all();
        machine.end_all();
        logger::log(logger::Level::Info, "serve", "stopped");
        note("stopped");
    });
}

}  // namespace apogee::commands
