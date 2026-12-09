#pragma once

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "contracts/provider.h"
#include "httpserver/activity.h"
#include "httpserver/machine_link.h"
#include "platform/child_process.h"

/// The machine mode over the network (59b): `serve`'s registry of live
/// network sessions, and the relay between each one's child and the paired
/// devices attached to it.
///
/// **One protocol, two transports.** A network session is a child `apogee
/// chat` or `execute` in machine mode, started the way `apogee acp` starts
/// one (`acp/session.cpp`) and owned by `serve`, never by a connection --
/// the stdio session stays the only session implementation (ADR 0011), and
/// its stream is byte for byte what a stdio driver reads. The relay sits on
/// the child's side of the pipes, so the stdio stream gains no field: it adds
/// `seq` to each event it relays, the network's own lines (`net_*`), and
/// strips a line's `line_id` before the child reads it.
///
/// **A turn outlives its connection** because the child does. The child's
/// stdout is read at all times and every event logged by `seq`, so a slow or
/// absent device never blocks it; a drop detaches a device and never closes
/// the child's stdin -- `net_end` does, as any driver ends machine mode. A
/// device reconnects with its cursor (`after`) and gets every event it missed
/// once, then goes live.
///
/// **Answers.** Every attached device gets every event; lines from all of
/// them reach the child in arrival order, held while a turn runs -- a line
/// the child read while a question waits would be dropped there -- and
/// written as it ends. A question takes the first device's `answer`, and
/// `net_answered` (logged, so a device attaching later sees it) closes it on
/// the rest. With no device attached a question waits, with no clock, listed
/// with its tool and target.
///
/// Socket-free: every connection is a `MachineLink`, which `serve.cpp`
/// implements over a WebSocket and the tests in memory.
namespace apogee::httpserver {

/// How a network session's child is started: `platform::start_child`, or a
/// test's fake.
using ChildStarter = std::function<std::unique_ptr<platform::ChildProcess>(
    const platform::ChildCommand&, std::string& error)>;

struct MachineSessionsOptions {
    /// The binary itself, under `serve`'s root (`cli/tui_child`'s
    /// `self_command`); a session's command and its launch options are
    /// appended to its arguments.
    platform::ChildCommand child{};
    /// The folders a session's `cwd` may sit under (`serve --workspace`);
    /// the first is a session's folder when it names none.
    std::vector<std::filesystem::path> workspaces{};
    /// The most a session's replay log keeps, past the `session` event and
    /// the open turn.
    std::size_t replay_bytes = std::size_t{8} * 1024 * 1024;
    /// How many `line_id`s a session remembers for dropping a resend.
    std::size_t line_ids_kept = 256;
    /// How long a new session's child may take to say `session`.
    std::chrono::milliseconds open_timeout{std::chrono::seconds{60}};
    /// Unset, `platform::start_child`.
    ChildStarter start_child{};
    /// The most live network sessions at once (`serve --max-sessions`, 59c);
    /// the next `net_connect` that would start one is refused by name. The
    /// lanes bound the work; this bounds the processes.
    std::size_t max_sessions = 16;
    /// Serves a session child's model channel (59c): given the child and its
    /// caller's name, what keeps the channel served for the child's life.
    /// Set, each child is started with `--model-channel` and a pipe pair of
    /// its own, so it uses the server's resident models and holds no key;
    /// unset, a child loads its own, as before.
    /// `gate` is the session's meter (63c), or null: every model call the
    /// child makes through the channel is asked of it and counted, so a
    /// member's network session spends their allowance as a served turn does.
    std::function<std::shared_ptr<void>(platform::ChildProcess&, const std::string& caller,
                                        std::shared_ptr<harness::CallGate> gate)>
        channel{};
    /// The meter a device's session runs under (63c), or null: `serve`
    /// hands in the inference plane's `meter_for`. Unset, nothing is metered.
    std::function<std::shared_ptr<harness::CallGate>(const secrets::DeviceView& caller)>
        meter_for{};
    /// The variables a channel's child does not inherit (59c): the
    /// conventional key variables, so a child on the channel holds no key in
    /// its environment either. `serve` names them from the one key resolver.
    std::vector<std::string> channel_unset{};
    /// One line per device attached, left or refused -- the device by its
    /// name, never its token; nothing of a private chat. Unset, nothing.
    std::function<void(std::string_view)> on_log{};
    /// A task's event log followed from a cursor (59e, `net_attach`):
    /// `cli/task_cmd`'s `attach_task_stream`, handed in by `serve` -- each
    /// line sent through `emit`, until the task's stream ends or `stop`
    /// says so. Returns why it is refused, or empty. Unset, `net_attach` is
    /// refused.
    /// `person` is the caller's (63b: a member's id, or empty for the
    /// owner's): the task is looked for in that person's folder alone, so
    /// another person's is a task that is not there.
    std::function<std::string(const std::string& person, const std::string& task_id,
                              std::int64_t after, const std::function<bool(std::string_view)>& emit,
                              const std::function<bool()>& stop)>
        task_attach{};
    /// The credential that carried a task's start (59f; `started_via` since
    /// 63b): `app:<id>`, or empty -- read from its ledger in `person`'s
    /// folder, so an app follows only its own. Unset, every task is the
    /// person's.
    std::function<std::string(const std::string& person, const std::string& task_id)>
        task_starter{};
    /// The backends a suite's members name (59f), so an app's `suite` is
    /// held to its scope. Unset, an app names no suite.
    std::function<std::vector<std::string>(const std::string& suite)> suite_backends{};
    /// An app's own tools for the tasks it started (60c), a served task
    /// running apart from any session child. `app_tools_declare`: the app's
    /// connection (an opaque key, and the way to send to it) declared or
    /// withdrew its own tools. `app_tools_deliver`: a result or progress
    /// line from the app -- true when one of its tasks' calls takes it, so
    /// the session never sees it. `app_tools_drop`: the connection closed.
    /// Unset, an app's lines reach its session alone.
    std::function<void(const std::string& app, const void* connection,
                       std::function<bool(std::string_view)> send, const nlohmann::json& line)>
        app_tools_declare{};
    std::function<bool(const std::string& app, const nlohmann::json& line)> app_tools_deliver{};
    std::function<void(const void* connection)> app_tools_drop{};
    /// The activity table (62e): an attached link is one entry of its
    /// device's or app's row, state `attached`, for as long as it is open.
    /// Null keeps none. Outlives the sessions.
    ActivityTable* activity = nullptr;
};

class NetworkSession;

class MachineSessions {
public:
    explicit MachineSessions(MachineSessionsOptions options);
    /// Ends every session (`end_all`).
    ~MachineSessions();

