#include "httpserver/mux.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <string>
#include <utility>

#include "contracts/suggested_command.h"
#include "contracts/utf8.h"
#include "httpserver/activity.h"
#include "httpserver/admin_activity.h"
#include "httpserver/admin_audit.h"
#include "httpserver/admin_auth.h"
#include "httpserver/admin_served.h"
#include "httpserver/admin_usage.h"
#include "httpserver/request_audit.h"

namespace apogee::httpserver {
namespace {

using RouteFn = HttpResponse (*)(Handler&, AdminHandler*, const HttpRequest&, const std::string&);

struct Route {
    const char* method;
    const char* pattern;
    bool admin;
    RouteFn call;
};

constexpr std::string_view kAdminPrefix = "/v1/admin";

/// The table. `tests/scripts/cmake/http_api_conformance.cmake` reads the method/pattern
/// pairs off these lines and requires each to be documented in
/// `documentation/reference/cli/http-api.md`, and each documented route to be
/// here -- so the reference a client author trusts cannot drift from the
/// routes that exist. Admin rows are only reachable through the gate.
constexpr std::array<Route, 118> kRoutes{{
    {"POST", "/v1/chat/completions", false,
     +[](Handler& h, AdminHandler*, const HttpRequest& r, const std::string&) {
         return h.chat_completions(r);
     }},
    {"POST", "/v1/completions", false,
     +[](Handler& h, AdminHandler*, const HttpRequest& r, const std::string&) {
         return h.completions(r);
     }},
    {"GET", "/v1/models", false,
     +[](Handler& h, AdminHandler*, const HttpRequest& r, const std::string&) {
         return h.list_models(r);
     }},
    {"GET", "/v1/model/status", false,
     +[](Handler& h, AdminHandler*, const HttpRequest& r, const std::string&) {
         return h.model_status(r);
     }},
    {"GET", "/health", false,
     +[](Handler& h, AdminHandler*, const HttpRequest& r, const std::string&) {
         return h.health(r);
     }},
    {"GET", "/v1/sessions", false,
     +[](Handler& h, AdminHandler*, const HttpRequest& r, const std::string&) {
         return h.list_sessions(r);
     }},
    {"GET", "/v1/sessions/{id}", false,
     +[](Handler& h, AdminHandler*, const HttpRequest& r, const std::string& id) {
         return h.get_session(r, id);
     }},
    {"DELETE", "/v1/sessions/{id}", false,
     +[](Handler& h, AdminHandler*, const HttpRequest& r, const std::string& id) {
         return h.delete_session(r, id);
     }},
    // --- the control plane ------------------------------------------------
    {"GET", "/v1/admin/backends", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->list_backends(r);
     }},
    {"POST", "/v1/admin/backends", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->create_backend(r);
     }},
    {"POST", "/v1/admin/backends/default", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->set_default(r);
     }},
    {"POST", "/v1/admin/backends/default-embedding", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->set_default_embedding(r);
     }},
    {"POST", "/v1/admin/backends/default-extraction", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->set_default_extraction(r);
     }},
    {"POST", "/v1/admin/backends/default-vision", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->set_default_vision(r);
     }},
    {"POST", "/v1/admin/backends/default-transcription", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->set_default_transcription(r);
     }},
    {"POST", "/v1/admin/backends/default-utility", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->set_default_utility(r);
     }},
    {"GET", "/v1/admin/backends/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->get_backend(r, id);
     }},
    {"DELETE", "/v1/admin/backends/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->delete_backend(r, id);
     }},
    {"POST", "/v1/admin/backends/{id}/rename", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->rename_backend(r, id);
     }},
    {"PATCH", "/v1/admin/backends/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->set_backend_fields(r, id);
     }},
    {"PUT", "/v1/admin/config/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->put_config_value(r, id);
     }},
    {"POST", "/v1/admin/config/format", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->format_config(r);
     }},
    {"GET", "/v1/admin/mcp-servers", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->list_mcp_servers(r);
     }},
    {"POST", "/v1/admin/mcp-servers", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->create_mcp_server(r);
     }},
    {"GET", "/v1/admin/mcp-servers/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->get_mcp_server(r, id);
     }},
    {"DELETE", "/v1/admin/mcp-servers/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->delete_mcp_server(r, id);
     }},
    {"PUT", "/v1/admin/mcp-servers/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->set_mcp_server_enabled(r, id);
     }},
    {"GET", "/v1/admin/agents", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->list_agents(r);
     }},
    {"POST", "/v1/admin/agents", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->create_agent(r);
     }},
    {"GET", "/v1/admin/agents/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->get_agent(r, id);
     }},
    {"PUT", "/v1/admin/agents/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->put_agent(r, id);
     }},
    {"DELETE", "/v1/admin/agents/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->delete_agent(r, id);
     }},
    // The symphonies slice (27q): the twins of create, edit and delete, and
    // the reads list and show serve; play stays on the command line.
    {"GET", "/v1/admin/symphonies", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->list_symphonies(r);
     }},
    {"POST", "/v1/admin/symphonies", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->create_symphony(r);
     }},
    {"GET", "/v1/admin/symphonies/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->get_symphony(r, id);
     }},
    {"PUT", "/v1/admin/symphonies/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->put_symphony(r, id);
     }},
    {"DELETE", "/v1/admin/symphonies/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->delete_symphony(r, id);
     }},
    {"POST", "/v1/admin/knowledge", true,
     +[](Handler& h, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->create_knowledge(h, r);
     }},
    {"POST", "/v1/admin/knowledge/capture", true,
     +[](Handler& h, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->capture_knowledge(h, r);
     }},
    {"POST", "/v1/admin/knowledge/refine", true,
     +[](Handler& h, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->refine_knowledge(h, r);
     }},
    {"POST", "/v1/admin/knowledge/reindex", true,
     +[](Handler& h, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->reindex_knowledge(h, r);
     }},
    {"GET", "/v1/admin/knowledge", true,
     +[](Handler& h, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->list_knowledge(h, r);
     }},
    // The literal knowledge paths above are matched before the `{id}` rows,
    // so `capture`, `refine` and `reindex` are never read as record ids.
    {"GET", "/v1/admin/knowledge/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->get_knowledge(r, id);
     }},
    {"PATCH", "/v1/admin/knowledge/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->patch_knowledge(r, id);
     }},
    {"DELETE", "/v1/admin/knowledge/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->delete_knowledge(r, id);
     }},
    // The knowledge graph over a collection or a named graph -- `{id}` is
    // resolved graphs-first. It sits mid-path, which the matcher handles
    // segment by segment; the fixed tails keep `build`, `stats`, `entity`,
    // `communities` and `dedupe` distinct from the bare `DELETE`.
    {"POST", "/v1/admin/graph/{id}/build", true,
     +[](Handler& h, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->build_graph(h, r, id);
     }},
    {"GET", "/v1/admin/graph/{id}/stats", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->graph_stats(r, id);
     }},
    {"GET", "/v1/admin/graph/{id}/entity", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->graph_entity(r, id);
     }},
    // Navigation (27l): reads only, the `graph` verbs' JSON documents.
    {"GET", "/v1/admin/graph/{id}/path", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->graph_path(r, id);
     }},
    {"GET", "/v1/admin/graph/{id}/explain", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->graph_explain(r, id);
     }},
    {"GET", "/v1/admin/graph/{id}/neighbors", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->graph_neighbors(r, id);
     }},
    {"GET", "/v1/admin/graph/{id}/query", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->graph_query(r, id);
     }},
    {"POST", "/v1/admin/graph/{id}/communities", true,
     +[](Handler& h, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->build_communities(h, r, id);
     }},
    {"GET", "/v1/admin/graph/{id}/communities", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->list_communities(r, id);
     }},
    {"POST", "/v1/admin/graph/{id}/dedupe", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->dedupe_graph(r, id);
     }},
    {"DELETE", "/v1/admin/graph/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->delete_graph(r, id);
     }},
    {"PUT", "/v1/admin/embeddings/{id}/graph", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->set_graph_enabled(r, id);
     }},
    // The graphs: config slice -- named multi-collection graphs' entries;
    // the data lives behind /v1/admin/graph/{id}/* above.
    {"GET", "/v1/admin/graphs", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->list_graphs(r);
     }},
    {"POST", "/v1/admin/graphs", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->create_graph(r);
     }},
    {"GET", "/v1/admin/graphs/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->get_graph(r, id);
     }},
    {"PUT", "/v1/admin/graphs/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->put_graph(r, id);
     }},
    {"DELETE", "/v1/admin/graphs/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->delete_graph_config(r, id);
     }},
    // The suites: config slice (27d) -- the literal `default` first, so it
    // is never read as a suite's name on a POST.
    {"GET", "/v1/admin/suites", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->list_suites(r);
     }},
    {"POST", "/v1/admin/suites", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->create_suite(r);
     }},
    {"POST", "/v1/admin/suites/default", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->set_default_suite(r);
     }},
    {"GET", "/v1/admin/suites/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->get_suite(r, id);
     }},
    {"PUT", "/v1/admin/suites/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->put_suite(r, id);
     }},
    {"DELETE", "/v1/admin/suites/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->delete_suite(r, id);
     }},
    {"PUT", "/v1/admin/suites/{id}/members", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->set_suite_member(r, id);
     }},
    {"PUT", "/v1/admin/suites/{id}/consult", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->set_suite_consult(r, id);
     }},
    {"PUT", "/v1/admin/suites/{id}/validate", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->set_suite_validate(r, id);
     }},
    {"PUT", "/v1/admin/suites/{id}/orchestrate", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->set_suite_orchestrate(r, id);
     }},
    // The datasets slice: the literal paths first, so `synth` and `kits`
    // are never read as dataset names.
    {"GET", "/v1/admin/datasets", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->list_datasets(r);
     }},
    {"POST", "/v1/admin/datasets", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->create_dataset(r);
     }},
    {"POST", "/v1/admin/datasets/synth", true,
     +[](Handler& h, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->synth_dataset(h, r);
     }},
    {"GET", "/v1/admin/datasets/kits", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->list_kits(r);
     }},
    {"GET", "/v1/admin/datasets/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->get_dataset(r, id);
     }},
    {"DELETE", "/v1/admin/datasets/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->delete_dataset(r, id);
     }},
    // The training slice: reads only. `train run|eval|promote|rollback|setup`,
    // `pipeline run|resume`, `regime run` and `cycle run|halt|resume` have
    // no route by the track's constraint -- control is CLI-only. A
    // pipeline's events (65c) are a read: its log's replay.
    {"GET", "/v1/admin/training/status", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->training_status(r);
     }},
    {"GET", "/v1/admin/training/runs", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->list_training_runs(r);
     }},
    {"GET", "/v1/admin/training/runs/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->get_training_run(r, id);
     }},
    {"GET", "/v1/admin/training/versions", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->list_training_versions(r);
     }},
    {"GET", "/v1/admin/training/pipelines/{id}/events", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->pipeline_events(r, id);
     }},
    {"GET", "/v1/admin/training/cycle", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->training_cycle(r);
     }},
    // The tasks slice (27j): reads only, the training split. `task run`,
    // `resume`, `halt` and `cancel` have no route -- task control is
    // CLI-only.
    {"GET", "/v1/admin/tasks", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->list_tasks(r);
     }},
    {"GET", "/v1/admin/tasks/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->get_task(r, id);
     }},
    {"GET", "/v1/admin/permissions", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->list_permissions(r);
     }},
    {"PUT", "/v1/admin/permissions/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->put_permission(r, id);
     }},
    {"GET", "/v1/admin/allowed-hosts", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->list_allowed_hosts(r);
     }},
    {"PUT", "/v1/admin/allowed-hosts/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->put_allowed_host(r, id);
     }},
    {"DELETE", "/v1/admin/allowed-hosts/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->delete_allowed_host(r, id);
     }},
    {"GET", "/v1/admin/auth", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->list_credentials(r);
     }},
    {"PUT", "/v1/admin/auth/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->put_credential(r, id);
     }},
    {"DELETE", "/v1/admin/auth/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->clear_credential(r, id);
     }},
    {"GET", "/v1/admin/events", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->events_stream(r);
     }},
    // What the running server is doing (62a): counts and states, no path.
    {"GET", "/v1/admin/status", true,
     +[](Handler& h, AdminHandler* a, const HttpRequest&, const std::string&) {
         return admin_status(a->options().server, h, a->jobs());
     }},
    // Who is connected and what each credential is doing (62e): metadata,
    // never contents.
    {"GET", "/v1/admin/activity", true,
     +[](Handler& h, AdminHandler* a, const HttpRequest&, const std::string&) {
         return admin_activity(a->options().activity, a->options().devices, h.sessions());
     }},
    // Who changed, approved or used what (62f): the audit log, the twin of
    // `audit list --output-format json`.
    {"GET", "/v1/admin/audit", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& request, const std::string&) {
         return admin_audit(request, a->options().config_path);
     }},
    // What each person served used (63c): the twin of `usage
    // --output-format json`.
    {"GET", "/v1/admin/usage", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& request, const std::string&) {
         return admin_usage(request, a->options().config_path);
     }},
    // Reload the running server, and what it serves against the file (62b).
    {"POST", "/v1/admin/reload", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return admin_reload(a->options().served, r);
     }},
    {"GET", "/v1/admin/served", true,
     +[](Handler&, AdminHandler* a, const HttpRequest&, const std::string&) {
         return admin_served(a->options().served);
     }},
    {"GET", "/v1/admin/jobs", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->list_jobs(r);
     }},
    {"GET", "/v1/admin/jobs/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->get_job(r, id);
     }},
    {"DELETE", "/v1/admin/jobs/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->cancel_job(r, id);
     }},
    // The device slice (59a): views only, a name in the body, never the path.
    {"GET", "/v1/admin/devices", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->list_devices(r);
     }},
    {"POST", "/v1/admin/devices/revoke", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->revoke_device(r);
     }},
    // The app slice (59f), shaped as the device slice: a name in the body.
    {"GET", "/v1/admin/apps", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->list_apps(r);
     }},
    {"POST", "/v1/admin/apps/scope", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->scope_app(r);
     }},
    {"POST", "/v1/admin/apps/revoke", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->revoke_app(r);
     }},
    // What a local admin screen reads (62h): renames with both names in the
    // body, and the pending pairings as their own collection, so a device
    // named `pending` cannot collide with a route. Nothing here mints a code.
    {"POST", "/v1/admin/devices/rename", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->rename_device(r);
     }},
    {"POST", "/v1/admin/apps/rename", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->rename_app(r);
     }},
    // The people slice (63a): views, add, rename and access, remove. Adding
    // a person mints nothing; binding one stays on the server's terminal.
    {"GET", "/v1/admin/people", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->list_people(r);
     }},
    {"POST", "/v1/admin/people", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->add_person(r);
     }},
    {"PATCH", "/v1/admin/people/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& name) {
         return a->patch_person(r, name);
     }},
    {"DELETE", "/v1/admin/people/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& name) {
         return a->delete_person(r, name);
     }},
    {"GET", "/v1/admin/pairings", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->list_pairings(r);
     }},
    {"DELETE", "/v1/admin/pairings", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string&) {
         return a->cancel_pairings(r);
     }},
    {"DELETE", "/v1/admin/pairings/{id}", true,
     +[](Handler&, AdminHandler* a, const HttpRequest& r, const std::string& id) {
         return a->cancel_pairing(r, id);
     }},
}};

