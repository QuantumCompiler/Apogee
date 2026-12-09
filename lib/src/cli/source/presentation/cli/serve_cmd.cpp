#include "cli/serve_cmd.h"

#include <CLI/CLI.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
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
#include "audit/audit.h"
#include "backends/factory.h"
#include "backends/model_channel_protocol.h"
#include "cli/apps_cmd.h"
#include "cli/devices_cmd.h"
#include "cli/helpers.h"
#include "cli/permissions.h"
#include "cli/remote_parity.h"
#include "cli/serve_activity.h"
#include "cli/serve_build.h"
#include "cli/serve_reload.h"
#include "cli/serve_service_cmd.h"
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
#include "httpserver/activity.h"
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
#include "httpserver/served.h"
#include "httpserver/served_tasks.h"
#include "logger/operational.h"
#include "mcp/registry.h"
#include "mcp/types.h"
#include "modelstore/footprint.h"
#include "operations/serve_service.h"
#include "operations/serve_settings.h"
#include "operations/suites.h"
#include "platform/child_process.h"
#include "platform/platform.h"
#include "runtime/serve_record.h"
#include "scope/meter.h"
#include "secrets/devices.h"
#include "secrets/grants.h"
#include "secrets/people.h"
#include "secrets/resolve.h"
#include "tasks/ledger.h"
#include "tasks/recipe.h"
#include "tls/identity.h"
#include "tools/todo.h"
#include "tools/toolsets.h"
#include "usage/ledger.h"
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
    /// The OpenAI-compatible door (62c): the inference plane's routes.
    bool openai_door = true;
    /// Each transport option, kept so a given flag can be told from its
    /// default (62c): a given one wins over the config's `serve.<key>`.
    CLI::Option* bind_option = nullptr;
    CLI::Option* port_option = nullptr;
    CLI::Option* allow_remote_option = nullptr;
    CLI::Option* tls_option = nullptr;
    CLI::Option* tls_cert_option = nullptr;
    CLI::Option* tls_key_option = nullptr;
    CLI::Option* devices_only_option = nullptr;
    CLI::Option* openai_door_option = nullptr;
    CLI::Option* tools_option = nullptr;
    CLI::Option* session_ttl_option = nullptr;
    /// Where each setting came from, once resolved: the record carries it.
    nlohmann::json sources = nlohmann::json::object();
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
        {"openai_door", flags.openai_door},
        {"sources", flags.sources},
        {"workspaces", flags.workspaces},
        {"cloud_parallel", flags.cloud_parallel},
        {"queue_limit", flags.queue_limit},
        {"max_sessions", flags.max_sessions}};
}

/// The startup line for a set as `serve` built it.
std::string summary_of(const ServedBuild& served, int session_ttl) {
    return serve_summary(ServeSummaryInput{
        .served = served.options.served,
        .default_backend = served.options.default_backend,
        .tools = served.registry.get(),
        .permission = served.options.permission,
        .fs_root = tools::effective_fs_root(harness::expand_env(served.config.tools.fs_root)).path,
        .rag = served.rag,
        .session_ttl_minutes = session_ttl});
}

/// What a build skipped, the suite it resolves under, and how the tools are
/// ranked -- said at startup and after each reload that applied.
void say_build_notes(const ServedBuild& served, bool verbose) {
    for (const std::string& name : served.skipped_cli) {
        note("skipping " + name +
             ": a vendor-CLI backend runs on a personal subscription and is not served over "
             "HTTP");
    }
    for (const auto& [name, reason] : served.options.unavailable) {
        note("skipping " + name + ": " + reason);
    }
    // The suite every request resolves under, said once (27d): the
    // config's default -- never a request's, so nothing one client asks
    // for can move another's roles.
    if (harness::active_suite(served.config) != nullptr) {
        note("resolving roles under suite " + served.config.models.default_suite);
    }
    if (!served.ranked_by.empty() && served.registry != nullptr) {
        std::cerr << "[tools] " << served.registry->size()
                  << " registered: each request offers the ones its question needs, ranked by "
                  << served.ranked_by << "\n";
    }
    (void)verbose;
}

/// Loads each served local model not in `already` now.
void preload(const ServedBuild& served, const std::vector<std::string>& already, bool verbose) {
    for (const std::string& name : served.options.served) {
        if (std::ranges::find(already, name) != already.end()) {
            continue;
        }
        try {
            const bool loaded =
                served.harness->preload_model(name, [&](const harness::StatusEvent& event) {
                    if (event.type == harness::StatusEvent::Type::ModelReady) {
                        note("preloaded " + name);
                    }
                });
            if (!loaded && verbose) {
                note(name + " has nothing to preload");
            }
        } catch (const harness::HarnessError& e) {
            note("preload failed for " + name + ": " + e.what());
        }
    }
}

