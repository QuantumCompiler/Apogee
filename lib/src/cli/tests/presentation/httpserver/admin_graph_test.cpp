#include "httpserver/admin_graph.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "agentloop/graph_context.h"
#include "backends/mock.h"
#include "contracts/config.h"
#include "contracts/config_edit.h"
#include "embedstore/store.h"
#include "events/bus.h"
#include "harness/harness.h"
#include "httpserver/handler.h"
#include "httpserver/jobs.h"
#include "httpserver/mux.h"
#include "operations/graph_dedupe_pass.h"
#include "operations/graph_sources.h"
#include "platform/file_lock.h"
#include "support/env_guard.h"

/// The graph slice of the control plane: the build as an async job on the
/// plane's harness with the CLI's resolution and refusals, its progress and
/// counts, cancellation; stats never an error; entity lookup exact then
/// fuzzy; delete; the `enabled` twin through the one editor; and the routes
/// behind the gate through the mux.
namespace {

using apogee::backends::MockProvider;
using apogee::backends::MockTurn;
using apogee::embedstore::Store;
using apogee::httpserver::AdminConfigContext;
using apogee::httpserver::Handler;
using apogee::httpserver::HandlerOptions;
using apogee::httpserver::HttpRequest;
using apogee::httpserver::HttpResponse;
using apogee::httpserver::JobRegistry;
using apogee::httpserver::JobStatus;
using apogee::httpserver::JobWorkers;

constexpr std::string_view kExtraction =
    R"({"entities": [{"name": "Atlas", "type": "system", "description": "collects readings"},
                     {"name": "Vault", "type": "system", "description": "the warehouse"}],
        "relations": [{"source": "Atlas", "target": "Vault", "relation": "stores readings in",
                       "description": ""}]})";

