#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <string>

#include "httpserver/handler.h"
#include "httpserver/http_types.h"
#include "httpserver/jobs.h"
#include "httpserver/serve_counters.h"

/// `GET /v1/admin/status` (62a): what the running server is doing now,
/// behind the admin bearer like every `/v1/admin/` route.
///
/// Counts and states only: the instance id, start time and uptime, the
/// version, each served backend with its load state, the live session count,
/// open connections and requests in flight, and running admin jobs. No path,
/// no pid and no config value -- those are the runtime record's, read on the
/// server's own machine -- and no session id, message or person.
namespace apogee::httpserver {

/// Who this server is, set by `serve` before the admin plane is built.
struct ServerFacts {
    /// The instance id the runtime record names: what tells this server from
    /// any other process on a reused pid.
    std::string instance{};
    std::chrono::system_clock::time_point started{};
    std::string version{};
    /// The listener's counters; null reads as zero (a plane with no
    /// listener, as in a test).
    const ServeCounters* counters = nullptr;
};

/// A served backend's load state, as the route says it: `loaded`,
/// `not_loaded` (a local model that loads on first use), `loading`,
/// `error`, or `nothing_to_load` (a backend that reports no load state -- a
/// cloud API).
[[nodiscard]] std::string backend_load_state(const harness::Harness& harness,
                                             const std::string& backend);

/// The route's document at `now`.
[[nodiscard]] nlohmann::json server_status_document(const ServerFacts& facts, Handler& plane,
                                                    const JobRegistry& jobs,
                                                    std::chrono::system_clock::time_point now);

/// `GET /v1/admin/status`.
[[nodiscard]] HttpResponse admin_status(const ServerFacts& facts, Handler& plane,
                                        const JobRegistry& jobs);

}  // namespace apogee::httpserver
