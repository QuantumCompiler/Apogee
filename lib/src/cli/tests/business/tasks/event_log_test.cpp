#include "tasks/event_log.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "support/env_guard.h"
#include "tasks/ledger.h"

/// A task's event log (59e): each line appended whole and numbered by its
/// place; a read after a cursor gives exactly the lines after it; a torn
/// last line is never served and is cut off by the next writer, which
/// numbers on from the lines kept; and a follower serves a writer's lines as
/// they land, ending at `task_finished` or when the task no longer runs.
namespace {

namespace t = apogee::tasks;

constexpr std::string_view kId = "task-20261130-120000";

struct Fixture {
    apogee::testing::TempDir dir{"task-events-" + std::to_string(std::random_device{}())};
    std::filesystem::path root = dir.path() / "tasks";
};

std::string line(int n) {
    return R"({"type":"notice","text":"line )" + std::to_string(n) + R"("})";
}

const std::string kFinished =
    R"({"reason":"done","status":"done","task":{},"task_id":"x","type":"task_finished"})";

std::string file_bytes(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    return std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

}  // namespace

TEST_CASE("each line is appended whole and numbered from 1", "[tasks][event_log]") {
    const Fixture fixture;
    std::string error;
    std::optional<t::EventLogWriter> writer = t::EventLogWriter::open(fixture.root, kId, error);
    REQUIRE(writer.has_value());
    CHECK(writer->last_seq() == 0);
    CHECK(writer->append(line(1)) == 1);
    CHECK(writer->append(line(2)) == 2);
    CHECK(writer->append(line(3)) == 3);
    // The file is the lines exactly, one per line: the stream, never
    // re-serialised and with no field added.
    CHECK(file_bytes(t::event_log_path(fixture.root, kId)) ==
          line(1) + "\n" + line(2) + "\n" + line(3) + "\n");
}

TEST_CASE("a read after a cursor gives exactly the lines after it", "[tasks][event_log]") {
    const Fixture fixture;
    CHECK_FALSE(t::read_after(fixture.root, kId, 0).exists);  // a task with no log
    std::string error;
    std::optional<t::EventLogWriter> writer = t::EventLogWriter::open(fixture.root, kId, error);
    REQUIRE(writer.has_value());
    for (int n = 1; n <= 5; ++n) {
        (void)writer->append(line(n));
    }
    const t::LogRead all = t::read_after(fixture.root, kId, 0);
    CHECK(all.exists);
    CHECK(all.last_seq == 5);
    REQUIRE(all.lines.size() == 5);
    CHECK(all.lines.front().seq == 1);
    CHECK(all.lines.front().line == line(1));

    const t::LogRead tail = t::read_after(fixture.root, kId, 3);
    REQUIRE(tail.lines.size() == 2);
    CHECK(tail.lines[0].seq == 4);
    CHECK(tail.lines[0].line == line(4));
    CHECK(tail.lines[1].seq == 5);

    // A cursor at or past the end: nothing, and the last seq said.
    const t::LogRead past = t::read_after(fixture.root, kId, 9);
    CHECK(past.lines.empty());
    CHECK(past.last_seq == 5);
}

TEST_CASE("a torn last line is never served, and the next writer cuts it off",
          "[tasks][event_log]") {
    const Fixture fixture;
    {
        std::string error;
        std::optional<t::EventLogWriter> writer = t::EventLogWriter::open(fixture.root, kId, error);
        REQUIRE(writer.has_value());
        (void)writer->append(line(1));
        (void)writer->append(line(2));
    }
    // A kill -9 mid-write: half a line, no newline.
    {
        std::ofstream out{t::event_log_path(fixture.root, kId), std::ios::binary | std::ios::app};
        out << R"({"type":"notice","te)";
    }
    const t::LogRead torn = t::read_after(fixture.root, kId, 0);
    CHECK(torn.last_seq == 2);
    CHECK(torn.lines.size() == 2);

    // The resumed run's writer: the torn bytes gone, its first line seq 3.
    std::string error;
    std::optional<t::EventLogWriter> writer = t::EventLogWriter::open(fixture.root, kId, error);
    REQUIRE(writer.has_value());
    CHECK(writer->last_seq() == 2);
    CHECK(writer->append(line(3)) == 3);
    CHECK(file_bytes(t::event_log_path(fixture.root, kId)) ==
          line(1) + "\n" + line(2) + "\n" + line(3) + "\n");
}