/// The harness plane (59a): every row behind the device gate unless it is
/// the exchange that admits a device. A sibling's route on the plane is a
/// row here, wherever its path lies (59b's `GET /v1/machine`), so the gate
/// cannot be left off it. `cli.http_api_conformance` reads these rows too.
/// What a harness row is handed: the gate, and each mounted part of the
/// plane (null when not mounted).
struct HarnessPlane {
    const DeviceGate* gate;
    MachineSessions* machine;
    CommandDoor* door;
    const CapabilityRoute* capabilities;
    /// For the config's path a usage read names people by (63c).
    const AdminHandler* admin;
};

using HarnessFn = HttpResponse (*)(const HarnessPlane&, const secrets::DeviceView&,
                                   const HttpRequest&, const std::string&);

/// The machine mode over the network (59b): the WebSocket's path.
constexpr std::string_view kMachinePath = "/v1/harness/machine";

HttpResponse door_not_mounted() {
    return error_response(404, "the command door is not served here", kNotFoundError);
}

HttpResponse machine_not_mounted() {
    return error_response(404, "the machine mode over the network is not served here",
                          kNotFoundError);
}

struct HarnessRoute {
    const char* method;
    const char* pattern;
    /// Whether the device gate admits the caller first.
    bool gated;
    HarnessFn call;
};

