#include "cli/serve_reload.h"

#include <iostream>
#include <memory>
#include <stdexcept>
#include <utility>

#include "cli/helpers.h"
#include "cli/notes.h"
#include "contracts/cancellation.h"
#include "contracts/paths.h"
#include "httpserver/admin_auth.h"
#include "machine/json_reporter.h"

namespace apogee::commands {
namespace {

constexpr std::chrono::seconds kConnectTimeout{2};

/// Asks the server `record` names to reload.
ServerReload ask_reload(const runtime::ServeRecord& record, const std::optional<std::string>& token,
                        backends::HttpTransport& transport, const ServeReloadProbe& probe) {
    ServerReload out{.record = record};
    if (!token.has_value()) {
        out.problem =
            "cannot ask " + record.address.url + ": there is no admin token beside the config";
        return out;
    }
    backends::HttpRequest request;
    request.method = "POST";
    request.url = record.admin.url + "/reload";
    request.headers.push_back({.name = "Authorization", .value = "Bearer " + *token});
    request.headers.push_back({.name = "Content-Type", .value = "application/json"});
    request.body = nlohmann::json{{"trigger", probe.trigger}}.dump();
    request.connect_timeout = kConnectTimeout;
    request.timeout = probe.timeout;
    request.follow_redirects = false;
    request.no_proxy = true;
    request.max_body_bytes = std::size_t{1} << 20U;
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
    if (response.status == 409 && body.is_object() && body.contains("error") &&
        body.at("error").is_object()) {
        const nlohmann::json& error = body.at("error");
        out.refused = error.value("message", std::string{"the file was refused"});
        if (const auto report = error.find("reload");
            report != error.end() && report->is_object()) {
            out.report = *report;
        }
        return out;
    }
    if (!response.ok() || !body.is_object() || !body.contains("reloaded")) {
        out.problem = "the server on " + record.address.url + " answered " +
                      std::to_string(response.status) +
                      (response.status == 404 ? " (a server older than serve reload)" : "");
        return out;
    }
    out.report = body;
    return out;
}

std::string value_words(const nlohmann::json& value) {
    return value.is_null() ? std::string{"(none)"} : value.dump();
}

}  // namespace

std::vector<ServerReload> reload_servers(const ServeReloadProbe& probe) {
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
    std::vector<ServerReload> out;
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
        out.push_back(ask_reload(entry.record, token, *transport, probe));
    }
    return out;
}

std::string render_reload(const nlohmann::json& report) {
    if (report.value("refused", nlohmann::json()).is_object()) {
        return "refused: " + report.at("refused").value("why", std::string{}) +
               " -- still serving the old set\n";
    }
    std::string out;
    for (const nlohmann::json& field : report.value("applied", nlohmann::json::array())) {
        out += "applied " + field.value("field", std::string{});
        out += field.value("redacted", false)
                   ? " (a secret; not shown)\n"
                   : ": " + value_words(field.value("from", nlohmann::json())) + " -> " +
                         value_words(field.value("to", nlohmann::json())) + "\n";
    }
    for (const nlohmann::json& field : report.value("held_by_flag", nlohmann::json::array())) {
        out += "held by " + field.value("flag", std::string{}) + ": " +
               field.value("field", std::string{}) + "\n";
    }
    const nlohmann::json restart = report.value("needs_restart", nlohmann::json::array());
    for (const nlohmann::json& field : restart) {
        out += "needs a restart: " + field.value("field", std::string{}) + " -- " +
               field.value("why", std::string{}) + "\n";
    }
    if (out.empty()) {
        return "nothing changed\n";
    }
    if (restart.empty()) {
        out += "nothing else differs\n";
    }
    return out;
}

void add_serve_reload(CLI::App& serve, const RootContext& context) {
    auto format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* reload = serve.add_subcommand(
        "reload",
        "Apply the config file to the running server now -- a hand edit's way in -- and say "
        "what it applied, what it holds by a flag, and what needs a restart");
    add_read_format(reload, format);
    reload->footer(
        "Asks each running server for this install POST /v1/admin/reload over loopback with "
        "the admin token, as 'serve status' asks its status. A file the server would not start "
        "on is refused: the server keeps serving what it had, and this exits non-zero. A "
        "config verb run while a server runs applies its change on its own; this is for hand "
        "edits and scripts. On POSIX, SIGHUP reloads a server whose stderr is not a terminal.");
    reload->callback([&context, format]() {
        std::filesystem::path config_path;
        try {
            config_path = harness::resolve_config_path(context.config_path);
        } catch (const std::exception& e) {
            say_note("serve reload", e.what());
            throw CLI::RuntimeError(kUserError);
        }
        std::vector<ServerReload> answers;
        try {
            answers = reload_servers(ServeReloadProbe{.config_path = config_path});
        } catch (const std::runtime_error& e) {
            say_note("serve reload", e.what());
            throw CLI::RuntimeError(kUserError);
        }
        if (answers.empty()) {
            say_note("serve reload", "no server is running for this install (" +
                                         config_path.parent_path().string() + ")");
            throw CLI::RuntimeError(kUserError);
        }
        bool failed = false;
        nlohmann::json documents = nlohmann::json::array();
        for (const ServerReload& answer : answers) {
            const std::string who =
                "pid " + std::to_string(answer.record.pid) + " on " + answer.record.address.url;
            if (!answer.problem.empty()) {
                say_note("serve reload", answer.problem);
                failed = true;
                continue;
            }
            if (!answer.refused.empty()) {
                say_note("serve reload", who + " refused the file: " + answer.refused);
                failed = true;
            }
            if (*format == ReadFormat::Json) {
                documents.push_back(answer.report.value_or(nlohmann::json()));
            } else if (answer.report.has_value()) {
                std::cout << (answers.size() > 1 ? who + "\n" : std::string{})
                          << render_reload(*answer.report);
            }
        }
        if (*format == ReadFormat::Json && !documents.empty()) {
            // One server, its document as the route returned it; several, a
            // list of them in record order.
            std::cout << (documents.size() == 1 ? documents.front() : documents).dump(2) << "\n";
        }
        if (failed) {
            throw CLI::RuntimeError(kUserError);
        }
    });
}

}  // namespace apogee::commands
