#include "cli/serve_build.h"

#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <utility>

#include "agentloop/rerank.h"
#include "agentloop/tool_selection.h"
#include "cli/helpers.h"
#include "cli/permissions.h"
#include "cli/tool_vectors.h"
#include "contracts/config_diff.h"
#include "harness/roles.h"
#include "httpserver/handler.h"
#include "operations/backend_names.h"
#include "operations/suites.h"
#include "tools/todo.h"

namespace apogee::commands {
namespace {

std::string join(const std::vector<std::string>& items) {
    std::string out;
    for (const std::string& item : items) {
        out += out.empty() ? "" : ", ";
        out += item;
    }
    return out;
}

[[noreturn]] void refuse(const std::string& why) {
    throw httpserver::ReloadRefused(why);
}

/// The file's text hashed: what names the set it built.
std::string file_id(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    if (!in) {
        return {};
    }
    const std::string text{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
    return httpserver::snapshot_id(text);
}

}  // namespace

std::string reload_line(const httpserver::ReloadReport& report) {
    if (report.refused.has_value()) {
        return "reload (" + report.trigger +
               ") refused, still serving the old set: " + *report.refused;
    }
    std::vector<std::string> applied;
    std::vector<std::string> restart;
    std::vector<std::string> held;
    for (const httpserver::FieldState& state : report.fields) {
        switch (state.standing) {
            case httpserver::FieldStanding::Applied:
                applied.push_back(state.change.field);
                break;
            case httpserver::FieldStanding::Restart:
                restart.push_back(state.change.field + " (" + state.why + ")");
                break;
            case httpserver::FieldStanding::HeldByFlag:
                held.push_back(state.change.field + " (" + state.flag + ")");
                break;
        }
    }
    std::string line = "reloaded (" + report.trigger + "): ";
    if (applied.empty() && restart.empty() && held.empty()) {
        return line + "nothing changed";
    }
    std::string parts;
    const auto add = [&parts](const std::string& label, const std::vector<std::string>& names) {
        if (!names.empty()) {
            parts += (parts.empty() ? "" : "; ") + label + join(names);
        }
    };
    add("applied ", applied);
    add("needs a restart: ", restart);
    add("held by flags: ", held);
    return line + parts;
}

httpserver::HeldFlags held_flags(const ServeBuildInput& input, bool tls_files_given,
                                 std::map<std::string, std::string> serve_flags) {
    return httpserver::HeldFlags{.model = !input.model.empty(),
                                 .rag = input.rag_given,
                                 .ignore_timeout = input.ignore_timeout,
                                 .tls_files = tls_files_given,
                                 .serve = std::move(serve_flags)};
}

std::shared_ptr<const ServedBuild> build_served(
    const ServeBuildInput& input, const harness::Config& file,
    const std::shared_ptr<const httpserver::ServedSnapshot>& previous_snapshot) {
    // Every snapshot comes from this one builder.
    const auto previous = std::static_pointer_cast<const ServedBuild>(previous_snapshot);
    auto out = std::make_shared<ServedBuild>();
    out->file = file;
    out->config = file;
    harness::Config& config = out->config;

    if (input.ignore_timeout) {
        // An in-memory override for this process only -- no file is
        // touched. Serve is the one surface allowed to hold a resident
        // model, and a deployment that says so should not lose it to a
        // quiet hour.
        for (auto& [name, entry] : config.backends) {
            entry.idle_unload_seconds.reset();
        }
    }
    if (!input.model.empty() && !names_a_configured_backend(config, input.model)) {
        refuse("no backend named '" + input.model +
               "' (configured: " + join(config.backend_names()) + ")");
    }
    if (!agentloop::valid_rerank(input.rerank, config)) {
        refuse("--rerank: no backend named '" + input.rerank + "'");
    }
    // Retrieval: the flag, else the config's auto_rag -- the one shared
    // decision every surface makes. A collection is named, never pathed
    // (CLI-M45).
    out->rag = choose_rag_collection(input.rag_given, input.rag, config.auto_rag);
    if (const std::string refused = rag_choice_refusal(out->rag); !refused.empty()) {
        refuse(refused);
    }
    // A suite member naming nothing is refused, never routed around per
    // request (27d).
    if (const std::string refused = validate_active_suite(config); !refused.empty()) {
        refuse(refused);
    }

    out->harness = std::make_shared<harness::Harness>(config);
    harness::Harness& engine = *out->harness;
    backends::BuildOptions build_options;
    build_options.web_search = input.search;
    build_options.config_path = input.config_path;
    if (previous != nullptr) {
        // A backend equal in every field keeps its provider, and with it a
        // loaded model (62b).
        build_options.reuse = [previous, &file](const std::string& name) {
            const harness::BackendConfig* before = previous->file.find_backend(name);
            const harness::BackendConfig* after = file.find_backend(name);
            if (before == nullptr || after == nullptr || !harness::same_backend(*before, *after)) {
                return std::shared_ptr<harness::LLMProvider>{};
            }
            return previous->harness->shared_provider(name);
        };
    }
    out->built = backends::build_providers(engine, build_options);

    // Which backends this server answers for. The default alone unless told
    // otherwise -- adding an entry to the config must not silently expose
    // it -- and never a vendor-CLI backend, by type.
    const std::string default_key = input.model.empty()
                                        ? harness::resolve_chat_backend(config, {})
                                        : configured_backend_key(config, input.model);
    httpserver::HandlerOptions& options = out->options;
    options.default_backend = default_key;
    for (const backends::BackendStatus& status : out->built.statuses) {
        const harness::BackendConfig* entry = config.find_backend(status.name);
        if (status.constructed && (entry == nullptr || !httpserver::is_vendor_cli(entry->type))) {
            out->channel_backends.push_back(status.name);
        }
        if (!input.all_backends && status.name != default_key) {
            continue;
        }
        if (entry != nullptr && httpserver::is_vendor_cli(entry->type)) {
            out->skipped_cli.push_back(status.name);
            continue;
        }
        if (!status.constructed) {
            options.unavailable[status.name] = status.reason;
            continue;
        }
        options.served.push_back(status.name);
    }
    if (options.served.empty()) {
        std::string message = "no servable backend";
        if (default_key.empty()) {
            message += " -- set models.default, or pass -m";
        } else if (!out->skipped_cli.empty() && options.unavailable.empty()) {
            message += " -- '" + default_key +
                       "' is a vendor-CLI backend; serve dispatches to API-billing and local "
                       "backends only (pass -m, or --all-backends)";
        } else if (!out->built.skipped_summary().empty()) {
            message += " -- " + out->built.skipped_summary();
        }
        refuse(message);
    }

    options.rag_collection = out->rag.collection;
    options.rag_source = out->rag.source;
    options.rag_limit = input.rag_limit;
    options.retriever = input.retriever == "auto" ? std::string{} : input.retriever;
    options.rerank = input.rerank;
    options.session_ttl = std::chrono::minutes{input.session_ttl};

    out->mcp_registry = std::make_shared<mcp::Registry>();
    if (input.tools) {
        // A connection whose entry did not change is kept (62b): the new
        // registry adopts it, and the dial passes over it.
        if (previous != nullptr && previous->mcp_registry != nullptr) {
            for (const auto& [name, server] : file.mcp_servers) {
                const auto before = previous->file.mcp_servers.find(name);
                if (before != previous->file.mcp_servers.end() &&
                    harness::same_mcp_server(before->second, server)) {
                    (void)out->mcp_registry->adopt(*previous->mcp_registry, name);
                }
            }
        }
        out->registry = std::make_shared<agent::ToolRegistry>(
            make_built_in_tools(BuiltInToolOptions{.config = &config,
                                                   .harness = &engine,
                                                   .mcp = out->mcp_registry,
                                                   .mcp_status = input.say,
                                                   .mcp_server_log = input.mcp_server_log,
                                                   .mcp_spawn = input.mcp_spawn}));
        agent::ToolRegistry& registry = *out->registry;
        // The session todo (41d): each request's board is its own
        // conversation's, set where the request runs.
        tools::register_todo_tool(registry);
        // Nobody is attached to a served request: the config's levels
        // decide, and ask is deny.
        options.permission = make_permission_checker(config, nullptr);
        // Past a dozen and a half tools, each request offers the ones its
        // question needs (26g).
        if (registry.size() > agentloop::kToolSelectionThreshold) {
            options.tool_ranker =
                make_tool_ranker(engine, config, registry,
                                 tool_vector_cache_path(input.config_path), out->ranked_by);
        }
        // A served backend the config's suite pins a toolset on is offered
        // that toolset (27d).
        for (const std::string& name : options.served) {
            if (!harness::suite_pins(config, name).toolset.has_value()) {
                continue;
            }
            auto pinned =
                std::make_shared<const agent::ToolRegistry>(pin_toolset(registry, config, name));
            std::shared_ptr<const agentloop::ToolRanker> ranker;
            if (pinned->size() > agentloop::kToolSelectionThreshold) {
                std::string ranked_by;
                ranker = make_tool_ranker(engine, config, *pinned,
                                          tool_vector_cache_path(input.config_path), ranked_by);
            }
            options.pinned_tools[name] = httpserver::HandlerOptions::PinnedTools{
                .registry = std::move(pinned), .ranker = std::move(ranker)};
        }
        out->tools = out->registry;
        for (const mcp::ServerStatus& status : out->mcp_registry->status()) {
            out->mcp.push_back(httpserver::ServedMcpServer{.name = status.name,
                                                           .enabled = status.enabled,
                                                           .connected = status.connected,
                                                           .error = status.error,
                                                           .tools = status.tools.size()});
        }
    }

    // Many sessions at once (59c): the process's lanes and memory check.
    if (input.lanes != nullptr) {
        engine.set_lanes(input.lanes);
    }
    if (input.admission != nullptr) {
        engine.set_admission(input.admission, input.ignore_timeout);
    }
    out->engine = out->harness;
    if (input.describe_flags) {
        out->flags = input.describe_flags(out->rag, options.served, default_key);
    }
    out->id = file_id(input.config_path);
    return out;
}

}  // namespace apogee::commands