constexpr std::array<HarnessRoute, 13> kHarnessRoutes{{
    {"POST", "/v1/pair", false,
     +[](const HarnessPlane& p, const secrets::DeviceView&, const HttpRequest& r,
         const std::string&) { return p.gate->pair(r); }},
    {"GET", "/v1/harness/device", true,
     +[](const HarnessPlane&, const secrets::DeviceView& d, const HttpRequest&,
         const std::string&) { return DeviceGate::own_view(d); }},
    // The machine mode over the network (59b). The WebSocket itself is
    // upgraded by serve.cpp once `upgrade_refusal` admits it; a request that
    // reaches this row asked for no upgrade.
    {"GET", "/v1/harness/machine", true,
     +[](const HarnessPlane& p, const secrets::DeviceView&, const HttpRequest&,
         const std::string&) {
         if (p.machine == nullptr) {
             return machine_not_mounted();
         }
         HttpResponse out = error_response(
             426,
             "/v1/harness/machine speaks the machine mode over a WebSocket: ask for the "
             "upgrade (Upgrade: websocket)");
         out.headers["Upgrade"] = "websocket";
         return out;
     }},
    {"GET", "/v1/harness/machine/sessions", true,
     +[](const HarnessPlane& p, const secrets::DeviceView& d, const HttpRequest&,
         const std::string&) {
         return p.machine == nullptr ? machine_not_mounted()
                                     : json_response(200, p.machine->listing(d));
     }},
    // The command door (59d): the commands a person types, run on the server.
    {"POST", "/v1/harness/run", true,
     +[](const HarnessPlane& p, const secrets::DeviceView& d, const HttpRequest& r,
         const std::string&) {
         return p.door == nullptr ? door_not_mounted() : p.door->run(r, d);
     }},
    {"POST", "/v1/harness/jobs", true,
     +[](const HarnessPlane& p, const secrets::DeviceView& d, const HttpRequest& r,
         const std::string&) {
         return p.door == nullptr ? door_not_mounted() : p.door->start_job(r, d);
     }},
    {"GET", "/v1/harness/jobs", true,
     +[](const HarnessPlane& p, const secrets::DeviceView& d, const HttpRequest&,
         const std::string&) {
         return p.door == nullptr ? door_not_mounted() : p.door->list_jobs(d);
     }},
    {"GET", "/v1/harness/jobs/{id}", true,
     +[](const HarnessPlane& p, const secrets::DeviceView& d, const HttpRequest&,
         const std::string& id) {
         return p.door == nullptr ? door_not_mounted() : p.door->get_job(id, d);
     }},
    {"GET", "/v1/harness/jobs/{id}/events", true,
     +[](const HarnessPlane& p, const secrets::DeviceView& d, const HttpRequest& r,
         const std::string& id) {
         return p.door == nullptr ? door_not_mounted() : p.door->job_events(r, id, d);
     }},
    {"DELETE", "/v1/harness/jobs/{id}", true,
     +[](const HarnessPlane& p, const secrets::DeviceView& d, const HttpRequest&,
         const std::string& id) {
         return p.door == nullptr ? door_not_mounted() : p.door->cancel_job(id, d);
     }},
    {"GET", "/v1/harness/commands", true,
     +[](const HarnessPlane& p, const secrets::DeviceView& d, const HttpRequest&,
         const std::string&) {
         return p.door == nullptr ? door_not_mounted() : p.door->commands(d);
     }},
    // What may I use (59g): the caller's capability document.
    {"GET", "/v1/harness/capabilities", true,
     +[](const HarnessPlane& p, const secrets::DeviceView& d, const HttpRequest&,
         const std::string&) {
         return p.capabilities == nullptr
                    ? error_response(404, "the capability document is not served here",
                                     kNotFoundError)
                    : p.capabilities->read(d);
     }},
    // What I used (63c): the caller's own person's row of the usage
    // document, never anyone else's.
    {"GET", "/v1/harness/usage", true,
     +[](const HarnessPlane& p, const secrets::DeviceView& d, const HttpRequest& r,
         const std::string&) {
         return p.admin == nullptr ? error_response(404, "usage is not served here", kNotFoundError)
                                   : harness_usage(r, d, p.admin->options().config_path);
     }},
}};

