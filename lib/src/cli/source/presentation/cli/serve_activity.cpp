#include "cli/serve_activity.h"

#include <algorithm>
#include <cctype>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <utility>

#include "cli/helpers.h"
#include "cli/notes.h"
#include "contracts/cancellation.h"
#include "contracts/paths.h"
#include "contracts/suggested_command.h"
#include "httpserver/admin_auth.h"

namespace apogee::commands {
namespace {

constexpr std::chrono::seconds kConnectTimeout{2};
constexpr std::chrono::seconds kTotalTimeout{5};

/// Asks the server `record` names `GET <admin url>/activity`.
ServerActivity ask(const runtime::ServeRecord& record, const std::optional<std::string>& token,
                   backends::HttpTransport& transport) {
    ServerActivity out{.record = record};
    if (!token.has_value()) {
        out.problem =
            "cannot ask " + record.address.url + ": there is no admin token beside the config";
        return out;
    }
    backends::HttpRequest request;
    request.method = "GET";
    request.url = record.admin.url + "/activity";
    request.headers.push_back({.name = "Authorization", .value = "Bearer " + *token});
    request.connect_timeout = kConnectTimeout;
    request.timeout = kTotalTimeout;
    request.follow_redirects = false;
    request.no_proxy = true;
    request.max_body_bytes = std::size_t{8} << 20U;
    if (record.address.scheme == "https") {
        if (record.address.pin.empty()) {
            out.problem =
                "cannot ask " + record.address.url + ": the record names no TLS pin to trust it by";
            return out;
        }
        request.pinned_public_key = record.address.pin;
    }
    backends::HttpResponse response;
    try {
        const harness::CancellationToken never;
        response = transport.send(request, nullptr, never);
    } catch (const std::exception& e) {
        out.problem = "no answer on " + record.address.url + " (" + e.what() + ")";
        return out;
    }
    if (response.status == 401) {
        out.problem = "the server on " + record.address.url + " refused this install's admin token";
        return out;
    }
    const nlohmann::json body = nlohmann::json::parse(response.body, nullptr, false);
    if (!response.ok() || !body.is_object() || body.value("object", std::string{}) != "activity") {
        out.problem = "the server on " + record.address.url + " answered " +
                      std::to_string(response.status) +
                      (response.status == 404 ? " (a server older than serve activity)" : "");
        return out;
    }
    out.body = response.body;
    return out;
}

std::string lower(std::string_view text) {
    std::string out{text};
    std::ranges::transform(out, out.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string text_at(const nlohmann::json& object, const char* key) {
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string{};
}

std::int64_t number_at(const nlohmann::json& object, const char* key) {
    const auto found = object.find(key);
    return found != object.end() && found->is_number_integer() ? found->get<std::int64_t>() : 0;
}

/// One row's line.
std::string row_line(const nlohmann::json& row) {
    std::string out = text_at(row, "key");
    if (row.value("revoked", false)) {
        out += " (revoked)";
    }
    if (row.value("connected", false)) {
        out += "  connected since " + text_at(row, "connected_since");
    } else {
        out += "  not connected";
    }
    const std::string last = text_at(row, "last_seen");
    if (!last.empty()) {
        out += ", last seen " + last;
    }
    std::string from;
    for (const nlohmann::json& address : row.value("addresses", nlohmann::json::array())) {
        from += (from.empty() ? "" : ", ") + address.get<std::string>();
    }
    if (!from.empty()) {
        out += "  from " + from;
    }
    if (row.contains("folded")) {
        out += "  (" + std::to_string(number_at(row, "folded")) + " addresses folded)";
    }
    const nlohmann::json requests = row.value("requests", nlohmann::json::object());
    out += "  requests " + std::to_string(number_at(requests, "ok")) + " ok, " +
           std::to_string(number_at(requests, "refused")) + " refused, " +
           std::to_string(number_at(requests, "failed")) + " failed, " +
           std::to_string(number_at(requests, "cancelled")) + " cancelled";
    const std::size_t sessions = row.value("sessions", nlohmann::json::array()).size();
    if (sessions > 0) {
        out += "  sessions " + std::to_string(sessions);
    }
    for (const nlohmann::json& backend : row.value("backends", nlohmann::json::array())) {
        const nlohmann::json estimated = backend.value("estimated", nlohmann::json::object());
        const std::int64_t reported =
            number_at(backend, "prompt_tokens") + number_at(backend, "completion_tokens");
        const std::int64_t guessed =
            number_at(estimated, "prompt_tokens") + number_at(estimated, "completion_tokens");
        out += "  " + text_at(backend, "name") + " " +
               std::to_string(number_at(backend, "requests")) + " requests, " +
               std::to_string(reported) + " tokens";
        if (guessed > 0) {
            out += " + ~" + std::to_string(guessed) + " estimated";
        }
    }
    std::string tools;
    const nlohmann::json counted = row.value("tools", nlohmann::json::object());
    for (const auto& [name, count] : counted.items()) {
        tools +=
            (tools.empty() ? "" : ", ") + name + " " + std::to_string(count.get<std::int64_t>());
    }
    if (!tools.empty()) {
        out += "  tools " + tools;
    }
    return out + "\n";
}

std::string in_flight_line(const nlohmann::json& entry) {
    std::string out = "  in flight: " + text_at(entry, "method") + " " + text_at(entry, "route");
    if (const std::string backend = text_at(entry, "backend"); !backend.empty()) {
        out += " on " + backend;
    }
    if (const std::string session = text_at(entry, "session_id"); !session.empty()) {
        out += ", session " + session;
    }
    out += ", " + text_at(entry, "state");
    if (entry.contains("place")) {
        out += " (place " + std::to_string(number_at(entry, "place")) + ")";
    }
    if (const auto question = entry.find("question"); question != entry.end()) {
        out += " (" + text_at(*question, "kind") +
               (text_at(*question, "tool").empty() ? "" : " for " + text_at(*question, "tool")) +
               ")";
    }
    return out + " since " + text_at(entry, "started") + "\n";
}

}  // namespace

std::vector<ServerActivity> read_activity(const ServeActivityProbe& probe) {
    const runtime::RecordsRead read = runtime::read_records(probe.config_path);
    if (!read.error.empty()) {
        throw std::runtime_error(read.error);
    }
    const runtime::ProcessProbe running =
        probe.running ? probe.running : runtime::running_processes();
    std::unique_ptr<backends::HttpTransport> owned;
    backends::HttpTransport* transport = probe.transport;
    std::optional<std::string> token;
    bool token_read = false;
    std::vector<ServerActivity> out;
    for (const runtime::RecordsRead::Entry& entry : read.records) {
        if (runtime::is_stale(entry.record, running)) {
            continue;
        }
        // The token is read once, without creating one, and only when a
        // live server is there to ask.
        if (!token_read) {
            token = httpserver::read_admin_token(probe.config_path);
            token_read = true;
        }
        if (transport == nullptr) {
            owned = std::make_unique<backends::CurlTransport>();
            transport = owned.get();
        }
        out.push_back(ask(entry.record, token, *transport));
    }
    return out;
}

std::optional<nlohmann::json> narrow_activity(const nlohmann::json& document,
                                              std::string_view name) {
    const std::string wanted = lower(name);
    nlohmann::json rows = nlohmann::json::array();
    for (const nlohmann::json& row : document.value("rows", nlohmann::json::array())) {
        if (lower(text_at(row, "name")) == wanted || lower(text_at(row, "key")) == wanted) {
            rows.push_back(row);
        }
    }
    if (rows.empty()) {
        return std::nullopt;
    }
    nlohmann::json out = document;
    out["rows"] = std::move(rows);
    return out;
}

std::string render_activity(const nlohmann::json& document) {
    std::string out = "activity since " + text_at(document, "since") + "\n";
    const nlohmann::json rows = document.value("rows", nlohmann::json::array());
    if (rows.empty()) {
        return out + "no caller yet\n";
    }
    for (const bool connected : {true, false}) {
        for (const nlohmann::json& row : rows) {
            if (row.value("connected", false) != connected) {
                continue;
            }
            out += row_line(row);
            for (const nlohmann::json& entry : row.value("in_flight", nlohmann::json::array())) {
                out += in_flight_line(entry);
            }
        }
    }
    return out;
}

int run_serve_activity(const ServeActivityProbe& probe, const std::string& name, ReadFormat format,
                       std::ostream& out) {
    std::vector<ServerActivity> answers;
    try {
        answers = read_activity(probe);
    } catch (const std::runtime_error& e) {
        say_note("serve activity", e.what());
        return kUserError;
    }
    if (answers.empty()) {
        say_note("serve activity", "no server is running for this install (" +
                                       probe.config_path.parent_path().string() + ")");
        return kUserError;
    }
    bool failed = false;
    bool matched = false;
    std::vector<std::string> outputs;
    for (const ServerActivity& answer : answers) {
        if (!answer.problem.empty()) {
            say_note("serve activity", answer.problem);
            failed = true;
            continue;
        }
        if (name.empty() && format == ReadFormat::Json) {
            // The route's body, unchanged: the twin prints what it returns.
            outputs.push_back(answer.body);
            matched = true;
            continue;
        }
        nlohmann::json document = nlohmann::json::parse(answer.body);
        if (!name.empty()) {
            std::optional<nlohmann::json> narrowed = narrow_activity(document, name);
            if (!narrowed.has_value()) {
                continue;
            }
            document = std::move(*narrowed);
        }
        matched = true;
        outputs.push_back(format == ReadFormat::Json ? document.dump() : render_activity(document));
    }
    if (!name.empty() && !matched && !failed) {
        say_note("serve activity",
                 "no row named '" + name + "' on the running server -- '" +
                     harness::render(harness::SuggestedCommand{.verbs = {"devices", "list"}}) +
                     "' names the paired devices, and '" +
                     harness::render(harness::SuggestedCommand{.verbs = {"apps", "list"}}) +
                     "' the apps");
        return kUserError;
    }
    if (format == ReadFormat::Json && outputs.size() > 1) {
        // Several servers on one install: a list of their documents, in
        // record order, as serve reload lists its answers.
        std::string list = "[";
        for (std::size_t index = 0; index < outputs.size(); ++index) {
            list += (index == 0 ? "" : ",") + outputs[index];
        }
        outputs = {list + "]"};
    }
    for (std::size_t index = 0; index < outputs.size(); ++index) {
        const std::string& text = outputs[index];
        out << (index == 0 ? "" : "\n") << text << (text.ends_with('\n') ? "" : "\n");
    }
    return failed ? kUserError : 0;
}

void add_serve_activity(CLI::App& serve, const RootContext& context) {
    auto format = std::make_shared<ReadFormat>(ReadFormat::Text);
    auto name = std::make_shared<std::string>();
    CLI::App* activity = serve.add_subcommand(
        "activity",
        "Who is connected to the running server, from where, doing what, and how much each "
        "device, app and caller has used since it started -- metadata, never contents");
    activity
        ->add_option("name", *name,
                     "One row: a device's or app's name, or a row's key (admin, "
                     "anonymous:<address>)")
        ->type_name(kDeviceValue);
    add_read_format(activity, format);
    activity->footer(
        "Asks each running server for this install GET /v1/admin/activity over loopback with "
        "the admin token, as 'serve status' asks its status; --output-format json prints the "
        "route's document as it came. A row per credential -- each paired device and app, the "
        "admin token, each anonymous address -- with its addresses, whether it is connected "
        "(a request open, or one within 5 minutes), its requests in flight, its live sessions, "
        "its requests by outcome, its tokens per backend (reported, or estimated where the "
        "backend reports none) and the names of the tools it ran. Kept in memory for the "
        "server's run. It never holds a message, an answer, a title or a tool's arguments; "
        "whoever controls this Mac can still read its disk, where served transcripts are saved "
        "as chat saves them. Behind a reverse proxy every remote row shows the proxy's "
        "address.");
    activity->callback([&context, format, name]() {
        std::filesystem::path config_path;
        try {
            config_path = harness::resolve_config_path(context.config_path);
        } catch (const std::exception& e) {
            say_note("serve activity", e.what());
            throw CLI::RuntimeError(kUserError);
        }
        const int code = run_serve_activity(ServeActivityProbe{.config_path = config_path}, *name,
                                            *format, std::cout);
        if (code != 0) {
            throw CLI::RuntimeError(code);
        }
    });
}

}  // namespace apogee::commands
