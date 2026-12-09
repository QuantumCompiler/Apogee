#include "operations/pipeline_events.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "contracts/config.h"
#include "operations/training_reads.h"
#include "platform/pid_lock.h"
#include "support/env_guard.h"
#include "tasks/event_log.h"
#include "training/pipeline.h"
#include "training/store.h"

/// A pipeline's event log, read (65c): `train pipeline attach`'s stream --
/// `pipeline_attached` first, then the logged lines after the cursor with
/// their seq; a cursor past the end refused naming the last seq; a pipeline
/// run before the log was kept attached with `logged: false` and nothing
/// replayed -- and the follow of a log another thread writes while this
/// process holds the pipeline's lock, ending once the lock is let go. The
/// events route's replay is the same bytes.
namespace {

namespace fs = std::filesystem;
using apogee::training::PipelineRunManifest;

struct Home {
    apogee::testing::TempDir root{"pipeline-events-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", root.path().string()};
    apogee::training::TrainingStore store{root.path() / "training"};

    /// A pipeline run's manifest, `status` its status.
    [[nodiscard]] fs::path pipeline(const std::string& id, const std::string& status) const {
        PipelineRunManifest m;
        m.pipeline_run_id = id;
        m.spec_name = "two";
        m.status = status;
        m.started_at = "2026-12-05T09:00:00Z";
        apogee::training::PipelineStageRecord stage;
        stage.name = "a";
        stage.status = "passed";
        m.stages.push_back(stage);
        REQUIRE(apogee::training::write_pipeline_manifest(store.pipeline_dir(id), m).empty());
        return store.pipeline_dir(id);
    }
};

std::string line(int n) {
    return R"({"type":"notice","text":"line )" + std::to_string(n) + R"("})";
}

void log_lines(const fs::path& dir, int from, int to) {
    std::string error;
    std::optional<apogee::tasks::EventLogWriter> writer =
        apogee::tasks::EventLogWriter::open(dir, error);
    REQUIRE(writer.has_value());
    for (int n = from; n <= to; ++n) {
        (void)writer->append(line(n));
    }
}

/// What attach writes, and its refusal.
struct Attached {
    std::string refusal;
    std::vector<std::string> lines;
};

Attached attach(const std::string& id, std::int64_t after) {
    Attached out;
    out.refusal = apogee::operations::attach_pipeline_stream(
        apogee::operations::PipelineAttach{.id = id,
                                           .after = after,
                                           .emit =
                                               [&out](std::string_view text) {
                                                   out.lines.emplace_back(text);
                                                   return true;
                                               },
                                           .stop = {},
                                           .poll = std::chrono::milliseconds{5}},
        apogee::harness::Config{});
    return out;
}

[[nodiscard]] nlohmann::json status_document(const std::string& id) {
    std::string error;
    const std::optional<nlohmann::json> document =
        apogee::operations::training_pipeline_document(id, apogee::harness::Config{}, error);
    REQUIRE(document.has_value());
    return *document;
}

}  // namespace

TEST_CASE("attach replays a finished pipeline's log after its first line, from a cursor",
          "[operations][pipeline_events][65c]") {
    const Home home;
    const std::string id = "pipe-20261205-090000";
    log_lines(home.pipeline(id, "complete"), 1, 4);

    Attached all = attach(id, 0);
    REQUIRE(all.refusal.empty());
    REQUIRE(all.lines.size() == 5);
    const nlohmann::json first = nlohmann::json::parse(all.lines[0]);
    CHECK(first == nlohmann::json{{"type", "pipeline_attached"},
                                  {"pipeline_id", id},
                                  {"after", 0},
                                  {"status", "complete"},
                                  {"live", false},
                                  {"logged", true},
                                  {"last_seq", 4},
                                  {"pipeline", status_document(id)}});
    CHECK(all.lines[1] == R"({"type":"notice","text":"line 1","seq":1})");
    CHECK(all.lines[4] == R"({"type":"notice","text":"line 4","seq":4})");

    // After a cursor: only the lines after it.
    const Attached rest = attach(id, 2);
    REQUIRE(rest.lines.size() == 3);
    CHECK(nlohmann::json::parse(rest.lines[0]).at("after") == 2);
    CHECK(rest.lines[1] == R"({"type":"notice","text":"line 3","seq":3})");
    // The cursor at the end: the first line alone.
    CHECK(attach(id, 4).lines.size() == 1);

    // Past the end: refused, naming the last seq, nothing written.
    const Attached past = attach(id, 9);
    CHECK(past.refusal ==
          "--after 9 is past the end of pipeline " + id + "'s event log: its last seq is 4");
    CHECK(past.lines.empty());

    // The events route's body is the replay's lines, the same bytes.
    const apogee::operations::PipelineEventsReplay replay =
        apogee::operations::pipeline_events_replay(id, 2);
    CHECK(replay.refusal.empty());
    CHECK(replay.body == rest.lines[1] + "\n" + rest.lines[2] + "\n");
}