constexpr std::string_view kForbidden = "forbidden";

/// The most of a refused value a refusal echoes back.
constexpr std::size_t kEchoLimit = 200;

std::string lower(std::string_view text) {
    std::string out{text};
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

bool all_digits(std::string_view text) noexcept {
    for (const char c : text) {
        if (c < '0' || c > '9') {
            return false;
        }
    }
    return !text.empty();
}

/// The host of an authority -- `name`, `name:port`, `[v6]`, `[v6]:port` --
/// lower-cased, brackets kept; empty when it is not one.
std::string host_of_authority(std::string_view authority) {
    std::string_view host;
    std::string_view rest;
    if (authority.starts_with('[')) {
        const std::size_t close = authority.find(']');
        if (close == std::string_view::npos) {
            return {};
        }
        host = authority.substr(0, close + 1);
        rest = authority.substr(close + 1);
    } else {
        const std::size_t colon = authority.find(':');
        host = authority.substr(0, colon);
        rest = colon == std::string_view::npos ? std::string_view{} : authority.substr(colon);
    }
    if (!rest.empty()) {
        // One port, of digits only: `127.0.0.1:8080:9` is no address.
        if (rest.front() != ':') {
            return {};
        }
        rest.remove_prefix(1);
        if (!all_digits(rest) || rest.size() > 5) {
            return {};
        }
    }
    if (host.empty() || host == "[]") {
        return {};
    }
    return lower(host);
}

/// The host of a serialized origin -- `scheme://authority` and nothing after
/// it -- or empty: `null` names no host.
std::string host_of_origin(std::string_view origin) {
    const std::size_t separator = origin.find("://");
    if (separator == std::string_view::npos || separator == 0) {
        return {};
    }
    const std::string_view authority = origin.substr(separator + 3);
    if (authority.find_first_of("/?#@") != std::string_view::npos) {
        return {};
    }
    return host_of_authority(authority);
}

/// `127.a.b.c`, written as four decimal numbers each at most 255.
bool is_dotted_loopback(std::string_view host) noexcept {
    int octets = 0;
    bool first_is_127 = false;
    while (true) {
        const std::size_t dot = host.find('.');
        const std::string_view octet = host.substr(0, dot);
        if (!all_digits(octet) || octet.size() > 3) {
            return false;
        }
        int value = 0;
        for (const char c : octet) {
            value = (value * 10) + (c - '0');
        }
        if (value > 255) {
            return false;
        }
        if (octets == 0) {
            first_is_127 = value == 127;
        }
        ++octets;
        if (dot == std::string_view::npos) {
            break;
        }
        host.remove_prefix(dot + 1);
    }
    return octets == 4 && first_is_127;
}

/// A name only this machine answers to, as a `Host` or an `Origin` writes
/// it -- strictly: no prefix or suffix of one is one.
bool is_loopback_name(std::string_view host) noexcept {
    return host == "localhost" || host == "[::1]" || is_dotted_loopback(host);
}

/// A value the client set, safe to put back in a JSON body.
std::string echo(std::string_view value) {
    return harness::valid_utf8(value.substr(0, kEchoLimit));
}

}  // namespace

