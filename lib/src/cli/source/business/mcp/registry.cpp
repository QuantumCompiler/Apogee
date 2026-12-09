#include "mcp/registry.h"

#include <mutex>
#include <set>
#include <string>
#include <utility>

#include "events/bus.h"

namespace apogee::mcp {

Registry::~Registry() {
    close_all();
}

void Registry::connect_all(const std::vector<ServerSpec>& servers, const RegistryOptions& options) {
    const auto say = [&options](const std::string& line) {
        if (options.status) {
            options.status(line);
        }
    };
    for (const ServerSpec& server : servers) {
        if (clients_.contains(server.name)) {
            continue;  // adopted from the registry a reload replaced (62b)
        }
        ServerStatus status;
        status.name = server.name;
        status.enabled = server.enabled;
        if (!server.enabled) {
            statuses_.push_back(std::move(status));
            continue;  // listed, never dialled
        }
        // Before the dial, not after: without this the line sits on the
        // previous server's result for up to the connect timeout.
        say("[mcp] connecting: " + server.name + "...");

        std::string error;
        std::unique_ptr<Transport> transport;
        if (server.command.empty()) {
            error = "no command set";
        } else if (options.spawn) {
            transport = options.spawn(server, options.server_log, error);
        } else {
            transport =
                spawn_stdio(server.command, server.args, server.env, options.server_log, error);
        }
        if (transport == nullptr) {
            status.error = error.empty() ? "could not start" : error;
            say("[mcp] warning: " + server.name + ": connect failed (skipped): " + status.error);
            statuses_.push_back(std::move(status));
            continue;
        }

        ClientOptions client_options;
        client_options.connect_timeout = options.connect_timeout;
        client_options.call_timeout = options.call_timeout;
        client_options.client_version = options.client_version;
        // Diagnostics ride the progress writer during construction only:
        // after startup that writer may be a status line a live turn owns.
        client_options.log = options.status;
        std::unique_ptr<Client> client =
            Client::connect(server.name, std::move(transport), client_options, error);
        if (client == nullptr) {
            status.error = error;
            const bool timed_out = error.find("timed out") != std::string::npos;
            say("[mcp] warning: " + server.name +
                (timed_out ? ": connect timed out after " +
                                 std::to_string(std::chrono::duration_cast<std::chrono::seconds>(
                                                    options.connect_timeout)
                                                    .count()) +
                                 "s (skipped)"
                           : ": connect failed (skipped): " + error));
            statuses_.push_back(std::move(status));
            continue;
        }
        // Once connected, the client logs nowhere: the writer may become a
        // live status line, and a background thread writing there would
        // stop the spinner.
        status.connected = true;
        status.protocol_version = client->protocol_version();
        status.server_name = client->server_name();
        for (const ToolInfo& tool : client->tools()) {
            status.tools.push_back(tool.name);
        }
        say("[mcp] connected: " + server.name + " (" + std::to_string(status.tools.size()) +
            " tools)");
        events::emit("mcp.server.connected",
                     {{"name", server.name}, {"tools", status.tools.size()}});
        clients_[server.name] = std::shared_ptr<Client>{std::move(client)};
        statuses_.push_back(std::move(status));
    }
}

std::vector<ServerStatus> Registry::status() const {
    return statuses_;
}

std::size_t Registry::connected_count() const noexcept {
    return clients_.size();
}

void Registry::register_into(agent::ToolRegistry& registry,
                             const std::function<bool(std::string_view)>& named) const {
    for (const auto& [server, client] : clients_) {
        for (const ToolInfo& info : client->tools()) {
            agent::Tool tool;
            tool.name = namespaced_name(server, info.name);
            tool.description =
                info.description.empty() ? "(" + server + ") " + info.name : info.description;
            tool.parameters_schema = info.input_schema.dump();
            // The definition (60a): what its server said of it, MCP's own
            // defaults where it said nothing -- a hint, never the gate's
            // reading, which is `writes` below.
            tool.title = info.title;
            tool.hints = agent::ToolHints{.read_only = info.read_only_hint.value_or(false),
                                          .destructive = info.destructive_hint.value_or(true),
                                          .open_world = info.open_world_hint.value_or(true)};
            // MCP has no kind; guessing one from a hint would change cards
            // ACP hosts already draw.
            tool.kind = "other";
            tool.origin = agent::ToolOrigin{.kind = agent::ToolOriginKind::Mcp, .server = server};
            // A `deny` or `ask` the person set outranks the server's hint
            // (57o): the tool is gated, and the checker decides it by that
            // level.
            tool.writes = !(info.read_only_hint.has_value() && *info.read_only_hint) ||
                          (named && named(tool.name));
            tool.run = [connection = client, name = info.name](std::string_view arguments) {
                const ToolCallResult result =
                    connection->call_tool(name, arguments, harness::CancellationToken{});
                return agent::ToolOutcome{result.text, result.is_error};
            };
            tool.describe_target = [name = info.name](std::string_view arguments) {
                std::string text{arguments};
                if (text.size() > 80) {
                    text = text.substr(0, 77) + "...";
                }
                return text;
            };
            // The whole arguments (57p): the target is cut to a prompt's
            // line, and what this call does may be in its tail.
            tool.describe_detail = [](std::string_view arguments) {
                return std::string{arguments};
            };
            registry.add(tool);
        }
    }
}

ToolCallResult Registry::call(std::string_view namespaced, std::string_view arguments,
                              std::string& error) const {
    std::string server;
    std::string tool;
    if (!split_namespaced(namespaced, server, tool)) {
        error = "'" + std::string{namespaced} + "' is not an MCP tool name (mcp__<server>__<tool>)";
        return {};
    }
    const auto it = clients_.find(server);
    if (it == clients_.end()) {
        error = "no connected server '" + server + "'";
        return {};
    }
    return it->second->call_tool(tool, arguments, harness::CancellationToken{});
}

bool Registry::adopt(const Registry& previous, std::string_view name) {
    const auto found = previous.clients_.find(std::string{name});
    if (found == previous.clients_.end()) {
        return false;
    }
    {
        const std::lock_guard<std::mutex> lock{previous.handed_on_mutex_};
        previous.handed_on_.insert(std::string{name});
    }
    clients_[found->first] = found->second;
    for (const ServerStatus& status : previous.statuses_) {
        if (status.name == name) {
            statuses_.push_back(status);
        }
    }
    return true;
}

void Registry::close_all() {
    std::set<std::string, std::less<>> handed_on;
    {
        const std::lock_guard<std::mutex> lock{handed_on_mutex_};
        handed_on = handed_on_;
    }
    for (auto& [name, client] : clients_) {
        if (handed_on.contains(name)) {
            continue;  // a later registry's now
        }
        client->close();
        events::emit("mcp.server.disconnected", {{"name", name}});
    }
    clients_.clear();
}

}  // namespace apogee::mcp
