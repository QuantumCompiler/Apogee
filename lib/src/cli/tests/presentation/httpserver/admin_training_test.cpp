#include "httpserver/admin_training.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <random>
#include <string>

#include "contracts/config.h"
#include "contracts/layout.h"
#include "events/bus.h"
#include "harness/harness.h"
#include "httpserver/admin.h"
#include "httpserver/handler.h"
#include "httpserver/jobs.h"
#include "httpserver/mux.h"
#include "operations/pipeline_events.h"
#include "platform/pid_lock.h"
#include "platform/platform.h"
#include "support/env_guard.h"
#include "tasks/event_log.h"
#include "training/cycle.h"
#include "training/manifest.h"
#include "training/pipeline.h"
#include "training/store.h"

/// The training reads on the control plane: status with the running ids
/// and the ledgers, the runs list newest first with `data` never null and
/// the kind filter, one run's manifest with an honest 404 (and a 400 for a
/// path-shaped id), the versions -- one ledger or all -- and every route
/// behind the gate. The CLI writes; this only reads what it wrote.
namespace {

using apogee::httpserver::AdminConfigContext;
using apogee::httpserver::HttpRequest;
using apogee::httpserver::HttpResponse;

nlohmann::json parsed(const HttpResponse& response) {
    const nlohmann::json body = nlohmann::json::parse(response.body, nullptr, false);
    REQUIRE_FALSE(body.is_discarded());
    return body;
}

struct Fixture {
    apogee::testing::TempDir home{"admin-training-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::path config_path = home.path() / "config" / "config.yaml";
    apogee::harness::Config config;
    apogee::training::TrainingStore store{home.path() / "training"};

    Fixture() {
        std::filesystem::create_directories(config_path.parent_path());
        std::ofstream{config_path, std::ios::binary} << "backends:\n  mock:\n    type: mock\n";
        config = apogee::harness::load_config(config_path);
    }

    [[nodiscard]] AdminConfigContext context() const {
        return AdminConfigContext{.config_path = config_path, .startup = &config};
    }

    void run(const std::string& id, const std::string& status, bool with_eval = false) const {
        apogee::training::RunManifest m;
        m.run_id = id;
        m.trainer = "mock";
        m.base_model = "/snap";
        m.dataset = "/d.jsonl";
        m.method = "lora";
        m.status = status;
        m.final_loss = 0.25;
        m.started_at = "2026-09-19T12:00:00Z";
        if (with_eval) {
            apogee::training::EvalResults eval;
            eval.passed = true;
            eval.score = 1.0;
            eval.total = 2;
            eval.num_passed = 2;
            m.eval = eval;
        }
        REQUIRE(apogee::training::write_manifest(store.run_dir(id), m).empty());
    }

    void ledger(const std::string& backend, int active, int count) const {
        apogee::training::VersionLedger l;
        l.backend = backend;
        l.active_version = active;
        for (int v = 1; v <= count; ++v) {
            apogee::training::VersionEntry e;
            e.version = v;
            e.run_id = "r" + std::to_string(v);
            e.gguf_path = "/v/" + backend + "/v" + std::to_string(v) + ".gguf";
            e.promoted_at = "2026-09-19T12:00:00Z";
            l.versions.push_back(e);
        }
        REQUIRE(apogee::training::save_ledger(store.versions_dir(), l).empty());
    }

    void pipeline(const std::string& id, const std::string& status,
                  const std::string& started) const {
        apogee::training::PipelineRunManifest m;
        m.pipeline_run_id = id;
        m.spec_name = "skills";
        m.student = "tiny";
        m.base_model = "/snap";
        m.status = status;
        m.started_at = started;
        apogee::training::PipelineStageRecord a;
        a.index = 0;
        a.name = "a";
        a.status = "passed";
        a.run_id = id + "-s0";
        m.stages.push_back(a);
        REQUIRE(apogee::training::write_pipeline_manifest(store.pipeline_dir(id), m).empty());
    }

    [[nodiscard]] static HttpRequest get(const std::string& path) {
        HttpRequest out;
        out.remote_address = "127.0.0.1";  // this machine (62g)
        out.method = "GET";
        out.path = path;
        return out;
    }
};

}  // namespace

TEST_CASE(
    "status reports the runs, the running ids, the ledgers, and the reserved pipeline "
    "fields",
    "[httpserver][admin][training][status]") {
    Fixture fixture;
    const nlohmann::json empty =
        parsed(apogee::httpserver::admin_training_status(fixture.context()));
    CHECK(empty["runs"] == 0);
    CHECK(empty["running"].is_array());
    CHECK(empty["running"].empty());
    CHECK(empty["versions"].is_array());
    CHECK(empty["active_pipeline"].is_null());
    CHECK(empty["cycle_active"] == false);
    CHECK(empty["cycle"].is_null());
    CHECK(empty["cycle_error"].is_null());
    CHECK(empty["pipelines"] == 0);

    fixture.run("20260919-100000", "complete", true);
    fixture.run("20260919-110000", "running");
    fixture.run("20260919-120000", "failed");
    fixture.ledger("tuned", 2, 2);
    const nlohmann::json status =
        parsed(apogee::httpserver::admin_training_status(fixture.context()));
    CHECK(status["runs"] == 3);
    CHECK(status["running"] == nlohmann::json::array({"20260919-110000"}));
    REQUIRE(status["versions"].size() == 1);
    CHECK(status["versions"][0]["backend"] == "tuned");
    CHECK(status["versions"][0]["active_version"] == 2);
    CHECK(status["versions"][0]["kept"] == 2);
    CHECK(status["versions"][0]["total"] == 2);

    // A running pipeline is the active one; a halted cycle's headline fields
    // and the lock show through.
    fixture.pipeline("pipe-20260919-090000", "complete", "2026-09-19T09:00:00Z");
    fixture.pipeline("pipe-20260919-113000", "running", "2026-09-19T11:30:00Z");
    apogee::training::CycleHistory history;
    history.backend = "nightly";
    history.halted = true;
    history.halt_reason = "manual";
    history.consecutive_fails = 2;
    history.anchor_version = 1;
    history.total_runs = 4;
    const std::filesystem::path cycle_dir = fixture.home.path() / "training" / "cycle";
    REQUIRE(apogee::training::save_history(cycle_dir, history).empty());
    // A `running` manifest is the active pipeline only while a live process
    // holds its lock (57g): here, this one.
    CHECK(parsed(apogee::httpserver::admin_training_status(fixture.context()))["active_pipeline"]
              .is_null());
    apogee::platform::PidLock::Refusal refusal;
    const std::optional<apogee::platform::PidLock> pipeline_lock =
        apogee::platform::PidLock::acquire(
            fixture.store.pipeline_dir("pipe-20260919-113000") / "pipeline.lock",
            "pipe-20260919-113000", false, refusal);
    REQUIRE(pipeline_lock.has_value());
    std::string lock_error;
    std::optional<apogee::training::CycleLock> lock =
        apogee::training::CycleLock::acquire(cycle_dir, lock_error);
    REQUIRE(lock.has_value());
    const nlohmann::json busy =
        parsed(apogee::httpserver::admin_training_status(fixture.context()));
    CHECK(busy["pipelines"] == 2);
    CHECK(busy["active_pipeline"] == "pipe-20260919-113000");
    CHECK(busy["cycle_active"] == true);
    CHECK(busy["stale_lock"].is_null());
    // The pipeline's own document names the process that runs it.
    const nlohmann::json running = parsed(
        apogee::httpserver::admin_get_training_run(fixture.context(), "pipe-20260919-113000"));
    CHECK(running["holder"]["pid"] == apogee::platform::current_process_id());
    CHECK(busy["cycle"]["backend"] == "nightly");
    CHECK(busy["cycle"]["halted"] == true);
    CHECK(busy["cycle"]["consecutive_fails"] == 2);
    CHECK(busy["cycle"]["anchor_version"] == 1);
    CHECK(busy["cycle"]["total_runs"] == 4);
    CHECK(busy["cycle_error"].is_null());

    // A pass killed outright (57g): its lock left with a dead id is never a
    // running pass -- `cycle_active` false, the file named.
    lock->release();
    std::ofstream{cycle_dir / "cycle.lock"} << "999999999\n";
    const nlohmann::json stale =
        parsed(apogee::httpserver::admin_training_status(fixture.context()));
    CHECK(stale["cycle_active"] == false);
    CHECK(stale["stale_lock"] == (cycle_dir / "cycle.lock").string());

    // An unreadable history (57h): `cycle` null and `cycle_error` naming the
    // file -- never the fresh install's two nulls.
    for (const std::string body :
         {R"({"backend":"x","runs":[)", R"({"backend":"x","runs":{}})", R"({"halted": "yes"})"}) {
        INFO(body);
        std::ofstream{cycle_dir / "history.json", std::ios::binary} << body;
        const nlohmann::json unreadable =
            parsed(apogee::httpserver::admin_training_status(fixture.context()));
        CHECK(unreadable["cycle"].is_null());
        REQUIRE(unreadable["cycle_error"].is_string());
        CHECK(unreadable["cycle_error"].get<std::string>().starts_with(
            (cycle_dir / "history.json").string()));
    }
}

TEST_CASE(
    "pipelines list under /runs tagged by kind, filter by kind, and read by id; the cycle "
    "route serves the history with the lock state or an honest 404",
    "[httpserver][admin][training][pipelines][cycle]") {
    Fixture fixture;
    fixture.run("20260919-100000", "complete", true);
    fixture.pipeline("pipe-20260919-090000", "aborted", "2026-09-19T09:00:00Z");
    fixture.pipeline("pipe-20260919-113000", "complete", "2026-09-19T11:30:00Z");
    const nlohmann::json all =
        parsed(apogee::httpserver::admin_list_training_runs(fixture.context(), Fixture::get("/x")));
    // Newest first by start time across both kinds: the run started at
    // 12:00, the pipelines at 11:30 and 09:00.
    REQUIRE(all["data"].size() == 3);
    CHECK(all["data"][0]["kind"] == "run");
    CHECK(all["data"][0]["id"] == "20260919-100000");
    CHECK(all["data"][1]["kind"] == "pipeline");
    CHECK(all["data"][1]["id"] == "pipe-20260919-113000");
    CHECK(all["data"][2]["id"] == "pipe-20260919-090000");
    CHECK(all["data"][2]["spec_name"] == "skills");
    CHECK(all["data"][2]["stages"] == 1);
    CHECK(all["data"][2]["passed"] == 1);
    HttpRequest pipelines = Fixture::get("/x");
    pipelines.query["kind"] = "pipeline";
    const nlohmann::json only =
        parsed(apogee::httpserver::admin_list_training_runs(fixture.context(), pipelines));
    REQUIRE(only["data"].size() == 2);
    CHECK(only["data"][0]["kind"] == "pipeline");
    HttpRequest runs = Fixture::get("/x");
    runs.query["kind"] = "run";
    CHECK(parsed(apogee::httpserver::admin_list_training_runs(fixture.context(), runs))["data"]
              .size() == 1);

    const HttpResponse one =
        apogee::httpserver::admin_get_training_run(fixture.context(), "pipe-20260919-113000");
    CHECK(one.status == 200);
    CHECK(parsed(one)["kind"] == "pipeline");
    CHECK(parsed(one)["pipeline"]["pipeline_run_id"] == "pipe-20260919-113000");
    CHECK(parsed(one)["pipeline"]["stages"][0]["run_id"] == "pipe-20260919-113000-s0");
    CHECK(parsed(one)["holder"].is_null());
    // Complete: no resume, and no spec reference recorded (57h).
    CHECK(parsed(one)["resume"].is_null());
    CHECK(parsed(one)["spec_ref"].is_null());
    CHECK(apogee::httpserver::admin_get_training_run(fixture.context(), "pipe-nope").status == 404);
    // There and unreadable is said, never a 404 (57h).
    std::filesystem::create_directories(fixture.store.pipeline_dir("pipe-mistyped"));
    std::ofstream{fixture.store.pipeline_dir("pipe-mistyped") / "manifest.json"}
        << R"({"pipeline_run_id": "pipe-mistyped", "stages": [{"index": "one"}]})";
    const HttpResponse mistyped =
        apogee::httpserver::admin_get_training_run(fixture.context(), "pipe-mistyped");
    CHECK(mistyped.status == 500);
    CHECK(mistyped.body.find("manifest.json") != std::string::npos);
    // The listing skips it, as it skips a malformed one.
    CHECK(parsed(apogee::httpserver::admin_list_training_runs(fixture.context(), pipelines))["data"]
              .size() == 2);

    // No history yet (65a): 200, the empty history, recorded false.
    const HttpResponse fresh = apogee::httpserver::admin_training_cycle(fixture.context());
    CHECK(fresh.status == 200);
    CHECK(parsed(fresh)["recorded"] == false);
    CHECK(parsed(fresh)["runs"].empty());
    CHECK(parsed(fresh)["total_runs"] == 0);
    CHECK(parsed(fresh)["halted"] == false);
    CHECK(parsed(fresh)["active"] == false);
    CHECK(parsed(fresh)["stale_lock"].is_null());
    CHECK_FALSE(std::filesystem::exists(fixture.home.path() / "training" / "cycle"));
    apogee::training::CycleHistory history;
    history.backend = "nightly";
    history.anchor_version = 1;
    history.anchor_score = 0.9;
    history.runs.push_back(apogee::training::CycleRunRecord{.run_at = "2026-09-19T03:00:00Z",
                                                            .gate = "pass",
                                                            .cycle_score = 0.9,
                                                            .promoted_version = 1});
    history.total_runs = 1;
    const std::filesystem::path cycle_dir = fixture.home.path() / "training" / "cycle";
    REQUIRE(apogee::training::save_history(cycle_dir, history).empty());
    const HttpResponse idle = apogee::httpserver::admin_training_cycle(fixture.context());
    CHECK(idle.status == 200);
    CHECK(parsed(idle)["backend"] == "nightly");
    CHECK(parsed(idle)["active"] == false);
    CHECK(parsed(idle)["stale_lock"].is_null());
    CHECK(parsed(idle)["anchor_version"] == 1);
    CHECK(parsed(idle)["runs"][0]["gate"] == "pass");
    CHECK(parsed(idle)["halted"] == false);
    CHECK(parsed(idle)["recorded"] == true);
    std::string lock_error;
    std::optional<apogee::training::CycleLock> lock =
        apogee::training::CycleLock::acquire(cycle_dir, lock_error);
    REQUIRE(lock.has_value());
    CHECK(parsed(apogee::httpserver::admin_training_cycle(fixture.context()))["active"] == true);
    // A dead pass's lock (57g): not active, its file named.
    lock->release();
    std::ofstream{cycle_dir / "cycle.lock"} << "999999999\n";
    const nlohmann::json stale =
        parsed(apogee::httpserver::admin_training_cycle(fixture.context()));
    CHECK(stale["active"] == false);
    CHECK(stale["stale_lock"] == (cycle_dir / "cycle.lock").string());
    std::ofstream{cycle_dir / "history.json"} << "{";
    CHECK(apogee::httpserver::admin_training_cycle(fixture.context()).status == 500);
}

TEST_CASE(
    "the runs list is newest first with data never null, the kind filter applies, and "
    "one run is its manifest or an honest 404",
    "[httpserver][admin][training][runs]") {
    Fixture fixture;
    const HttpResponse none =
        apogee::httpserver::admin_list_training_runs(fixture.context(), Fixture::get("/x"));
    CHECK(none.status == 200);
    CHECK(parsed(none)["object"] == "list");
    CHECK(parsed(none)["data"].is_array());
    CHECK(parsed(none)["data"].empty());

    fixture.run("20260919-100000", "complete", true);
    fixture.run("20260919-110000", "running");
    const nlohmann::json listed =
        parsed(apogee::httpserver::admin_list_training_runs(fixture.context(), Fixture::get("/x")));
    REQUIRE(listed["data"].size() == 2);
    CHECK(listed["data"][0]["id"] == "20260919-110000");
    CHECK(listed["data"][0]["status"] == "running");
    CHECK(listed["data"][0]["kind"] == "run");
    CHECK_FALSE(listed["data"][0].contains("eval_passed"));
    CHECK(listed["data"][1]["eval_passed"] == true);
    CHECK(listed["data"][1]["eval_score"] == 1.0);

    HttpRequest runs_only = Fixture::get("/x");
    runs_only.query["kind"] = "run";
    CHECK(parsed(apogee::httpserver::admin_list_training_runs(fixture.context(), runs_only))["data"]
              .size() == 2);
    HttpRequest pipelines = Fixture::get("/x");
    pipelines.query["kind"] = "pipeline";
    CHECK(parsed(apogee::httpserver::admin_list_training_runs(fixture.context(), pipelines))["data"]
              .empty());
    HttpRequest bad = Fixture::get("/x");
    bad.query["kind"] = "job";
    CHECK(apogee::httpserver::admin_list_training_runs(fixture.context(), bad).status == 400);

    const HttpResponse one =
        apogee::httpserver::admin_get_training_run(fixture.context(), "20260919-100000");
    CHECK(one.status == 200);
    CHECK(parsed(one)["kind"] == "run");
    CHECK(parsed(one)["run"]["run_id"] == "20260919-100000");
    CHECK(parsed(one)["run"]["trainer"] == "mock");
    CHECK(parsed(one)["run"]["eval_results"]["passed"] == true);
    CHECK(apogee::httpserver::admin_get_training_run(fixture.context(), "nope").status == 404);
    CHECK(apogee::httpserver::admin_get_training_run(fixture.context(), "../x").status == 400);
}

TEST_CASE("versions: one ledger by backend or 404, else every ledger as a list",
          "[httpserver][admin][training][versions]") {
    Fixture fixture;
    const HttpResponse none =
        apogee::httpserver::admin_list_training_versions(fixture.context(), Fixture::get("/x"));
    CHECK(none.status == 200);
    CHECK(parsed(none)["data"].is_array());
    CHECK(parsed(none)["data"].empty());
    HttpRequest missing = Fixture::get("/x");
    missing.query["backend"] = "tuned";
    CHECK(apogee::httpserver::admin_list_training_versions(fixture.context(), missing).status ==
          404);

    fixture.ledger("tuned", 3, 3);
    fixture.ledger("alpha", 1, 1);
    const nlohmann::json one =
        parsed(apogee::httpserver::admin_list_training_versions(fixture.context(), missing));
    CHECK(one["backend_name"] == "tuned");
    CHECK(one["active_version"] == 3);
    CHECK(one["versions"].size() == 3);
    CHECK(one["versions"][2]["gguf_path"] == "/v/tuned/v3.gguf");
    const nlohmann::json all = parsed(
        apogee::httpserver::admin_list_training_versions(fixture.context(), Fixture::get("/x")));
    REQUIRE(all["data"].size() == 2);
    CHECK(all["data"][0]["backend_name"] == "alpha");
    CHECK(all["data"][1]["backend_name"] == "tuned");
}

TEST_CASE(
    "the training routes are gated, served through the mux, and nothing under them "
    "mutates",
    "[httpserver][admin][training][mux]") {
    Fixture fixture;
    fixture.run("20260919-100000", "complete");
    apogee::harness::Harness harness{fixture.config};
    apogee::httpserver::Handler handler{harness, {}, nullptr};
    apogee::events::Bus bus;
    apogee::httpserver::JobRegistry jobs{bus};
    apogee::httpserver::AdminOptions options;
    options.config_path = fixture.config_path;
    options.startup = fixture.config;
    apogee::httpserver::AdminHandler admin{options, jobs, bus};
    const apogee::httpserver::Mux mux{handler, admin, "secret"};

    apogee::training::CycleHistory history;
    history.backend = "nightly";
    REQUIRE(apogee::training::save_history(fixture.home.path() / "training" / "cycle", history)
                .empty());
    for (const char* path : {"/v1/admin/training/status", "/v1/admin/training/runs",
                             "/v1/admin/training/runs/20260919-100000",
                             "/v1/admin/training/versions", "/v1/admin/training/cycle"}) {
        HttpRequest probe = Fixture::get(path);
        INFO(path);
        CHECK(mux.dispatch(probe).status == 401);
        probe.headers["authorization"] = "Bearer secret";
        CHECK(mux.dispatch(probe).status == 200);
    }
    HttpRequest by_query = Fixture::get("/v1/admin/training/runs");
    by_query.query["kind"] = "pipeline";
    by_query.headers["authorization"] = "Bearer secret";
    const HttpResponse filtered = mux.dispatch(by_query);
    CHECK(filtered.status == 200);
    CHECK(parsed(filtered)["data"].empty());

    HttpRequest post = Fixture::get("/v1/admin/training/runs");
    post.method = "POST";
    post.headers["authorization"] = "Bearer secret";
    CHECK(mux.dispatch(post).status != 200);
    HttpRequest promote = Fixture::get("/v1/admin/training/promote");
    promote.method = "POST";
    promote.headers["authorization"] = "Bearer secret";
    CHECK(mux.dispatch(promote).status == 404);
    for (const char* path : {"/v1/admin/training/cycle/halt", "/v1/admin/training/cycle/resume",
                             "/v1/admin/training/cycle/run", "/v1/admin/training/regime/run",
                             "/v1/admin/training/pipelines/x/resume"}) {
        HttpRequest control = Fixture::get(path);
        control.method = "POST";
        control.headers["authorization"] = "Bearer secret";
        INFO(path);
        CHECK(mux.dispatch(control).status == 404);
    }
    HttpRequest halt_get = Fixture::get("/v1/admin/training/cycle/halt");
    halt_get.headers["authorization"] = "Bearer secret";
    CHECK(mux.dispatch(halt_get).status == 404);
}

TEST_CASE(
    "a pipeline's events route answers its log's lines after a cursor as attach replays "
    "them, behind the gate; 404 for an unknown pipeline, 400 for a path",
    "[httpserver][admin][training][mux][65c]") {
    Fixture fixture;
    const std::string id = "pipe-20261205-100000";
    fixture.pipeline(id, "complete", "2026-12-05T10:00:00Z");
    {
        std::string error;
        std::optional<apogee::tasks::EventLogWriter> writer =
            apogee::tasks::EventLogWriter::open(fixture.store.pipeline_dir(id), error);
        REQUIRE(writer.has_value());
        (void)writer->append(R"({"type":"job","verb":"train pipeline run"})");
        (void)writer->append(R"({"type":"notice","text":"[pipeline] two"})");
        (void)writer->append(
            R"({"type":"stage","index":1,"count":1,"label":"a","state":"passed"})");
    }
    apogee::harness::Harness harness{fixture.config};
    apogee::httpserver::Handler handler{harness, {}, nullptr};
    apogee::events::Bus bus;
    apogee::httpserver::JobRegistry jobs{bus};
    apogee::httpserver::AdminOptions options;
    options.config_path = fixture.config_path;
    options.startup = fixture.config;
    apogee::httpserver::AdminHandler admin{options, jobs, bus};
    const apogee::httpserver::Mux mux{handler, admin, "secret"};

    HttpRequest request = Fixture::get("/v1/admin/training/pipelines/" + id + "/events");
    CHECK(mux.dispatch(request).status == 401);
    request.headers["authorization"] = "Bearer secret";
    HttpResponse all = mux.dispatch(request);
    CHECK(all.status == 200);
    CHECK(all.content_type == "application/x-ndjson");
    CHECK(all.body == R"({"type":"job","verb":"train pipeline run","seq":1})"
                      "\n"
                      R"({"type":"notice","text":"[pipeline] two","seq":2})"
                      "\n"
                      R"({"type":"stage","index":1,"count":1,"label":"a","state":"passed","seq":3})"
                      "\n");

    // After a cursor: the same bytes attach replays after its first line.
    request.query["after"] = "1";
    const HttpResponse rest = mux.dispatch(request);
    CHECK(rest.status == 200);
    std::string replayed;
    bool first = true;
    REQUIRE(apogee::operations::attach_pipeline_stream(
                apogee::operations::PipelineAttach{.id = id,
                                                   .after = 1,
                                                   .emit =
                                                       [&](std::string_view line) {
                                                           if (!first) {
                                                               replayed += std::string{line} + "\n";
                                                           }
                                                           first = false;
                                                           return true;
                                                       },
                                                   .stop = {},
                                                   .poll = std::chrono::milliseconds{5}},
                fixture.config)
                .empty());
    CHECK(rest.body == replayed);

    request.query["after"] = "7";
    HttpResponse past = mux.dispatch(request);
    CHECK(past.status == 400);
    CHECK(past.body.find("its last seq is 3") != std::string::npos);
    request.query["after"] = "x";
    CHECK(mux.dispatch(request).status == 400);
    request.query.erase("after");

    HttpRequest unknown = Fixture::get("/v1/admin/training/pipelines/pipe-20261205-000000/events");
    unknown.headers["authorization"] = "Bearer secret";
    CHECK(mux.dispatch(unknown).status == 404);
    HttpRequest dotted = Fixture::get("/v1/admin/training/pipelines/../events");
    dotted.headers["authorization"] = "Bearer secret";
    CHECK(mux.dispatch(dotted).status != 200);
    CHECK(apogee::httpserver::admin_pipeline_events(Fixture::get("/"), "..").status == 400);

    // A pipeline run before its log was kept: no lines.
    fixture.pipeline("pipe-20261205-100001", "aborted", "2026-12-05T10:00:01Z");
    HttpRequest older = Fixture::get("/v1/admin/training/pipelines/pipe-20261205-100001/events");
    older.headers["authorization"] = "Bearer secret";
    const HttpResponse none = mux.dispatch(older);
    CHECK(none.status == 200);
    CHECK(none.body.empty());
}