std::string request_refusal(const HttpRequest& request, bool check_host) {
    std::string host;
    const auto host_header = request.headers.find("host");
    if (host_header != request.headers.end()) {
        host = host_of_authority(host_header->second);
        if (check_host && !is_loopback_name(host)) {
            return "request refused: this server answers only requests addressed to it on "
                   "loopback (Host " +
                   echo(host_header->second) + ")";
        }
    }
    const auto origin_header = request.headers.find("origin");
    if (origin_header != request.headers.end()) {
        const std::string origin = host_of_origin(origin_header->second);
        const bool trusted =
            !origin.empty() && (is_loopback_name(origin) || (!host.empty() && origin == host));
        if (!trusted) {
            return "request refused: this server answers no request from a page on another "
                   "site (Origin " +
                   echo(origin_header->second) + ")";
        }
    }
    return {};
}

bool is_admin_path(std::string_view path) noexcept {
    return path == kAdminPrefix || path.starts_with("/v1/admin/");
}

bool admin_peer_is_local(const HttpRequest& request, bool allow_remote) {
    if (!is_loopback_host(request.remote_address)) {
        return false;
    }
    // A forwarding header is a proxy's: whoever it speaks for is not here.
    if (request.headers.contains("forwarded") || request.headers.contains("x-forwarded-for")) {
        return false;
    }
    if (!allow_remote) {
        // The Host check ahead of every route already held the name.
        return true;
    }
    const auto host = request.headers.find("host");
    return host != request.headers.end() && is_loopback_name(host_of_authority(host->second));
}

