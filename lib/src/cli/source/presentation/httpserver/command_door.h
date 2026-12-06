#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "httpserver/http_types.h"
#include "httpserver/jobs.h"
#include "httpserver/machine_sessions.h"
#include "httpserver/scope_file.h"
#include "httpserver/served_tasks.h"
#include "platform/child_process.h"
#include "secrets/devices.h"

/// The command door (59d): a paired device runs the commands a person types
/// after `apogee`, on the server, and gets back the same document and the
/// same refusals -- by construction, since the door runs the command itself
/// as a captured child of `serve`'s own binary, never a second
/// implementation of it (ADR 0002: one core, many renderers).
///
/// **A short command** (`POST /v1/harness/run`) answers what `CapturedRun`
/// holds on the Mac: its exit, its stdout whole (16 MiB, flagged past it),
/// a 64 KiB stderr tail and whether it ran out of time -- interrupted as
/// Ctrl-C would be. **A long command runs as a job** (`POST
/// /v1/harness/jobs`): its stream-json lines, or its text lines relayed as
/// `notice`s after a `job` line marked `relay`, each numbered with `seq` and
/// kept (the last 4,096) for a device that reconnects with `after`, the
/// stream ending on the door's own `net_exit`. It runs on after the device
/// leaves, is cancelled with the interrupt Ctrl-C sends (SIGTERM ten seconds
/// later), and is a `command` job in the admin registry too.
///
/// **Every word is classified** before anything runs: the classifier
/// (`cli/remote_parity`, handed in by `serve`) is the door's one source of
/// refusals -- `403 refused_remotely` in its words, the runner never called.
/// An `Administer` verdict (62g) is decided by the caller: it runs for a
/// device its owner marked, read fresh from the registry at each request
/// (`DeviceView::admin`), and for no other caller. The door judges a device
/// by its credential, never its peer, so loopback is held as the network is.
///
/// Socket-free, and free of `cli/`: the runner, the child starter and the
/// classifier are values `serve_cmd` wires, so every route is tested with a
/// scripted runner or a scripted child and no port. A door child gets its
/// three pipes and nothing else (`platform::start_child`), serve's root and
/// environment, and never a device's token.
namespace apogee::httpserver {

/// A command's door over the network.
enum class DoorKind : std::uint8_t {
    /// Run through `POST /v1/harness/run`, a captured child.
    Command,
    /// Run through `POST /v1/harness/jobs`, its stream relayed.
    Job,
    /// A session: 59b's machine mode over the network, `/v1/harness/machine`.
    Session,
    /// 59e's served task.
    Task,
    /// Not run over the network, for the reason recorded.
    Refused,
    /// Administering the server (62g): its settings and who may reach it.
    /// Run as a `Command`, and only for a paired device its owner marked at
    /// the server's Mac (`DeviceView::admin`); refused `403
    /// refused_remotely` to every other device and to every app, whatever
    /// its scope, the runner never called.
    Administer,
};

[[nodiscard]] std::string_view to_string(DoorKind kind) noexcept;

/// What the classification says of one argv.
struct DoorVerdict {
    DoorKind kind = DoorKind::Refused;
    /// The row's words (`models list`), or empty when none matched.
    std::string words{};
    /// Why it is refused or sent elsewhere; empty for a command or a job.
    std::string reason{};
    /// A job that runs with `--output-format stream-json`.
    bool streams = false;
};

using DoorClassifier = std::function<DoorVerdict(const std::vector<std::string>& argv)>;

/// One short command, as the door runs it.
struct DoorRequest {
    std::vector<std::string> argv{};
    /// Bytes for its stdin, then closed; unset, closed at once.
    std::optional<std::string> stdin_bytes{};
    std::chrono::milliseconds timeout{std::chrono::seconds{120}};
    /// The folder it runs in; empty, where `serve` started.
    std::filesystem::path cwd{};
    /// A paired app's grant (59f): the child is started with it on
    /// `--scope-file`, so its every verb is held to the app's scope. Unset
    /// for the person's devices.
    std::optional<ScopeGrant> grant{};
};

/// What one short command left: `CapturedRun`'s fields on the Mac.
struct DoorResult {
    /// Its exit code; unset when it could not start.
    std::optional<int> exit{};
    /// Set when the door had to end it by signal (`SIGTERM` after the grace).
    std::string signal{};
    std::string stdout_text{};
    bool stdout_truncated = false;
    std::string stderr_tail{};
    bool timed_out = false;
    /// Why it could not start; empty otherwise.
    std::string error{};
};

/// Runs one short command to its end.
using DoorRunner = std::function<DoorResult(const DoorRequest&)>;

/// The door's bounds -- the ticket's defaults.
struct DoorLimits {
    std::chrono::milliseconds command_timeout{std::chrono::seconds{120}};
    std::size_t max_stdout = std::size_t{16} * 1024 * 1024;
    std::size_t stderr_tail = std::size_t{64} * 1024;
    std::size_t max_stdin = std::size_t{1024} * 1024;
    /// Short commands at once; the next waits within its own time limit.
    std::size_t max_commands = 4;
    /// Jobs at once; the next is refused `busy`.
    std::size_t max_jobs = 2;
    /// The lines a job keeps for a device that reconnects.
    std::size_t job_lines = 4096;
    /// How long an interrupted child has before it is terminated.
    std::chrono::milliseconds grace{std::chrono::seconds{10}};
};

/// Runs `request` as `base` (the binary under serve's root) with its argv
/// appended -- after `--scope-file` and a grant written for it, when the
/// request carries an app's (59f), removed once the child has gone -- started by `start` (unset,
/// `platform::start_child`), under `limits`: stdin written then closed, stdout whole up to the
/// bound, stderr a tail, the deadline an interrupt and then `SIGTERM`. Stops early, as at its
/// deadline, once `stopped` says so (serve is stopping).
[[nodiscard]] DoorResult run_door_command(const platform::ChildCommand& base,
                                          const ChildStarter& start, const DoorRequest& request,
                                          const DoorLimits& limits,
                                          const std::function<bool()>& stopped = {});

struct CommandDoorOptions {
    /// The meter a device's served task runs under (63c), or null: `serve`
    /// hands in the inference plane's `meter_for`. Unset, nothing is metered.
    std::function<std::shared_ptr<harness::CallGate>(const secrets::DeviceView& caller)>
        meter_for{};
    /// The binary itself under serve's root (`cli/tui_child`'s
    /// `self_command`); a request's argv is appended to its arguments.
    platform::ChildCommand child{};
    /// Unset, `platform::start_child`. Jobs start through it.
    ChildStarter start_child{};
    /// Unset, `run_door_command` over `child` and `start_child`.
    DoorRunner run{};
    /// The classification (`cli/remote_parity`'s `remote_door`). Unset,
    /// everything is refused.
    DoorClassifier classify{};
    /// `GET /v1/harness/commands`'s rows.
    nlohmann::json commands = nlohmann::json::array();
    /// The config read fresh against what serve started with, as the admin
    /// plane says it. Unset, false.
    std::function<bool()> restart_required{};
    /// The folders a request's `cwd` may sit under (`serve --workspace`).
    std::vector<std::filesystem::path> workspaces{};
    DoorLimits limits{};
    /// Where a job is recorded for the admin plane (kind `command`), or null.
    JobRegistry* registry = nullptr;
    /// One line per command run, job started and job ended -- the device by
    /// its name and the command by its row's words alone, never an operand
    /// or a token. Unset, nothing.
    std::function<void(std::string_view)> on_log{};
    /// Polled by every run: true stops it as a deadline would. Unset,
    /// `shutdown_requested()`.
    std::function<bool()> stopping{};
    /// The served task (59e): a `Task` row's words -- `task run`, `task
    /// resume` -- started on the server (`ServedTasks::start`), answered
    /// `202 harness.task` with its id once it has begun, or as `run` answers
    /// a command when it was refused. Unset, a `Task` row is refused.
    std::function<ServedTaskStart(const ServedTaskRequest&)> task{};
};

class DoorJob;

class CommandDoor {
public:
    explicit CommandDoor(CommandDoorOptions options);
    /// Stops every job (`stop_all`).
    ~CommandDoor();

