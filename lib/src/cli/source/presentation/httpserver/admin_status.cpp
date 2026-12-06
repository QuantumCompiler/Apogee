#include "httpserver/admin_status.h"

#include <algorithm>
#include <cstdint>
#include <optional>

#include "httpserver/served.h"
#include "httpserver/session.h"

namespace apogee::httpserver {

std::string backend_load_state(const harness::Harness& harness, const std::string& backend) {
    const std::optional<harness::StatusEvent> status = harness.model_status(backend);
    if (!status.has_value()) {
        return "nothing_to_load";
    }
    if (status->phase == harness::StatusEvent::Phase::Error) {
        return "error";
    }
    if (status->type == harness::StatusEvent::Type::ModelReady) {
        return "loaded";
    }
    if (status->type == harness::StatusEvent::Type::ModelLoading) {
        return status->phase == harness::StatusEvent::Phase::Start ? "loading" : "not_loaded";
    }
    return "nothing_to_load";
}

nlohmann::json server_status_document(const ServerFacts& facts, Handler& plane,
                                      const JobRegistry& jobs,
                                      std::chrono::system_clock::time_point now) {
    nlohmann::json backends = nlohmann::json::array();
    const std::shared_ptr<const ServedSnapshot> served = plane.snapshot();
    const HandlerOptions& options = served->options;
    for (const std::string& name : options.served) {
        backends.push_back({{"name", name},
                            {"default", name == options.default_backend},
                            {"state", backend_load_state(*served->engine, name)}});
    }
    std::int64_t running = 0;
    for (const JobRecord& job : jobs.list()) {
        if (job.status == JobStatus::Running) {
            ++running;
        }
    }
    const std::int64_t uptime = std::max<std::int64_t>(
        0, std::chrono::duration_cast<std::chrono::seconds>(now - facts.started).count());
    const std::int64_t open =
        facts.counters == nullptr ? 0 : facts.counters->open_connections.load();
    const std::int64_t in_flight = facts.counters == nullptr ? 0 : facts.counters->in_flight.load();
    return nlohmann::json{{"instance", facts.instance},
                          {"started", format_utc(facts.started)},
                          {"uptime_seconds", uptime},
                          {"version", facts.version},
                          {"backends", std::move(backends)},
                          {"sessions", {{"live", plane.sessions().size()}}},
                          {"connections", {{"open", open}, {"in_flight", in_flight}}},
                          {"jobs", {{"running", running}}}};
}

HttpResponse admin_status(const ServerFacts& facts, Handler& plane, const JobRegistry& jobs) {
    return json_response(
        200, server_status_document(facts, plane, jobs, std::chrono::system_clock::now()));
}

}  // namespace apogee::httpserver