std::string bytes(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

nlohmann::json parsed(const HttpResponse& response) {
    const nlohmann::json body = nlohmann::json::parse(response.body, nullptr, false);
    REQUIRE_FALSE(body.is_discarded());
    return body;
}

/// A job result's `warnings` (CLI-M59), or null when it carries none.
nlohmann::json warnings_of(const apogee::httpserver::JobRecord& record) {
    const auto it = record.result.find("warnings");
    return it == record.result.end() ? nlohmann::json{} : *it;
}

/// The embedding role's backend: none -- the role falls to the default,
/// `mock`, which cannot embed -- or a mock embedder, free or billed per
/// call (CLI-M59).
enum class Embedder { None, Free, Metered };

struct Fixture {
    apogee::testing::TempDir home{"admin-graph-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::path config_path = home.path() / "config" / "config.yaml";
    apogee::harness::Config config;
    std::unique_ptr<apogee::harness::Harness> harness;
    std::shared_ptr<MockProvider> provider;
    std::unique_ptr<Handler> handler;
    apogee::events::Bus bus;
    JobRegistry jobs{bus};
    // Declared after the handler: destroyed first, so every worker is
    // cancelled and joined before the plane it works on goes.
    JobWorkers workers;

    /// `metered_default` makes the default a paid backend (Anthropic with a
    /// key) that the cost policy refuses by fall-through; `extra_config` is
    /// appended verbatim; `embedder` names the embedding role's backend.
    explicit Fixture(std::vector<MockTurn> turns = {MockTurn{std::string{kExtraction}}},
                     bool serve = true, bool metered_default = false,
                     std::string_view extra_config = {}, Embedder embedder = Embedder::None) {
        std::filesystem::create_directories(config_path.parent_path());
        const bool embeds = embedder != Embedder::None;
        std::ofstream{config_path, std::ios::binary}
            << "models:\n  default: " << (metered_default ? "paid" : "mock") << "\n"
            << (embeds ? "  default_embedding: embed\n" : "")
            << "backends:\n  mock:\n    type: mock\n  vendor:\n    type: claude-cli\n"
            << "  paid:\n    type: anthropic\n    api_key: sk-ant-test\n"
            << (embeds ? "  embed:\n    type: mock\n    embedding_model: mock-space\n" : "")
            << extra_config;
        config = apogee::harness::load_config(config_path);
        harness = std::make_unique<apogee::harness::Harness>(config);
        MockProvider::Options options;
        options.backend_name = "mock";
        options.turns = std::move(turns);
        provider = std::make_shared<MockProvider>(std::move(options));
        harness->register_provider("mock", provider);
        // A second mock that claims to be metered: the cost policy is
        // testable against a paid backend with no network.
        MockProvider::Options paid_options;
        paid_options.backend_name = "paid";
        paid_options.turns = {MockTurn{std::string{kExtraction}}};
        paid_options.metered = true;
        harness->register_provider("paid", std::make_shared<MockProvider>(std::move(paid_options)));
        if (embeds) {
            auto embedding = std::make_shared<apogee::backends::MockEmbeddingProvider>("embed");
            embedding->set_model_name("mock-space");
            embedding->set_metered(embedder == Embedder::Metered);
            harness->register_provider("embed", embedding);
        }
        harness->use_default_router();
        HandlerOptions served;
        if (serve) {
            served.served = {"mock", "paid"};
            served.default_backend = metered_default ? "paid" : "mock";
        }
        handler = std::make_unique<Handler>(*harness, served, nullptr);
    }

    void ingest() const {
        Store store{home.path() / "embeddings" / "notes.db"};
        store.replace_source("a.md", {"Atlas collects readings from the field probes."});
        store.replace_source("b.md", {"The warehouse keeps every record for seven years."});
    }

    [[nodiscard]] Store store() const {
        return Store{home.path() / "embeddings" / "notes.db"};
    }

    [[nodiscard]] AdminConfigContext context() const {
        return AdminConfigContext{.config_path = config_path, .startup = &config};
    }

    [[nodiscard]] static HttpRequest request(std::string method, const nlohmann::json& body = {}) {
        HttpRequest out;
        out.method = std::move(method);
        if (!body.is_null()) {
            out.body = body.dump();
        }
        out.remote_address = "127.0.0.1";
        return out;
    }

    [[nodiscard]] HttpResponse build(std::string_view collection, const nlohmann::json& body = {}) {
        return apogee::httpserver::admin_build_graph(context(), *handler, jobs, workers, collection,
                                                     request("POST", body));
    }

    [[nodiscard]] HttpResponse stats(std::string_view collection) const {
        return apogee::httpserver::admin_graph_stats(context(), collection, request("GET"));
    }

    [[nodiscard]] HttpResponse entity(std::string_view collection, std::string name) const {
        HttpRequest get = request("GET");
        get.query["name"] = std::move(name);
        return apogee::httpserver::admin_graph_entity(context(), collection, get);
    }

    [[nodiscard]] HttpResponse remove(std::string_view collection) const {
        return apogee::httpserver::admin_delete_graph(context(), collection, request("DELETE"));
    }

    [[nodiscard]] HttpResponse enable(std::string_view collection,
                                      const nlohmann::json& body) const {
        return apogee::httpserver::admin_set_graph_enabled(context(), collection,
                                                           request("PUT", body));
    }

    [[nodiscard]] HttpResponse communities(std::string_view name, const nlohmann::json& body = {}) {
        return apogee::httpserver::admin_build_communities(context(), *handler, jobs, workers, name,
                                                           request("POST", body));
    }

    [[nodiscard]] HttpResponse list_communities(std::string_view name) const {
        return apogee::httpserver::admin_list_communities(context(), name, request("GET"));
    }

    [[nodiscard]] HttpResponse dedupe(std::string_view name,
                                      const nlohmann::json& body = {}) const {
        return apogee::httpserver::admin_dedupe_graph(context(), name, request("POST", body));
    }

    /// A second member collection for a named graph.
    void ingest_meetings() const {
        Store store{home.path() / "embeddings" / "meetings.db"};
        store.replace_source("c.md", {"Atlas was discussed at the Monday meeting."});
    }

    /// Waits for the job to leave `running`; a test never asserts on a
    /// thread's timing, only on the record it leaves.
    [[nodiscard]] apogee::httpserver::JobRecord wait(const std::string& id) const {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{20};
        while (std::chrono::steady_clock::now() < deadline) {
            const std::optional<apogee::httpserver::JobRecord> record = jobs.get(id);
            REQUIRE(record.has_value());
            if (record->status != JobStatus::Running) {
                return *record;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{10});
        }
        FAIL("the job never finished");
        return {};
    }
};

}  // namespace

TEST_CASE(
    "POST /graph/{name}/build runs the build as a job on the plane's harness and records "
    "the counts, then the enabled write lands through the one editor",
    "[httpserver][admin][graph][build]") {
    Fixture fixture;
    fixture.ingest();
    const std::string before = bytes(fixture.config_path);
    HttpResponse response = fixture.build("notes");
    REQUIRE(response.status == 202);
    const std::string id = parsed(response)["job_id"].get<std::string>();
    const apogee::httpserver::JobRecord done = fixture.wait(id);
    INFO(done.error);
    CHECK(done.status == JobStatus::Succeeded);
    CHECK(done.kind == "graph-build");
    CHECK(done.result["collection"] == "notes");
    CHECK(done.result["files_planned"] == 2);
    CHECK(done.result["files_extracted"] == 2);
    CHECK(done.result["chunks_extracted"] == 2);
    CHECK(done.result["nodes_upserted"] == 2);
    CHECK(done.result["edges_upserted"] == 2);  // one edge, corroborated by the second chunk
    CHECK(done.result["mentions_added"] == 4);
    CHECK(done.result["record_nodes"] == 0);
    CHECK(done.result["enabled"] == true);
    // `mock` cannot embed: why the entities stay full-text only, in the words
    // `graph build notes` says (CLI-M59).
    CHECK(warnings_of(done) == nlohmann::json::array({"entity vectors skipped for \"notes\" -- "
                                                      "backend 'mock' cannot embed; entity search "
                                                      "will be full-text only."}));
    CHECK(fixture.provider->requests().size() == 2);
    CHECK(fixture.provider->requests().front().transient.side_request);
    CHECK(fixture.store().graph_stats().nodes == 2);
    // The config gained the entry and its graph block, exactly as the CLI
    // would have written them.
    const std::string after = bytes(fixture.config_path);
    CHECK(after.starts_with(before));
    CHECK(after.ends_with("embeddings:\n  notes:\n    graph:\n      enabled: true\n"));
    CHECK(apogee::harness::load_config(fixture.config_path).find_embedding("notes")->graph.enabled);

    // A second build plans nothing and leaves the config alone.
    response = fixture.build("notes", nlohmann::json::object());
    REQUIRE(response.status == 202);
    const apogee::httpserver::JobRecord again =
        fixture.wait(parsed(response)["job_id"].get<std::string>());
    CHECK(again.status == JobStatus::Succeeded);
    CHECK(again.result["files_planned"] == 0);
    CHECK_FALSE(again.result.contains("enabled"));
    CHECK(bytes(fixture.config_path) == after);
    // A forced build re-extracts, with the limit honoured.
    response = fixture.build("notes", nlohmann::json{{"force", true}, {"limit", 1}});
    REQUIRE(response.status == 202);
    const apogee::httpserver::JobRecord forced =
        fixture.wait(parsed(response)["job_id"].get<std::string>());
    CHECK(forced.result["chunks_extracted"] == 1);
    CHECK(forced.result["limit_hit"] == true);
}

TEST_CASE("the build route refuses what the CLI refuses, with the status a client acts on",
          "[httpserver][admin][graph][refusals]") {
    Fixture fixture;
    CHECK(fixture.build("notes").status == 404);  // no collection yet
    fixture.ingest();
    CHECK(fixture.build("../x").status == 400);
    CHECK(fixture.build("notes", nlohmann::json{{"model", 7}}).status == 400);
    CHECK(fixture.build("notes", nlohmann::json{{"limit", -1}}).status == 400);
    CHECK(fixture.build("notes", nlohmann::json{{"model", "vendor"}}).status == 400);
    CHECK(fixture.build("notes", nlohmann::json{{"model", "ghost"}}).status == 400);
    CHECK(fixture.store().graph_stats().nodes == 0);
    CHECK(fixture.jobs.list().empty());

    // A metered default is refused by fall-through; named, or reached
    // through the collection's block or the role, it is allowed.
    Fixture metered{{MockTurn{std::string{kExtraction}}}, true, true};
    metered.ingest();
    HttpResponse refused = metered.build("notes");
    CHECK(refused.status == 400);
    CHECK(parsed(refused)["error"]["message"].get<std::string>().find("metered") !=
          std::string::npos);
    CHECK(metered.jobs.list().empty());
    HttpResponse named = metered.build("notes", nlohmann::json{{"model", "mock"}});
    CHECK(named.status == 202);
    CHECK(metered.wait(parsed(named)["job_id"].get<std::string>()).status == JobStatus::Succeeded);
    // The metered backend itself, named explicitly: allowed -- it is the
    // fall-through that is refused, not the backend.
    HttpResponse paid = metered.build("notes", nlohmann::json{{"model", "paid"}, {"force", true}});
    CHECK(paid.status == 202);
    CHECK(metered.wait(parsed(paid)["job_id"].get<std::string>()).status == JobStatus::Succeeded);

    Fixture pinned{{MockTurn{std::string{kExtraction}}},
                   true,
                   true,
                   "embeddings:\n  notes:\n    graph:\n      extract_backend: mock\n"};
    pinned.ingest();
    HttpResponse through_pin = pinned.build("notes");
    CHECK(through_pin.status == 202);
    CHECK(pinned.wait(parsed(through_pin)["job_id"].get<std::string>()).status ==
          JobStatus::Succeeded);

    // No generation backend at all: 501.
    Fixture unserved{{MockTurn{std::string{kExtraction}}}, /*serve=*/false};
    unserved.ingest();
    CHECK(unserved.build("notes").status == 501);
}

TEST_CASE("a build job is cancellable between chunks, and a failing extractor counts",
          "[httpserver][admin][graph][cancel]") {
    Fixture fixture{{MockTurn{"I cannot produce JSON."}, MockTurn{"still prose"}}};
    fixture.ingest();
    HttpResponse response = fixture.build("notes");
    REQUIRE(response.status == 202);
    const apogee::httpserver::JobRecord done =
        fixture.wait(parsed(response)["job_id"].get<std::string>());
    CHECK(done.status == JobStatus::Succeeded);
    CHECK(done.result["chunks_failed"] == 2);
    CHECK(done.result["files_extracted"] == 0);
    CHECK(fixture.store().source_states().empty());

    // Cancel wins: a cancelled job stays cancelled whatever the worker does.
    Fixture slow;
    slow.ingest();
    HttpResponse started = slow.build("notes");
    REQUIRE(started.status == 202);
    const std::string id = parsed(started)["job_id"].get<std::string>();
    REQUIRE(slow.jobs.cancel(id).has_value());
    const apogee::httpserver::JobRecord cancelled = slow.wait(id);
    CHECK(cancelled.status == JobStatus::Cancelled);
}

TEST_CASE(
    "GET stats is never an error, entity lookup is exact then fuzzy, and DELETE clears the "
    "rows",
    "[httpserver][admin][graph][reads]") {
    Fixture fixture;
    // Nothing on disk: zeros, not a 404.
    HttpResponse response = fixture.stats("notes");
    REQUIRE(response.status == 200);
    CHECK(parsed(response)["nodes"] == 0);
    CHECK(parsed(response)["nodes_by_type"].is_object());
    CHECK(fixture.stats("../x").status == 400);
    CHECK(fixture.entity("notes", "Atlas").status == 404);
    CHECK(fixture.remove("notes").status == 404);

    fixture.ingest();
    CHECK(parsed(fixture.stats("notes"))["total_chunks"] == 2);
    CHECK(parsed(fixture.stats("notes"))["stale_files"] == 2);
    REQUIRE(fixture.build("notes").status == 202);
    (void)fixture.wait(fixture.jobs.list().front().id);
    response = fixture.stats("notes");
    CHECK(parsed(response)["nodes"] == 2);
    CHECK(parsed(response)["nodes_by_type"]["system"] == 2);
    CHECK(parsed(response)["chunks_with_mentions"] == 2);
    CHECK(parsed(response)["extract_model"] == "mock");
    CHECK(parsed(response)["stale_files"] == 0);

    CHECK(fixture.entity("notes", "").status == 400);
    response = fixture.entity("notes", "  ATLAS ");
    REQUIRE(response.status == 200);
    nlohmann::json body = parsed(response);
    CHECK(body["fuzzy"] == false);
    REQUIRE(body["data"].size() == 1);
    CHECK(body["data"][0]["name"] == "Atlas");
    CHECK(body["data"][0]["mentions"] == 2);
    REQUIRE(body["data"][0]["relations"].size() == 1);
    CHECK(body["data"][0]["relations"][0]["direction"] == "out");
    CHECK(body["data"][0]["relations"][0]["peer"] == "Vault");
    CHECK(body["data"][0]["chunks"].size() == 2);
    response = fixture.entity("notes", "warehouse");
    REQUIRE(response.status == 200);
    body = parsed(response);
    CHECK(body["fuzzy"] == true);
    CHECK(body["data"][0]["name"] == "Vault");
    CHECK(fixture.entity("notes", "nothing like this").status == 404);

    response = fixture.remove("notes");
    REQUIRE(response.status == 200);
    CHECK(parsed(response)["deleted"]["nodes"] == 2);
    CHECK(parsed(response)["deleted"]["edges"] == 1);
    CHECK(fixture.store().graph_stats().nodes == 0);
    CHECK(fixture.store().chunk_count() == 2);
    CHECK(parsed(fixture.stats("notes"))["nodes"] == 0);
}

TEST_CASE("PUT /embeddings/{name}/graph is the twin of the auto-enable write",
          "[httpserver][admin][graph][enabled]") {
    Fixture fixture{{MockTurn{std::string{kExtraction}}},
                    true,
                    false,
                    "embeddings:\n  notes:\n    chunk_size: 512\n"};
    const std::string before = bytes(fixture.config_path);
    CHECK(fixture.enable("notes", nlohmann::json{{"enabled", "yes"}}).status == 400);
    CHECK(fixture.enable("notes", nlohmann::json::object()).status == 400);
    CHECK(fixture.enable("ghost", nlohmann::json{{"enabled", true}}).status == 404);
    CHECK(bytes(fixture.config_path) == before);

    HttpResponse response = fixture.enable("notes", nlohmann::json{{"enabled", true}});
    REQUIRE(response.status == 200);
    CHECK(parsed(response)["enabled"] == true);
    // Byte-identical to the CLI's own edit of the same file.
    CHECK(bytes(fixture.config_path) ==
          apogee::harness::set_embedding_graph_enabled(before, "notes", true));
    CHECK(apogee::harness::load_config(fixture.config_path).find_embedding("notes")->graph.enabled);
    response = fixture.enable("notes", nlohmann::json{{"enabled", false}});
    REQUIRE(response.status == 200);
    CHECK_FALSE(
        apogee::harness::load_config(fixture.config_path).find_embedding("notes")->graph.enabled);
}

TEST_CASE("PUT /embeddings/{name}/graph answers 404 only for an absent entry",
          "[httpserver][admin][graph][enabled][M46]") {
    // CLI-M46: every editor refusal was a 404, though the entry was there --
    // a lock held past the wait, a hand-written key the editor cannot edit.
    Fixture fixture{{MockTurn{std::string{kExtraction}}},
                    true,
                    false,
                    "embeddings:\n  notes:\n    chunk_size: 512\n"};
    const std::string before = bytes(fixture.config_path);
    CHECK(fixture.enable("ghost", nlohmann::json{{"enabled", true}}).status == 404);
    SECTION("a lock held past the editor's wait") {
        const apogee::platform::FileLock held =
            apogee::harness::lock_config_file(fixture.config_path);
        const HttpResponse response = fixture.enable("notes", nlohmann::json{{"enabled", true}});
        CHECK(response.status == 400);
        CHECK(parsed(response)["error"]["message"].get<std::string>().find("lock") !=
              std::string::npos);
        CHECK(bytes(fixture.config_path) == before);
    }
    SECTION("a hand-written key the line editor does not edit") {
        std::ofstream{fixture.config_path, std::ios::binary}
            << "models:\n  default: mock\nbackends:\n  mock:\n    type: mock\n"
            << "embeddings:\n  \"my notes\":\n    chunk_size: 512\n";
        const std::string written = bytes(fixture.config_path);
        REQUIRE(apogee::harness::load_config(fixture.config_path).find_embedding("my notes") !=
                nullptr);
        const HttpResponse response = fixture.enable("my notes", nlohmann::json{{"enabled", true}});
        CHECK(response.status == 400);
        CHECK(bytes(fixture.config_path) == written);
    }
}

TEST_CASE("a build over a store the config cannot register warns, naming the registration",
          "[httpserver][admin][graph][build][M46]") {
    Fixture fixture;
    {
        Store store{fixture.home.path() / "embeddings" / "my notes.db"};
        store.replace_source("a.md", {"Atlas collects readings from the field probes."});
    }
    const std::string before = bytes(fixture.config_path);
    const HttpResponse response = fixture.build("my notes");
    REQUIRE(response.status == 202);
    const apogee::httpserver::JobRecord done =
        fixture.wait(parsed(response)["job_id"].get<std::string>());
    INFO(done.error);
    CHECK(done.status == JobStatus::Succeeded);
    CHECK(done.result["nodes_upserted"] == 2);
    REQUIRE(done.result.contains("config_warning"));
    const std::string warning = done.result["config_warning"].get<std::string>();
    INFO(warning);
    CHECK(warning.find("cannot be registered") != std::string::npos);
    CHECK(warning.find("retrieval won't expand") != std::string::npos);
    CHECK_FALSE(done.result.contains("enabled"));
    CHECK(bytes(fixture.config_path) == before);
}

TEST_CASE("the graph routes sit behind the gate and dispatch through the mux",
          "[httpserver][admin][graph][mux]") {
    Fixture fixture;
    apogee::httpserver::AdminOptions options;
    options.config_path = fixture.config_path;
    options.startup = fixture.config;
    apogee::httpserver::AdminHandler admin{options, fixture.jobs, fixture.bus};
    const apogee::httpserver::Mux mux{*fixture.handler, admin, "secret"};

    HttpRequest anonymous;
    anonymous.remote_address = "127.0.0.1";  // this machine (62g)
    anonymous.method = "GET";
    anonymous.path = "/v1/admin/graph/notes/stats";
    CHECK(mux.dispatch(anonymous).status == 401);

    HttpRequest stats = anonymous;
    stats.headers["authorization"] = "Bearer secret";
    HttpResponse response = mux.dispatch(stats);
    REQUIRE(response.status == 200);
    CHECK(parsed(response)["nodes"] == 0);

    HttpRequest entity = stats;
    entity.path = "/v1/admin/graph/notes/entity";
    entity.query["name"] = "x";
    CHECK(mux.dispatch(entity).status == 404);  // no collection: the route ran

    HttpRequest build = stats;
    build.method = "POST";
    build.path = "/v1/admin/graph/notes/build";
    CHECK(mux.dispatch(build).status == 404);  // no collection: the route ran
    build.method = "GET";
    CHECK(mux.dispatch(build).status == 405);

    HttpRequest remove = stats;
    remove.method = "DELETE";
    remove.path = "/v1/admin/graph/notes";
    CHECK(mux.dispatch(remove).status == 404);
    remove.method = "GET";
    CHECK(mux.dispatch(remove).status == 405);

    HttpRequest enable = stats;
    enable.method = "PUT";
    enable.path = "/v1/admin/embeddings/notes/graph";
    enable.body = R"({"enabled": true})";
    CHECK(mux.dispatch(enable).status == 404);  // the route ran; no such entry
    apogee::harness::edit_config_file(fixture.config_path, [](std::string_view content) {
        return apogee::harness::append_embedding(content, "notes",
                                                 apogee::harness::EmbeddingConfig{}, false);
    });
    CHECK(mux.dispatch(enable).status == 200);
    CHECK(apogee::harness::load_config(fixture.config_path).find_embedding("notes")->graph.enabled);
}

TEST_CASE(
    "the graph routes resolve a graphs: entry first: a named build into its own database, "
    "stats per member, an entity's chunks by collection, delete removing the file",
    "[httpserver][admin][graph][named]") {
    Fixture fixture{{MockTurn{std::string{kExtraction}}},
                    true,
                    false,
                    "graphs:\n  work:\n    collections: [notes, meetings, absent]\n"};
    // Unbuilt: stats are zeros with the graph's shape; the rest is 404.
    HttpResponse response = fixture.stats("work");
    REQUIRE(response.status == 200);
    CHECK(parsed(response)["nodes"] == 0);
    CHECK(parsed(response)["graph"] == "work");
    CHECK(parsed(response)["collections"].size() == 3);
    CHECK(fixture.entity("work", "atlas").status == 404);
    CHECK(fixture.remove("work").status == 404);
    CHECK(fixture.build("work").status == 404);  // no member has data
    fixture.ingest();
    fixture.ingest_meetings();
    const std::string config_before = bytes(fixture.config_path);
    response = fixture.build("work");
    REQUIRE(response.status == 202);
    const apogee::httpserver::JobRecord done =
        fixture.wait(parsed(response)["job_id"].get<std::string>());
    INFO(done.error);
    CHECK(done.status == JobStatus::Succeeded);
    CHECK(done.result["graph"] == "work");
    CHECK(done.result["collections"].size() == 3);
    // The CLI's lines for the same build, in its order (CLI-M59): the member
    // without a database, then why the entities stay full-text only.
    CHECK(warnings_of(done) ==
          nlohmann::json::array(
              {"member collection \"absent\" has no database -- it contributes nothing this build.",
               "entity vectors skipped for \"work\" -- backend 'mock' cannot embed; entity search "
               "will be full-text only."}));
    CHECK(done.result["files_planned"] == 3);
    CHECK(done.result["nodes_upserted"] == 2);
    CHECK(done.result["mentions_added"] == 6);
    CHECK_FALSE(done.result.contains("enabled"));  // nothing to enable
    CHECK(bytes(fixture.config_path) == config_before);
    CHECK(std::filesystem::exists(apogee::agentloop::graph_db_path("work")));
    CHECK(fixture.store().graph_stats().nodes == 0);  // the member was never written

    response = fixture.stats("work");
    REQUIRE(response.status == 200);
    const nlohmann::json stats = parsed(response);
    CHECK(stats["nodes"] == 2);
    CHECK(stats["mentions"] == 6);
    CHECK(stats["total_chunks"] == 3);
    CHECK(stats["chunks_with_mentions"] == 3);
    REQUIRE(stats["members"].size() == 3);
    CHECK(stats["members"][0]["collection"] == "absent");
    CHECK(stats["members"][0]["missing"] == true);
    CHECK(stats["members"][1]["collection"] == "meetings");
    CHECK(stats["members"][1]["mentions"] == 2);
    CHECK(stats["members"][2]["collection"] == "notes");
    CHECK(stats["members"][2]["chunks_with_mentions"] == 2);

    response = fixture.entity("work", "atlas");
    REQUIRE(response.status == 200);
    const nlohmann::json atlas = parsed(response)["data"][0];
    CHECK(atlas["mentions"] == 3);
    REQUIRE(atlas["chunks"].size() == 3);
    CHECK(atlas["chunks"][0]["collection"] == "meetings");
    CHECK(atlas["chunks"][1]["collection"] == "notes");
    CHECK(atlas["chunks"][1]["source"] == "a.md");

    response = fixture.remove("work");
    REQUIRE(response.status == 200);
    CHECK(parsed(response)["deleted"]["nodes"] == 2);
    CHECK_FALSE(std::filesystem::exists(apogee::agentloop::graph_db_path("work")));
    CHECK(apogee::harness::load_config(fixture.config_path).find_graph("work") != nullptr);
}

TEST_CASE(
    "under a hand-made collision the routes resolve the graphs: entry first, as the CLI "
    "does",
    "[httpserver][admin][graph][named][collision]") {
    // The ban keeps this from being written; a hand-edited config can still
    // say it, and the rule is then what makes `check` right to fail it.
    Fixture fixture{{MockTurn{std::string{kExtraction}}},
                    true,
                    false,
                    "graphs:\n  notes:\n    collections: [meetings]\n"};
    fixture.ingest();
    const HttpResponse stats = fixture.stats("notes");
    REQUIRE(stats.status == 200);
    CHECK(parsed(stats)["graph"] == "notes");  // the graph, not the collection's own
    CHECK(parsed(stats)["nodes"] == 0);
    CHECK(fixture.entity("notes", "atlas").status == 404);  // unbuilt graph, not the store
}

TEST_CASE(
    "POST /graph/{name}/communities runs the summariser as a job; GET lists; the "
    "refusals",
    "[httpserver][admin][graph][communities]") {
    Fixture fixture;
    CHECK(fixture.communities("notes").status == 404);  // no data
    CHECK(fixture.list_communities("notes").status == 200);
    CHECK(parsed(fixture.list_communities("notes"))["data"].empty());
    fixture.ingest();
    CHECK(fixture.communities("notes", nlohmann::json{{"min_size", -1}}).status == 400);
    CHECK(fixture.communities("notes", nlohmann::json{{"model", "vendor"}}).status == 400);
    CHECK(fixture.communities("../x").status == 400);
    HttpResponse response = fixture.build("notes");
    REQUIRE(response.status == 202);
    REQUIRE(fixture.wait(parsed(response)["job_id"].get<std::string>()).status ==
            JobStatus::Succeeded);
    // The mock answers the extraction text as its "summary" -- prose enough.
    response = fixture.communities("notes", nlohmann::json{{"min_size", 2}});
    REQUIRE(response.status == 202);
    const apogee::httpserver::JobRecord done =
        fixture.wait(parsed(response)["job_id"].get<std::string>());
    INFO(done.error);
    CHECK(done.status == JobStatus::Succeeded);
    CHECK(done.kind == "graph-communities");
    CHECK(done.result["detected"] == 1);
    CHECK(done.result["summarized"] == 1);
    CHECK(done.result["unchanged"] == 0);
    CHECK(done.result["embedded"] == 0);
    // Why the summaries stay full-text only, in the words `graph communities`
    // says (CLI-M59).
    CHECK(warnings_of(done) == nlohmann::json::array({"summary vectors skipped for \"notes\" -- "
                                                      "backend 'mock' cannot embed; summaries "
                                                      "will be full-text searchable only."}));
    // One plain call, a side request, the community prompt as the system
    // message and no schema: prose, not JSON.
    REQUIRE(fixture.provider->requests().size() == 3);  // two chunks, one summary
    const apogee::harness::ChatRequest& summary = fixture.provider->requests().back();
    CHECK(summary.transient.side_request);
    CHECK(summary.transient.response_schema.empty());
    CHECK(summary.messages.front().content.plain_text().find("corpus analyst") !=
          std::string::npos);
    // Straight after the job: its store may still be closing (2026-10-07,
    // windows-arm64 answered 500 here -- embedstore/store.cpp's busy timeout).
    response = fixture.list_communities("notes");
    INFO(response.body);
    REQUIRE(response.status == 200);
    const nlohmann::json listed = parsed(response)["data"];
    REQUIRE(listed.size() == 1);
    CHECK(listed[0]["size"] == 2);
    CHECK(listed[0]["top_members"] == nlohmann::json({"Atlas", "Vault"}));
    CHECK(listed[0]["summary"].get<std::string>().find("Atlas") != std::string::npos);
    CHECK(fixture.store().graph_stats().communities == 1);
    // Unchanged on a second run; forced regenerates.
    response = fixture.communities("notes", nlohmann::json{{"min_size", 2}});
    CHECK(fixture.wait(parsed(response)["job_id"].get<std::string>()).result["unchanged"] == 1);
    response = fixture.communities("notes", nlohmann::json{{"min_size", 2}, {"force", true}});
    CHECK(fixture.wait(parsed(response)["job_id"].get<std::string>()).result["summarized"] == 1);
    // The metered default is refused by fall-through here too; 501 unserved.
    Fixture metered{{MockTurn{std::string{kExtraction}}}, true, true};
    metered.ingest();
    response = metered.build("notes", nlohmann::json{{"model", "mock"}});
    REQUIRE(response.status == 202);
    REQUIRE(metered.wait(parsed(response)["job_id"].get<std::string>()).status ==
            JobStatus::Succeeded);
    const HttpResponse refused = metered.communities("notes");
    CHECK(refused.status == 400);
    CHECK(parsed(refused)["error"]["message"].get<std::string>().find("metered") !=
          std::string::npos);
    CHECK(metered.communities("notes", nlohmann::json{{"model", "mock"}}).status == 202);
    Fixture unserved{{MockTurn{std::string{kExtraction}}}, /*serve=*/false};
    unserved.ingest();
    CHECK(unserved.communities("notes").status == 501);
}

TEST_CASE("POST /graph/{name}/dedupe merges synchronously, previews with dry_run, and validates",
          "[httpserver][admin][graph][dedupe]") {
    Fixture fixture;
    CHECK(fixture.dedupe("notes").status == 404);
    fixture.ingest();
    CHECK(fixture.dedupe("notes", nlohmann::json{{"threshold", 0}}).status == 400);
    CHECK(fixture.dedupe("notes", nlohmann::json{{"threshold", "x"}}).status == 400);
    CHECK(fixture.dedupe("notes", nlohmann::json{{"dry_run", 1}}).status == 400);
    HttpResponse response = fixture.build("notes");
    REQUIRE(response.status == 202);
    REQUIRE(fixture.wait(parsed(response)["job_id"].get<std::string>()).status ==
            JobStatus::Succeeded);
    {
        Store store = fixture.store();
        const std::int64_t atlas = store.find_nodes("Atlas").front().id;
        store.update_node_embedding(atlas, {1.0F, 0.0F, 0.0F});
        const std::int64_t twin = store.upsert_node("Atlas Prime", "system", "the twin").id;
        store.update_node_embedding(twin, {0.99F, 0.1F, 0.0F});
        (void)store.add_mention(twin, store.chunks_by_source("b.md").front().id);
    }
    response = fixture.dedupe("notes", nlohmann::json{{"dry_run", true}});
    REQUIRE(response.status == 200);
    nlohmann::json report = parsed(response);
    CHECK(report["dry_run"] == true);
    CHECK(report["threshold"] == 0.92);
    CHECK(report["merged_nodes"] == 1);
    REQUIRE(report["groups"].size() == 1);
    CHECK(report["groups"][0]["kept"] == "Atlas");
    CHECK(report["groups"][0]["kept_type"] == "system");
    CHECK(report["groups"][0]["merged"] == nlohmann::json({"Atlas Prime"}));
    CHECK(fixture.store().find_nodes("Atlas Prime").size() == 1);
    response = fixture.dedupe("notes", nlohmann::json{{"threshold", 0.9}});
    REQUIRE(response.status == 200);
    report = parsed(response);
    CHECK(report["dry_run"] == false);
    CHECK(report["merged_nodes"] == 1);
    CHECK(fixture.store().find_nodes("Atlas Prime").empty());
    CHECK(parsed(fixture.dedupe("notes"))["merged_nodes"] == 0);
}

TEST_CASE("the dedupe route's body is the one pass's document, which the command line prints",
          "[httpserver][admin][graph][dedupe][parity]") {
    // M31: the body was built here alone; it is `operations/graph_dedupe_pass`'s
    // now, the very document `graph dedupe --output-format json` prints.
    Fixture fixture;
    fixture.ingest();
    HttpResponse response = fixture.build("notes");
    REQUIRE(response.status == 202);
    REQUIRE(fixture.wait(parsed(response)["job_id"].get<std::string>()).status ==
            JobStatus::Succeeded);
    const auto preview = [&fixture](double threshold) {
        Store store = fixture.store();
        apogee::operations::GraphDedupePass pass =
            apogee::operations::plan_graph_dedupe(store, threshold, /*dry_run=*/true);
        apogee::operations::run_graph_dedupe(store, pass);
        return apogee::operations::graph_dedupe_document(pass);
    };
    // Nothing to compare: skipped, and said.
    CHECK(fixture.dedupe("notes", nlohmann::json{{"dry_run", true}}).body ==
          preview(apogee::embedstore::kDefaultDedupeThreshold).dump());
    CHECK(preview(apogee::embedstore::kDefaultDedupeThreshold).contains("prose_skipped"));
    {
        Store store = fixture.store();
        const std::int64_t atlas = store.find_nodes("Atlas").front().id;
        store.update_node_embedding(atlas, {1.0F, 0.0F, 0.0F});
        const std::int64_t twin = store.upsert_node("Atlas Prime", "system", "the twin").id;
        store.update_node_embedding(twin, {0.99F, 0.1F, 0.0F});
    }
    const nlohmann::json expected = preview(0.9);
    CHECK(expected.at("merged_nodes") == 1);
    CHECK(fixture.dedupe("notes", nlohmann::json{{"dry_run", true}, {"threshold", 0.9}}).body ==
          expected.dump());
    // A dry run wrote nothing: the merge makes exactly the groups previewed.
    nlohmann::json merged = parsed(fixture.dedupe("notes", nlohmann::json{{"threshold", 0.9}}));
    CHECK(merged.at("dry_run") == false);
    merged["dry_run"] = true;
    CHECK(merged == expected);
}

TEST_CASE("the new graph routes sit behind the gate and dispatch through the mux",
          "[httpserver][admin][graph][mux][global]") {
    Fixture fixture;
    apogee::httpserver::AdminOptions options;
    options.config_path = fixture.config_path;
    options.startup = fixture.config;
    apogee::httpserver::AdminHandler admin{options, fixture.jobs, fixture.bus};
    const apogee::httpserver::Mux mux{*fixture.handler, admin, "secret"};

    HttpRequest anonymous;
    anonymous.remote_address = "127.0.0.1";  // this machine (62g)
    anonymous.method = "GET";
    anonymous.path = "/v1/admin/graphs";
    CHECK(mux.dispatch(anonymous).status == 401);
    HttpRequest graphs = anonymous;
    graphs.headers["authorization"] = "Bearer secret";
    HttpResponse response = mux.dispatch(graphs);
    REQUIRE(response.status == 200);
    CHECK(parsed(response)["data"].empty());

    HttpRequest create = graphs;
    create.method = "POST";
    create.body = R"({"name": "work", "collections": ["notes"]})";
    CHECK(mux.dispatch(create).status == 201);
    HttpRequest one = graphs;
    one.path = "/v1/admin/graphs/work";
    CHECK(mux.dispatch(one).status == 200);
    one.method = "PUT";
    one.body = R"({"collections": ["notes", "meetings"]})";
    CHECK(mux.dispatch(one).status == 200);
    one.method = "PATCH";
    CHECK(mux.dispatch(one).status == 405);

    // The data routes, named-aware: `work` resolves as the graph.
    HttpRequest communities = graphs;
    communities.path = "/v1/admin/graph/work/communities";
    CHECK(mux.dispatch(communities).status == 200);  // the list: empty, unbuilt
    communities.method = "POST";
    CHECK(mux.dispatch(communities).status == 404);  // unbuilt
    HttpRequest dedupe = communities;
    dedupe.path = "/v1/admin/graph/work/dedupe";
    CHECK(mux.dispatch(dedupe).status == 404);
    dedupe.method = "GET";
    CHECK(mux.dispatch(dedupe).status == 405);

    one.method = "DELETE";
    one.body.clear();
    CHECK(mux.dispatch(one).status == 200);
    CHECK(mux.dispatch(one).status == 404);
}

namespace {

/// A source tree for a code graph, outside the fixture's home: two Python
/// modules, one calling the other.
struct SourceTree {
    apogee::testing::TempDir dir{"admin-graph-src-" + std::to_string(std::random_device{}())};

    SourceTree() {
        std::filesystem::create_directories(dir.path() / "pkg");
        std::ofstream{dir.path() / "pkg" / "lib.py", std::ios::binary}
            << "def helper():\n    return 1\n";
        std::ofstream{dir.path() / "pkg" / "app.py", std::ios::binary}
            << "from .lib import helper\n\n\ndef run():\n    return helper() + len([])\n";
    }

    [[nodiscard]] std::string entry() const {
        return "graphs:\n  code:\n    sources: [\"" + dir.path().generic_string() +
               "\"]\n  prose:\n    collections: [notes]\n";
    }

    /// A mixed graph (CLI-M59): this tree and `collections`, the entry
    /// `graph build <name> --source <tree>` leaves over a graph made with
    /// `config add-graph <name> --collections <collections>`.
    [[nodiscard]] std::string mixed(std::string_view name, std::string_view collections) const {
        return "graphs:\n  " + std::string{name} + ":\n    sources: [\"" +
               dir.path().generic_string() + "\"]\n    collections: [" + std::string{collections} +
               "]\n";
    }
};

}  // namespace

TEST_CASE("a code graph builds and updates over the plane with no generation backend served",
          "[httpserver][admin][graph][code]") {
    const SourceTree tree;
    Fixture fixture{{}, /*serve=*/false, false, tree.entry()};

    HttpResponse response = fixture.build("code");
    REQUIRE(response.status == 202);
    const apogee::httpserver::JobRecord built = fixture.wait(parsed(response).at("job_id"));
    REQUIRE(built.status == JobStatus::Succeeded);
    const nlohmann::json code = built.result.at("code");
    CHECK(code.at("files_parsed") == 2);
    CHECK(code.at("files_by_language").at("python") == 2);
    CHECK(code.at("references_resolved").get<int>() >= 2);
    CHECK(code.at("references_unresolved") == 1);  // len, a name -- never a guess
    CHECK(code.at("skipped").empty());
    CHECK_FALSE(built.result.contains("warnings"));  // trees alone: nothing to say (CLI-M59)
    CHECK(fixture.provider->requests().empty());

    const nlohmann::json stats = parsed(fixture.stats("code"));
    CHECK(stats.at("code_files") == 2);
    CHECK(stats.at("edges_extracted").get<int>() > 0);
    CHECK(stats.at("edges_inferred") == 0);

    // `"update": true` is `graph update`: nothing changed, nothing parsed.
    response = fixture.build("code", nlohmann::json{{"update", true}});
    REQUIRE(response.status == 202);
    const apogee::httpserver::JobRecord updated = fixture.wait(parsed(response).at("job_id"));
    REQUIRE(updated.status == JobStatus::Succeeded);
    CHECK(updated.result.at("code").at("files_parsed") == 0);
    CHECK(updated.result.at("code").at("files_unchanged") == 2);

    // Update's refusals, as the CLI's: not a named graph, or one with no trees.
    CHECK(fixture.build("notes", nlohmann::json{{"update", true}}).status == 400);
    CHECK(fixture.build("prose", nlohmann::json{{"update", true}}).status == 400);
    CHECK(fixture.build("code", nlohmann::json{{"update", "yes"}}).status == 400);
    // A graph with prose still needs its extractor: no backend served, 501.
    CHECK(fixture.build("prose").status == 501);
}

TEST_CASE(
    "communities cluster with no model over the plane when asked, and dedupe says what "
    "each layer had",
    "[httpserver][admin][graph][code][model-free]") {
    const SourceTree tree;
    Fixture fixture{{}, /*serve=*/false, false, tree.entry()};
    HttpResponse response = fixture.build("code");
    REQUIRE(response.status == 202);
    REQUIRE(fixture.wait(parsed(response).at("job_id")).status == JobStatus::Succeeded);

    // Summaries wanted with nothing to write them: the 501 says the way out.
    response = fixture.communities("code");
    CHECK(response.status == 501);
    CHECK(response.body.find("\\\"summaries\\\": false") != std::string::npos);
    CHECK(fixture.communities("code", nlohmann::json{{"summaries", 1}}).status == 400);

    response = fixture.communities("code", nlohmann::json{{"summaries", false}, {"min_size", 2}});
    REQUIRE(response.status == 202);
    const apogee::httpserver::JobRecord clustered = fixture.wait(parsed(response).at("job_id"));
    REQUIRE(clustered.status == JobStatus::Succeeded);
    CHECK(clustered.result.at("summarized") == 0);
    CHECK(clustered.result.at("clustered").get<int>() >= 1);
    CHECK(clustered.result.at("summaries_absent").get<int>() >= 1);
    CHECK_FALSE(clustered.result.contains("warnings"));  // no embedder asked, nothing said
    CHECK(fixture.provider->requests().empty());
    const nlohmann::json listed = parsed(fixture.list_communities("code"));
    REQUIRE_FALSE(listed.at("data").empty());
    CHECK(listed.at("data").front().at("summary") == "");

    const nlohmann::json dedupe = parsed(fixture.dedupe("code"));
    CHECK(dedupe.at("merged_nodes") == 0);
    CHECK(dedupe.at("code_entities").get<int>() > 0);
    CHECK(dedupe.at("prose_skipped") == "no prose entities -- nothing to compare by vector");
}

TEST_CASE("DELETE /graph/{id} of a named graph is a 409 while a build holds its lock",
          "[httpserver][admin][graph][delete][lock][57t]") {
    const SourceTree tree;
    Fixture fixture{{}, /*serve=*/false, false, tree.entry()};
    HttpResponse response = fixture.build("code");
    REQUIRE(response.status == 202);
    REQUIRE(fixture.wait(parsed(response).at("job_id")).status == JobStatus::Succeeded);
    const std::filesystem::path db = apogee::agentloop::graph_db_path("code");
    REQUIRE(std::filesystem::exists(db));
    {
        apogee::platform::FileLock::Refusal refusal;
        const std::optional<apogee::platform::FileLock> building =
            apogee::platform::FileLock::acquire(apogee::commands::graph_build_lock_path(db),
                                                std::chrono::milliseconds{0}, refusal);
        REQUIRE(building.has_value());
        const HttpResponse refused = fixture.remove("code");
        CHECK(refused.status == 409);
        CHECK(parsed(refused)["error"]["message"] ==
              "a build of \"code\" is running -- stop it, or wait for it, then delete");
        CHECK(parsed(refused)["error"]["type"] == "conflict");
        CHECK(std::filesystem::exists(db));
        // A build job that finds the lock held fails, saying why -- it never
        // builds into a file a delete is removing.
        response = fixture.build("code", nlohmann::json{{"update", true}});
        REQUIRE(response.status == 202);
        const apogee::httpserver::JobRecord blocked = fixture.wait(parsed(response).at("job_id"));
        CHECK(blocked.status == JobStatus::Failed);
        CHECK(blocked.error.find("another build or a delete of \"code\" is running") !=
              std::string::npos);
    }
    const HttpResponse deleted = fixture.remove("code");
    CHECK(deleted.status == 200);
    CHECK_FALSE(std::filesystem::exists(db));
    CHECK(fixture.remove("code").status == 404);
}

TEST_CASE("a code build's job names a file that is not UTF-8 under mended, and uses it",
          "[httpserver][admin][graph][code][utf8][57t]") {
    const SourceTree tree;
    std::ofstream{tree.dir.path() / "pkg" / "m.py", std::ios::binary}
        << "def caf\xe9_atlas():\n    return 1\n";
    Fixture fixture{{}, /*serve=*/false, false, tree.entry()};
    const HttpResponse response = fixture.build("code");
    REQUIRE(response.status == 202);
    const apogee::httpserver::JobRecord built = fixture.wait(parsed(response).at("job_id"));
    INFO(built.error);
    REQUIRE(built.status == JobStatus::Succeeded);
    const nlohmann::json code = built.result.at("code");
    CHECK(code.at("files_parsed") == 3);
    CHECK(code.at("skipped").empty());
    REQUIRE(code.at("mended").size() == 1);
    CHECK(code.at("mended")[0].at("file") == "pkg/m.py");
    CHECK(code.at("mended")[0].at("bytes") == 1);
}

TEST_CASE(
    "a mixed graph whose members hold no data builds its code over the plane, with no model, "
    "and says why, as the CLI does",
    "[httpserver][admin][graph][code][M59]") {
    // CLI-M59: the route told a code-only graph by its having no collections,
    // so `ghosty` -- a tree and a member with no database -- answered `404 no
    // member collection of graph 'ghosty' has any data` (c-http), and `501`
    // with nothing served, while `graph build ghosty` built its code and
    // exited 0 (c-n1b).
    const SourceTree tree;
    const auto built = [](Fixture& fixture, const nlohmann::json& body,
                          const nlohmann::json& warnings) {
        const HttpResponse response = fixture.build("ghosty", body);
        INFO(response.body);
        REQUIRE(response.status == 202);
        const apogee::httpserver::JobRecord done = fixture.wait(parsed(response).at("job_id"));
        INFO(done.error);
        REQUIRE(done.status == JobStatus::Succeeded);
        CHECK(done.kind == "graph-build");
        CHECK(done.result.at("graph") == "ghosty");
        CHECK(done.result.at("code").at("files_parsed") == 2);
        CHECK(done.result.at("code").at("missing_sources").empty());
        CHECK(warnings_of(done) == warnings);
        CHECK_FALSE(done.result.contains("files_planned"));  // no prose build ran
        CHECK(fixture.provider->requests().empty());         // no extractor call
    };
    const nlohmann::json ghost = nlohmann::json::array(
        {"member collection \"ghost\" has no database -- it contributes nothing this build.",
         "no member collection of \"ghosty\" has any data yet -- only its code was built."});
    SECTION("on a server that serves a generation backend") {
        Fixture fixture{{MockTurn{std::string{kExtraction}}},
                        /*serve=*/true,
                        false,
                        tree.mixed("ghosty", "ghost")};
        built(fixture, nlohmann::json::object(), ghost);
    }
    SECTION("with a model that names no backend: it is never consulted") {
        Fixture fixture{{MockTurn{std::string{kExtraction}}},
                        /*serve=*/true,
                        false,
                        tree.mixed("ghosty", "ghost")};
        built(fixture, nlohmann::json{{"model", "nothing-by-that-name"}}, ghost);
    }
    SECTION("on a server that serves none, as a graph of trees alone builds") {
        Fixture fixture{{}, /*serve=*/false, false, tree.mixed("ghosty", "ghost")};
        built(fixture, nlohmann::json::object(), ghost);
    }
    SECTION("a member whose database holds nothing: only the outcome is said") {
        Fixture fixture{{}, /*serve=*/false, false, tree.mixed("ghosty", "ghost")};
        {
            Store empty{fixture.home.path() / "embeddings" / "ghost.db"};
        }
        built(fixture, nlohmann::json::object(),
              nlohmann::json::array({"no member collection of \"ghosty\" has any data yet -- only "
                                     "its code was built."}));
    }
}

TEST_CASE(
    "a named graph with no trees, a collection never ingested and a mixed graph with data keep "
    "their refusals; a gone tree stays in missing_sources",
    "[httpserver][admin][graph][refusals][M59]") {
    const SourceTree tree;
    const std::string entries = tree.entry() + "  mix:\n    sources: [\"" +
                                tree.dir.path().generic_string() +
                                "\"]\n    collections: [notes, ghost]\n";
    {
        Fixture fixture{{MockTurn{std::string{kExtraction}}}, true, false, entries};
        HttpResponse refused = fixture.build("prose");
        CHECK(refused.status == 404);
        CHECK(parsed(refused)["error"]["message"] ==
              "no member collection of graph 'prose' has any data");
        refused = fixture.build("notes");
        CHECK(refused.status == 404);
        CHECK(parsed(refused)["error"]["message"] == "no graph or collection named 'notes'");
        CHECK(fixture.jobs.list().empty());
    }
    {
        // Nothing served: the graph of collections, and a mixed graph whose
        // member holds data, still need their extractor.
        Fixture unserved{{}, /*serve=*/false, false, entries};
        unserved.ingest();
        for (const std::string_view name : {"prose", "mix"}) {
            INFO(name);
            const HttpResponse refused = unserved.build(name);
            CHECK(refused.status == 501);
            CHECK(parsed(refused)["error"]["message"] ==
                  "this server has no generation backend to run the extractor on");
        }
        CHECK(unserved.jobs.list().empty());
    }
    {
        // A tree gone from a graph of trees alone: `missing_sources` says it,
        // and `warnings` does not repeat it.
        const std::filesystem::path gone =
            tree.dir.path().parent_path() / (tree.dir.path().filename().string() + "-gone");
        Fixture fixture{{},
                        /*serve=*/false,
                        false,
                        "graphs:\n  code:\n    sources: [\"" + tree.dir.path().generic_string() +
                            "\", \"" + gone.generic_string() + "\"]\n"};
        const HttpResponse response = fixture.build("code");
        REQUIRE(response.status == 202);
        const apogee::httpserver::JobRecord done = fixture.wait(parsed(response).at("job_id"));
        INFO(done.error);
        REQUIRE(done.status == JobStatus::Succeeded);
        CHECK(done.result.at("code").at("missing_sources").size() == 1);
        CHECK(done.result.at("code").at("files_parsed") == 2);
        CHECK_FALSE(done.result.contains("warnings"));
    }
}

TEST_CASE(
    "a mixed graph with data says its empty member and the entity-vector skip beside its "
    "code, and its update says neither",
    "[httpserver][admin][graph][code][M59]") {
    // CLI-M59: `build-named-mix` listed `collections: ["notes","ghost"]` and
    // nothing more (http-jobs), where `graph build mix` said both (g6).
    const SourceTree tree;
    Fixture fixture{
        {MockTurn{std::string{kExtraction}}}, true, false, tree.mixed("mix", "notes, ghost")};
    fixture.ingest();
    HttpResponse response = fixture.build("mix");
    REQUIRE(response.status == 202);
    const apogee::httpserver::JobRecord done = fixture.wait(parsed(response).at("job_id"));
    INFO(done.error);
    REQUIRE(done.status == JobStatus::Succeeded);
    CHECK(done.result.at("code").at("files_parsed") == 2);
    CHECK(done.result.at("files_planned") == 2);
    CHECK(done.result.at("collections") == nlohmann::json::array({"notes", "ghost"}));
    CHECK(warnings_of(done) ==
          nlohmann::json::array(
              {"member collection \"ghost\" has no database -- it contributes nothing this build.",
               "entity vectors skipped for \"mix\" -- backend 'mock' cannot embed; entity search "
               "will be full-text only."}));

    response = fixture.build("mix", nlohmann::json{{"update", true}});
    REQUIRE(response.status == 202);
    const apogee::httpserver::JobRecord updated = fixture.wait(parsed(response).at("job_id"));
    REQUIRE(updated.status == JobStatus::Succeeded);
    CHECK(updated.result.at("code").at("files_unchanged") == 2);
    CHECK_FALSE(updated.result.contains("warnings"));
}

TEST_CASE(
    "a paid embedder's skip carries the spend rule's words, on the build and the communities "
    "run",
    "[httpserver][admin][graph][communities][M59]") {
    Fixture fixture{{MockTurn{std::string{kExtraction}}}, true, false, {}, Embedder::Metered};
    fixture.ingest();
    const std::string why =
        "indexed for text search only: 'mock-space' is a paid embedder, and vectorising a whole "
        "collection through it takes --retriever vector (or a retriever: vector pin)";
    HttpResponse response = fixture.build("notes");
    REQUIRE(response.status == 202);
    const apogee::httpserver::JobRecord built = fixture.wait(parsed(response).at("job_id"));
    INFO(built.error);
    REQUIRE(built.status == JobStatus::Succeeded);
    CHECK(built.result.at("entities_embedded") == 0);
    CHECK(warnings_of(built) ==
          nlohmann::json::array({"entity vectors skipped for \"notes\" -- " + why +
                                 "; entity search will be full-text only."}));

    response = fixture.communities("notes", nlohmann::json{{"min_size", 2}});
    REQUIRE(response.status == 202);
    const apogee::httpserver::JobRecord summarized = fixture.wait(parsed(response).at("job_id"));
    INFO(summarized.error);
    REQUIRE(summarized.status == JobStatus::Succeeded);
    CHECK(summarized.result.at("embedded") == 0);
    CHECK(warnings_of(summarized) ==
          nlohmann::json::array({"summary vectors skipped for \"notes\" -- " + why +
                                 "; summaries will be full-text searchable only."}));
}

TEST_CASE("with an embedder that embeds and every member present, no graph job carries warnings",
          "[httpserver][admin][graph][communities][M59]") {
    Fixture fixture{{MockTurn{std::string{kExtraction}}},
                    true,
                    false,
                    "graphs:\n  work:\n    collections: [notes, meetings]\n",
                    Embedder::Free};
    fixture.ingest();
    fixture.ingest_meetings();
    for (const std::string_view name : {"notes", "work"}) {
        INFO(name);
        HttpResponse response = fixture.build(name);
        REQUIRE(response.status == 202);
        const apogee::httpserver::JobRecord built = fixture.wait(parsed(response).at("job_id"));
        INFO(built.error);
        REQUIRE(built.status == JobStatus::Succeeded);
        CHECK(built.result.at("entities_embedded") == 2);
        CHECK_FALSE(built.result.contains("embed_error"));
        CHECK_FALSE(built.result.contains("warnings"));

        response = fixture.communities(name, nlohmann::json{{"min_size", 2}});
        REQUIRE(response.status == 202);
        const apogee::httpserver::JobRecord summarized =
            fixture.wait(parsed(response).at("job_id"));
        INFO(summarized.error);
        REQUIRE(summarized.status == JobStatus::Succeeded);
        CHECK(summarized.result.at("summarized") == 1);
        CHECK(summarized.result.at("embedded") == 1);
        CHECK_FALSE(summarized.result.contains("warnings"));
    }
}

TEST_CASE("a job's warnings reach the admin.job.completed event as they are on the record",
          "[httpserver][admin][graph][events][M59]") {
    Fixture fixture;
    fixture.ingest();
    apogee::events::Subscription subscription = apogee::events::subscribe(fixture.bus);
    const HttpResponse response = fixture.build("notes");
    REQUIRE(response.status == 202);
    const std::string id = parsed(response).at("job_id");
    const apogee::httpserver::JobRecord done = fixture.wait(id);
    REQUIRE(done.status == JobStatus::Succeeded);
    std::optional<apogee::events::Event> completed;
    while (const std::optional<apogee::events::Event> event =
               subscription.subscriber().wait_for(std::chrono::seconds{5})) {
        if (event->type == apogee::events::kJobCompleted && event->data.value("job_id", "") == id) {
            completed = event;
            break;
        }
    }
    REQUIRE(completed.has_value());
    REQUIRE(warnings_of(done).is_array());
    CHECK(completed->data.at("warnings") == warnings_of(done));
}