/// The transport flags given on this command line (62c), each unset when
/// absent so the config's key applies.
operations::ServeOverrides overrides_of(const ServeFlags& flags) {
    operations::ServeOverrides out;
    const auto given = [](const CLI::Option* option) {
        return option != nullptr && option->count() > 0;
    };
    if (given(flags.bind_option)) {
        out.bind = flags.bind;
    }
    if (given(flags.port_option)) {
        out.port = flags.port;
    }
    if (given(flags.allow_remote_option)) {
        out.allow_remote = flags.allow_remote;
    }
    if (given(flags.tls_option)) {
        out.tls = flags.tls;
    }
    if (given(flags.tls_cert_option)) {
        out.tls_cert = flags.tls_cert;
    }
    if (given(flags.tls_key_option)) {
        out.tls_key = flags.tls_key;
    }
    if (given(flags.devices_only_option)) {
        out.devices_only = flags.devices_only;
    }
    if (given(flags.openai_door_option)) {
        out.openai_door = flags.openai_door;
    }
    if (given(flags.tools_option)) {
        out.tools = flags.tools;
    }
    if (given(flags.session_ttl_option)) {
        out.session_ttl = flags.session_ttl;
    }
    return out;
}

/// The run's flags take the resolved values: everything after reads them.
/// The certificate paths stay the flags' own -- `supplied_tls` reads the
/// config's itself.
void apply_settings(ServeFlags& flags, const operations::ServeSettings& settings) {
    flags.bind = settings.bind.value;
    flags.port = settings.port.value;
    flags.allow_remote = settings.allow_remote.value;
    flags.tls = settings.tls.value;
    flags.devices_only = settings.devices_only.value;
    flags.openai_door = settings.openai_door.value;
    flags.tools = settings.tools.value;
    flags.session_ttl = settings.session_ttl.value;
    flags.sources = operations::serve_sources_json(settings);
}

/// The `serve.*` keys a flag holds for this run, by the flag as given
/// (62c): a reload reports a change to one as held, not owed.
std::map<std::string, std::string> held_serve_flags(const ServeFlags& flags) {
    std::map<std::string, std::string> out;
    const auto hold = [&](const CLI::Option* option, const std::string& key, std::string flag) {
        if (option != nullptr && option->count() > 0) {
            out.emplace(key, std::move(flag));
        }
    };
    const auto word = [](bool on, const std::string& name) {
        return on ? "--" + name : "--no-" + name;
    };
    hold(flags.bind_option, "serve.bind", "--bind");
    hold(flags.port_option, "serve.port", "--port");
    hold(flags.allow_remote_option, "serve.allow_remote", word(flags.allow_remote, "allow-remote"));
    hold(flags.tls_option, "serve.tls", "--tls");
    hold(flags.devices_only_option, "serve.devices_only", word(flags.devices_only, "devices-only"));
    hold(flags.openai_door_option, "serve.openai_door", word(flags.openai_door, "openai-door"));
    hold(flags.tools_option, "serve.tools", word(flags.tools, "tools"));
    hold(flags.session_ttl_option, "serve.session_ttl", "--session-ttl");
    return out;
}

