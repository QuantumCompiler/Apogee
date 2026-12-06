#include "cli/serve_status.h"

#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>

#include "cli/helpers.h"
#include "cli/notes.h"
#include "contracts/cancellation.h"
#include "contracts/paths.h"
#include "contracts/suggested_command.h"
#include "httpserver/admin_auth.h"
#include "machine/json_reporter.h"

namespace apogee::commands {
namespace {

/// How long a local server has to answer: a hung one is said as such in
/// seconds, never waited on.
constexpr std::chrono::seconds kConnectTimeout{2};
constexpr std::chrono::seconds kTotalTimeout{5};

/// One record's verdict.
struct Asked {
    std::string state;
    std::optional<nlohmann::json> live{};
    std::string problem{};
};

/// Asks the server `record` names, with `token`, through `transport`, at
/// `<admin url><path>`.
Asked ask(const runtime::ServeRecord& record, const std::optional<std::string>& token,
          backends::HttpTransport& transport, const std::string& path = "/status") {
    const std::string url = record.admin.url + path;
    if (!token.has_value()) {
        return {.state = "unresponsive",
                .problem = "cannot ask " + record.address.url +
                           ": there is no admin token beside the config"};
    }
    backends::HttpRequest request;
    request.method = "GET";
    request.url = url;
    request.headers.push_back({.name = "Authorization", .value = "Bearer " + *token});
    request.connect_timeout = kConnectTimeout;
    request.timeout = kTotalTimeout;
    request.follow_redirects = false;
    request.no_proxy = true;
    request.max_body_bytes = std::size_t{1} << 20U;
    if (record.address.scheme == "https") {
        if (record.address.pin.empty()) {
            return {.state = "unresponsive",
                    .problem = "cannot ask " + record.address.url +
                               ": the record names no TLS pin to trust it by"};
        }
        request.pinned_public_key = record.address.pin;
    }
    backends::HttpResponse response;
    try {
        const harness::CancellationToken never;
        response = transport.send(request, nullptr, never);
    } catch (const std::exception& e) {
        return {.state = "unresponsive",
                .problem = "no answer on " + record.address.url + " (" + e.what() + ")"};
    }
    if (response.status == 401) {
        return {.state = "unresponsive",
                .problem = "the server on " + record.address.url +
                           " refused this install's "
                           "admin token"};
    }
    if (!response.ok()) {
        return {.state = "unresponsive",
                .problem = "the server on " + record.address.url + " answered " +
                           std::to_string(response.status)};
    }
    nlohmann::json live = nlohmann::json::parse(response.body, nullptr, false);
    if (live.is_discarded() || !live.is_object()) {
        return {.state = "unresponsive",
                .problem = "the server on " + record.address.url + " did not answer as Apogee"};
    }
    if (path != "/status") {
        return {.state = "running", .live = std::move(live)};
    }
    const auto instance = live.find("instance");
    if (instance == live.end() || !instance->is_string() ||
        instance->get<std::string>() != record.instance) {
        return {.state = "unresponsive",
                .problem = "another server answers on " + record.address.url};
    }
    return {.state = "running", .live = std::move(live)};
}

std::string duration_words(std::int64_t seconds) {
    const std::int64_t days = seconds / 86400;
    const std::int64_t hours = (seconds % 86400) / 3600;
    const std::int64_t minutes = (seconds % 3600) / 60;
    if (days > 0) {
        return std::to_string(days) + "d " + std::to_string(hours) + "h";
    }
    if (hours > 0) {
        return std::to_string(hours) + "h " + std::to_string(minutes) + "m";
    }
    if (minutes > 0) {
        return std::to_string(minutes) + "m " + std::to_string(seconds % 60) + "s";
    }
    return std::to_string(seconds) + "s";
}

std::string text_at(const nlohmann::json& object, const char* key) {
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string{};
}

std::int64_t number_at(const nlohmann::json& object, const char* outer, const char* inner) {
    const auto found = object.find(outer);
    if (found == object.end() || !found->is_object()) {
        return 0;
    }
    const auto value = found->find(inner);
    return value != found->end() && value->is_number_integer() ? value->get<std::int64_t>() : 0;
}

/// What a server serves, from its live answer when it gave one, else its
/// record.
std::string serving_words(const nlohmann::json& server) {
    std::string served;
    std::string fallback_default;
    const nlohmann::json& live = server.at("live");
    if (live.is_object() && live.contains("backends") && live.at("backends").is_array()) {
        for (const nlohmann::json& backend : live.at("backends")) {
            served += (served.empty() ? "" : ", ") + text_at(backend, "name");
            const std::string state = text_at(backend, "state");
            if (state == "loaded" || state == "not_loaded" || state == "loading" ||
                state == "error") {
                served += " (" + state + ")";
            }
            if (backend.value("default", false)) {
                fallback_default = text_at(backend, "name");
            }
        }
    } else {
        const nlohmann::json& backends = server.at("record").at("backends");
        for (const nlohmann::json& name : backends.at("served")) {
            served += (served.empty() ? "" : ", ") + name.get<std::string>();
        }
        fallback_default = text_at(backends, "default");
    }
    return served + (fallback_default.empty() ? "" : " -- default " + fallback_default);
}

}  // namespace

nlohmann::json serve_status_document(const ServeStatusProbe& probe) {
    const runtime::RecordsRead read = runtime::read_records(probe.config_path);
    if (!read.error.empty()) {
        throw std::runtime_error(read.error);
    }
    const runtime::ProcessProbe running =
        probe.running ? probe.running : runtime::running_processes();
    std::unique_ptr<backends::HttpTransport> owned;
    backends::HttpTransport* transport = probe.transport;
    // The token is read once, without creating one, and only when there is
    // a live server to ask.
    std::optional<std::string> token;
    bool token_read = false;

    nlohmann::json servers = nlohmann::json::array();
    bool any_running = false;
    for (const runtime::RecordsRead::Entry& entry : read.records) {
        Asked asked;
        if (runtime::is_stale(entry.record, running)) {
            asked = {.state = "stale",
                     .problem = "pid " + std::to_string(entry.record.pid) +
                                " is not running -- its record was left by a server that did "
                                "not stop cleanly"};
        } else {
            if (!token_read) {
                token = httpserver::read_admin_token(probe.config_path);
                token_read = true;
            }
            if (transport == nullptr) {
                owned = std::make_unique<backends::CurlTransport>();
                transport = owned.get();
            }
            asked = ask(entry.record, token, *transport);
        }
        // What it serves against the file (62b): one computation with
        // `GET /v1/admin/served`. Null from a server older than the route.
        nlohmann::json served;
        nlohmann::json drift;
        if (asked.state == "running") {
            const Asked asked_served = ask(entry.record, token, *transport, "/served");
            if (asked_served.live.has_value() &&
                asked_served.live->value("object", std::string{}) == "served") {
                served = asked_served.live->value("served", nlohmann::json());
                drift = asked_served.live->value("drift", nlohmann::json());
            }
        }
        any_running = any_running || asked.state == "running";
        nlohmann::json server{
            {"state", asked.state},
            {"record", runtime::to_json(entry.record)},
            {"live", asked.live.has_value() ? *asked.live : nlohmann::json()},
            {"problem", asked.problem.empty() ? nlohmann::json() : nlohmann::json(asked.problem)},
            {"served", std::move(served)},
            {"drift", std::move(drift)}};
        server["record"]["file"] = entry.file.string();
        servers.push_back(std::move(server));
    }
    nlohmann::json unreadable = nlohmann::json::array();
    for (const runtime::UnreadableRecord& bad : read.unreadable) {
        unreadable.push_back({{"file", bad.file}, {"reason", bad.reason}});
    }
    return nlohmann::json{{"schema", runtime::kServeRecordSchema},
                          {"running", any_running},
                          {"servers", std::move(servers)},
                          {"unreadable", std::move(unreadable)}};
}

std::string render_serve_status(const nlohmann::json& document,
                                const std::filesystem::path& config_path) {
    std::string out;
    const nlohmann::json& servers = document.at("servers");
    if (servers.empty()) {
        out +=
            "no server is running for this install (" + config_path.parent_path().string() + ")\n";
    }
    for (const nlohmann::json& server : servers) {
        const nlohmann::json& record = server.at("record");
        const nlohmann::json& address = record.at("address");
        const std::string state = server.at("state").get<std::string>();
        const std::string pid = std::to_string(record.at("pid").get<long>());
        out += out.empty() ? "" : "\n";
        out += state + "  pid " + pid + "  " + text_at(address, "url") +
               (address.value("loopback", true) ? " (loopback)" : " (not loopback)") + "\n";
        if (state == "stale") {
            out += "  " + server.at("problem").get<std::string>() + "\n";
            out += "  record " + text_at(record, "file") + " -- '" + harness::printed_program() +
                   " check --fix' or the next serve removes it\n";
            continue;
        }
        if (server.at("problem").is_string()) {
            out += "  " + server.at("problem").get<std::string>() + "\n";
        }
        const nlohmann::json& live = server.at("live");
        std::string since = "  since " + text_at(record, "started");
        if (live.is_object()) {
            since += " (up " + duration_words(live.value("uptime_seconds", std::int64_t{0})) + ")";
        }
        out += since + "\n";
        out += "  serving " + serving_words(server) + "\n";
        if (live.is_object()) {
            out += "  sessions " + std::to_string(number_at(live, "sessions", "live")) +
                   " live; connections " + std::to_string(number_at(live, "connections", "open")) +
                   " open, " + std::to_string(number_at(live, "connections", "in_flight")) +
                   " in flight; jobs " + std::to_string(number_at(live, "jobs", "running")) +
                   " running\n";
        }
        const nlohmann::json drift = server.value("drift", nlohmann::json());
        if (drift.is_array()) {
            std::string fields;
            for (const nlohmann::json& entry : drift) {
                fields += (fields.empty() ? "" : ", ") + text_at(entry, "field") + " (" +
                          text_at(entry, "status") + ")";
            }
            out += drift.empty() ? "  serving what the config file says\n"
                                 : "  the config file differs: " + fields + " -- '" +
                                       harness::printed_program() +
                                       " serve reload' applies what a reload can\n";
        }
        out += "  admin " + text_at(record.at("admin"), "url") + ", token in " +
               text_at(record.at("admin"), "token_file") + "\n";
    }
    for (const nlohmann::json& bad : document.at("unreadable")) {
        out += "not a record: " + text_at(bad, "file") + " " + text_at(bad, "reason") + "\n";
    }
    return out;
}

void add_serve_status(CLI::App& serve, const RootContext& context) {
    auto format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* status = serve.add_subcommand(
        "status",
        "Whether this install serves, where and how, and what each running server is doing now "
        "(asked over loopback with the admin token)");
    add_read_format(status, format);
    status->footer(
        "Reads the runtime records beside the config (config/servers/) and asks each running "
        "server GET /v1/admin/status. States: running, stale (its pid is gone -- '" +
        harness::printed_program() +
        " check --fix' removes the record), unresponsive (no answer, or another server "
        "answers). Creates nothing, and prints no token. Exit 0 whenever it answers.");
    status->callback([&context, format]() {
        std::filesystem::path config_path;
        try {
            config_path = harness::resolve_config_path(context.config_path);
        } catch (const std::exception& e) {
            say_note("serve status", e.what());
            throw CLI::RuntimeError(kUserError);
        }
        nlohmann::json document;
        try {
            document = serve_status_document(ServeStatusProbe{.config_path = config_path});
        } catch (const std::runtime_error& e) {
            say_note("serve status", e.what());
            throw CLI::RuntimeError(kUserError);
        }
        if (*format == ReadFormat::Json) {
            std::cout << document.dump(2) << "\n";
        } else {
            std::cout << render_serve_status(document, config_path);
        }
    });
}

}  // namespace apogee::commands
