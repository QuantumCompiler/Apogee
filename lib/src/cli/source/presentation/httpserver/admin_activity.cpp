#include "httpserver/admin_activity.h"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace apogee::httpserver {
namespace {

nlohmann::json when(const std::optional<std::chrono::system_clock::time_point>& at) {
    return at.has_value() ? nlohmann::json(format_utc(*at)) : nlohmann::json();
}

nlohmann::json text_or_null(const std::string& text) {
    return text.empty() ? nlohmann::json() : nlohmann::json(text);
}

nlohmann::json in_flight_json(const InFlightView& entry) {
    nlohmann::json out{{"method", entry.method},
                       {"route", entry.route},
                       {"backend", text_or_null(entry.backend)},
                       {"session_id", text_or_null(entry.session_id)},
                       {"state", entry.state},
                       {"started", format_utc(entry.started)}};
    if (entry.place.has_value()) {
        out["place"] = *entry.place;
    }
    if (entry.state == "waiting") {
        out["question"] = {{"kind", entry.question_kind}, {"tool", text_or_null(entry.tool)}};
    }
    return out;
}

}  // namespace

nlohmann::json activity_document(const ActivityDocument& table,
                                 const secrets::DeviceRegistry* devices,
                                 const SessionStore& sessions) {
    // What is still paired, by kind and name: a revoked credential's row
    // stays, marked, with its counts.
    std::set<std::string, std::less<>> paired;
    if (devices != nullptr) {
        for (const secrets::DeviceView& view : devices->list()) {
            paired.insert(std::string{view.is_app() ? kCallerApp : kCallerDevice} + ":" +
                          view.name);
        }
    }
    std::map<std::string, SessionSummary, std::less<>> live;
    for (SessionSummary& summary : sessions.list()) {
        std::string id = summary.id;
        live.emplace(std::move(id), std::move(summary));
    }

    nlohmann::json rows = nlohmann::json::array();
    for (const ActivityRowView& row : table.rows) {
        const bool credential = row.kind == kCallerDevice || row.kind == kCallerApp;
        nlohmann::json in_flight = nlohmann::json::array();
        std::set<std::string, std::less<>> busy;
        for (const InFlightView& entry : row.in_flight) {
            in_flight.push_back(in_flight_json(entry));
            if (!entry.session_id.empty()) {
                busy.insert(entry.session_id);
            }
        }
        nlohmann::json row_sessions = nlohmann::json::array();
        for (const auto& [id, backend] : row.sessions) {
            const auto found = live.find(id);
            if (found == live.end()) {
                continue;  // left memory: a live session only
            }
            row_sessions.push_back({{"session_id", id},
                                    {"backend", found->second.backend},
                                    {"turns", found->second.turns},
                                    {"last_active", format_utc(found->second.last_active)},
                                    {"state", busy.contains(id) ? "running" : "idle"}});
        }
        nlohmann::json backends = nlohmann::json::array();
        for (const BackendCountsView& counts : row.backends) {
            backends.push_back({{"name", counts.name},
                                {"requests", counts.requests},
                                {"prompt_tokens", counts.prompt_tokens},
                                {"completion_tokens", counts.completion_tokens},
                                {"estimated",
                                 {{"prompt_tokens", counts.estimated_prompt_tokens},
                                  {"completion_tokens", counts.estimated_completion_tokens}}},
                                {"last_used", when(counts.last_used)}});
        }
        nlohmann::json tools = nlohmann::json::object();
        for (const auto& [name, count] : row.tools) {
            tools[name] = count;
        }
        nlohmann::json out{
            {"key", row.key},
            {"kind", row.kind},
            {"name", text_or_null(row.name)},
            {"revoked", credential && devices != nullptr &&
                            !paired.contains(std::string{row.kind} + ":" + row.name)},
            {"addresses", row.addresses},
            {"connected", row.connected},
            {"connected_since", when(row.connected_since)},
            {"last_seen", when(row.last_seen)},
            {"in_flight", std::move(in_flight)},
            {"sessions", std::move(row_sessions)},
            {"requests",
             {{"ok", row.requests.ok},
              {"refused", row.requests.refused},
              {"failed", row.requests.failed},
              {"cancelled", row.requests.cancelled}}},
            {"backends", std::move(backends)},
            {"tools", std::move(tools)}};
        if (row.key == kAnonymousOthers) {
            out["folded"] = row.folded;
        }
        rows.push_back(std::move(out));
    }
    return nlohmann::json{{"object", "activity"},
                          {"since", format_utc(table.since)},
                          {"window_seconds", table.window.count()},
                          {"rows", std::move(rows)}};
}

HttpResponse admin_activity(const ActivityTable* table, const secrets::DeviceRegistry* devices,
                            const SessionStore& sessions) {
    if (table == nullptr) {
        return error_response(501, "this plane keeps no activity table -- serve keeps one");
    }
    return json_response(200, activity_document(table->snapshot(), devices, sessions));
}

}  // namespace apogee::httpserver