HttpResponse admin_remote_refusal() {
    return error_response(
        403,
        "the admin plane answers this machine only -- administer on the server's Mac, or from a "
        "device its owner marked ('" +
            harness::render(
                harness::SuggestedCommand{.verbs = {"devices", "admin", "NAME", "on"}}) +
            "' there), through the command door",
        kForbidden);
}

std::optional<std::string> match_route(std::string_view pattern, std::string_view path) {
    std::string captured;
    while (true) {
        const std::size_t pattern_slash = pattern.find('/');
        const std::size_t path_slash = path.find('/');
        const std::string_view pattern_segment = pattern.substr(0, pattern_slash);
        const std::string_view path_segment = path.substr(0, path_slash);

        if (pattern_segment == "{id}") {
            if (path_segment.empty()) {
                return std::nullopt;
            }
            captured = std::string{path_segment};
        } else if (pattern_segment != path_segment) {
            return std::nullopt;
        }

        const bool pattern_done = pattern_slash == std::string_view::npos;
        const bool path_done = path_slash == std::string_view::npos;
        if (pattern_done || path_done) {
            return pattern_done && path_done ? std::optional<std::string>{captured} : std::nullopt;
        }
        pattern.remove_prefix(pattern_slash + 1);
        path.remove_prefix(path_slash + 1);
    }
}

Mux::Mux(Handler& handler) : handler_{&handler} {}

Mux::Mux(Handler& handler, AdminHandler& admin, std::string admin_token)
    : handler_{&handler}, admin_{&admin}, admin_token_{std::move(admin_token)} {}

std::vector<RouteSpec> Mux::routes() {
    std::vector<RouteSpec> out;
    out.reserve(kRoutes.size() + kHarnessRoutes.size());
    for (const Route& route : kRoutes) {
        out.push_back(RouteSpec{route.method, route.pattern, route.admin});
    }
    for (const HarnessRoute& route : kHarnessRoutes) {
        out.push_back(RouteSpec{.method = route.method,
                                .pattern = route.pattern,
                                .admin = false,
                                .harness = route.gated});
    }
    return out;
}

std::optional<HttpResponse> Mux::upgrade_refusal(const HttpRequest& request) const {
    if (const std::string refusal = request_refusal(request, host_check_); !refusal.empty()) {
        return error_response(403, refusal, kForbidden);
    }
    if (devices_ == nullptr) {
        return error_response(404, "the harness plane is not mounted on this server",
                              kNotFoundError);
    }
    // The harness gate first, for every harness path: an unpaired probe
    // learns nothing, and nothing is upgraded for it.
    if (!devices_->admit(request).has_value()) {
        return device_unauthorized_response();
    }
    if (request.path != kMachinePath) {
        return error_response(404, "no WebSocket at " + request.path, kNotFoundError);
    }
    if (machine_ == nullptr) {
        return machine_not_mounted();
    }
    return std::nullopt;
}

namespace {

/// The reads of the table itself and of 62a's status (62e): they move the
/// admin row's `last_seen` and are never counted or listed in flight, so
/// the server window can poll without filling its own table.
[[nodiscard]] bool is_activity_read(const HttpRequest& request) {
    return request.method == "GET" &&
           (request.path == "/v1/admin/activity" || request.path == "/v1/admin/status");
}

}  // namespace

std::string route_pattern(std::string_view method, std::string_view path) {
    for (const Route& route : kRoutes) {
        if (method == route.method && match_route(route.pattern, path).has_value()) {
            return route.pattern;
        }
    }
    for (const HarnessRoute& route : kHarnessRoutes) {
        if (method == route.method && match_route(route.pattern, path).has_value()) {
            return route.pattern;
        }
    }
    return "(no route)";
}

Mux::Resolved Mux::resolve(const HttpRequest& request) const {
    Resolved out;
    if (is_admin_path(request.path)) {
        out.admin = admin_ != nullptr && bearer_valid(request, admin_token_);
        out.caller = out.admin ? admin_caller(request.remote_address)
                               : caller_view(std::nullopt, request.remote_address);
        return out;
    }
    if (devices_ != nullptr) {
        const bool harness_row = std::any_of(
            kHarnessRoutes.begin(), kHarnessRoutes.end(), [&](const HarnessRoute& route) {
                return match_route(route.pattern, request.path).has_value();
            });
        const std::string bearer = bearer_of(request);
        const bool apogee_bearer = bearer.starts_with(secrets::kDeviceTokenPrefix) ||
                                   bearer.starts_with(secrets::kAppTokenPrefix);
        if ((is_harness_path(request.path) || harness_row || apogee_bearer) && !bearer.empty()) {
            out.device = devices_->admit(request);
        }
    }
    out.caller = caller_view(out.device, request.remote_address);
    return out;
}

