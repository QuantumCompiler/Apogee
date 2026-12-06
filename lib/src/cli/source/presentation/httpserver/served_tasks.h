#pragma once

#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <ostream>
#include <string>
#include <thread>
#include <vector>

#include "contracts/cancellation.h"
#include "contracts/provider.h"
#include "httpserver/scope_file.h"

/// The served task (59e): a task a paired device starts runs on the server,
/// in `serve`'s own process, whether or not the device stays connected.
///
/// **One task path.** The run is `task run`'s own (`cli/task_cmd`'s
/// `run_task_events`, the one the shell's Task view runs in-process),
/// handed in by `serve_cmd` as a `ServedTaskRunner`, so this host is free of
/// `cli/` and tested with a scripted runner. The server is the run's driver:
/// its events go to the task's log beside the ledger, and a device follows
/// them from a cursor with `net_attach` -- so the device's connection is not
/// the run's, and its leaving touches nothing.
///
/// **A start answers once the run has begun, waits, or is refused.** `start`
/// waits until the runner says the task's id (every refusal behind it, the
/// ledger written) or ends first -- then the refusal is the command's exit
/// and its words, as `task run` says them.
///
/// **A task with no free slot waits** (63e): the runner writes its ledger
/// `queued` and says its id, so the device gets the task and follows it.
/// The **dispatcher**, a thread of this host, starts waiting tasks when a
/// slot frees -- a run ending, `kick` (a reload, a start), `serve` starting
/// with tasks left waiting, and a poll for slots another process let go --
/// asking `ServedTasksOptions::waiting` which may start now, in the fair
/// order, and starting each through the same `start`.
///
/// **`serve` stopping cancels a running task** through its stop token, the
/// loop's own cancellation, as SIGTERM cancels one at a terminal (57g): the
/// ledger says so, and any device resumes it once the server is back.
namespace apogee::httpserver {

/// What a device asked for: the words after `apogee` (`task run …` or
/// `task resume …`), the folder, and who asked.
struct ServedTaskRequest {
    std::vector<std::string> argv{};
    /// The folder the task works in; empty, the runner decides (the first
    /// workspace for a new task, the task's own for a resume).
    std::filesystem::path cwd{};
    std::string device{};
    /// A paired app's grant (59f): the task is held to its scope -- its kind,
    /// backend and grants -- run on the config narrowed to it, recorded as the
    /// app's, and reached by that app alone. Unset for the person's devices.
    std::optional<ScopeGrant> grant{};
    /// The meter its model calls run under (63c): the person's, so a member's
    /// task draws on their allowance and halts with reason `allowance` past
    /// it. Null meters nothing.
    std::shared_ptr<harness::CallGate> gate{};
    /// The dispatcher starting a waiting task (63e): it runs only while its
    /// ledger still says `queued`, and a slot taken in between leaves it
    /// waiting, the run then ending with no id and exit 0.
    bool from_queue = false;
};

/// What the runner is handed beside the request.
struct ServedTaskHooks {
    /// Cancelled when `serve` stops.
    harness::CancellationToken stop{};
    /// Call once the run has begun, with the task's id.
    std::function<void(const std::string& id)> started{};
    /// Where the run's diagnostics go -- a refusal's words among them.
    std::ostream* diagnostics = nullptr;
};

/// Runs one task to its end and returns the command's exit code.
using ServedTaskRunner = std::function<int(const ServedTaskRequest&, const ServedTaskHooks&)>;

/// What `start` answers.
struct ServedTaskStart {
    /// The task's id once it began; empty when it was refused.
    std::string task_id{};
    /// A refused start's exit code.
    int exit = 0;
    /// A refused start's diagnostics, its last 64 KiB.
    std::string stderr_tail{};
};

struct ServedTasksOptions {
    ServedTaskRunner run{};
    /// One line per task started, refused or ended -- the device by its name
    /// and the task by its id, never a goal or a grant. Unset, nothing.
    std::function<void(const std::string&)> on_log{};
    /// The waiting tasks that may start now, in the order they start, each
    /// as the request that starts it (63e) -- and, on the way, each waiting
    /// task's changed place re-told in its log. Unset, no dispatcher runs.
    std::function<std::vector<ServedTaskRequest>()> waiting{};
    /// A waiting task the dispatcher started was refused (63e): told, so its
    /// ledger can say why rather than wait forever.
    std::function<void(const ServedTaskRequest&, const ServedTaskStart&)> on_queue_refused{};
    /// How often the dispatcher looks again with nothing to wake it: a slot
    /// another process let go (the owner's task at a terminal ending).
    std::chrono::milliseconds poll{2000};
};

class ServedRun;

class ServedTasks {
public:
    explicit ServedTasks(ServedTasksOptions options);
    /// `stop_all`.
    ~ServedTasks();

    ServedTasks(const ServedTasks&) = delete;
    ServedTasks& operator=(const ServedTasks&) = delete;
    ServedTasks(ServedTasks&&) = delete;
    ServedTasks& operator=(ServedTasks&&) = delete;

    /// Starts `request` on a thread of its own and waits until it has begun
    /// or ended. The run goes on after this returns, whatever becomes of the
    /// caller.
    [[nodiscard]] ServedTaskStart start(const ServedTaskRequest& request);

    /// How many runs are still going.
    [[nodiscard]] std::size_t running() const;

    /// Wakes the dispatcher now (63e): a slot may have freed, or the limits
    /// changed (a reload).
    void kick();

    /// `serve` stops: every run's stop token cancelled, and each waited for.
    void stop_all();

private:
    void reap();
    [[nodiscard]] ServedTaskStart start_run(const ServedTaskRequest& request);
    void dispatch_loop();
    void dispatch_once();

    ServedTasksOptions options_;
    mutable std::mutex mutex_;
    std::vector<std::shared_ptr<ServedRun>> runs_;
    bool stopping_ = false;

    std::mutex dispatch_mutex_;
    std::condition_variable dispatch_changed_;
    /// Set to look now; the first look is at once, for the tasks a stopped
    /// server left waiting.
    bool kicked_ = true;
    bool dispatch_stopping_ = false;
    std::thread dispatcher_;
};

}  // namespace apogee::httpserver
