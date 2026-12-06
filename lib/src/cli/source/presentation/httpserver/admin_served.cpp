#include "httpserver/admin_served.h"

#include <nlohmann/json.hpp>

#include "httpserver/served.h"

namespace apogee::httpserver {
namespace {

HttpResponse not_reloadable() {
    return to_response(HttpError{.status = 501,
                                 .message = "this server does not reload its config",
                                 .type = "not_implemented"});
}

}  // namespace

HttpResponse admin_reload(SnapshotHolder* holder, const HttpRequest& request) {
    if (holder == nullptr || !holder->reloads()) {
        return not_reloadable();
    }
    std::string trigger = "route";
    if (!request.body.empty()) {
        const nlohmann::json body = nlohmann::json::parse(request.body, nullptr, false);
        const nlohmann::json asked =
            body.is_object() ? body.value("trigger", nlohmann::json("route")) : nlohmann::json();
        if (!asked.is_string() || (asked != "route" && asked != "cli" && asked != "verb")) {
            return error_response(400, "trigger takes route, cli or verb");
        }
        trigger = asked.get<std::string>();
    }
    const ReloadReport report = holder->reload(trigger);
    nlohmann::json body = to_json(report);
    if (report.refused.has_value()) {
        return to_response(HttpError{.status = 409,
                                     .message = *report.refused,
                                     .type = "config_refused",
                                     .extra = nlohmann::json{{"reload", std::move(body)}}});
    }
    body["object"] = "reload";
    return json_response(200, body);
}

HttpResponse admin_served(const SnapshotHolder* holder) {
    if (holder == nullptr) {
        return not_reloadable();
    }
    return json_response(200, served_document(*holder));
}

}  // namespace apogee::httpserver