namespace {

/// The door a path belongs to (62f).
[[nodiscard]] std::string_view door_of(std::string_view path, bool harness_row) {
    if (is_admin_path(path)) {
        return audit::kDoorAdmin;
    }
    if (path == "/v1/harness/run" || path.starts_with("/v1/harness/jobs")) {
        return audit::kDoorCommand;
    }
    if (is_harness_path(path) || harness_row) {
        return audit::kDoorHarness;
    }
    return audit::kDoorInference;
}

/// The error envelope's `type`, never its message (62f).
[[nodiscard]] std::string error_type(const HttpResponse& response) {
    if (response.streamed() || response.status < 400) {
        return {};
    }
    const nlohmann::json body = nlohmann::json::parse(response.body, nullptr, false);
    if (body.is_object() && body.contains("error") && body["error"].is_object()) {
        return body["error"].value("type", std::string{});
    }
    return {};
}

}  // namespace

std::shared_ptr<RequestAudit> Mux::open_audit(const HttpRequest& request, const Resolved& resolved,
                                              bool refused) const {
    if (!audit::enabled()) {
        return nullptr;
    }
    const std::string pattern = route_pattern(request.method, request.path);
    const bool harness_row =
        std::any_of(kHarnessRoutes.begin(), kHarnessRoutes.end(),
                    [&](const HarnessRoute& route) { return route.pattern == pattern; });
    audit::AuditEntry entry;
    entry.door = door_of(request.path, harness_row);
    // The method and the route's pattern -- never the path's own values
    // beyond its `{id}`, and never the query string.
    entry.action = request.method + " " + pattern;
    if (const std::optional<std::string> id = match_route(pattern, request.path);
        id.has_value() && !id->empty()) {
        if (entry.door == audit::kDoorInference) {
            entry.session = *id;
        } else {
            entry.target.push_back(*id);
        }
    }
    entry.actor = actor_of(resolved.caller,
                           resolved.device.has_value() ? resolved.device->device : std::string{});
    if (refused) {
        entry.actor =
            audit::Actor{.kind = std::string{audit::kUnknown}, .peer = request.remote_address};
    }
    // Reads are not acts (the ticket's default): a GET is recorded only when
    // a gate refuses it.
    const bool record = refused || request.method != "GET";
    return std::make_shared<RequestAudit>(std::move(entry), record);
}

void Mux::close_audit(const std::shared_ptr<RequestAudit>& audited, const HttpRequest& request,
                      const HttpResponse& response) const {
    if (audited == nullptr) {
        return;
    }
    audited->status(response.status);
    if (const std::string type = error_type(response); !type.empty()) {
        audited->reason(type);
    }
    if (response.status == 401) {
        // A credential the gate did not admit names nobody (62f).
        audited->refused_by_gate(request.remote_address);
    } else if (response.status == 403) {
        audited->refused_by_gate({});
    }
}

HttpResponse Mux::dispatch(const HttpRequest& request) const {
    // Who may reach the server at all, ahead of every route and the admin
    // gate (57n): a page's forged request learns nothing about either. Its
    // refusal is counted against the peer, as anonymous (62e).
    std::string refusal = request_refusal(request, host_check_);
    // The admin plane answers this machine only (62g): a peer that is not is
    // refused here, before `resolve` would compare its bearer -- so a remote
    // caller can never test a guess against the token.
    const bool admin_remote = refusal.empty() && is_admin_path(request.path) &&
                              !admin_peer_is_local(request, !host_check_);
    if (admin_remote) {
        refusal = "admin plane";
    }
    const Resolved resolved =
        refusal.empty() ? resolve(request)
                        : Resolved{.caller = caller_view(std::nullopt, request.remote_address)};
    // The audit's entry (62f), opened before the route so a config change
    // the route makes is absorbed into it: one request, one entry.
    std::shared_ptr<RequestAudit> audited = open_audit(request, resolved, !refusal.empty());
    HttpRequest held = request;
    held.audit = audited;
    std::optional<audit::ScopedActor> scope;
    if (audited != nullptr) {
        scope.emplace(audited->scope(audited));
    }
    if (activity_ == nullptr) {
        HttpResponse response = refusal.empty()
                                    ? route(held, resolved)
                                    : (admin_remote ? admin_remote_refusal()
                                                    : error_response(403, refusal, kForbidden));
        close_audit(audited, request, response);
        if (response.streamed() && audited != nullptr) {
            response.stream = [kept = std::move(audited), body = std::move(response.stream)](
                                  const WriteFn& write) { body(write); };
        }
        return response;
    }
    if (refusal.empty() && resolved.admin && is_activity_read(request)) {
        activity_->touch(resolved.caller);
        return route(held, resolved);
    }
    // Every other request is one entry, opened before its route runs and
    // counted by its outcome when it ends -- a streamed one when its body
    // closes, the stream holding the entry.
    std::shared_ptr<ActivityEntry> entry = activity_->begin(
        resolved.caller, request.method, route_pattern(request.method, request.path));
    // The audit hears what the entry hears, and is written when it ends.
    entry->audit(audited);
    audited.reset();
    if (const std::optional<std::string> id = match_route("/v1/sessions/{id}", request.path);
        id.has_value()) {
        entry->session(*id);
    }
    HttpResponse response;
    if (!refusal.empty()) {
        response =
            (admin_remote ? admin_remote_refusal() : error_response(403, refusal, kForbidden));
    } else {
        held.activity = entry;
        response = route(held, resolved);
    }
    entry->status(response.status);
    close_audit(entry->request_audit(), request, response);
    held = HttpRequest{};
    if (response.streamed()) {
        response.stream = [held = std::move(entry), body = std::move(response.stream)](
                              const WriteFn& write) { body(write); };
    }
    return response;
}