    CommandDoor(const CommandDoor&) = delete;
    CommandDoor& operator=(const CommandDoor&) = delete;
    CommandDoor(CommandDoor&&) = delete;
    CommandDoor& operator=(CommandDoor&&) = delete;

    /// `POST /v1/harness/run`: `{argv, stdin?, timeout_s?, cwd?}`.
    [[nodiscard]] HttpResponse run(const HttpRequest& request, const secrets::DeviceView& device);

    /// `POST /v1/harness/jobs`: `{argv, cwd?}`, `202 {job_id}`.
    [[nodiscard]] HttpResponse start_job(const HttpRequest& request,
                                         const secrets::DeviceView& device);

    /// `GET /v1/harness/jobs`. An app lists the jobs it started alone
    /// (59f); the person's devices, every one.
    [[nodiscard]] HttpResponse list_jobs() const;
    [[nodiscard]] HttpResponse list_jobs(const secrets::DeviceView& caller) const;

    /// `GET /v1/harness/jobs/{id}`; another app's job is `404`, as an
    /// unknown id is (59f).
    [[nodiscard]] HttpResponse get_job(const std::string& id) const;
    [[nodiscard]] HttpResponse get_job(const std::string& id,
                                       const secrets::DeviceView& caller) const;

    /// `GET /v1/harness/jobs/{id}/events?after=N`: SSE, each `data:` one
    /// line with `seq`, `id:` the `seq`; `Last-Event-ID` read when `after`
    /// is absent. Ends after `net_exit`.
    [[nodiscard]] HttpResponse job_events(const HttpRequest& request, const std::string& id) const;
    [[nodiscard]] HttpResponse job_events(const HttpRequest& request, const std::string& id,
                                          const secrets::DeviceView& caller) const;