/// The record's served fields from the set serving now (62b).
void fill_served(runtime::ServeRecord& record, const httpserver::SnapshotHolder& holder, int port) {
    const std::shared_ptr<const httpserver::ServedSnapshot> served = holder.current();
    record.flags = served->flags.is_object() ? served->flags : nlohmann::json::object();
    record.flags["port"] = port;
    record.served = served->options.served;
    record.default_backend = served->options.default_backend;
    record.snapshot = served->id;
    if (const std::optional<httpserver::ReloadReport> last = holder.last()) {
        nlohmann::json names = httpserver::field_names(*last);
        names["at"] = last->at;
        // The record keeps a refusal's why (the bus and the log say only
        // that it was refused).
        names["refused"] =
            last->refused.has_value() ? nlohmann::json{{"why", *last->refused}} : nlohmann::json();
        record.last_reload = std::move(names);
    }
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

std::string remote_admin_note(const std::vector<secrets::DeviceView>& devices) {
    std::vector<std::string> marked;
    for (const secrets::DeviceView& device : devices) {
        if (device.admin && !device.is_app()) {
            marked.push_back(device.name);
        }
    }
    std::string out = "/v1/admin answers this machine only; remote administering: ";
    if (marked.empty()) {
        return out + "off -- '" +
               harness::render(
                   harness::SuggestedCommand{.verbs = {"devices", "admin", "NAME", "on"}}) +
               "' on this Mac allows a paired device, through the command door";
    }
    return out + "from the device" + (marked.size() == 1 ? " " : "s ") + join(marked) +
           ", through the command door";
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
    flags->bind_option = cmd->add_option(
        "--bind", flags->bind,
        "Host to listen on (default serve.bind, else 127.0.0.1; a non-loopback host needs "
        "--allow-remote)");
    flags->port_option =
        cmd->add_option("--port", flags->port,
                        "Port to listen on (default serve.port, else 8080; 0 picks a free one)");
    flags->allow_remote_option =
        cmd->add_flag("--allow-remote,!--no-allow-remote", flags->allow_remote,
                      "Permit a non-loopback --bind, and on any bind answer whatever Host a "
                      "reverse proxy forwards (its access control owns the name): this is a "
                      "server deployment (default serve.allow_remote)");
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
    flags->tools_option = cmd->add_flag(
        "--tools,!--no-tools", flags->tools,
        "Let the model call tools server-side, the built-in set as chat has it: files "
        "under tools.fs_root (the launch folder by default), notes, rag, graph, shell "
        "and git where this build can start programs, fetch_url to "
        "tools.allowed_hosts, web_search where tools.search names a SearXNG, the "
        "session todo, and every enabled MCP server. A tool "
        "that writes runs only where the config's permissions say allow. Any client "
        "of the port can ask, and sees only the final answer; the startup line names "
        "what runs unasked (default serve.tools; --no-tools turns it off for a run)");
    cmd->add_flag("--search", flags->search,
                  "Enable the provider's own server-side web search, where it has one");
    cmd->add_flag("--preload", flags->preload,
                  "Load every served local model now rather than on the first request");
    cmd->add_flag("--ignore-timeout", flags->ignore_timeout,
                  "Keep local models resident: ignore idle_unload_seconds");
    flags->session_ttl_option =
        cmd->add_option("--session-ttl", flags->session_ttl,
                        "Minutes a server-side session may sit idle before it is dropped from "
                        "memory (default serve.session_ttl, else 60; 0 keeps them)")
            ->check(CLI::Range(0, harness::kServeSessionTtlMax));
    cmd->add_flag("-v,--verbose", flags->verbose, "Log every request to stderr");
    cmd->add_flag("--print-admin-token", flags->print_admin_token,
                  "Print the /v1/admin bearer token (generating it if needed) and exit");
    flags->tls_option =
        cmd->add_option("--tls", flags->tls,
                        "TLS on the listener: auto (on a non-loopback bind, plain HTTP on "
                        "loopback), on, or off (plain HTTP for a proxy that terminates TLS in "
                        "front; the harness plane is then not mounted on a remote bind; default "
                        "serve.tls)")
            ->type_name(words_value(tls_modes()))
            ->check([](const std::string& value) {
                // A plain check: CLI::IsMember would append the set its type name
                // already declares, and help and completion would show it twice.
                return std::ranges::find(tls_modes(), value) != tls_modes().end()
                           ? std::string{}
                           : "takes auto, on or off, not '" + value + "'";
            });
    flags->tls_cert_option =
        cmd->add_option("--tls-cert", flags->tls_cert,
                        "Present this certificate in place of the self-signed one (with "
                        "--tls-key; default serve.tls_cert)")
            ->type_name(kPathValue);
    flags->tls_key_option =
        cmd->add_option("--tls-key", flags->tls_key,
                        "That certificate's private key, readable by its owner alone (default "
                        "serve.tls_key)")
            ->type_name(kPathValue);
    flags->devices_only_option =
        cmd->add_flag("--devices-only,!--no-devices-only", flags->devices_only,
                      "Put the inference plane behind the device gate too: a client sends a "
                      "paired device's token as its API key (default serve.devices_only)");
    flags->openai_door_option = cmd->add_flag(
        "--openai-door,!--no-openai-door", flags->openai_door,
        "Serve the OpenAI-compatible routes -- chat and text completions, models, model "
        "status, sessions (default serve.openai_door, else on); off, they answer 404 and "
        "/health stays");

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
        "(config/servers/), removed when it stops. A config verb run while it serves applies "
        "its change to it at once; '" +
        harness::printed_program() + " serve reload' applies a hand edit. '" +
        harness::printed_program() +
        " serve service install' runs it as a background service on a Mac.");
    // What the running server is doing (62a): a verb of its own, so bare
    // `serve` serves exactly as it always has.
    add_serve_status(*cmd, context);
    add_serve_activity(*cmd, context);
    // A hand edit's way in (62b).
    add_serve_reload(*cmd, context);
    // The server as a background service on the Mac (62d).
    add_serve_service(*cmd, context);

    cmd->callback([&context, flags, cmd]() {
        if (!cmd->get_subcommands().empty()) {
            return;  // `serve status` answered
        }
        harness::Config file;
        std::filesystem::path config_path;
        try {
            config_path = harness::resolve_config_path(context.config_path);
            file = harness::load_config(config_path);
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
            // That it was printed, never the token (62f).
            audit::record(audit::in_scope(audit::AuditEntry{.action = "admin-token print"}));
            return;
        }

        // How clients connect (62c): a flag, then the config's `serve:`, then
        // the built-in default, resolved once before anything binds.
        const operations::ServeSettings settings =
            operations::resolve_serve_settings(file.serve, overrides_of(*flags), config_path);
        for (const std::string& warning : settings.warnings) {
            note(warning);
        }
        if (!settings.refusals.empty()) {
            for (std::size_t i = 0; i + 1 < settings.refusals.size(); ++i) {
                note(settings.refusals[i]);
            }
            fail_user(settings.refusals.back());
        }
        // The background service is the root's only server while it runs
        // (62d): a serve started by hand beside it would split its requests.
        // The service's own serve carries its label and is not refused.
        const std::string managed_by =
            platform::utf8_environment(operations::kServiceVariable).value_or(std::string{});
        if (managed_by.empty()) {
            const std::string label = operations::service_label(harness::baked_channel());
            const runtime::ProcessProbe running = runtime::running_processes();
            for (const runtime::RecordsRead::Entry& entry :
                 runtime::read_records(config_path).records) {
                if (entry.record.managed_by == label && !runtime::is_stale(entry.record, running)) {
                    fail_user("the background service already serves this install (pid " +
                              std::to_string(entry.record.pid) + ", " + entry.record.address.url +
                              ") -- '" +
                              harness::render(harness::SuggestedCommand{
                                  .verbs = {"serve", "service", "stop"}}) +
                              "' stops it first");
                }
            }
        }
        const bool tls_files_given =
            flags->tls_cert_option->count() > 0 || flags->tls_key_option->count() > 0;
        apply_settings(*flags, settings);
        const std::string bind_from_config =
            settings.bind.source == operations::SettingSource::Config ? config_path.string()
                                                                      : std::string{};

        // Many sessions at once (59c): a lane per loaded model, a bounded,
        // fair line, cloud backends side by side, and the memory check
        // before another local model loads. Composed here alone: no
        // standalone surface has anything to schedule. One of each for the
        // process: every set a reload builds runs on them (62b).
        std::unique_ptr<httpserver::SnapshotHolder> holder;
        harness::Lanes lanes{
            harness::LanesOptions{.queue_limit = static_cast<std::size_t>(flags->queue_limit),
                                  .cloud_width = static_cast<std::size_t>(flags->cloud_parallel)}};
        const harness::Admission admission{harness::AdmissionOptions{
            .price =
                [&holder, &file](const std::vector<std::string>& resident,
                                 std::string_view candidate) {
                    // Priced on the set serving now.
                    const std::shared_ptr<const ServedBuild> current =
                        holder != nullptr
                            ? std::static_pointer_cast<const ServedBuild>(holder->current())
                            : nullptr;
                    return models::served_footprint(current != nullptr ? current->config : file,
                                                    resident, candidate,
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

        // What is served (62b): built by the one builder a reload calls too.
        std::atomic<int> bound_port{flags->port};
        ServeBuildInput build_input;
        build_input.config_path = config_path;
        build_input.model = flags->model;
        build_input.all_backends = flags->all_backends;
        build_input.search = flags->search;
        build_input.tools = flags->tools;
        build_input.ignore_timeout = flags->ignore_timeout;
        build_input.rag_given = flags->rag_option->count() > 0;
        build_input.rag = flags->rag;
        build_input.rag_limit = flags->rag_limit;
        build_input.retriever = flags->retriever;
        build_input.rerank = flags->rerank;
        build_input.session_ttl = flags->session_ttl;
        build_input.lanes = &lanes;
        build_input.admission = &admission;
        // A daemon's stderr is its log: a server's stderr goes there too,
        // so one that misbehaves hours in stays diagnosable.
        build_input.say = [](std::string_view line) { std::cerr << line << "\n"; };
        build_input.mcp_server_log = [](std::string_view bytes) {
            std::cerr << bytes << std::flush;
        };
        build_input.describe_flags = [flags, &bound_port](const RagChoice& rag,
                                                          const std::vector<std::string>& served,
                                                          const std::string& default_backend) {
            return effective_flags(*flags, bound_port.load(), rag, served, default_backend);
        };
        std::shared_ptr<const ServedBuild> initial;
        try {
            initial = build_served(build_input, file, nullptr);
        } catch (const httpserver::ReloadRefused& e) {
            fail_user(e.what());
        }
        say_build_notes(*initial, flags->verbose);
        holder = std::make_unique<httpserver::SnapshotHolder>(
            initial, config_path,
            [&build_input](const harness::Config& next,
                           const std::shared_ptr<const httpserver::ServedSnapshot>& previous)
                -> std::shared_ptr<const httpserver::ServedSnapshot> {
                return build_served(build_input, next, previous);
            },
            held_flags(build_input, tls_files_given, held_serve_flags(*flags)));
        const harness::Config& config = initial->config;

        httpserver::Handler handler{*holder};
        // Who is connected and what each credential is doing (62e): memory
        // for this server's run, kept across a reload, fed by the mux and
        // the handlers directly. A session leaving memory leaves its row.
        httpserver::ActivityTable activity;
        handler.sessions().on_ended(
            [&activity](const std::string& id) { activity.end_session(id); });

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
        admin_options.activity = &activity;
        admin_options.server = httpserver::ServerFacts{.instance = instance,
                                                       .started = started,
                                                       .version = std::string{version::semantic()},
                                                       .counters = &counters};
        admin_options.config_path = config_path;
        admin_options.startup = config;
        // The holder a reload and the served read act on (62b).
        admin_options.served = holder.get();
        // A suite's consultable members are held to local, unmetered
        // backends over HTTP as on the command line (27f).
        admin_options.metered = provider_metered_probe(config_path);
        // The device registry and the TLS identity (59a): read here, by
        // serve, and never by a standalone command.
        secrets::DeviceRegistry devices{secrets::devices_path(config_path)};
        // The people registry (63a), read fresh by mtime: a member's row
        // resolves through it, and an unknown person fails closed.
        const secrets::PeopleRegistry people{secrets::people_path(config_path)};
        // One meter per caller over one usage ledger (63c): what each person
        // served used, counted at the Harness, and a member held to their
        // cloud allowance. The 80% notice is said once a period (the people
        // registry's mark), and a person's first refusal of a period is told
        // to the audit -- the backend by name, never more.
        {
            auto meters = std::make_shared<scope::MeterShared>();
            meters->ledger = std::make_shared<usage::Ledger>(harness::usage_dir());
            auto marks =
                std::make_shared<secrets::PeopleRegistry>(secrets::people_path(config_path));
            auto marks_mutex = std::make_shared<std::mutex>();
            meters->notify_once = [marks, marks_mutex](std::string_view id,
                                                       std::string_view period) {
                const std::lock_guard lock{*marks_mutex};
                return marks->mark_notified(id, period);
            };
            meters->on_first_refusal = [](std::string_view id, std::string_view backend) {
                audit::AuditEntry entry;
                entry.action = "allowance refused";
                entry.target = {std::string{backend}};
                entry.outcome = std::string{audit::kRefused};
                entry.reason = "allowance_exhausted";
                entry.backend = std::string{backend};
                entry = audit::in_scope(std::move(entry));
                if (entry.actor.person.empty()) {
                    entry.actor.person = std::string{id};
                }
                audit::record(std::move(entry));
            };
            handler.set_meters(std::move(meters));
        }
        // Each person's own `always` answers (63d): a member's in their folder.
        handler.set_grants_config(config_path);
        admin_options.devices = &devices;
        // An app's scope is approved against the network door's families and
        // the recipe book, as `apps scope` approves it (59f).
        admin_options.is_command = [](std::string_view words) { return is_command_family(words); };
        admin_options.recipe_exists = [](std::string_view name) {
            return tasks::recipe_book(harness::recipes_dir()).find(name) != nullptr;
        };
        httpserver::AdminHandler admin{std::move(admin_options), jobs, events::default_bus()};
        httpserver::Mux mux{handler, admin, admin_token};
        mux.mount_activity(activity);

        // A refused bind writes nothing: asked before an identity is made.
        if (const std::string refusal = httpserver::bind_refusal(
                httpserver::BindOptions{.host = flags->bind,
                                        .port = flags->port,
                                        .allow_remote = flags->allow_remote,
                                        .bind_from_config = bind_from_config});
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
        const httpserver::DeviceGate gate{
            devices, identity.has_value() ? identity->pin : std::string{}, &people};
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
        // vendor CLIs aside, as the server itself would call them -- the set
        // serving when the child starts, held for the child's life (62b).
        for (const harness::BackendType type :
             {harness::BackendType::Anthropic, harness::BackendType::OpenAI,
              harness::BackendType::Google}) {
            for (const std::string_view variable : secrets::conventional_variables(type)) {
                machine_options.channel_unset.emplace_back(variable);
            }
        }
        machine_options.channel =
            [&holder](platform::ChildProcess& child, const std::string& caller,
                      std::shared_ptr<harness::CallGate> gate) -> std::shared_ptr<void> {
            struct Held {
                std::shared_ptr<const ServedBuild> served;
                std::shared_ptr<httpserver::ModelChannelHost> host;
            };
            auto held = std::make_shared<Held>();
            held->served = std::static_pointer_cast<const ServedBuild>(holder->current());
            held->host = std::make_shared<httpserver::ModelChannelHost>(
                *held->served->harness,
                backends::channel::Pipe{
                    .write =
                        [&child](std::string_view bytes) { return child.write_channel(bytes); },
                    .read =
                        [&child](std::string& out, std::chrono::milliseconds timeout) {
                            return child.read_channel(out, timeout);
                        }},
                caller, held->served->channel_backends, std::move(gate));
            return held;
        };
        // A device's session is metered as its served turns are (63c).
        machine_options.meter_for =
            [&handler,
             &holder](const secrets::DeviceView& caller) -> std::shared_ptr<harness::CallGate> {
            return handler.meter_for(caller, *holder->current());
        };
        if (flags->verbose) {
            machine_options.on_log = [](std::string_view line) {
                std::cerr << "apogee serve: " << line << "\n";
            };
        }
        // A task's log followed from a cursor over the network (59e): the
        // local verb's own core, each line as `task attach` prints it.
        // Who started a task (59f), from its ledger: an app follows its own.
        machine_options.task_starter = [](const std::string& person, const std::string& task_id) {
            std::string error;
            const std::optional<tasks::Task> task =
                tasks::load_task(harness::tasks_dir_of(person), task_id, error);
            return task.has_value() ? task->policy.started_via : std::string{};
        };
        // The backends a suite's members name (59f), so an app's suite is
        // held to its scope.
        machine_options.suite_backends = [&holder](const std::string& suite) {
            std::vector<std::string> backends;
            const std::shared_ptr<const httpserver::ServedSnapshot> served = holder->current();
            const harness::Config& now = served->engine->config();
            if (const auto found = now.suites.find(suite); found != now.suites.end()) {
                for (const auto& [role, member] : found->second.members) {
                    backends.push_back(member.backend);
                }
            }
            return backends;
        };
        machine_options.task_attach = [](const std::string& person, const std::string& task_id,
                                         std::int64_t after,
                                         const std::function<bool(std::string_view)>& emit,
                                         const std::function<bool()>& stop) {
            return attach_task_stream(task_id, after, emit, stop, harness::tasks_dir_of(person));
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
        machine_options.activity = &activity;
        httpserver::MachineSessions machine{std::move(machine_options)};
        if (machine_served) {
            mux.mount_machine(machine);
        }

        // The command door (59d): a paired device's command run as a child of
        // this binary under this root, in the folder serve started in or one
        // a --workspace names, classified by the network door's one table.
        httpserver::CommandDoorOptions door_options;
        // A device's served task is metered as its served turns are (63c).
        door_options.meter_for =
            [&handler,
             &holder](const secrets::DeviceView& caller) -> std::shared_ptr<harness::CallGate> {
            return handler.meter_for(caller, *holder->current());
        };
        door_options.child = self_command(context, platform::executable_path(), {});
        door_options.classify = [](const std::vector<std::string>& argv) {
            return remote_door(argv);
        };
        door_options.commands = remote_commands_json();
        door_options.workspaces = workspaces;
        door_options.registry = &jobs;
        // What only a restart applies, against the file now (62b).
        door_options.restart_required = [&holder]() {
            for (const httpserver::DriftEntry& entry : holder->drift()) {
                if (entry.state.standing == httpserver::FieldStanding::Restart) {
                    return true;
                }
            }
            return false;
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
        // A task runs on the set serving when it starts, held to its end
        // (62b).
        httpserver::ServedTasksOptions task_options;
        task_options.run = [&context, &holder, config_path, &app_tools](
                               const httpserver::ServedTaskRequest& asked,
                               const httpserver::ServedTaskHooks& hooks) {
            const auto served = std::static_pointer_cast<const ServedBuild>(holder->current());
            const ServedTaskServer task_server{.config = &served->config,
                                               .config_path = config_path,
                                               .harness = served->harness.get(),
                                               .built = &served->built,
                                               .app_tools = &app_tools};
            return run_served_task(context, machine_budget, task_server, asked, hooks);
        };
        if (flags->verbose) {
            task_options.on_log = [](const std::string& line) {
                std::cerr << "apogee serve: " << line << "\n";
            };
        }
        // The task queue (63e): a task with no free slot waits, and the
        // dispatcher starts it when one frees -- resumed as the credential
        // that started it would resume it, on its person's meter. A waiting
        // task whose credential is gone, or whose start is refused, ends
        // `failed` saying why, so it never holds the line.
        auto told = std::make_shared<std::map<std::string, std::optional<int>>>();
        task_options.waiting = [&holder, &devices, &people, &handler,
                                told]() -> std::vector<httpserver::ServedTaskRequest> {
            const auto served = std::static_pointer_cast<const ServedBuild>(holder->current());
            const tasks::SlotLimits limits = tasks::slot_limits(served->config.tasks);
            std::vector<httpserver::ServedTaskRequest> out;
            const std::vector<QueuedStart> next = queue_pass(limits, *told);
            if (next.empty()) {
                return out;
            }
            const std::vector<secrets::DeviceView> rows = devices.list();
            for (const QueuedStart& start : next) {
                httpserver::ServedTaskRequest asked{
                    .argv = {"task", "resume", start.id}, .cwd = {}, .device = {}};
                asked.from_queue = true;
                std::optional<secrets::DeviceView> caller;
                for (const secrets::DeviceView& row : rows) {
                    if (!start.started_via.empty() &&
                        secrets::owns_record(start.started_via, row)) {
                        caller = httpserver::bind_person(row, &people);
                        break;
                    }
                }
                if (caller.has_value() && caller->person != start.person) {
                    caller.reset();
                }
                if (!caller.has_value() && !start.person.empty()) {
                    (void)fail_queued_task(start.person, start.id,
                                           "the device or app that started it is no longer "
                                           "paired with this server");
                    continue;
                }
                if (caller.has_value()) {
                    asked.device = caller->name;
                    if (caller->scope.has_value()) {
                        asked.grant = httpserver::grant_of(*caller);
                    }
                    asked.gate = handler.meter_for(*caller, *served);
                } else {
                    asked.device = "this server";
                }
                out.push_back(std::move(asked));
            }
            return out;
        };
        task_options.on_queue_refused = [](const httpserver::ServedTaskRequest& asked,
                                           const httpserver::ServedTaskStart& refused) {
            const std::string person = asked.grant.has_value() ? asked.grant->person : "";
            std::string why =
                "its start from the queue was refused (exit " + std::to_string(refused.exit) + ")";
            if (const std::size_t at = refused.stderr_tail.rfind("apogee task: ");
                at != std::string::npos) {
                std::string words = refused.stderr_tail.substr(at + 13);
                while (!words.empty() && (words.back() == '\n' || words.back() == '\r')) {
                    words.pop_back();
                }
                if (!words.empty()) {
                    why = "its start from the queue was refused: " + words;
                }
            }
            (void)fail_queued_task(person, asked.argv.back(), why);
        };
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
            .harness = initial->harness.get(),
            .served = initial->options.served,
            .default_backend = initial->options.default_backend,
            .tools = initial->registry.get(),
            .door = machine_served ? &door : nullptr,
            .version = std::string{version::semantic()},
            .folders =
                httpserver::tool_folders(config, std::filesystem::current_path(serve_folder_code)),
            // The set serving at each read (62b).
            .snapshots = holder.get(),
            .working = std::filesystem::current_path(serve_folder_code)}};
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
        mux.set_openai_door(flags->openai_door);
        // Who may administer from off this Mac (62g): said when the server
        // can be reached from another machine at all.
        if (!loopback || flags->allow_remote) {
            note(remote_admin_note(devices.list()));
        }

        if (flags->preload) {
            preload(*initial, {}, flags->verbose);
        }

        httpserver::ServeOptions serve_options;
        serve_options.bind.host = flags->bind;
        serve_options.bind.port = flags->port;
        serve_options.bind.allow_remote = flags->allow_remote;
        serve_options.bind.bind_from_config = bind_from_config;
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
        // SIGHUP reloads a server whose stderr is not a terminal -- a
        // daemon's convention -- and stops one on a terminal, as closing it
        // would (62b).
        const bool hangup_reloads =
            httpserver::hangup_supported() && !platform::is_terminal(platform::StandardStream::Err);
        // Held for the reload listener, which rewrites it whole (62b).
        std::mutex record_mutex;
        runtime::ServeRecord record;
        const auto write_runtime_record = [&](std::string_view scheme, int port) {
            const std::lock_guard lock{record_mutex};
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
            bound_port.store(port);
            record.hangup_reloads = hangup_reloads;
            record.managed_by = managed_by;
            fill_served(record, *holder, port);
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
        const std::string summary = summary_of(*initial, flags->session_ttl);
        note(summary);
        // Every value the config supplied, so a stored transport is never a
        // surprise (62c).
        if (const std::vector<std::string> stored = operations::from_config(settings);
            !stored.empty()) {
            note("from " + config_path.filename().string() + ": " + join(stored));
        }
        if (!flags->openai_door) {
            note(std::string{"the OpenAI door is off (serve.openai_door): /v1/chat/completions, "
                             "/v1/completions, /v1/models, /v1/model/status and /v1/sessions "
                             "answer 404; /health stays"} +
                 (flags->devices_only ? " -- devices_only has nothing to gate" : ""));
        }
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
        if (!loopback && !flags->devices_only && flags->openai_door) {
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
        // Who may spend (63c): the members holding a cloud grant, counted;
        // and on an open inference plane with a metered backend served, the
        // anonymous calls said to spend without a limit.
        {
            std::size_t granted = 0;
            for (const secrets::Person& person : people.list()) {
                if (!person.allowance.cloud.empty()) {
                    ++granted;
                }
            }
            if (granted > 0) {
                note(std::to_string(granted) + " member" + (granted == 1 ? "" : "s") +
                     " with a cloud allowance -- '" + harness::printed_program() +
                     " usage' says what each used");
            }
            const bool metered_served =
                std::ranges::any_of(initial->options.served, [&initial](const std::string& name) {
                    return initial->harness->generation_is_metered(name);
                });
            if (metered_served && !flags->devices_only && flags->openai_door) {
                note(
                    "a metered backend is served on an open inference plane: anonymous calls "
                    "are counted but never limited -- --devices-only admits paired devices "
                    "and apps alone");
            }
        }
        logger::log(logger::Level::Info, "serve", summary);

        // A reload said where the operator reads (62b): one line naming
        // what changed, by field name, then -- when it applied -- the build's
        // notes and the summary as startup said them; the record rewritten;
        // and under --preload a newly served model loaded. Reloads are
        // serialized, and this runs inside one.
        std::vector<std::string> served_before = initial->options.served;
        holder->on_reloaded([&, flags](const httpserver::ReloadReport& report) {
            note(reload_line(report));
            // The task limits may have changed (63e): look at the queue now.
            served_tasks.kick();
            const auto current = std::static_pointer_cast<const ServedBuild>(holder->current());
            // The summary again after a reload that applied something (57n:
            // what the operator is told is what a client can make happen).
            if (report.reloaded && report.any(httpserver::FieldStanding::Applied)) {
                say_build_notes(*current, flags->verbose);
                const std::string reprinted = summary_of(*current, flags->session_ttl);
                note(reprinted);
                logger::log(logger::Level::Info, "serve", reprinted);
                if (flags->preload) {
                    preload(*current, served_before, flags->verbose);
                }
                served_before = current->options.served;
            }
            const std::lock_guard lock{record_mutex};
            if (record_held.has_value()) {
                fill_served(record, *holder, bound_port.load());
                try {
                    (void)runtime::write_record(config_path, record);
                } catch (const std::exception& e) {
                    note(std::string{e.what()} + " -- the runtime record still names the old set");
                }
            }
        });
        if (hangup_reloads) {
            serve_options.on_hangup = [&holder]() { (void)holder->reload("signal"); };
        }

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
