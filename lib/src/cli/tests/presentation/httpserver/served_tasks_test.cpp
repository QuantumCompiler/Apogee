#include "httpserver/served_tasks.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

/// The served task's host (59e), over a scripted runner: a start answers
/// once the run has begun -- its id -- or with the refusal when it ended
/// first; the run goes on after the start has answered, whatever becomes of
/// whoever asked; and `serve` stopping cancels every run through its stop
/// token and waits for it. No task, no port.
namespace {

using apogee::httpserver::ServedTaskHooks;
using apogee::httpserver::ServedTaskRequest;
using apogee::httpserver::ServedTasks;
using apogee::httpserver::ServedTasksOptions;
using apogee::httpserver::ServedTaskStart;
using namespace std::chrono_literals;

/// A runner the test releases: it begins, then waits for `release` or its
/// stop.
struct Gate {
    std::mutex mutex;
    std::condition_variable changed;
    bool released = false;
    bool finished = false;
    bool cancelled = false;

    int run(const ServedTaskRequest& request, const ServedTaskHooks& hooks) {
        if (request.argv.size() > 2 && request.argv[2] == "refuse") {
            *hooks.diagnostics << "apogee task: --allow write_file: the config denies it\n";
            return 1;
        }
        hooks.started("task-" + request.argv[2]);
        std::unique_lock lock{mutex};
        while (!released && !hooks.stop.stop_requested()) {
            changed.wait_for(lock, 5ms);
        }
        cancelled = hooks.stop.stop_requested();
        finished = true;
        changed.notify_all();
        return cancelled ? 130 : 0;
    }

    void release() {
        {
            const std::lock_guard lock{mutex};
            released = true;
        }
        changed.notify_all();
    }

    bool wait_finished() {
        std::unique_lock lock{mutex};
        return changed.wait_for(lock, 5s, [this] { return finished; });
    }
};

}  // namespace

TEST_CASE("a served task's start answers once it begins, and the run goes on after",
          "[httpserver][served_task][59e]") {
    Gate gate;
    std::vector<std::string> logged;
    std::mutex log_mutex;
    ServedTasks tasks{
        ServedTasksOptions{.run = [&gate](const ServedTaskRequest& r,
                                          const ServedTaskHooks& h) { return gate.run(r, h); },
                           .on_log =
                               [&logged, &log_mutex](const std::string& line) {
                                   const std::lock_guard lock{log_mutex};
                                   logged.push_back(line);
                               }}};
    const ServedTaskStart started = tasks.start(
        ServedTaskRequest{.argv = {"task", "run", "one"}, .cwd = {}, .device = "phone"});
    CHECK(started.task_id == "task-one");
    // The start has answered -- the device may be gone -- and the run is
    // still going on the server.
    std::this_thread::sleep_for(20ms);
    CHECK(tasks.running() == 1);
    CHECK_FALSE(gate.finished);
    gate.release();
    REQUIRE(gate.wait_finished());
    CHECK_FALSE(gate.cancelled);
    const std::lock_guard lock{log_mutex};
    REQUIRE_FALSE(logged.empty());
    CHECK(logged.front() == "device phone started task task-one");
}

TEST_CASE("a served task refused before it begins answers with its exit and words",
          "[httpserver][served_task][59e]") {
    Gate gate;
    ServedTasks tasks{
        ServedTasksOptions{.run = [&gate](const ServedTaskRequest& r,
                                          const ServedTaskHooks& h) { return gate.run(r, h); },
                           .on_log = {}}};
    const ServedTaskStart refused = tasks.start(
        ServedTaskRequest{.argv = {"task", "run", "refuse"}, .cwd = {}, .device = "phone"});
    CHECK(refused.task_id.empty());
    CHECK(refused.exit == 1);
    CHECK(refused.stderr_tail == "apogee task: --allow write_file: the config denies it\n");
}

TEST_CASE("serve stopping cancels a running served task through its stop, and waits for it",
          "[httpserver][served_task][59e]") {
    Gate gate;
    ServedTasks tasks{
        ServedTasksOptions{.run = [&gate](const ServedTaskRequest& r,
                                          const ServedTaskHooks& h) { return gate.run(r, h); },
                           .on_log = {}}};
    REQUIRE(
        tasks.start(ServedTaskRequest{.argv = {"task", "run", "long"}, .cwd = {}, .device = "p"})
            .task_id == "task-long");
    tasks.stop_all();
    CHECK(gate.finished);
    CHECK(gate.cancelled);
    CHECK(tasks.running() == 0);
    // Stopped: nothing more starts.
    const ServedTaskStart late =
        tasks.start(ServedTaskRequest{.argv = {"task", "run", "late"}, .cwd = {}, .device = "p"});
    CHECK(late.task_id.empty());
    CHECK(late.stderr_tail.find("stopping") != std::string::npos);
}
