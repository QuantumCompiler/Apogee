#include "httpserver/admin_graph.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "agentloop/graph_context.h"
#include "contracts/collection_name.h"
#include "contracts/config.h"
#include "contracts/config_edit.h"
#include "embedstore/store.h"
#include "graph/build.h"
#include "graph/communities.h"
#include "graph/extract.h"
#include "harness/roles.h"
#include "httpserver/caller.h"
#include "httpserver/handler.h"
#include "httpserver/served.h"
#include "operations/collections.h"
#include "operations/graph_dedupe_pass.h"
#include "operations/graph_members.h"
#include "operations/graph_notes.h"
#include "operations/graph_sources.h"
#include "platform/file_lock.h"

namespace apogee::httpserver {
namespace {

constexpr std::string_view kBuildJobKind = "graph-build";
constexpr std::string_view kCommunitiesJobKind = "graph-communities";
constexpr std::string_view kConfigError = "config_error";
constexpr std::string_view kConflict = "conflict";
constexpr int kNotImplemented = 501;

/// The collections' read rule (CLI-M45), for a graph's name as for a
/// collection's.
[[nodiscard]] bool plain_name(std::string_view name) {
    return !harness::name_leaves_folder(name);
}

[[nodiscard]] bool file_exists(const std::filesystem::path& path) {
    std::error_code code;
    return std::filesystem::exists(path, code);
}

[[nodiscard]] std::optional<harness::Config> load_now(const AdminConfigContext& context,
                                                      HttpResponse& failure) {
    try {
        return harness::load_config(context.config_path);
    } catch (const harness::ConfigError& e) {
        failure = error_response(500, std::string{"the config cannot be read: "} + e.what(),
                                 kConfigError);
        return std::nullopt;
    }
}

/// What `{name}` resolved to, graphs-first -- the CLI's rule.
struct Target {
    std::string name;
    /// A copy, so a worker thread can outlive the request's config.
    std::optional<harness::NamedGraphConfig> named;
    const harness::EmbeddingConfig* entry = nullptr;
    std::filesystem::path db_path;

    [[nodiscard]] bool is_named() const noexcept {
        return named.has_value();
    }

    [[nodiscard]] std::string entry_backend() const {
        if (named.has_value()) {
            return named->extract_backend;
        }
        return entry != nullptr ? entry->graph.extract_backend : std::string{};
    }

    [[nodiscard]] std::string extractor_hint() const {
        return named.has_value() ? "set extract_backend on graph '" + name + "'"
                                 : "set graph.extract_backend on '" + name + "'";
    }

