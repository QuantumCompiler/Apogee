#include "httpserver/admin_training.h"

#include <nlohmann/json.hpp>

#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

#include "operations/pipeline_events.h"
#include "operations/training_reads.h"
#include "training/manifest.h"

namespace apogee::httpserver {

HttpResponse admin_training_status(const AdminConfigContext& /*context*/) {
    // The CLI's `train status --output-format json`, byte for byte (37f).
    return json_response(200, operations::training_status_document());
}

HttpResponse admin_list_training_runs(const AdminConfigContext& /*context*/,
                                      const HttpRequest& request) {
    const std::string kind = request.query_value("kind");
    if (!kind.empty() && kind != "run" && kind != "pipeline") {
        return error_response(400, "kind must be run or pipeline");
    }
    // With `kind=pipeline`, `train pipeline status --output-format json`
    // byte for byte (55h).
    return json_response(200, operations::training_runs_document(kind));
}

HttpResponse admin_get_training_run(const AdminConfigContext& context, std::string_view id) {
    if (!training::valid_run_id(id)) {
        return error_response(400, "'" + std::string{id} + "' is not a run id");
    }
    // A pipeline's: `train pipeline status <id> --output-format json`,
    // byte for byte (55h) -- its `resume` naming the spec from the config on
    // disk, as the command reads it (57h).
    std::string error;
    std::optional<nlohmann::json> document = operations::training_run_document(
        id, operations::config_for_reads(context.config_path), error);
    if (!error.empty()) {
        // There and unreadable is said, never a 404 (57h).
        return error_response(500, "the pipeline run is unreadable: " + error);
    }
    if (!document.has_value()) {
        return error_response(404, "no run or pipeline '" + std::string{id} + "'");
    }
    return json_response(200, std::move(*document));
}

HttpResponse admin_pipeline_events(const HttpRequest& request, std::string_view id) {
    std::int64_t after = 0;
    if (request.has_query("after")) {
        const std::string text = request.query_value("after");
        const char* const end = text.data() + text.size();
        const auto [ptr, code] = std::from_chars(text.data(), end, after);
        if (text.empty() || code != std::errc{} || ptr != end) {
            return error_response(400, "after is a seq, 0 or more: '" + text + "'");
        }
    }
    operations::PipelineEventsReplay replay = operations::pipeline_events_replay(id, after);
    if (!replay.refusal.empty()) {
        return error_response(replay.unknown ? 404 : 400, replay.refusal);
    }
    HttpResponse response;
    response.status = 200;
    response.content_type = "application/x-ndjson";
    response.body = std::move(replay.body);
    return response;
}

HttpResponse admin_training_cycle(const AdminConfigContext& context) {
    // `train cycle status --output-format json`, byte for byte (55h).
    std::string error;
    nlohmann::json document = operations::training_cycle_document(
        operations::config_for_reads(context.config_path), error);
    if (!error.empty()) {
        return error_response(500, "the cycle history is unreadable: " + error);
    }
    // Before the first pass: the empty history, recorded false (65a).
    return json_response(200, std::move(document));
}

HttpResponse admin_list_training_versions(const AdminConfigContext& /*context*/,
                                          const HttpRequest& request) {
    // The CLI's `train versions --output-format json`, byte for byte (37f).
    const std::string backend = request.query_value("backend");
    std::optional<nlohmann::json> document = operations::training_versions_document(backend);
    if (!document.has_value()) {
        return error_response(404, "no version history for backend '" + backend + "'");
    }
    return json_response(200, std::move(*document));
}

}  // namespace apogee::httpserver