TEST_CASE("a pipeline run before its log was kept is attached as not logged, nothing replayed",
          "[operations][pipeline_events][65c]") {
    const Home home;
    const std::string id = "pipe-20261205-090001";
    (void)home.pipeline(id, "aborted");
    const Attached attached = attach(id, 0);
    REQUIRE(attached.refusal.empty());
    REQUIRE(attached.lines.size() == 1);
    const nlohmann::json first = nlohmann::json::parse(attached.lines[0]);
    CHECK(first.at("logged") == false);
    CHECK(first.at("last_seq") == 0);
    CHECK(first.at("status") == "aborted");
    CHECK(first.at("pipeline") == status_document(id));
    const apogee::operations::PipelineEventsReplay replay =
        apogee::operations::pipeline_events_replay(id, 0);
    CHECK(replay.refusal.empty());
    CHECK_FALSE(replay.logged);
    CHECK(replay.body.empty());
}

TEST_CASE("attach finds the pipeline by name only, and defaults to the newest",
          "[operations][pipeline_events][65c]") {
    const Home home;
    CHECK(attach("", 0).refusal == "no pipeline runs yet");
    CHECK(attach("../escape", 0).refusal == "'../escape' is not a pipeline run id");
    CHECK(attach("pipe-20261205-000000", 0).refusal == "no pipeline run 'pipe-20261205-000000'");
    const apogee::operations::PipelineEventsReplay unknown =
        apogee::operations::pipeline_events_replay("pipe-20261205-000000", 0);
    CHECK(unknown.unknown);
    CHECK_FALSE(apogee::operations::pipeline_events_replay("a/b", 0).unknown);
    CHECK_FALSE(apogee::operations::pipeline_events_replay("a/b", 0).refusal.empty());

    (void)home.pipeline("pipe-20261205-090001", "aborted");
    (void)home.pipeline("pipe-20261205-090002", "complete");
    const Attached newest = attach("", 0);
    REQUIRE(newest.lines.size() == 1);
    CHECK(nlohmann::json::parse(newest.lines[0]).at("pipeline_id") == "pipe-20261205-090002");
}

TEST_CASE(
    "attach follows a log another thread writes while the lock is held, and ends once it "
    "is let go",
    "[operations][pipeline_events][65c]") {
    const Home home;
    const std::string id = "pipe-20261205-090003";
    const fs::path dir = home.pipeline(id, "running");
    log_lines(dir, 1, 1);
    apogee::platform::PidLock::Refusal refusal;
    std::optional<apogee::platform::PidLock> lock = apogee::platform::PidLock::acquire(
        dir / apogee::training::kPipelineLockFileName, id, true, refusal);
    REQUIRE(lock.has_value());

    std::atomic<int> received{0};
    std::atomic<bool> stopping{false};
    std::vector<std::string> lines;
    std::mutex guard;
    std::future<std::string> attached = std::async(std::launch::async, [&]() {
        return apogee::operations::attach_pipeline_stream(
            apogee::operations::PipelineAttach{.id = id,
                                               .after = 0,
                                               .emit =
                                                   [&](std::string_view text) {
                                                       const std::lock_guard<std::mutex> hold{
                                                           guard};
                                                       lines.emplace_back(text);
                                                       ++received;
                                                       return true;
                                                   },
                                               .stop = [&stopping] { return stopping.load(); },
                                               .poll = std::chrono::milliseconds{5}},
            apogee::harness::Config{});
    });

    // However the test ends, the follow is stopped before its future waits.
    struct StopOnExit {
        std::atomic<bool>& flag;

        ~StopOnExit() {
            flag = true;
        }
    } const stop_on_exit{stopping};

    const auto wait_for = [&received](int count) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
        while (received.load() < count && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        return received.load() >= count;
    };
    // The replay: the first line, then line 1.
    REQUIRE(wait_for(2));
    // A writer appends while the lock is held: each line followed as written.
    std::thread writer{[&dir]() { log_lines(dir, 2, 3); }};
    writer.join();
    REQUIRE(wait_for(4));
    // Still live: the follow has not ended.
    CHECK(attached.wait_for(std::chrono::milliseconds{50}) == std::future_status::timeout);
    // A torn line (a `kill -9` mid-write), then the lock let go: never sent.
    {
        std::ofstream torn{apogee::tasks::event_log_path(dir), std::ios::binary | std::ios::app};
        torn << R"({"type":"iter)";
    }
    lock.reset();
    REQUIRE(attached.wait_for(std::chrono::seconds{10}) == std::future_status::ready);
    CHECK(attached.get().empty());
    const std::lock_guard<std::mutex> hold{guard};
    REQUIRE(lines.size() == 4);
    CHECK(nlohmann::json::parse(lines[0]).at("live") == true);
    CHECK(lines[3] == R"({"type":"notice","text":"line 3","seq":3})");
}