    /// `DELETE /v1/harness/jobs/{id}`: the interrupt.
    [[nodiscard]] HttpResponse cancel_job(const std::string& id);
    [[nodiscard]] HttpResponse cancel_job(const std::string& id, const secrets::DeviceView& caller);

    /// `GET /v1/harness/commands`. An app's is its own classification
    /// (59f): a row outside its families, or never an app's, `refused`.
    /// Each row says, for the asking caller, whether it would run (`runs`,
    /// 62g): an `administer` row for a device its owner marked alone, with
    /// the refusal it would meet otherwise.
    [[nodiscard]] HttpResponse commands() const;
    [[nodiscard]] HttpResponse commands(const secrets::DeviceView& caller) const;
    /// The rows `commands(caller)` answers: the classification as `caller`
    /// sees it, an app's scope refusing what it keeps from it. The
    /// capability document's families read them (59g).
    [[nodiscard]] nlohmann::json commands_for(const secrets::DeviceView& caller) const;

    /// `serve` stops: every job interrupted, recorded cancelled, waited for
    /// `limits.grace` and then terminated; their threads joined.
    void stop_all();

private:
    [[nodiscard]] std::optional<HttpResponse> refuse(const std::vector<std::string>& argv,
                                                     DoorVerdict& verdict, bool job,
                                                     const secrets::DeviceView& device) const;
    [[nodiscard]] std::shared_ptr<DoorJob> find(const std::string& id) const;
    /// The job `id` when `caller` may see it (59f): an app its own alone.
    [[nodiscard]] std::shared_ptr<DoorJob> find(const std::string& id,
                                                const secrets::DeviceView& caller) const;
    [[nodiscard]] HttpResponse start_task(const nlohmann::json& body, std::vector<std::string> argv,
                                          const secrets::DeviceView& device);
    void log(const std::string& line) const;

    CommandDoorOptions options_;
    mutable std::mutex mutex_;
    std::condition_variable slots_;
    std::size_t running_commands_ = 0;
    std::map<std::string, std::shared_ptr<DoorJob>, std::less<>> jobs_;
};

/// `argv` as a JSON body field: an array of strings, at least one -- or why
/// not.
[[nodiscard]] std::string argv_refusal(const nlohmann::json& argv);

}  // namespace apogee::httpserver