TEST_CASE("a follower serves a writer's lines as they land and ends at task_finished",
          "[tasks][event_log]") {
    const Fixture fixture;
    std::string error;
    std::optional<t::EventLogWriter> writer = t::EventLogWriter::open(fixture.root, kId, error);
    REQUIRE(writer.has_value());
    (void)writer->append(line(1));
    (void)writer->append(line(2));

    std::vector<t::LoggedLine> seen;
    std::atomic<bool> following{true};
    std::optional<t::FollowEnd> end;
    std::thread follower{[&]() {
        end = t::follow_log(t::FollowRequest{.root = fixture.root,
                                             .id = std::string{kId},
                                             .after = 1,
                                             .emit =
                                                 [&seen](const t::LoggedLine& logged) {
                                                     seen.push_back(logged);
                                                     return true;
                                                 },
                                             .running = [] { return true; },
                                             .stop = {},
                                             .poll = std::chrono::milliseconds{5}});
        following = false;
    }};
    std::this_thread::sleep_for(std::chrono::milliseconds{30});
    (void)writer->append(line(3));
    std::this_thread::sleep_for(std::chrono::milliseconds{30});
    CHECK(following.load());  // live: still waiting for more
    (void)writer->append(kFinished);
    (void)writer->append(line(99));  // after the end: never served
    follower.join();
    REQUIRE(end.has_value());
    CHECK(*end == t::FollowEnd::Finished);
    REQUIRE(seen.size() == 3);
    CHECK(seen[0].seq == 2);
    CHECK(seen[1].seq == 3);
    CHECK(seen[2].seq == 4);
    CHECK(seen[2].line == kFinished);
}

TEST_CASE("a follower ends once the task no longer runs and its lines are served, or is stopped",
          "[tasks][event_log]") {
    const Fixture fixture;
    std::string error;
    std::optional<t::EventLogWriter> writer = t::EventLogWriter::open(fixture.root, kId, error);
    REQUIRE(writer.has_value());
    (void)writer->append(line(1));
    (void)writer->append(line(2));

    std::vector<std::int64_t> seen;
    const auto emit = [&seen](const t::LoggedLine& logged) {
        seen.push_back(logged.seq);
        return true;
    };
    // Nobody runs it (the lock names no process): what is there, then the end.
    CHECK(t::follow_log(t::FollowRequest{.root = fixture.root,
                                         .id = std::string{kId},
                                         .after = 0,
                                         .emit = emit,
                                         .running = {},
                                         .stop = {},
                                         .poll = std::chrono::milliseconds{5}}) ==
          t::FollowEnd::NotRunning);
    CHECK(seen == std::vector<std::int64_t>{1, 2});

    // Stopped by the caller while it waits on a live task.
    seen.clear();
    std::atomic<int> polls{0};
    CHECK(t::follow_log(t::FollowRequest{.root = fixture.root,
                                         .id = std::string{kId},
                                         .after = 2,
                                         .emit = emit,
                                         .running = [] { return true; },
                                         .stop = [&polls] { return ++polls > 3; },
                                         .poll = std::chrono::milliseconds{5}}) ==
          t::FollowEnd::Stopped);
    CHECK(seen.empty());

    // An emit that refuses stops it at once.
    CHECK(t::follow_log(t::FollowRequest{.root = fixture.root,
                                         .id = std::string{kId},
                                         .after = 0,
                                         .emit = [](const t::LoggedLine&) { return false; },
                                         .running = [] { return true; },
                                         .stop = {},
                                         .poll = std::chrono::milliseconds{5}}) ==
          t::FollowEnd::Stopped);
}

TEST_CASE("only task_finished is a task's last event", "[tasks][event_log]") {
    CHECK(t::is_task_finished(kFinished));
    CHECK_FALSE(t::is_task_finished(R"({"type":"notice","text":"task_finished"})"));
    CHECK_FALSE(t::is_task_finished("not json task_finished"));
}

TEST_CASE("one writer, under the lock: the lock's holder writes, the log continues across runs",
          "[tasks][event_log]") {
    const Fixture fixture;
    std::string error;
    {
        std::optional<t::TaskLock> lock = t::TaskLock::acquire(fixture.root, kId, error);
        REQUIRE(lock.has_value());
        std::optional<t::EventLogWriter> writer = t::EventLogWriter::open(fixture.root, kId, error);
        REQUIRE(writer.has_value());
        (void)writer->append(line(1));
        // A second run of the task is refused the lock, so it never writes.
        std::string refused;
        CHECK_FALSE(t::TaskLock::acquire(fixture.root, "task-other", refused).has_value());
        lock->release();
    }
    std::optional<t::TaskLock> lock = t::TaskLock::acquire(fixture.root, kId, error);
    REQUIRE(lock.has_value());
    std::optional<t::EventLogWriter> writer = t::EventLogWriter::open(fixture.root, kId, error);
    REQUIRE(writer.has_value());
    CHECK(writer->append(line(2)) == 2);
}