HttpResponse Mux::route(const HttpRequest& request, const Resolved& resolved) const {
    if (is_admin_path(request.path)) {
        if (admin_ == nullptr) {
            return error_response(404, "the admin plane is not mounted on this server",
                                  kNotFoundError);
        }
        // The gate runs BEFORE routing: an unauthenticated probe learns
        // nothing about which routes exist.
        if (!resolved.admin) {
            return unauthorized_response();
        }
    }

    // The harness plane (59a): its prefix gated before routing, as the admin
    // prefix is, so a probe without a device learns nothing about its routes.
    std::optional<secrets::DeviceView> device;
    const std::optional<secrets::DeviceView>& admitted = resolved.device;
    const bool harness_row =
        std::any_of(kHarnessRoutes.begin(), kHarnessRoutes.end(), [&](const HarnessRoute& route) {
            return match_route(route.pattern, request.path).has_value();
        });
    if (is_harness_path(request.path) || harness_row) {
        if (devices_ == nullptr) {
            return error_response(404, "the harness plane is not mounted on this server",
                                  kNotFoundError);
        }
        if (is_harness_path(request.path)) {
            device = admitted;
            if (!device.has_value()) {
                return device_unauthorized_response();
            }
        }
        std::string allowed;
        for (const HarnessRoute& route : kHarnessRoutes) {
            const std::optional<std::string> captured = match_route(route.pattern, request.path);
            if (!captured.has_value()) {
                continue;
            }
            if (request.method != route.method) {
                allowed += allowed.empty() ? "" : ", ";
                allowed += route.method;
                continue;
            }
            if (route.gated && !device.has_value()) {
                device = admitted;
                if (!device.has_value()) {
                    return device_unauthorized_response();
                }
            }
            return route.call(HarnessPlane{.gate = devices_,
                                           .machine = machine_,
                                           .door = door_,
                                           .capabilities = capabilities_,
                                           .admin = admin_},
                              device.value_or(secrets::DeviceView{}), request, *captured);
        }
        if (!allowed.empty()) {
            HttpResponse out =
                error_response(405, request.method + " is not allowed on " + request.path +
                                        " (allowed: " + allowed + ")");
            out.headers["Allow"] = allowed;
            return out;
        }
        return error_response(404, "no route for " + request.method + " " + request.path,
                              kNotFoundError);
    }

    // The OpenAI door off (62c): its routes unmounted, before any gate of
    // theirs runs -- so a probe learns only that they are not here.
    // `/health` stays for a liveness check.
    if (!openai_door_ && !is_admin_path(request.path) && request.path != "/health") {
        return error_response(404,
                              "no route for " + request.method + " " + request.path +
                                  " -- the OpenAI door is off on this server "
                                  "(serve.openai_door)",
                              kNotFoundError);
    }

    // Who is calling the inference plane (59f). A bearer with an Apogee
    // prefix is resolved wherever the gate is mounted, so an app is held to
    // its scope on an open plane as on a gated one, and an unknown or
    // revoked one is `401` -- never quietly served as anonymous. Any other
    // bearer (a stock client's dummy key) stays anonymous, as before.
    HttpRequest routed = request;
    if (!is_admin_path(request.path) && devices_ != nullptr) {
        const std::string bearer = bearer_of(request);
        if (bearer.starts_with(secrets::kDeviceTokenPrefix) ||
            bearer.starts_with(secrets::kAppTokenPrefix)) {
            routed.caller = admitted;
            if (!routed.caller.has_value()) {
                return device_unauthorized_response();
            }
        }
    }
    // `--devices-only` (59a): the inference plane admits a paired device or
    // app alone -- a stock OpenAI client sends its token as its API key.
    if (devices_only_ && !is_admin_path(request.path) && !routed.caller.has_value()) {
        return device_unauthorized_response();
    }

    std::string allowed;
    for (const Route& route : kRoutes) {
        const std::optional<std::string> captured = match_route(route.pattern, request.path);
        if (!captured.has_value()) {
            continue;
        }
        if (request.method != route.method) {
            allowed += allowed.empty() ? "" : ", ";
            allowed += route.method;
            continue;
        }
        return route.call(*handler_, admin_, routed, *captured);
    }
    if (!allowed.empty()) {
        HttpResponse out = error_response(405, request.method + " is not allowed on " +
                                                   request.path + " (allowed: " + allowed + ")");
        out.headers["Allow"] = allowed;
        return out;
    }
    return error_response(404, "no route for " + request.method + " " + request.path,
                          kNotFoundError);
}

}  // namespace apogee::httpserver