    MachineSessions(const MachineSessions&) = delete;
    MachineSessions& operator=(const MachineSessions&) = delete;
    MachineSessions(MachineSessions&&) = delete;
    MachineSessions& operator=(MachineSessions&&) = delete;

    /// Serves one device's connection until it closes, the device is
    /// revoked, or `stop` is called: its `net_connect`, `net_leave` and
    /// `net_end`, and the session lines it sends once attached -- or its
    /// `net_attach` (59e): a task's log followed on a thread of its own
    /// while the connection is read, the connection closed once the task's
    /// stream ends (`the task's stream ended`), a refusal a `net_refused`.
    void serve(MachineLink& link);

    /// `GET /v1/harness/machine/sessions`: every live network session -- its
    /// id, command, state, attached devices and last `seq`, and for a waiting
    /// one its question's `kind`, `tool`, `target`, `header` and `seq`.
    [[nodiscard]] nlohmann::json listing();

    /// The listing as `caller` may see it (59f): an app its own sessions
    /// alone, the person's devices every one.
    [[nodiscard]] nlohmann::json listing(const secrets::DeviceView& caller);

    /// Ends each session idle with no device attached for `ttl` or more
    /// (`--session-ttl`), never one running a turn or waiting on a question.
    /// Zero keeps them. Returns how many it ended.
    std::size_t evict_idle(std::chrono::minutes ttl);
    /// The same, measured at `now` -- for a test.
    std::size_t evict_idle(std::chrono::minutes ttl, std::chrono::steady_clock::time_point now);

    /// `serve` stops: every connection's `serve` returns, every child's
    /// stdin is closed -- a waiting question's turn rolled back as a closed
    /// stdin does, the saved chat resumable -- and each child is waited for,
    /// `budget` at most before it is terminated.
    void end_all(std::chrono::milliseconds budget = std::chrono::seconds{10});

private:
    void connect(MachineLink& link, const nlohmann::json& line,
                 std::shared_ptr<NetworkSession>& attached);
    [[nodiscard]] std::shared_ptr<NetworkSession> find(const std::string& id);
    [[nodiscard]] std::string refuse_launch(const nlohmann::json& line, std::string& cwd) const;
    /// Why `app` may not launch `line` (59f): a backend or suite outside its
    /// scope; empty otherwise.
    [[nodiscard]] std::string refuse_for_app(const nlohmann::json& line,
                                             const secrets::DeviceView& app) const;

    MachineSessionsOptions options_;
    std::mutex mutex_;
    std::map<std::string, std::shared_ptr<NetworkSession>, std::less<>> sessions_;
    /// Sessions whose children are starting: counted as live by the bound.
    std::size_t starting_ = 0;
    std::atomic<bool> stopping_{false};
    /// The chats each app started here, by id (59f): what it may resume.
    std::map<std::string, std::string, std::less<>> app_chats_;
};

/// A child's line with `"seq":N` added last, its own bytes otherwise kept:
/// never re-serialised, so the network reads exactly what stdio reads (59b;
/// the command door's job lines too, 59d). A line that is no JSON object is
/// returned as it is. `tasks::with_seq` (65c), which the logs' readers share.
[[nodiscard]] std::string with_seq(std::string_view line, std::int64_t seq);

/// Whether `cwd` sits under one of `workspaces` (each compared by its
/// canonical path, component by component), for a test.
[[nodiscard]] bool under_workspace(const std::filesystem::path& cwd,
                                   const std::vector<std::filesystem::path>& workspaces);

}  // namespace apogee::httpserver