    [[nodiscard]] nlohmann::json job_fields(std::string_view backend) const {
        // No model at all -- a clustering run without summaries (27k) -- says
        // so by carrying none.
        nlohmann::json out = backend.empty() ? nlohmann::json::object()
                                             : nlohmann::json{{"model", std::string{backend}}};
        out[named.has_value() ? "graph" : "collection"] = name;
        return out;
    }
};

[[nodiscard]] Target resolve_target(const harness::Config& config, std::string_view name) {
    Target target;
    target.name = std::string{name};
    if (const harness::NamedGraphConfig* named = config.find_graph(name); named != nullptr) {
        target.named = *named;
        target.db_path = agentloop::graph_db_path(name);
        return target;
    }
    target.entry = config.find_embedding(name);
    target.db_path = commands::collection_path(name);
    return target;
}

/// The "no data" answer for a target whose database is absent: an unbuilt
/// named graph, or a collection never ingested.
[[nodiscard]] HttpResponse missing_target(const Target& target) {
    if (target.is_named()) {
        return error_response(404, "graph '" + target.name + "' has not been built yet",
                              kNotFoundError);
    }
    return error_response(404, "no graph or collection named '" + target.name + "'",
                          kNotFoundError);
}

/// The generation backend for a build or a summariser run: the same chain
/// and the same refusals as the CLI, through the one role resolver -- then
/// the served set, since this plane dispatches only to what it was started
/// with. `what` names the run in the refusal.
struct Generation {
    std::string key;
    std::string kg_model;
};

[[nodiscard]] std::optional<Generation> resolve_generation(
    const harness::Config& config, Handler& plane,
    const std::shared_ptr<const ServedSnapshot>& served, std::string_view override,
    const Target& target, const std::string& what, HttpResponse& failure) {
    const harness::Resolution resolved = harness::resolve_backend(
        config, harness::RoleRequest{.role = harness::ModelRole::Extraction,
                                     .override = override,
                                     .entry_backend = target.entry_backend()});
    if (resolved.key.empty()) {
        failure = error_response(400, "no extraction backend: pass model, " +
                                          target.extractor_hint() + ", or set the extraction role");
        return std::nullopt;
    }
    std::string backend;
    try {
        backend = plane.resolve_served(*served, resolved.key);
    } catch (const HttpError& e) {
        failure = to_response(e);
        return std::nullopt;
    }
    if (resolved.from == harness::ResolvedFrom::Default &&
        served->engine->generation_is_metered(backend)) {
        failure = error_response(
            400, "a full " + what + " never runs on a metered backend on Apogee's initiative -- '" +
                     backend +
                     "' is the default backend and is billed per call; name it explicitly as "
                     "model, " +
                     target.extractor_hint() + ", or set the extraction role");
        return std::nullopt;
    }
    const harness::BackendConfig* entry = config.find_backend(backend);
    return Generation{
        .key = backend,
        .kg_model = entry == nullptr || entry->model.empty() ? backend : entry->model};
}

/// Entity and summary vectors under the embedding spend rule: a collection
/// through its own chain and pin, a named graph through the default chain.
[[nodiscard]] graph::EntityEmbedder resolve_embedder(
    const std::shared_ptr<const ServedSnapshot>& served, const harness::Config& config,
    const Target& target) {
    if (target.is_named() || target.entry == nullptr) {
        return graph::resolve_entity_embedder(*served->engine, config, "", "");
    }
    return graph::resolve_entity_embedder(*served->engine, config, target.entry->backend,
                                          target.entry->retriever);
}

/// What a mixed graph's code-only build says when no member holds data
/// (CLI-M59): each member without a database, then that only its code was
/// built -- the CLI's lines, in `build_named`'s order.
[[nodiscard]] std::vector<std::string> code_only_warnings(const Target& target,
                                                          const commands::GraphMembers& members) {
    std::vector<std::string> warnings = commands::members_without_database(members);
    warnings.push_back(commands::only_code_built(target.name));
    return warnings;
}

[[nodiscard]] nlohmann::json stats_json(const embedstore::GraphStats& stats) {
    nlohmann::json out{{"nodes", stats.nodes},
                       {"edges", stats.edges},
                       {"mentions", stats.mentions},
                       {"nodes_by_type", nlohmann::json::object()},
                       {"nodes_with_vectors", stats.nodes_with_vectors},
                       {"total_chunks", stats.total_chunks},
                       {"chunks_with_mentions", stats.chunks_with_mentions},
                       {"stale_files", stats.stale_files},
                       {"failed_chunks", stats.failed_chunks},
                       {"communities", stats.communities}};
    for (const auto& [type, count] : stats.nodes_by_type) {
        out["nodes_by_type"][type] = count;
    }
    if (!stats.extract_model.empty()) {
        out["extract_model"] = stats.extract_model;
    }
    // Origin is schema (27k): every edge parsed or asserted, and the split
    // said; the code layer's counts when it has one.
    out["edges_extracted"] = stats.edges_extracted;
    out["edges_inferred"] = stats.edges_inferred;
    if (stats.code_files > 0) {
        out["code_files"] = stats.code_files;
        out["code_files_by_language"] = stats.code_files_by_language;
        out["code_mentions"] = stats.code_mentions;
        out["unresolved_names"] = stats.unresolved_names;
    }
    return out;
}

/// What a code build did (27k), on the job's result.
[[nodiscard]] nlohmann::json code_fields(const commands::GraphSourceBuild& build) {
    const graph::SourceBuildResult& result = build.result;
    nlohmann::json skipped = nlohmann::json::array();
    for (const graph::SkippedFile& file : result.skipped) {
        skipped.push_back({{"member", file.member}, {"file", file.file}, {"reason", file.reason}});
    }
    // Used, with bytes that were not UTF-8 shown as U+FFFD (57t).
    nlohmann::json mended = nlohmann::json::array();
    for (const graph::MendedFile& file : result.mended) {
        mended.push_back({{"member", file.member}, {"file", file.file}, {"bytes", file.bytes}});
    }
    return nlohmann::json{{"files_used", result.files_used},
                          {"files_parsed", result.files_parsed},
                          {"files_unchanged", result.files_unchanged},
                          {"files_removed", result.files_removed},
                          {"files_by_language", result.files_by_language},
                          {"skipped", std::move(skipped)},
                          {"partial", result.partial},
                          {"mended", std::move(mended)},
                          {"missing_sources", build.missing},
                          {"empty_sources", build.empty},
                          {"references_resolved", result.counts.resolved()},
                          {"references_unresolved", result.counts.unresolved()},
                          {"nodes", result.nodes},
                          {"edges", result.edges}};
}

/// A named graph's source trees parsed into its database -- the model-free
/// half of a build, run on the job's worker. The CLI's `build_code` twin.
[[nodiscard]] commands::GraphSourceBuild build_code_layer(
    const std::filesystem::path& db_path, const std::string& name,
    const harness::NamedGraphConfig& named, bool force,
    const harness::CancellationToken& cancellation, JobRegistry& jobs, const std::string& job_id) {
    std::error_code code;
    std::filesystem::create_directories(db_path.parent_path(), code);
    embedstore::Store store{db_path};
    graph::SourceBuildOptions options;
    options.force = force;
    options.cancellation = cancellation;
    options.on_progress = [&jobs, job_id](const graph::SourceProgress& progress) {
        if (progress.parsing) {
            jobs.progress(job_id, "parsing " + progress.member + "/" + progress.file,
                          nlohmann::json{{"file", progress.index}, {"files", progress.count}});
        }
    };
    commands::GraphSourceBuild build = commands::build_graph_sources(store, named, options);
    if (!build.result.cancelled) {
        store.set_graph_meta(embedstore::kGraphMetaGraphName, name);
    }
    return build;
}

[[nodiscard]] nlohmann::json build_fields(const Target& target, const graph::BuildResult& result) {
    nlohmann::json fields{{"files_planned", result.files_planned},
                          {"files_extracted", result.files_extracted},
                          {"chunks_extracted", result.chunks_done - result.chunks_failed},
                          {"chunks_failed", result.chunks_failed},
                          {"nodes_upserted", result.nodes_upserted},
                          {"edges_upserted", result.edges_upserted},
                          {"mentions_added", result.mentions_added},
                          {"entities_embedded", result.nodes_embedded},
                          {"record_nodes", result.record_nodes},
                          {"supersedes_edges", result.supersedes_edges},
                          {"supersedes_skipped", result.supersedes_skipped},
                          {"limit_hit", result.limit_hit}};
    if (target.is_named()) {
        fields["graph"] = target.name;
        fields["collections"] = target.named->collections;
    } else {
        fields["collection"] = target.name;
    }
    if (!result.embed_error.empty()) {
        fields["embed_error"] = result.embed_error;
    }
    return fields;
}

/// The progress and failure callbacks every build form shares.
void wire_progress(graph::BuildOptions& options, JobRegistry& jobs, const std::string& job_id) {
    options.on_progress = [&jobs, job_id](const graph::Progress& progress) {
        if (progress.stage == graph::Progress::Stage::Extract) {
            nlohmann::json fields{{"file", progress.file_index},
                                  {"files", progress.file_count},
                                  {"chunks_done", progress.chunks_done},
                                  {"chunks_total", progress.chunks_total},
                                  {"failed", progress.failed}};
            std::string message = "extracting ";
            if (!progress.collection.empty()) {
                fields["collection"] = progress.collection;
                message += progress.collection + ": ";
            }
            jobs.progress(job_id, message + progress.file, std::move(fields));
        } else {
            jobs.progress(job_id, "embedding entities",
                          nlohmann::json{{"entities", progress.entities}});
        }
    };
    options.on_chunk_failed = [&jobs, job_id](const embedstore::Chunk& chunk,
                                              std::string_view error) {
        jobs.progress(
            job_id, "chunk extraction failed",
            nlohmann::json{
                {"source", chunk.source}, {"chunk", chunk.ordinal}, {"error", std::string{error}}});
    };
}

}  // namespace

HttpResponse admin_build_graph(const AdminConfigContext& context, Handler& plane, JobRegistry& jobs,
                               JobWorkers& workers, std::string_view name,
                               const HttpRequest& request) {
    // The set this request runs under (62b), held by any job it starts.
    const std::shared_ptr<const ServedSnapshot> served = plane.snapshot();
    if (!plain_name(name)) {
        return error_response(400, "'" + std::string{name} + "' is not a plain name");
    }
    // Every body field is optional, so an empty body means "build with the
    // entry's defaults" rather than a 400.
    nlohmann::json body = nlohmann::json::object();
    if (!request.body.empty()) {
        body = nlohmann::json::parse(request.body, nullptr, false);
        if (body.is_discarded() || !body.is_object()) {
            return error_response(400, "the request body must be a JSON object");
        }
    }
    std::string model;
    bool force = false;
    int limit = 0;
    if (const auto it = body.find("model"); it != body.end() && !it->is_null()) {
        if (!it->is_string()) {
            return error_response(400, "model must be a string");
        }
        model = it->get<std::string>();
    }
    if (const auto it = body.find("force"); it != body.end() && !it->is_null()) {
        if (!it->is_boolean()) {
            return error_response(400, "force must be a boolean");
        }
        force = it->get<bool>();
    }
    if (const auto it = body.find("limit"); it != body.end() && !it->is_null()) {
        if (!it->is_number_integer() || it->get<int>() < 0) {
            return error_response(400, "limit must be a non-negative integer");
        }
        limit = it->get<int>();
    }
    // `"update": true` is `graph update` (27k): a named graph's source trees
    // re-parsed where they changed, its collections left as they are.
    bool update = false;
    if (const auto it = body.find("update"); it != body.end() && !it->is_null()) {
        if (!it->is_boolean()) {
            return error_response(400, "update must be a boolean");
        }
        update = it->get<bool>();
    }
    // A named graph of source trees alone (27k) is built with no model: no
    // generation backend is needed, and none is asked for. So is a mixed
    // graph whose members hold no data (CLI-M59), its `warnings` the CLI's
    // lines for it.
    const auto start_code_only = [&](const Target& target, std::vector<std::string> warnings) {
        const JobRegistry::Started started =
            jobs.start(std::string{kBuildJobKind}, nlohmann::json{{"graph", target.name}},
                       caller_json(admin_caller(request.remote_address)));
        const std::string job_id = started.id;
        workers.run(started.cancellation, [&jobs, job_id, target, force,
                                           warnings = std::move(warnings),
                                           cancellation = started.cancellation] {
            try {
                // The graph build lock, as the CLI's build holds it (57t).
                std::string refusal;
                const std::optional<platform::FileLock> lock =
                    commands::lock_graph_build(target.db_path, target.name, refusal);
                if (!lock.has_value()) {
                    jobs.fail(job_id, refusal);
                    return;
                }
                const commands::GraphSourceBuild build = build_code_layer(
                    target.db_path, target.name, *target.named, force, cancellation, jobs, job_id);
                if (build.result.cancelled) {
                    return;
                }
                nlohmann::json fields{{"graph", target.name}, {"code", code_fields(build)}};
                if (!warnings.empty()) {
                    fields["warnings"] = warnings;
                }
                jobs.finish(job_id, std::move(fields));
            } catch (const std::exception& e) {
                jobs.fail(job_id, e.what());
            }
        });
        return json_response(202, nlohmann::json{{"job_id", job_id}});
    };
    const auto code_only = [](const Target& target) {
        return target.is_named() && target.named->collections.empty() &&
               !target.named->sources.empty();
    };
    if (update) {
        HttpResponse failure;
        const std::optional<harness::Config> config = load_now(context, failure);
        if (!config.has_value()) {
            return failure;
        }
        const Target target = resolve_target(*config, name);
        if (!target.is_named()) {
            return error_response(400, "'" + target.name +
                                           "' is not a named graph -- an update refreshes a "
                                           "named graph's source trees");
        }
        if (target.named->sources.empty()) {
            return error_response(400, "graph '" + target.name + "' has no source trees");
        }
        return start_code_only(target, {});
    }
    if (served->options.served.empty()) {
        HttpResponse unused;
        if (const std::optional<harness::Config> config = load_now(context, unused);
            config.has_value()) {
            const Target target = resolve_target(*config, name);
            if (code_only(target)) {
                return start_code_only(target, {});
            }
            // A mixed graph whose members hold no data needs no extractor
            // either (CLI-M59), decided before the 501 as the CLI decides it
            // before resolving one.
            if (target.is_named() && !target.named->sources.empty()) {
                const commands::GraphMembers members = commands::open_graph_members(*target.named);
                if (!members.any_data()) {
                    return start_code_only(target, code_only_warnings(target, members));
                }
            }
        }
        return error_response(kNotImplemented,
                              "this server has no generation backend to run the extractor on",
                              kBackendUnavailable);
    }
    HttpResponse failure;
    const std::optional<harness::Config> config = load_now(context, failure);
    if (!config.has_value()) {
        return failure;
    }
    const Target target = resolve_target(*config, name);
    if (code_only(target)) {
        return start_code_only(target, {});
    }
    // What must hold data: a collection's own store, or at least one of a
    // named graph's members (the graph's database is what the build makes).
    std::shared_ptr<commands::GraphMembers> members;
    if (target.is_named()) {
        if (target.named->collections.empty()) {
            return error_response(
                400, "graph '" + target.name + "' has no member collections or source trees");
        }
        members =
            std::make_shared<commands::GraphMembers>(commands::open_graph_members(*target.named));
        if (!members->any_data()) {
            // A mixed graph builds its code and says so, as `graph build`
            // does (CLI-M59); one with no trees has nothing to build.
            if (!target.named->sources.empty()) {
                return start_code_only(target, code_only_warnings(target, *members));
            }
            return error_response(
                404, "no member collection of graph '" + target.name + "' has any data",
                kNotFoundError);
        }
    } else if (!file_exists(target.db_path)) {
        return missing_target(target);
    }
    const std::optional<Generation> generation =
        resolve_generation(*config, plane, served, model, target, "graph build", failure);
    if (!generation.has_value()) {
        return failure;
    }
    // Entity vectors under the embedding spend rule, decided before the job
    // starts, in the one place the CLI decides it too.
    const graph::EntityEmbedder entity_embedder = resolve_embedder(served, *config, target);
    const graph::EmbedFn embed = entity_embedder.embed;
    const std::string embed_model = entity_embedder.model;
    // What the CLI says beside this build, in its order (CLI-M59): each member
    // without a database, then why the entities stay full-text only. A fact a
    // field already carries -- a gone tree, a stopped embed, a registration
    // that failed -- stays in that field alone.
    std::vector<std::string> warnings;
    if (members != nullptr) {
        warnings = commands::members_without_database(*members);
    }
    if (!embed) {
        warnings.push_back(commands::entity_vectors_skipped(target.name, entity_embedder.note));
    }
    // The edits a collection's first build makes, dry-run before the job
    // starts (CLI-M46), as the CLI's build does: one the config would refuse
    // is never attempted, and the job's warning names it.
    commands::CollectionWrite write;
    write.name = target.name;
    write.config = &*config;
    write.config_path = context.config_path;
    write.enable_graph = !target.is_named();
    commands::CollectionWritePlan plan;
    if (!target.is_named()) {
        plan = commands::plan_collection_write(write);
        if (plan.refused()) {
            return error_response(400, plan.words);
        }
    }
    write.config = nullptr;  // the job outlives the request's config

    const JobRegistry::Started started =
        jobs.start(std::string{kBuildJobKind}, target.job_fields(generation->key),
                   caller_json(admin_caller(request.remote_address)));
    const std::string job_id = started.id;
    const std::string backend = generation->key;
    const std::string kg_model = generation->kg_model;
    workers.run(started.cancellation, [served, &jobs, job_id, target, members, backend, kg_model,
                                       embed, embed_model, force, limit, write, plan, warnings,
                                       cancellation = started.cancellation] {
        try {
            graph::BuildOptions options;
            options.model = kg_model;
            options.embed_model = embed_model;
            options.force = force;
            options.limit = limit;
            options.cancellation = cancellation;
            wire_progress(options, jobs, job_id);
            const graph::ExtractFn extract =
                graph::make_structured_extractor(*served->engine, backend);
            graph::BuildResult result;
            std::optional<nlohmann::json> code;
            // A named graph's build holds its build lock for the whole run,
            // as the CLI's does (57t): a delete is refused while it runs.
            std::optional<platform::FileLock> lock;
            if (target.is_named()) {
                std::string refusal;
                lock = commands::lock_graph_build(target.db_path, target.name, refusal);
                if (!lock.has_value()) {
                    jobs.fail(job_id, refusal);
                    return;
                }
                // The code first, as on the CLI: free, local, no model.
                if (!target.named->sources.empty()) {
                    const commands::GraphSourceBuild build =
                        build_code_layer(target.db_path, target.name, *target.named, force,
                                         cancellation, jobs, job_id);
                    if (build.result.cancelled) {
                        return;
                    }
                    code = code_fields(build);
                }
                std::error_code error;
                std::filesystem::create_directories(target.db_path.parent_path(), error);
                embedstore::Store store{target.db_path};
                options.graph_name = target.name;
                result = graph::build_multi(store, members->members(*target.named), extract, embed,
                                            options);
            } else {
                embedstore::Store store{target.db_path};
                result = graph::build(store, extract, embed, options);
            }
            if (result.cancelled) {
                return;  // the registry already marked it
            }
            nlohmann::json fields = build_fields(target, result);
            if (code.has_value()) {
                fields["code"] = std::move(*code);
            }
            if (!warnings.empty()) {
                fields["warnings"] = warnings;
            }
            // A collection's first successful build records that the graph
            // exists, through the same editor the CLI uses -- byte-identical,
            // and only the edits the plan's dry run took. A failure, or an
            // edit the dry run refused, is a warning on the result naming the
            // edit: the graph is already built. A named graph has nothing to
            // enable: its entry is the enablement.
            if (!target.is_named()) {
                const commands::CollectionRegistration done =
                    commands::register_collection(write, plan);
                if (done.enabled) {
                    fields["enabled"] = true;
                }
                if (!plan.words.empty()) {
                    fields["config_warning"] = plan.words;
                } else if (!done.ok()) {
                    fields["config_warning"] = done.error;
                }
            }
            jobs.finish(job_id, std::move(fields));
        } catch (const std::exception& e) {
            jobs.fail(job_id, e.what());
        }
    });
    return json_response(202, nlohmann::json{{"job_id", job_id}});
}

HttpResponse admin_graph_stats(const AdminConfigContext& context, std::string_view name,
                               const HttpRequest& /*request*/) {
    if (!plain_name(name)) {
        return error_response(400, "'" + std::string{name} + "' is not a plain name");
    }
    HttpResponse failure;
    const std::optional<harness::Config> config = load_now(context, failure);
    if (!config.has_value()) {
        return failure;
    }
    const Target target = resolve_target(*config, name);
    // An unbuilt graph -- or a collection with no data yet -- reports zeros
    // rather than an error: a GUI polling an empty layer must not see one.
    if (!file_exists(target.db_path)) {
        nlohmann::json out = stats_json(embedstore::GraphStats{});
        if (target.is_named()) {
            out["graph"] = target.name;
            out["collections"] = target.named->collections;
        }
        return json_response(200, out);
    }
    try {
        const embedstore::Store store{target.db_path};
        if (!target.is_named()) {
            return json_response(200, stats_json(store.graph_stats()));
        }
        const commands::GraphMembers members = commands::open_graph_members(*target.named);
        const embedstore::GraphStatsMulti stats = store.graph_stats_multi(members.views());
        nlohmann::json out = stats_json(stats.totals);
        out["graph"] = target.name;
        out["collections"] = target.named->collections;
        if (const std::string embed_model = store.graph_meta(embedstore::kGraphMetaEmbedModel);
            !embed_model.empty()) {
            out["embed_model"] = embed_model;
        }
        out["members"] = nlohmann::json::array();
        for (const embedstore::MemberStats& member : stats.members) {
            nlohmann::json row{{"collection", member.collection},
                               {"mentions", member.mentions},
                               {"total_chunks", member.total_chunks},
                               {"chunks_with_mentions", member.chunks_with_mentions},
                               {"stale_files", member.stale_files}};
            if (member.missing) {
                row["missing"] = true;
            }
            out["members"].push_back(std::move(row));
        }
        return json_response(200, out);
    } catch (const std::exception& e) {
        return error_response(500, std::string{"could not read the graph: "} + e.what());
    }
}

HttpResponse admin_graph_entity(const AdminConfigContext& context, std::string_view name,
                                const HttpRequest& request) {
    if (!plain_name(name)) {
        return error_response(400, "'" + std::string{name} + "' is not a plain name");
    }
    const std::string entity = request.query_value("name");
    if (entity.empty()) {
        return error_response(400, "the name query parameter is required");
    }
    HttpResponse failure;
    const std::optional<harness::Config> config = load_now(context, failure);
    if (!config.has_value()) {
        return failure;
    }
    const Target target = resolve_target(*config, name);
    if (!file_exists(target.db_path)) {
        return missing_target(target);
    }
    try {
        const embedstore::Store store{target.db_path};
        std::optional<commands::GraphMembers> members;
        if (target.is_named()) {
            members.emplace(commands::open_graph_members(*target.named));
        }
        std::vector<embedstore::GraphNode> nodes = store.find_nodes(entity);
        bool fuzzy = false;
        nlohmann::json also = nlohmann::json::array();
        if (nodes.empty()) {
            const std::vector<embedstore::NodeResult> hits = store.search_nodes(entity, 5);
            if (hits.empty()) {
                return error_response(404, "no entity matching '" + entity + "'", kNotFoundError);
            }
            fuzzy = true;
            nodes.push_back(hits.front().node);
            for (std::size_t i = 1; i < hits.size(); ++i) {
                also.push_back(hits[i].node.name);
            }
        }
        nlohmann::json data = nlohmann::json::array();
        for (const embedstore::GraphNode& node : nodes) {
            nlohmann::json detail{{"name", node.name},
                                  {"type", node.type},
                                  {"mentions", node.mention_count},
                                  {"dim", node.dim},
                                  {"relations", nlohmann::json::array()},
                                  {"chunks", nlohmann::json::array()}};
            if (!node.description.empty()) {
                detail["description"] = node.description;
            }
            if (node.type == embedstore::kNodeTypeDecision) {
                const embedstore::DecisionNodeMetadata meta =
                    embedstore::parse_decision_node_metadata(node.metadata);
                detail["status"] = meta.status;
                if (!meta.discipline.empty()) {
                    detail["discipline"] = meta.discipline;
                }
            }
            for (const embedstore::Neighbor& neighbor : store.node_neighbors(node.id)) {
                nlohmann::json relation{{"relation", neighbor.relation},
                                        {"direction", neighbor.outgoing ? "out" : "in"},
                                        {"peer", neighbor.peer_name},
                                        {"peer_type", neighbor.peer_type},
                                        {"weight", neighbor.weight}};
                if (!neighbor.description.empty()) {
                    relation["description"] = neighbor.description;
                }
                detail["relations"].push_back(std::move(relation));
            }
            if (members.has_value()) {
                // A named graph's mentions point into member databases:
                // resolved through the member stores, each naming its
                // collection. A missing member or a chunk since reconciled
                // away has no text to show.
                for (const embedstore::ChunkRef& ref : store.node_mention_refs(node.id, 3)) {
                    const auto it = members->stores.find(ref.collection);
                    if (it == members->stores.end() || it->second == nullptr) {
                        continue;
                    }
                    const std::optional<embedstore::Chunk> chunk =
                        it->second->chunk_by_id(ref.chunk_id);
                    if (!chunk.has_value()) {
                        continue;
                    }
                    detail["chunks"].push_back(nlohmann::json{{"collection", ref.collection},
                                                              {"source", chunk->source},
                                                              {"chunk", chunk->ordinal},
                                                              {"text", chunk->text}});
                }
            } else {
                for (const embedstore::Chunk& chunk : store.node_chunks(node.id, 3)) {
                    detail["chunks"].push_back(nlohmann::json{
                        {"source", chunk.source}, {"chunk", chunk.ordinal}, {"text", chunk.text}});
                }
            }
            data.push_back(std::move(detail));
        }
        nlohmann::json out{{"data", std::move(data)}, {"fuzzy", fuzzy}};
        if (!also.empty()) {
            out["also_matched"] = std::move(also);
        }
        return json_response(200, out);
    } catch (const std::exception& e) {
        return error_response(500, std::string{"could not read the graph: "} + e.what());
    }
}

HttpResponse admin_delete_graph(const AdminConfigContext& context, std::string_view name,
                                const HttpRequest& /*request*/) {
    if (!plain_name(name)) {
        return error_response(400, "'" + std::string{name} + "' is not a plain name");
    }
    HttpResponse failure;
    const std::optional<harness::Config> config = load_now(context, failure);
    if (!config.has_value()) {
        return failure;
    }
    const Target target = resolve_target(*config, name);
    if (!file_exists(target.db_path)) {
        return missing_target(target);
    }
    try {
        embedstore::GraphStats stats;
        if (target.is_named()) {
            // Everything in a named graph's database is derived: the file
            // goes, under the graph build lock -- the CLI's one delete, 57t:
            // a 409 while a build of it runs. The graphs: entry stays --
            // DELETE /v1/admin/graphs/{name} removes that.
            const commands::NamedGraphDeletion deletion =
                commands::delete_named_graph(target.db_path, target.name);
            switch (deletion.outcome) {
                case commands::NamedGraphDeletion::Outcome::Absent:
                    return missing_target(target);
                case commands::NamedGraphDeletion::Outcome::Building:
                    return error_response(409, deletion.message, kConflict);
                case commands::NamedGraphDeletion::Outcome::Failed:
                    return error_response(500, deletion.message);
                case commands::NamedGraphDeletion::Outcome::Deleted:
                    break;
            }
            stats = deletion.stats;
        } else {
            embedstore::Store store{target.db_path};
            stats = store.graph_stats();
            store.delete_graph();
        }
        return json_response(
            200, nlohmann::json{{"deleted", nlohmann::json{{"nodes", stats.nodes},
                                                           {"edges", stats.edges},
                                                           {"mentions", stats.mentions}}}});
    } catch (const std::exception& e) {
        return error_response(500, std::string{"could not clear the graph: "} + e.what());
    }
}

HttpResponse admin_set_graph_enabled(const AdminConfigContext& context, std::string_view collection,
                                     const HttpRequest& request) {
    const nlohmann::json body = nlohmann::json::parse(request.body, nullptr, false);
    if (body.is_discarded() || !body.is_object()) {
        return error_response(400, "the request body must be a JSON object");
    }
    const auto it = body.find("enabled");
    if (it == body.end() || !it->is_boolean()) {
        return error_response(400, "enabled (a boolean) is required");
    }
    const bool enabled = it->get<bool>();
    // An absent entry is a 404; every other refusal of the editor -- a name it
    // cannot edit in a hand-written entry, a lock held past the wait -- is the
    // edit's 400 (CLI-M46), never "not found" for an entry the config holds.
    HttpResponse unreadable;
    const std::optional<harness::Config> config = load_now(context, unreadable);
    if (!config.has_value()) {
        return unreadable;
    }
    if (config->find_embedding(collection) == nullptr) {
        return error_response(404,
                              "collection '" + std::string{collection} + "' not found in config",
                              kNotFoundError);
    }
    try {
        harness::edit_config_file(context.config_path, [&](std::string_view content) {
            return harness::set_embedding_graph_enabled(content, collection, enabled);
        });
    } catch (const harness::ConfigEditError& e) {
        return error_response(400, e.what());
    } catch (const harness::ConfigError& e) {
        return error_response(500, std::string{"the config cannot be read: "} + e.what(),
                              kConfigError);
    } catch (const std::exception& e) {
        return error_response(500, e.what());
    }
    return json_response(
        200, nlohmann::json{{"collection", std::string{collection}}, {"enabled", enabled}});
}

HttpResponse admin_build_communities(const AdminConfigContext& context, Handler& plane,
                                     JobRegistry& jobs, JobWorkers& workers, std::string_view name,
                                     const HttpRequest& request) {
    // The set this request runs under (62b), held by any job it starts.
    const std::shared_ptr<const ServedSnapshot> served = plane.snapshot();
    if (!plain_name(name)) {
        return error_response(400, "'" + std::string{name} + "' is not a plain name");
    }
    nlohmann::json body = nlohmann::json::object();
    if (!request.body.empty()) {
        body = nlohmann::json::parse(request.body, nullptr, false);
        if (body.is_discarded() || !body.is_object()) {
            return error_response(400, "the request body must be a JSON object");
        }
    }
    std::string model;
    bool force = false;
    int min_size = 0;
    if (const auto it = body.find("model"); it != body.end() && !it->is_null()) {
        if (!it->is_string()) {
            return error_response(400, "model must be a string");
        }
        model = it->get<std::string>();
    }
    if (const auto it = body.find("force"); it != body.end() && !it->is_null()) {
        if (!it->is_boolean()) {
            return error_response(400, "force must be a boolean");
        }
        force = it->get<bool>();
    }
    if (const auto it = body.find("min_size"); it != body.end() && !it->is_null()) {
        if (!it->is_number_integer() || it->get<int>() < 0) {
            return error_response(400, "min_size must be a non-negative integer");
        }
        min_size = it->get<int>();
    }
    // `"summaries": false` is `--no-summaries` (27k): clustering alone, no
    // model, no backend needed -- the summaries reported absent.
    bool summaries = true;
    if (const auto it = body.find("summaries"); it != body.end() && !it->is_null()) {
        if (!it->is_boolean()) {
            return error_response(400, "summaries must be a boolean");
        }
        summaries = it->get<bool>();
    }
    if (summaries && served->options.served.empty()) {
        return error_response(kNotImplemented,
                              "this server has no generation backend to run the summariser on "
                              "-- send \"summaries\": false to cluster with no model",
                              kBackendUnavailable);
    }
    HttpResponse failure;
    const std::optional<harness::Config> config = load_now(context, failure);
    if (!config.has_value()) {
        return failure;
    }
    const Target target = resolve_target(*config, name);
    if (!file_exists(target.db_path)) {
        return missing_target(target);
    }
    std::optional<Generation> generation;
    graph::EmbedFn embed;
    // Why the summaries stay full-text only, in the CLI's words (CLI-M59);
    // with no summaries no embedder is asked, and nothing is said.
    std::vector<std::string> warnings;
    if (summaries) {
        generation = resolve_generation(*config, plane, served, model, target,
                                        "community summary run", failure);
        if (!generation.has_value()) {
            return failure;
        }
        const graph::EntityEmbedder embedder = resolve_embedder(served, *config, target);
        embed = embedder.embed;
        if (!embed) {
            warnings.push_back(commands::summary_vectors_skipped(target.name, embedder.note));
        }
    }

    const JobRegistry::Started started =
        jobs.start(std::string{kCommunitiesJobKind},
                   target.job_fields(generation.has_value() ? generation->key : std::string{}),
                   caller_json(admin_caller(request.remote_address)));
    const std::string job_id = started.id;
    const std::string backend = generation.has_value() ? generation->key : std::string{};
    const std::string kg_model = generation.has_value() ? generation->kg_model : std::string{};
    const std::filesystem::path db_path = target.db_path;
    workers.run(started.cancellation, [served, &jobs, job_id, db_path, backend, kg_model, embed,
                                       force, min_size, warnings = std::move(warnings),
                                       cancellation = started.cancellation] {
        try {
            embedstore::Store store{db_path};
            graph::CommunitiesOptions options;
            options.model = kg_model;
            options.force = force;
            options.min_size = min_size;
            options.cancellation = cancellation;
            options.on_progress = [&jobs, job_id](int done, int total) {
                jobs.progress(job_id, "summarising communities",
                              nlohmann::json{{"done", done}, {"total", total}});
            };
            const graph::CommunitiesResult result = graph::build_communities(
                store,
                backend.empty() ? graph::SummarizeFn{}
                                : graph::make_summarizer(*served->engine, backend),
                embed, options);
            if (result.cancelled) {
                return;
            }
            nlohmann::json fields{
                {"detected", result.detected},   {"summarized", result.summarized},
                {"unchanged", result.unchanged}, {"failed", result.failed},
                {"pruned", result.pruned},       {"embedded", result.embedded},
                {"clustered", result.clustered}, {"summaries_absent", result.summaries_absent}};
            if (!result.embed_error.empty()) {
                fields["embed_error"] = result.embed_error;
            }
            if (!warnings.empty()) {
                fields["warnings"] = warnings;
            }
            jobs.finish(job_id, std::move(fields));
        } catch (const std::exception& e) {
            jobs.fail(job_id, e.what());
        }
    });
    return json_response(202, nlohmann::json{{"job_id", job_id}});
}

HttpResponse admin_list_communities(const AdminConfigContext& context, std::string_view name,
                                    const HttpRequest& /*request*/) {
    if (!plain_name(name)) {
        return error_response(400, "'" + std::string{name} + "' is not a plain name");
    }
    HttpResponse failure;
    const std::optional<harness::Config> config = load_now(context, failure);
    if (!config.has_value()) {
        return failure;
    }
    const Target target = resolve_target(*config, name);
    nlohmann::json data = nlohmann::json::array();
    if (file_exists(target.db_path)) {
        try {
            const embedstore::Store store{target.db_path};
            for (const embedstore::GraphCommunity& community : store.graph_communities()) {
                nlohmann::json top = nlohmann::json::array();
                for (const embedstore::GraphNode& member : store.community_members(community.id)) {
                    if (top.size() == 3) {
                        break;
                    }
                    top.push_back(member.name);
                }
                nlohmann::json row{{"id", community.id},
                                   {"size", community.size},
                                   {"summary", community.summary},
                                   {"top_members", std::move(top)}};
                if (!community.model.empty()) {
                    row["model"] = community.model;
                }
                data.push_back(std::move(row));
            }
        } catch (const std::exception& e) {
            return error_response(500, std::string{"could not read the graph: "} + e.what());
        }
    }
    return json_response(200, nlohmann::json{{"object", "list"}, {"data", std::move(data)}});
}

HttpResponse admin_dedupe_graph(const AdminConfigContext& context, std::string_view name,
                                const HttpRequest& request) {
    if (!plain_name(name)) {
        return error_response(400, "'" + std::string{name} + "' is not a plain name");
    }
    nlohmann::json body = nlohmann::json::object();
    if (!request.body.empty()) {
        body = nlohmann::json::parse(request.body, nullptr, false);
        if (body.is_discarded() || !body.is_object()) {
            return error_response(400, "the request body must be a JSON object");
        }
    }
    double threshold = embedstore::kDefaultDedupeThreshold;
    bool dry_run = false;
    if (const auto it = body.find("threshold"); it != body.end() && !it->is_null()) {
        if (!it->is_number()) {
            return error_response(400, "threshold must be a number in (0, 1]");
        }
        threshold = it->get<double>();
    }
    // A JSON body cannot carry a NaN or an infinity, so this is the CLI's
    // guard kept the same shape for symmetry (57t).
    if (!std::isfinite(threshold) || threshold <= 0.0 || threshold > 1.0) {
        return error_response(400, "threshold must be a number in (0, 1]");
    }
    if (const auto it = body.find("dry_run"); it != body.end() && !it->is_null()) {
        if (!it->is_boolean()) {
            return error_response(400, "dry_run must be a boolean");
        }
        dry_run = it->get<bool>();
    }
    HttpResponse failure;
    const std::optional<harness::Config> config = load_now(context, failure);
    if (!config.has_value()) {
        return failure;
    }
    const Target target = resolve_target(*config, name);
    if (!file_exists(target.db_path)) {
        return missing_target(target);
    }
    try {
        embedstore::Store store{target.db_path};
        // Per layer, as the CLI reads it (27k): code entities are merged by
        // exact qualified name as they are built; the vector pass over prose
        // is skipped, and the reason said, when there is nothing to compare.
        // One pass and one document with `graph dedupe` (M31).
        operations::GraphDedupePass pass = operations::plan_graph_dedupe(store, threshold, dry_run);
        operations::run_graph_dedupe(store, pass);
        return json_response(200, operations::graph_dedupe_document(pass));
    } catch (const std::exception& e) {
        return error_response(500, std::string{"dedupe failed: "} + e.what());
    }
}

}  // namespace apogee::httpserver
