#include "httpserver/admin.h"

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <utility>

namespace apogee::httpserver {

AdminHandler::AdminHandler(AdminOptions options, JobRegistry& jobs, events::Bus& bus)
    : options_{std::move(options)}, jobs_{&jobs}, bus_{&bus} {}

AdminConfigContext AdminHandler::config_context() const {
    return AdminConfigContext{.config_path = options_.config_path,
                              .startup = &options_.startup,
                              .served = options_.served,
                              .metered = options_.metered};
}

HttpResponse AdminHandler::list_backends(const HttpRequest& /*request*/) {
    return admin_list_backends(config_context());
}

HttpResponse AdminHandler::create_backend(const HttpRequest& request) {
    return admin_create_backend(config_context(), request);
}

HttpResponse AdminHandler::get_backend(const HttpRequest& /*request*/, std::string_view name) {
    return admin_get_backend(config_context(), name);
}

HttpResponse AdminHandler::delete_backend(const HttpRequest& /*request*/, std::string_view name) {
    return admin_delete_backend(config_context(), name);
}

HttpResponse AdminHandler::rename_backend(const HttpRequest& request, std::string_view name) {
    return admin_rename_backend(config_context(), name, request);
}

HttpResponse AdminHandler::set_backend_fields(const HttpRequest& request, std::string_view name) {
    return admin_set_backend_fields(config_context(), name, request);
}

HttpResponse AdminHandler::list_agents(const HttpRequest&) {
    return admin_list_agents(config_context());
}

HttpResponse AdminHandler::create_agent(const HttpRequest& request) {
    return admin_create_agent(config_context(), request);
}

HttpResponse AdminHandler::get_agent(const HttpRequest&, std::string_view name) {
    return admin_get_agent(config_context(), name);
}

HttpResponse AdminHandler::put_agent(const HttpRequest& request, std::string_view name) {
    return admin_put_agent(config_context(), name, request);
}

HttpResponse AdminHandler::delete_agent(const HttpRequest& request, std::string_view name) {
    return admin_delete_agent(config_context(), name, request);
}

HttpResponse AdminHandler::list_symphonies(const HttpRequest&) {
    return admin_list_symphonies(config_context());
}

HttpResponse AdminHandler::create_symphony(const HttpRequest& request) {
    return admin_create_symphony(config_context(), request);
}

HttpResponse AdminHandler::get_symphony(const HttpRequest&, std::string_view name) {
    return admin_get_symphony(config_context(), name);
}

HttpResponse AdminHandler::put_symphony(const HttpRequest& request, std::string_view name) {
    return admin_put_symphony(config_context(), name, request);
}

HttpResponse AdminHandler::delete_symphony(const HttpRequest&, std::string_view name) {
    return admin_delete_symphony(config_context(), name);
}

HttpResponse AdminHandler::list_mcp_servers(const HttpRequest&) {
    return admin_list_mcp_servers(config_context());
}

HttpResponse AdminHandler::create_mcp_server(const HttpRequest& request) {
    return admin_create_mcp_server(config_context(), request);
}

HttpResponse AdminHandler::get_mcp_server(const HttpRequest&, std::string_view name) {
    return admin_get_mcp_server(config_context(), name);
}

HttpResponse AdminHandler::delete_mcp_server(const HttpRequest&, std::string_view name) {
    return admin_delete_mcp_server(config_context(), name);
}

HttpResponse AdminHandler::set_mcp_server_enabled(const HttpRequest& request,
                                                  std::string_view name) {
    return admin_set_mcp_server_enabled(config_context(), name, request);
}

HttpResponse AdminHandler::capture_knowledge(Handler& plane, const HttpRequest& request) {
    return admin_capture_knowledge(config_context(), plane, request);
}

HttpResponse AdminHandler::create_knowledge(Handler& plane, const HttpRequest& request) {
    return admin_create_knowledge(config_context(), plane, request);
}

HttpResponse AdminHandler::refine_knowledge(Handler& plane, const HttpRequest& request) {
    return admin_refine_knowledge(config_context(), plane, request);
}

HttpResponse AdminHandler::list_knowledge(Handler& plane, const HttpRequest& request) {
    return admin_list_knowledge(config_context(), plane, request);
}

HttpResponse AdminHandler::reindex_knowledge(Handler& plane, const HttpRequest& request) {
    return admin_reindex_knowledge(config_context(), plane, request);
}

HttpResponse AdminHandler::get_knowledge(const HttpRequest& request, std::string_view id) {
    return admin_get_knowledge(config_context(), id, request);
}

HttpResponse AdminHandler::patch_knowledge(const HttpRequest& request, std::string_view id) {
    return admin_patch_knowledge(config_context(), id, request);
}

HttpResponse AdminHandler::delete_knowledge(const HttpRequest& request, std::string_view id) {
    return admin_delete_knowledge(config_context(), id, request);
}

HttpResponse AdminHandler::list_permissions(const HttpRequest&) {
    return admin_list_permissions(config_context());
}

HttpResponse AdminHandler::put_permission(const HttpRequest& request, std::string_view tool) {
    return admin_put_permission(config_context(), tool, request);
}

HttpResponse AdminHandler::put_config_value(const HttpRequest& request, std::string_view key) {
    return admin_put_config_value(config_context(), key, request);
}

HttpResponse AdminHandler::list_allowed_hosts(const HttpRequest&) {
    return admin_list_allowed_hosts(config_context());
}

HttpResponse AdminHandler::put_allowed_host(const HttpRequest&, std::string_view host) {
    return admin_put_allowed_host(config_context(), host);
}

HttpResponse AdminHandler::delete_allowed_host(const HttpRequest&, std::string_view host) {
    return admin_delete_allowed_host(config_context(), host);
}

HttpResponse AdminHandler::set_default(const HttpRequest& request) {
    return admin_set_role(config_context(), "default", request);
}

HttpResponse AdminHandler::set_default_embedding(const HttpRequest& request) {
    return admin_set_role(config_context(), "default_embedding", request);
}

HttpResponse AdminHandler::set_default_extraction(const HttpRequest& request) {
    return admin_set_role(config_context(), "default_extraction", request);
}

HttpResponse AdminHandler::set_default_vision(const HttpRequest& request) {
    return admin_set_role(config_context(), "default_vision", request);
}

HttpResponse AdminHandler::set_default_transcription(const HttpRequest& request) {
    return admin_set_role(config_context(), "default_transcription", request);
}

HttpResponse AdminHandler::set_default_utility(const HttpRequest& request) {
    return admin_set_role(config_context(), "default_utility", request);
}

HttpResponse AdminHandler::format_config(const HttpRequest& /*request*/) {
    return admin_format_config(config_context());
}

HttpResponse AdminHandler::list_credentials(const HttpRequest& /*request*/) {
    return admin_list_credentials(
        AdminAuthContext{.config_path = options_.config_path, .env = options_.env});
}

HttpResponse AdminHandler::put_credential(const HttpRequest& request, std::string_view provider) {
    return admin_put_credential(
        AdminAuthContext{.config_path = options_.config_path, .env = options_.env}, provider,
        request);
}

HttpResponse AdminHandler::clear_credential(const HttpRequest& /*request*/,
                                            std::string_view provider) {
    return admin_clear_credential(
        AdminAuthContext{.config_path = options_.config_path, .env = options_.env}, provider);
}

namespace {

/// The people a route acts on: always the file, read fresh (its own lock
/// orders every write), so a write here and `serve`'s gate agree.
secrets::PeopleRegistry people_at(const std::filesystem::path& config_path) {
    return secrets::PeopleRegistry{secrets::people_path(config_path)};
}

}  // namespace

HttpResponse AdminHandler::list_devices(const HttpRequest& /*request*/) {
    const secrets::PeopleRegistry people = people_at(options_.config_path);
    if (options_.devices != nullptr) {
        return admin_list_devices(*options_.devices, &people);
    }
    const secrets::DeviceRegistry registry{secrets::devices_path(options_.config_path)};
    return admin_list_devices(registry, &people);
}

HttpResponse AdminHandler::list_people(const HttpRequest& /*request*/) {
    harness::Config config;
    try {
        config = harness::load_config(options_.config_path);
    } catch (const harness::ConfigError& e) {
        return error_response(500, e.what(), kServerError);
    }
    const PeopleContext context =
        people_context(config, options_.metered,
                       scope::ApproveContext{.is_command = options_.is_command,
                                             .recipe_exists = options_.recipe_exists});
    const secrets::PeopleRegistry people = people_at(options_.config_path);
    if (options_.devices != nullptr) {
        return admin_list_people(people, *options_.devices, context);
    }
    const secrets::DeviceRegistry registry{secrets::devices_path(options_.config_path)};
    return admin_list_people(people, registry, context);
}

HttpResponse AdminHandler::add_person(const HttpRequest& request) {
    harness::Config config;
    try {
        config = harness::load_config(options_.config_path);
    } catch (const harness::ConfigError& e) {
        return error_response(500, e.what(), kServerError);
    }
    const PeopleContext context =
        people_context(config, options_.metered,
                       scope::ApproveContext{.is_command = options_.is_command,
                                             .recipe_exists = options_.recipe_exists});
    secrets::PeopleRegistry people = people_at(options_.config_path);
    return admin_add_person(people, context, request);
}

HttpResponse AdminHandler::patch_person(const HttpRequest& request, std::string_view name) {
    harness::Config config;
    try {
        config = harness::load_config(options_.config_path);
    } catch (const harness::ConfigError& e) {
        return error_response(500, e.what(), kServerError);
    }
    const PeopleContext context =
        people_context(config, options_.metered,
                       scope::ApproveContext{.is_command = options_.is_command,
                                             .recipe_exists = options_.recipe_exists});
    secrets::PeopleRegistry people = people_at(options_.config_path);
    return admin_patch_person(people, context, name, request);
}

HttpResponse AdminHandler::delete_person(const HttpRequest& /*request*/, std::string_view name) {
    secrets::PeopleRegistry people = people_at(options_.config_path);
    if (options_.devices != nullptr) {
        return admin_delete_person(people, *options_.devices, name);
    }
    secrets::DeviceRegistry registry{secrets::devices_path(options_.config_path)};
    return admin_delete_person(people, registry, name);
}

HttpResponse AdminHandler::revoke_device(const HttpRequest& request) {
    if (options_.devices != nullptr) {
        return admin_revoke_device(*options_.devices, request);
    }
    secrets::DeviceRegistry registry{secrets::devices_path(options_.config_path)};
    return admin_revoke_device(registry, request);
}

HttpResponse AdminHandler::list_apps(const HttpRequest& /*request*/) {
    const secrets::PeopleRegistry people = people_at(options_.config_path);
    if (options_.devices != nullptr) {
        return admin_list_apps(*options_.devices, &people);
    }
    const secrets::DeviceRegistry registry{secrets::devices_path(options_.config_path)};
    return admin_list_apps(registry, &people);
}

HttpResponse AdminHandler::scope_app(const HttpRequest& request) {
    // Approved against the config as it is on disk now: the scope applies
    // to the next request, which reads the registry fresh.
    harness::Config config;
    try {
        config = harness::load_config(options_.config_path);
    } catch (const harness::ConfigError& e) {
        return error_response(500, e.what(), kServerError);
    }
    const scope::ApproveContext approve{.config = &config,
                                        .is_command = options_.is_command,
                                        .recipe_exists = options_.recipe_exists};
    const secrets::PeopleRegistry people = people_at(options_.config_path);
    if (options_.devices != nullptr) {
        return admin_scope_app(*options_.devices, approve, request, &people);
    }
    secrets::DeviceRegistry registry{secrets::devices_path(options_.config_path)};
    return admin_scope_app(registry, approve, request, &people);
}

HttpResponse AdminHandler::revoke_app(const HttpRequest& request) {
    if (options_.devices != nullptr) {
        return admin_revoke_app(*options_.devices, request);
    }
    secrets::DeviceRegistry registry{secrets::devices_path(options_.config_path)};
    return admin_revoke_app(registry, request);
}

HttpResponse AdminHandler::list_pairings(const HttpRequest& /*request*/) {
    if (options_.devices != nullptr) {
        return admin_list_pairings(*options_.devices);
    }
    const secrets::DeviceRegistry registry{secrets::devices_path(options_.config_path)};
    return admin_list_pairings(registry);
}

HttpResponse AdminHandler::cancel_pairing(const HttpRequest& /*request*/, const std::string& id) {
    if (options_.devices != nullptr) {
        return admin_cancel_pairing(*options_.devices, id);
    }
    secrets::DeviceRegistry registry{secrets::devices_path(options_.config_path)};
    return admin_cancel_pairing(registry, id);
}

HttpResponse AdminHandler::cancel_pairings(const HttpRequest& /*request*/) {
    if (options_.devices != nullptr) {
        return admin_cancel_pairings(*options_.devices);
    }
    secrets::DeviceRegistry registry{secrets::devices_path(options_.config_path)};
    return admin_cancel_pairings(registry);
}

HttpResponse AdminHandler::rename_device(const HttpRequest& request) {
    if (options_.devices != nullptr) {
        return admin_rename_device(*options_.devices, request);
    }
    secrets::DeviceRegistry registry{secrets::devices_path(options_.config_path)};
    return admin_rename_device(registry, request);
}

HttpResponse AdminHandler::rename_app(const HttpRequest& request) {
    if (options_.devices != nullptr) {
        return admin_rename_app(*options_.devices, request);
    }
    secrets::DeviceRegistry registry{secrets::devices_path(options_.config_path)};
    return admin_rename_app(registry, request);
}

HttpResponse AdminHandler::events_stream(const HttpRequest& /*request*/) {
    return event_stream(*bus_, options_.events);
}

HttpResponse AdminHandler::build_graph(Handler& plane, const HttpRequest& request,
                                       std::string_view collection) {
    return admin_build_graph(config_context(), plane, *jobs_, workers_, collection, request);
}

HttpResponse AdminHandler::graph_stats(const HttpRequest& request, std::string_view collection) {
    return admin_graph_stats(config_context(), collection, request);
}

HttpResponse AdminHandler::graph_entity(const HttpRequest& request, std::string_view collection) {
    return admin_graph_entity(config_context(), collection, request);
}

HttpResponse AdminHandler::graph_path(const HttpRequest& request, std::string_view name) {
    return admin_graph_path(config_context(), name, request);
}

HttpResponse AdminHandler::graph_explain(const HttpRequest& request, std::string_view name) {
    return admin_graph_explain(config_context(), name, request);
}

HttpResponse AdminHandler::graph_neighbors(const HttpRequest& request, std::string_view name) {
    return admin_graph_neighbors(config_context(), name, request);
}

HttpResponse AdminHandler::graph_query(const HttpRequest& request, std::string_view name) {
    return admin_graph_query(config_context(), name, request);
}

HttpResponse AdminHandler::delete_graph(const HttpRequest& request, std::string_view collection) {
    return admin_delete_graph(config_context(), collection, request);
}

HttpResponse AdminHandler::set_graph_enabled(const HttpRequest& request,
                                             std::string_view collection) {
    return admin_set_graph_enabled(config_context(), collection, request);
}

HttpResponse AdminHandler::build_communities(Handler& plane, const HttpRequest& request,
                                             std::string_view name) {
    return admin_build_communities(config_context(), plane, *jobs_, workers_, name, request);
}

HttpResponse AdminHandler::list_datasets(const HttpRequest& /*request*/) {
    return admin_list_datasets(config_context());
}

HttpResponse AdminHandler::create_dataset(const HttpRequest& request) {
    return admin_create_dataset(config_context(), request);
}

HttpResponse AdminHandler::get_dataset(const HttpRequest& /*request*/, std::string_view name) {
    return admin_get_dataset(config_context(), name);
}

HttpResponse AdminHandler::delete_dataset(const HttpRequest& /*request*/, std::string_view name) {
    return admin_delete_dataset(config_context(), name);
}

HttpResponse AdminHandler::synth_dataset(Handler& plane, const HttpRequest& request) {
    return admin_synth_dataset(config_context(), plane, *jobs_, workers_, request);
}

HttpResponse AdminHandler::list_kits(const HttpRequest& /*request*/) {
    return admin_list_kits(config_context());
}

HttpResponse AdminHandler::training_status(const HttpRequest& /*request*/) {
    return admin_training_status(config_context());
}

HttpResponse AdminHandler::list_training_runs(const HttpRequest& request) {
    return admin_list_training_runs(config_context(), request);
}

HttpResponse AdminHandler::get_training_run(const HttpRequest& /*request*/, std::string_view id) {
    return admin_get_training_run(config_context(), id);
}

HttpResponse AdminHandler::list_training_versions(const HttpRequest& request) {
    return admin_list_training_versions(config_context(), request);
}

HttpResponse AdminHandler::training_cycle(const HttpRequest& /*request*/) {
    return admin_training_cycle(config_context());
}

HttpResponse AdminHandler::pipeline_events(const HttpRequest& request, std::string_view id) {
    return admin_pipeline_events(request, id);
}

HttpResponse AdminHandler::list_tasks(const HttpRequest& request) const {
    const secrets::PeopleRegistry people = people_at(options_.config_path);
    return admin_list_tasks(request, &people);
}

HttpResponse AdminHandler::get_task(const HttpRequest& /*request*/, std::string_view id) const {
    const secrets::PeopleRegistry people = people_at(options_.config_path);
    return admin_get_task(id, &people);
}

HttpResponse AdminHandler::list_communities(const HttpRequest& request, std::string_view name) {
    return admin_list_communities(config_context(), name, request);
}

HttpResponse AdminHandler::dedupe_graph(const HttpRequest& request, std::string_view name) {
    return admin_dedupe_graph(config_context(), name, request);
}

HttpResponse AdminHandler::list_graphs(const HttpRequest& /*request*/) {
    return admin_list_graphs(config_context());
}

HttpResponse AdminHandler::create_graph(const HttpRequest& request) {
    return admin_create_graph(config_context(), request);
}

HttpResponse AdminHandler::get_graph(const HttpRequest& /*request*/, std::string_view name) {
    return admin_get_graph(config_context(), name);
}

HttpResponse AdminHandler::put_graph(const HttpRequest& request, std::string_view name) {
    return admin_put_graph(config_context(), name, request);
}

HttpResponse AdminHandler::delete_graph_config(const HttpRequest& /*request*/,
                                               std::string_view name) {
    return admin_delete_graph_config(config_context(), name);
}

HttpResponse AdminHandler::list_suites(const HttpRequest& /*request*/) {
    return admin_list_suites(config_context());
}

HttpResponse AdminHandler::create_suite(const HttpRequest& request) {
    return admin_create_suite(config_context(), request);
}

HttpResponse AdminHandler::set_default_suite(const HttpRequest& request) {
    return admin_set_default_suite(config_context(), request);
}

HttpResponse AdminHandler::get_suite(const HttpRequest& /*request*/, std::string_view name) {
    return admin_get_suite(config_context(), name);
}

HttpResponse AdminHandler::put_suite(const HttpRequest& request, std::string_view name) {
    return admin_put_suite(config_context(), name, request);
}

HttpResponse AdminHandler::delete_suite(const HttpRequest& /*request*/, std::string_view name) {
    return admin_delete_suite(config_context(), name);
}

HttpResponse AdminHandler::set_suite_member(const HttpRequest& request, std::string_view name) {
    return admin_set_suite_member(config_context(), name, request);
}

HttpResponse AdminHandler::set_suite_consult(const HttpRequest& request, std::string_view name) {
    return admin_set_suite_consult(config_context(), name, request);
}

HttpResponse AdminHandler::set_suite_validate(const HttpRequest& request, std::string_view name) {
    return admin_set_suite_validate(config_context(), name, request);
}

HttpResponse AdminHandler::set_suite_orchestrate(const HttpRequest& request,
                                                 std::string_view name) {
    return admin_set_suite_orchestrate(config_context(), name, request);
}

HttpResponse AdminHandler::list_jobs(const HttpRequest& /*request*/) {
    nlohmann::json data = nlohmann::json::array();
    for (const JobRecord& record : jobs_->list()) {
        data.push_back(job_json(record));
    }
    return json_response(200, nlohmann::json{{"object", "list"}, {"data", std::move(data)}});
}

HttpResponse AdminHandler::get_job(const HttpRequest& /*request*/, std::string_view id) {
    const std::optional<JobRecord> record = jobs_->get(std::string{id});
    if (!record.has_value()) {
        return error_response(404, "no job with id '" + std::string{id} + "'", kNotFoundError);
    }
    return json_response(200, job_json(*record));
}

HttpResponse AdminHandler::cancel_job(const HttpRequest& /*request*/, std::string_view id) {
    const std::optional<JobRecord> record = jobs_->cancel(std::string{id});
    if (!record.has_value()) {
        return error_response(404, "no job with id '" + std::string{id} + "'", kNotFoundError);
    }
    return json_response(200, job_json(*record));
}

}  // namespace apogee::httpserver
