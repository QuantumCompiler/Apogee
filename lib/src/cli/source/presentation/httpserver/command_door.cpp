#include "httpserver/command_door.h"

#include <algorithm>
#include <atomic>
#include <deque>
#include <exception>
#include <sstream>
#include <thread>
#include <utility>

#include "contracts/cancellation.h"
#include "contracts/suggested_command.h"
#include "contracts/utf8.h"
#include "events/bus.h"
#include "httpserver/caller.h"
#include "httpserver/request_audit.h"
#include "httpserver/shutdown.h"
#include "scope/scope.h"

namespace apogee::httpserver {

namespace {

/// An app asked for something outside its scope (59f).
constexpr std::string_view kScopeRefused = "scope_refused";

using Ordered = nlohmann::ordered_json;

/// How long one read of a child waits before the loop looks again.
constexpr std::chrono::milliseconds kSlice{25};
/// How long a job's event stream sleeps between looks when nothing comes.
constexpr std::chrono::milliseconds kEventPoll{500};
/// How often an idle event stream says it is alive.
constexpr std::chrono::seconds kHeartbeat{15};
/// What a refusal's error carries as its `type`.
constexpr std::string_view kRefusedRemotely = "refused_remotely";
constexpr std::string_view kStreamFlag = "--output-format";

[[nodiscard]] std::string dump(const Ordered& line) {
    return line.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

[[nodiscard]] ChildStarter starter_or_default(const ChildStarter& start) {
    if (start) {
        return start;
    }
    return [](const platform::ChildCommand& command, std::string& error) {
        return platform::start_child(command, error);
    };
}

/// One stream's bytes, split into lines as they come.
struct Lines {
    std::string pending;
    bool open = true;

    template <typename Fn>
    void take(const std::string& bytes, Fn&& line) {
        pending += bytes;
        for (std::size_t end = pending.find('\n'); end != std::string::npos;
             end = pending.find('\n')) {
            std::string one = pending.substr(0, end);
            if (!one.empty() && one.back() == '\r') {
                one.pop_back();
            }
            line(std::move(one));
            pending.erase(0, end + 1);
        }
    }

    template <typename Fn>
    void finish(Fn&& line) {
        if (!pending.empty()) {
            line(std::exchange(pending, std::string{}));
        }
    }
};

/// `tail` with `bytes` added, cut to its last `bound` bytes.
void keep_tail(std::string& tail, std::string_view bytes, std::size_t bound) {
    tail.append(bytes);
    if (tail.size() > bound) {
        tail.erase(0, tail.size() - bound);
    }
}

[[nodiscard]] std::string string_field(const nlohmann::json& object, const char* key) {
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string{};
}

/// Why `caller` may not run the administering row `words` (62g), or empty
/// when it may: a device its owner marked runs it; an app never does; any
/// other device is told the line that marks it, made at the server's Mac.
[[nodiscard]] std::string administer_refusal(std::string_view words,
                                             const secrets::DeviceView& caller) {
    if (caller.is_app()) {
        return "refused: '" + std::string{words} +
               "' administers this server, and an app never administers it, whatever its "
               "scope";
    }
    if (!caller.person.empty()) {
        // A member's device is never marked, and never administers (63a).
        return "refused: '" + std::string{words} +
               "' administers this server, and a member never administers it, whatever their "
               "access";
    }
    if (caller.admin) {
        return {};
    }
    const std::string name = secrets::clean_device_name(caller.name);
    return "refused: '" + std::string{words} + "' administers this server, and runs only for a " +
           "device its owner marked -- on the server's Mac, '" +
           harness::render(harness::SuggestedCommand{
               .verbs = {"devices", "admin", name.empty() ? std::string{"NAME"} : name, "on"}}) +
           "' marks " + (name.empty() ? std::string{"it"} : name);
}

/// The words a log line names a command by: its row's, never its operands.
[[nodiscard]] std::string logged_words(const DoorVerdict& verdict) {
    return verdict.words.empty() ? std::string{"an unclassified command"} : verdict.words;
}

[[nodiscard]] std::string exit_words(const std::optional<int>& code) {
    return code.has_value() ? "exit " + std::to_string(*code) : std::string{"not started"};
}

/// A short command's or a job's `cwd`: under a workspace, a relative one read
/// against the first (59b's rule) -- or why not.
[[nodiscard]] std::string cwd_refusal(const nlohmann::json& body,
                                      const std::vector<std::filesystem::path>& workspaces,
                                      std::filesystem::path& cwd) {
    const auto found = body.find("cwd");
    if (found == body.end() || found->is_null()) {
        return {};
    }
    if (!found->is_string() || found->get<std::string>().empty()) {
        return "cwd must be a folder's path";
    }
    std::filesystem::path asked{found->get<std::string>()};
    if (asked.is_relative() && !workspaces.empty()) {
        asked = workspaces.front() / asked;
    }
    if (!under_workspace(asked, workspaces)) {
        return "cwd must sit under a folder serve --workspace names";
    }
    std::error_code code;
    cwd = std::filesystem::canonical(asked, code);
    return code ? std::string{"cwd is not a folder on this server"} : std::string{};
}

[[nodiscard]] std::vector<std::string> argv_of(const nlohmann::json& body) {
    std::vector<std::string> out;
    for (const nlohmann::json& word : body.at("argv")) {
        out.push_back(word.get<std::string>());
    }
    return out;
}

}  // namespace

std::string_view to_string(DoorKind kind) noexcept {
    switch (kind) {
        case DoorKind::Command:
            return "command";
        case DoorKind::Job:
            return "job";
        case DoorKind::Session:
            return "session";
        case DoorKind::Task:
            return "task";
        case DoorKind::Refused:
            return "refused";
        case DoorKind::Administer:
            return "administer";
    }
    return "refused";
}

std::string argv_refusal(const nlohmann::json& argv) {
    if (!argv.is_array() || argv.empty()) {
        return "argv must be the words after 'apogee', an array of at least one string";
    }
    for (const nlohmann::json& word : argv) {
        if (!word.is_string()) {
            return "argv must hold strings alone";
        }
    }
    return {};
}

DoorResult run_door_command(const platform::ChildCommand& base, const ChildStarter& start,
                            const DoorRequest& request, const DoorLimits& limits,
                            const std::function<bool()>& stopped) {
    DoorResult result;
    platform::ChildCommand command = base;
    // An app's grant (59f) on the hidden root flag, before its words: the
    // child holds every verb to it. Removed once the child has gone.
    std::unique_ptr<ScopeFile> scope_file;
    if (request.grant.has_value()) {
        std::string error;
        scope_file = ScopeFile::write(*request.grant, {}, error);
        if (scope_file == nullptr) {
            result.error = "could not hand the command its scope: " + error;
            return result;
        }
        command.arguments.emplace_back(kScopeFileFlag);
        command.arguments.push_back(scope_file->path().string());
    }
    command.arguments.insert(command.arguments.end(), request.argv.begin(), request.argv.end());
    if (!request.cwd.empty()) {
        command.working_directory = request.cwd.string();
    }
    std::string error;
    const std::unique_ptr<platform::ChildProcess> child = starter_or_default(start)(command, error);
    if (child == nullptr) {
        result.error = "could not start the command: " + error;
        return result;
    }
    // One writer, its own thread: a child that writes before it reads must
    // never wait on a door blocked in its stdin.
    std::thread writer;
    if (request.stdin_bytes.has_value()) {
        writer = std::thread{[&child, &request]() {
            constexpr std::size_t kChunk = std::size_t{64} * 1024;
            const std::string& bytes = *request.stdin_bytes;
            for (std::size_t at = 0; at < bytes.size(); at += kChunk) {
                if (!child->write_stdin(std::string_view{bytes}.substr(at, kChunk))) {
                    break;
                }
            }
            child->close_stdin();
        }};
    } else {
        child->close_stdin();
    }
    const auto deadline = std::chrono::steady_clock::now() + request.timeout;
    std::optional<std::chrono::steady_clock::time_point> interrupted;
    bool terminated = false;
    bool out_open = true;
    bool err_open = true;
    while (out_open || err_open) {
        const auto now = std::chrono::steady_clock::now();
        if (!interrupted.has_value() && (now >= deadline || (stopped && stopped()))) {
            result.timed_out = now >= deadline;
            child->interrupt();
            interrupted = now;
        }
        if (interrupted.has_value() && !terminated && now - *interrupted >= limits.grace) {
            child->terminate();
            terminated = true;
            result.signal = "SIGTERM";
        }
        std::string bytes;
        if (err_open) {
            const platform::ReadStatus status = child->read_stderr(bytes, kSlice);
            if (status == platform::ReadStatus::Data) {
                keep_tail(result.stderr_tail, bytes, limits.stderr_tail);
            } else if (status != platform::ReadStatus::Timeout) {
                err_open = false;
            }
        }
        if (out_open) {
            bytes.clear();
            const platform::ReadStatus status =
                child->read_stdout(bytes, err_open ? std::chrono::milliseconds{0} : kSlice);
            if (status == platform::ReadStatus::Data) {
                const std::size_t room =
                    limits.max_stdout - std::min(limits.max_stdout, result.stdout_text.size());
                if (bytes.size() > room) {
                    result.stdout_truncated = true;
                }
                result.stdout_text.append(bytes, 0, std::min(room, bytes.size()));
            } else if (status != platform::ReadStatus::Timeout) {
                out_open = false;
            }
        }
    }
    std::optional<int> code = child->wait_for_exit(limits.grace);
    if (!code.has_value()) {
        child->terminate();
        result.signal = "SIGTERM";
        code = child->wait_for_exit(std::chrono::seconds{5});
    }
    if (writer.joinable()) {
        writer.join();
    }
    result.exit = code.value_or(-1);
    return result;
}

/// One job: its child's thread, its numbered lines, its record.
class DoorJob {
public:
    struct Line {
        std::int64_t seq = 0;
        std::string text;
    };

    DoorJob(std::string id, std::vector<std::string> argv, DoorVerdict verdict, std::string device,
            harness::CancellationToken cancellation)
        : id_{std::move(id)},
          argv_{std::move(argv)},
          verdict_{std::move(verdict)},
          device_{std::move(device)},
          cancellation_{std::move(cancellation)},
          started_{events::utc_now()} {}

    ~DoorJob() {
        join();
    }

    DoorJob(const DoorJob&) = delete;
    DoorJob& operator=(const DoorJob&) = delete;
    DoorJob(DoorJob&&) = delete;
    DoorJob& operator=(DoorJob&&) = delete;

    [[nodiscard]] const std::string& id() const noexcept {
        return id_;
    }

    /// The app that started it (59f), or empty for a device's.
    void set_app(std::string app) {
        app_ = std::move(app);
    }

    /// The person whose credential started it (63a): a member's id, or
    /// empty for the owner's.
    void set_person(std::string person) {
        person_ = std::move(person);
    }

    [[nodiscard]] const std::string& person() const noexcept {
        return person_;
    }

    [[nodiscard]] const std::string& app() const noexcept {
        return app_;
    }

    /// Keeps the grant's file while the job's child runs.
    void hold(std::shared_ptr<ScopeFile> file) {
        scope_file_ = std::move(file);
    }

    [[nodiscard]] const DoorVerdict& verdict() const noexcept {
        return verdict_;
    }

    [[nodiscard]] bool running() const {
        const std::lock_guard lock{mutex_};
        return status_ == JobStatus::Running;
    }

    void start(std::function<void(DoorJob&)> body) {
        thread_ = std::thread{[this, body = std::move(body)]() { body(*this); }};
    }

    void join() {
        if (thread_.joinable() && thread_.get_id() != std::this_thread::get_id()) {
            thread_.join();
        }
    }

    /// Asks the run to stop: the interrupt, as Ctrl-C. Cancel wins: the job
    /// is recorded cancelled however its child then ends.
    void cancel() {
        const std::lock_guard lock{mutex_};
        if (status_ == JobStatus::Running) {
            cancel_requested_ = true;
        }
    }

    [[nodiscard]] bool cancel_requested() const {
        const std::lock_guard lock{mutex_};
        return cancel_requested_ || cancellation_.stop_requested();
    }

    /// Logs `text` with the next `seq`: a JSON object line has `"seq":N`
    /// added to its own bytes; anything else is logged as it is.
    void append(const std::string& text, std::size_t keep) {
        {
            const std::lock_guard lock{mutex_};
            const std::int64_t seq = next_seq_++;
            log_.push_back(Line{.seq = seq, .text = with_seq(text, seq)});
            while (log_.size() > keep) {
                log_.pop_front();
            }
        }
        changed_.notify_all();
    }

    void keep_document(nlohmann::json document) {
        const std::lock_guard lock{mutex_};
        document_ = std::move(document);
    }

    /// The run ended: its record settled and its stream closed.
    JobStatus end(std::optional<int> code, std::string signal) {
        JobStatus status = JobStatus::Succeeded;
        {
            const std::lock_guard lock{mutex_};
            exit_ = code;
            signal_ = std::move(signal);
            finished_ = events::utc_now();
            if (cancel_requested_ || cancellation_.stop_requested()) {
                status_ = JobStatus::Cancelled;
            } else {
                status_ = code.value_or(-1) == 0 ? JobStatus::Succeeded : JobStatus::Failed;
            }
            status = status_;
            ended_ = true;
        }
        changed_.notify_all();
        return status;
    }

    [[nodiscard]] nlohmann::json record() const {
        const std::lock_guard lock{mutex_};
        nlohmann::json out{{"id", id_},
                           {"object", "harness.job"},
                           {"argv", argv_},
                           {"words", verdict_.words},
                           {"stream", verdict_.streams ? "stream-json" : "relay"},
                           {"device", device_},
                           {"status", std::string{to_string(status_)}},
                           {"started", started_},
                           {"last_seq", next_seq_ - 1}};
        if (!finished_.empty()) {
            out["finished"] = finished_;
            out["exit"] = exit_.has_value() ? nlohmann::json(*exit_) : nlohmann::json();
            if (!signal_.empty()) {
                out["signal"] = signal_;
            }
        }
        if (!document_.is_null()) {
            out["document"] = document_;
        }
        return out;
    }

    /// The stream from `after`: the gap first when the cursor is older than
    /// what is kept, then each line once, live, until the run's `net_exit`
    /// is sent, the client leaves, or the server stops.
    void stream(std::int64_t after, const WriteFn& write) const {
        std::int64_t cursor = after;
        std::string gap_frame;
        {
            const std::lock_guard lock{mutex_};
            const std::int64_t first_kept = log_.empty() ? next_seq_ : log_.front().seq;
            if (cursor + 1 < first_kept) {
                Ordered gap = Ordered::object();
                gap["type"] = "net_replay_gap";
                gap["from"] = cursor + 1;
                gap["to"] = first_kept - 1;
                gap["read"] = "GET /v1/harness/jobs/" + id_;
                gap_frame = "data: " + dump(gap) + "\n\n";
                cursor = first_kept - 1;
            }
        }
        if (!gap_frame.empty() && !write(gap_frame)) {
            return;
        }
        auto last_write = std::chrono::steady_clock::now();
        while (true) {
            std::vector<Line> fresh;
            bool done = false;
            {
                std::unique_lock lock{mutex_};
                changed_.wait_for(lock, kEventPoll, [&] {
                    return ended_ || (!log_.empty() && log_.back().seq > cursor);
                });
                for (const Line& line : log_) {
                    if (line.seq > cursor) {
                        fresh.push_back(line);
                    }
                }
                // `net_exit` is logged before the run is marked ended, so
                // an ended run's every line is in hand here.
                done = ended_;
            }
            for (const Line& line : fresh) {
                if (!write("id: " + std::to_string(line.seq) + "\ndata: " + line.text + "\n\n")) {
                    return;
                }
                cursor = line.seq;
                last_write = std::chrono::steady_clock::now();
            }
            if (done || shutdown_requested()) {
                return;
            }
            if (fresh.empty() && std::chrono::steady_clock::now() - last_write >= kHeartbeat) {
                if (!write(": heartbeat\n\n")) {
                    return;
                }
                last_write = std::chrono::steady_clock::now();
            }
        }
    }

private:
    std::string id_;
    std::vector<std::string> argv_;
    DoorVerdict verdict_;
    std::string device_;
    std::string app_;
    std::string person_;
    std::shared_ptr<ScopeFile> scope_file_;
    harness::CancellationToken cancellation_;
    std::string started_;
    mutable std::mutex mutex_;
    mutable std::condition_variable changed_;
    std::deque<Line> log_;
    std::int64_t next_seq_ = 1;
    nlohmann::json document_;
    JobStatus status_ = JobStatus::Running;
    bool cancel_requested_ = false;
    bool ended_ = false;
    std::optional<int> exit_;
    std::string signal_;
    std::string finished_;
    std::thread thread_;
};

namespace {

/// A job's run, on its own thread: the child started under serve's root,
/// its lines numbered as they come, the interrupt on a cancel, and
/// `net_exit` last.
void run_job(DoorJob& job, const platform::ChildCommand& command, const ChildStarter& start,
             const DoorLimits& limits, const std::function<bool()>& stopping) {
    const bool streams = job.verdict().streams;
    const auto notice = [&job, &limits](const std::string& text) {
        Ordered line = Ordered::object();
        line["type"] = "notice";
        line["text"] = harness::valid_utf8(text);
        job.append(dump(line), limits.job_lines);
    };
    if (!streams) {
        // The 52b relay's first line, marked: the verb prints text, and the
        // door relays it.
        Ordered first = Ordered::object();
        first["type"] = "job";
        first["verb"] = job.verdict().words;
        first["relay"] = true;
        job.append(dump(first), limits.job_lines);
    }
    std::string tail;
    std::string error;
    const std::unique_ptr<platform::ChildProcess> child = starter_or_default(start)(command, error);
    std::optional<int> code;
    std::string signal;
    if (child == nullptr) {
        keep_tail(tail, "could not start the command: " + error, limits.stderr_tail);
    } else {
        child->close_stdin();
        const auto out_line = [&](std::string text) {
            if (text.empty()) {
                return;
            }
            if (streams && text.front() == '{') {
                try {
                    const nlohmann::json parsed = nlohmann::json::parse(text);
                    if (parsed.is_object()) {
                        if (string_field(parsed, "type") == "document" &&
                            parsed.contains("document")) {
                            job.keep_document(parsed.at("document"));
                        }
                        job.append(harness::valid_utf8(text), limits.job_lines);
                        return;
                    }
                } catch (const std::exception&) {
                    // Not a JSON line: relayed as words below.
                }
            }
            notice(text);
        };
        const auto err_line = [&](std::string text) {
            keep_tail(tail, text + "\n", limits.stderr_tail);
            // A text job's notes in the house voice are relayed as they are
            // written, not only in the tail (CLI-M58's rule).
            if (!streams && text.starts_with("apogee ")) {
                notice(text);
            }
        };
        Lines out;
        Lines err;
        std::optional<std::chrono::steady_clock::time_point> interrupted;
        bool terminated = false;
        while (out.open || err.open) {
            const auto now = std::chrono::steady_clock::now();
            if (!interrupted.has_value() && (job.cancel_requested() || (stopping && stopping()))) {
                if (stopping && stopping()) {
                    job.cancel();
                }
                child->interrupt();
                interrupted = now;
            }
            if (interrupted.has_value() && !terminated && now - *interrupted >= limits.grace) {
                child->terminate();
                terminated = true;
                signal = "SIGTERM";
            }
            std::string bytes;
            if (err.open) {
                const platform::ReadStatus status = child->read_stderr(bytes, kSlice);
                if (status == platform::ReadStatus::Data) {
                    err.take(bytes, err_line);
                    continue;
                }
                if (status != platform::ReadStatus::Timeout) {
                    err.open = false;
                }
            }
            if (out.open) {
                bytes.clear();
                const platform::ReadStatus status =
                    child->read_stdout(bytes, err.open ? std::chrono::milliseconds{0} : kSlice);
                if (status == platform::ReadStatus::Data) {
                    out.take(bytes, out_line);
                } else if (status != platform::ReadStatus::Timeout) {
                    out.open = false;
                }
            }
        }
        out.finish(out_line);
        err.finish(err_line);
        code = child->wait_for_exit(limits.grace);
        if (!code.has_value()) {
            child->terminate();
            signal = "SIGTERM";
            code = child->wait_for_exit(std::chrono::seconds{5});
        }
    }
    Ordered last = Ordered::object();
    last["type"] = "net_exit";
    last["code"] = code.has_value() ? Ordered(*code) : Ordered();
    if (!signal.empty()) {
        last["signal"] = signal;
    }
    last["stderr_tail"] = harness::valid_utf8(tail);
    job.append(dump(last), limits.job_lines);
    (void)job.end(code, signal);
}

}  // namespace

CommandDoor::CommandDoor(CommandDoorOptions options) : options_{std::move(options)} {
    if (!options_.stopping) {
        options_.stopping = []() { return shutdown_requested(); };
    }
    if (!options_.run) {
        options_.run = [this](const DoorRequest& request) {
            return run_door_command(options_.child, options_.start_child, request, options_.limits,
                                    options_.stopping);
        };
    }
}

CommandDoor::~CommandDoor() {
    stop_all();
}

void CommandDoor::log(const std::string& line) const {
    if (options_.on_log) {
        options_.on_log(line);
    }
}

std::shared_ptr<DoorJob> CommandDoor::find(const std::string& id) const {
    const std::lock_guard lock{mutex_};
    const auto found = jobs_.find(id);
    return found == jobs_.end() ? nullptr : found->second;
}

std::optional<HttpResponse> CommandDoor::refuse(const std::vector<std::string>& argv,
                                                DoorVerdict& verdict, bool job,
                                                const secrets::DeviceView& device) const {
    verdict = options_.classify
                  ? options_.classify(argv)
                  : DoorVerdict{.kind = DoorKind::Refused,
                                .words = {},
                                .reason = "this server classifies no command for the door",
                                .streams = false};
    // A task's door (59e) is the served task, when this server serves one.
    const bool served_task = verdict.kind == DoorKind::Task && options_.task;
    if (verdict.kind == DoorKind::Refused || verdict.kind == DoorKind::Session ||
        (verdict.kind == DoorKind::Task && !served_task)) {
        HttpError error;
        error.status = 403;
        error.type = std::string{kRefusedRemotely};
        error.message = verdict.words.empty()
                            ? "refused: " + verdict.reason
                            : "refused: '" + verdict.words + "' -- " + verdict.reason;
        error.extra["words"] = verdict.words;
        error.extra["door"] = std::string{to_string(verdict.kind)};
        return to_response(error);
    }
    // Administering (62g): a device its owner marked, and no other caller.
    if (verdict.kind == DoorKind::Administer) {
        if (const std::string refused = administer_refusal(verdict.words, device);
            !refused.empty()) {
            HttpError error;
            error.status = 403;
            error.type = std::string{kRefusedRemotely};
            error.message = refused;
            error.extra["words"] = verdict.words;
            error.extra["door"] = std::string{to_string(verdict.kind)};
            return to_response(error);
        }
        return std::nullopt;
    }
    // A paired app runs the families its scope names alone (59f), checked
    // before anything runs; a task is held to its kinds where it starts.
    // A member's device runs its person's access alone (63a), and a
    // member's app its scope within it, as the gate composed them.
    if (device.scope.has_value() && verdict.kind != DoorKind::Task) {
        if (const std::string refused = scope::command_refusal(
                argv, *device.scope, device.is_app() ? device.name : std::string{},
                device.person_name);
            !refused.empty()) {
            HttpError error;
            error.status = 403;
            error.type = std::string{kScopeRefused};
            error.message = refused;
            error.extra["words"] = verdict.words;
            return to_response(error);
        }
    }
    if (verdict.kind == DoorKind::Job && !job) {
        HttpError error;
        error.status = 409;
        error.type = "runs_as_job";
        error.message = "'" + verdict.words +
                        "' runs for minutes, so it runs as a job: POST /v1/harness/jobs with "
                        "the same argv";
        error.extra["words"] = verdict.words;
        error.extra["door"] = std::string{to_string(verdict.kind)};
        return to_response(error);
    }
    return std::nullopt;
}

HttpResponse CommandDoor::start_task(const nlohmann::json& body, std::vector<std::string> argv,
                                     const secrets::DeviceView& device) {
    std::filesystem::path cwd;
    if (const std::string refusal = cwd_refusal(body, options_.workspaces, cwd); !refusal.empty()) {
        return error_response(403, refusal, kRefusedRemotely);
    }
    // A new task with no folder named works in the first workspace, as a
    // network session does (59b); a resume, where the task was started.
    if (cwd.empty() && argv.size() > 1 && argv[1] == "run" && !options_.workspaces.empty()) {
        cwd = options_.workspaces.front();
    }
    ServedTaskRequest asked{.argv = std::move(argv), .cwd = cwd, .device = device.name};
    if (device.scope.has_value()) {
        asked.grant = grant_of(device);
    }
    if (options_.meter_for) {
        asked.gate = options_.meter_for(device);
    }
    const ServedTaskStart started = options_.task(asked);
    if (started.task_id.empty()) {
        // Refused before it began: the command's exit and words, as `run`
        // answers any command.
        return json_response(
            200, nlohmann::json{{"object", "harness.run"},
                                {"exit", started.exit},
                                {"stdout", ""},
                                {"stdout_truncated", false},
                                {"stderr_tail", harness::valid_utf8(started.stderr_tail)},
                                {"timed_out", false},
                                {"restart_required", false}});
    }
    return json_response(
        202, nlohmann::json{
                 {"object", "harness.task"},
                 {"task_id", started.task_id},
                 {"attach", {{"type", "net_attach"}, {"task_id", started.task_id}, {"after", 0}}}});
}

namespace {

/// The command's classified words, the audit's target (62f) -- never an
/// argument it was given.
void note_words(const HttpRequest& request, const DoorVerdict& verdict) {
    if (request.audit != nullptr && !verdict.words.empty()) {
        request.audit->target(verdict.words);
    }
}

}  // namespace

HttpResponse CommandDoor::run(const HttpRequest& request, const secrets::DeviceView& device) {
    nlohmann::json body;
    try {
        body = nlohmann::json::parse(request.body);
    } catch (const std::exception&) {
        return error_response(400, "the body must be a JSON object: {\"argv\": [...]}");
    }
    if (!body.is_object()) {
        return error_response(400, "the body must be a JSON object: {\"argv\": [...]}");
    }
    if (const std::string refusal = argv_refusal(body.value("argv", nlohmann::json()));
        !refusal.empty()) {
        return error_response(400, refusal);
    }
    DoorRequest run;
    run.argv = argv_of(body);
    DoorVerdict verdict;
    std::optional<HttpResponse> refused = refuse(run.argv, verdict, false, device);
    note_words(request, verdict);
    if (refused.has_value()) {
        log("device " + device.name + " was refused " + logged_words(verdict));
        return *refused;
    }
    if (verdict.kind == DoorKind::Task) {
        return start_task(body, std::move(run.argv), device);
    }
    if (const auto found = body.find("stdin"); found != body.end() && !found->is_null()) {
        if (!found->is_string()) {
            return error_response(400, "stdin must be a string");
        }
        if (found->get_ref<const std::string&>().size() > options_.limits.max_stdin) {
            return error_response(
                413, "stdin is at most " + std::to_string(options_.limits.max_stdin) + " bytes");
        }
        run.stdin_bytes = found->get<std::string>();
    }
    run.timeout = options_.limits.command_timeout;
    if (const auto found = body.find("timeout_s"); found != body.end() && !found->is_null()) {
        if (!found->is_number() || found->get<double>() <= 0) {
            return error_response(400, "timeout_s must be a number of seconds, more than 0");
        }
        const auto asked =
            std::chrono::milliseconds{static_cast<std::int64_t>(found->get<double>() * 1000.0)};
        run.timeout = std::min(asked, options_.limits.command_timeout);
    }
    if (const std::string refusal = cwd_refusal(body, options_.workspaces, run.cwd);
        !refusal.empty()) {
        return error_response(403, refusal, kRefusedRemotely);
    }
    // An app's grant (59f), or a device's caller file (62f): the child's own
    // acts are audited as its caller's.
    run.grant = grant_of(device);

    // A slot of the few, waited for within the command's own time.
    {
        std::unique_lock lock{mutex_};
        if (!slots_.wait_for(lock, run.timeout,
                             [&] { return running_commands_ < options_.limits.max_commands; })) {
            return error_response(503,
                                  std::to_string(options_.limits.max_commands) +
                                      " commands are running on this server -- try again",
                                  kServerBusy);
        }
        ++running_commands_;
    }
    DoorResult result;
    try {
        result = options_.run(run);
    } catch (const std::exception& e) {
        result.error = e.what();
    }
    {
        const std::lock_guard lock{mutex_};
        --running_commands_;
    }
    slots_.notify_one();
    log("device " + device.name + " ran " + logged_words(verdict) + " -> " +
        exit_words(result.exit));
    if (!result.exit.has_value()) {
        return error_response(500, result.error.empty() ? "the command did not run" : result.error,
                              kServerError);
    }
    nlohmann::json out{
        {"object", "harness.run"},
        {"exit", *result.exit},
        {"stdout", harness::valid_utf8(result.stdout_text)},
        {"stdout_truncated", result.stdout_truncated},
        {"stderr_tail", harness::valid_utf8(result.stderr_tail)},
        {"timed_out", result.timed_out},
        {"restart_required", options_.restart_required ? options_.restart_required() : false}};
    if (!result.signal.empty()) {
        out["signal"] = result.signal;
    }
    return json_response(200, out);
}

HttpResponse CommandDoor::start_job(const HttpRequest& request, const secrets::DeviceView& device) {
    nlohmann::json body;
    try {
        body = nlohmann::json::parse(request.body);
    } catch (const std::exception&) {
        return error_response(400, "the body must be a JSON object: {\"argv\": [...]}");
    }
    if (!body.is_object()) {
        return error_response(400, "the body must be a JSON object: {\"argv\": [...]}");
    }
    if (const std::string refusal = argv_refusal(body.value("argv", nlohmann::json()));
        !refusal.empty()) {
        return error_response(400, refusal);
    }
    std::vector<std::string> argv = argv_of(body);
    DoorVerdict verdict;
    std::optional<HttpResponse> refused = refuse(argv, verdict, true, device);
    note_words(request, verdict);
    if (refused.has_value()) {
        log("device " + device.name + " was refused " + logged_words(verdict));
        return *refused;
    }
    if (verdict.kind == DoorKind::Task) {
        return start_task(body, std::move(argv), device);
    }
    if (verdict.kind == DoorKind::Command || verdict.kind == DoorKind::Administer) {
        // A command run as a job relays its text, as a long text verb does.
        verdict.streams = false;
    }
    if (verdict.streams) {
        // A streamed job's lines are its stream-json: asked for when absent,
        // and any other format refused, so the device decodes one stream.
        bool named = false;
        for (std::size_t i = 0; i < argv.size(); ++i) {
            const std::string& word = argv.at(i);
            std::string value;
            if (word == kStreamFlag && i + 1 < argv.size()) {
                value = argv.at(i + 1);
            } else if (word.starts_with(std::string{kStreamFlag} + "=")) {
                value = word.substr(kStreamFlag.size() + 1);
            } else {
                continue;
            }
            named = true;
            if (value != "stream-json") {
                return error_response(400,
                                      "a job's events are its stream-json: drop --output-format, "
                                      "or ask for --output-format stream-json");
            }
        }
        if (!named) {
            argv.emplace_back(kStreamFlag);
            argv.emplace_back("stream-json");
        }
    }
    std::filesystem::path cwd;
    if (const std::string refusal = cwd_refusal(body, options_.workspaces, cwd); !refusal.empty()) {
        return error_response(403, refusal, kRefusedRemotely);
    }

    std::shared_ptr<DoorJob> job;
    {
        const std::lock_guard lock{mutex_};
        std::string running;
        std::size_t count = 0;
        for (const auto& [id, entry] : jobs_) {
            if (entry->running()) {
                ++count;
                running += (running.empty() ? "" : ", ") + id + " (" + entry->verdict().words + ")";
            }
        }
        if (count >= options_.limits.max_jobs) {
            HttpError error;
            error.status = 409;
            error.type = "busy";
            error.message = std::to_string(count) + " jobs are running on this server -- " +
                            running + "; wait for one to end, or cancel it";
            return to_response(error);
        }
        std::string id;
        harness::CancellationToken cancellation;
        if (options_.registry != nullptr) {
            JobRegistry::Started started = options_.registry->start(
                "command", nlohmann::json{{"argv", argv}, {"device", device.name}},
                caller_json(caller_view(device, request.remote_address)));
            id = started.id;
            cancellation = started.cancellation;
        } else {
            id = new_job_id();
            cancellation = harness::CancellationToken::create();
        }
        job = std::make_shared<DoorJob>(id, argv, verdict, device.name, cancellation);
        if (device.is_app()) {
            job->set_app(device.name);
        }
        job->set_person(device.person);
        jobs_.emplace(id, job);
    }
    platform::ChildCommand command = options_.child;
    {
        // The app's grant (59f), or a device's caller file (62f), held by
        // the job while its child runs.
        std::string error;
        std::shared_ptr<ScopeFile> file = ScopeFile::write(grant_of(device), {}, error);
        if (file == nullptr) {
            {
                const std::lock_guard lock{mutex_};
                jobs_.erase(job->id());
            }
            if (options_.registry != nullptr) {
                options_.registry->fail(job->id(), error);
            }
            return error_response(500, "could not hand the job its scope: " + error, kServerError);
        }
        command.arguments.emplace_back(kScopeFileFlag);
        command.arguments.push_back(file->path().string());
        job->hold(std::move(file));
    }
    command.arguments.insert(command.arguments.end(), argv.begin(), argv.end());
    if (!cwd.empty()) {
        command.working_directory = cwd.string();
    }
    log("device " + device.name + " started " + verdict.words + " as " + job->id());
    JobRegistry* registry = options_.registry;
    const ChildStarter start = options_.start_child;
    const DoorLimits limits = options_.limits;
    const std::function<bool()> stopping = options_.stopping;
    const std::function<void(std::string_view)> on_log = options_.on_log;
    job->start([command, start, limits, stopping, registry, on_log](DoorJob& self) {
        run_job(self, command, start, limits, stopping);
        const nlohmann::json record = self.record();
        const std::string status = string_field(record, "status");
        if (registry != nullptr) {
            if (status == "succeeded") {
                registry->finish(self.id(), record);
            } else if (status == "failed") {
                registry->fail(self.id(), "exit " + record.at("exit").dump());
            } else {
                (void)registry->cancel(self.id());
            }
        }
        if (on_log) {
            on_log("job " + self.id() + " (" + self.verdict().words + ") ended " + status);
        }
        // The child has gone: its grant's file with it.
        self.hold(nullptr);
    });
    return json_response(202, nlohmann::json{{"job_id", job->id()}, {"object", "harness.job"}});
}

HttpResponse CommandDoor::list_jobs() const {
    return list_jobs(secrets::DeviceView{});
}

namespace {

/// Whether `caller` may see `job` (59f, by person since 63a): an app its
/// own, a member's device its person's, the owner's devices the owner's;
/// the admin plane (no caller) every one.
bool may_see_job(const DoorJob& job, const secrets::DeviceView& caller) {
    if (caller.kind.empty()) {
        return true;
    }
    if (caller.is_app()) {
        return job.app() == caller.name;
    }
    return job.person() == caller.person;
}

}  // namespace

std::shared_ptr<DoorJob> CommandDoor::find(const std::string& id,
                                           const secrets::DeviceView& caller) const {
    std::shared_ptr<DoorJob> job = find(id);
    return job != nullptr && may_see_job(*job, caller) ? job : nullptr;
}

HttpResponse CommandDoor::list_jobs(const secrets::DeviceView& caller) const {
    std::vector<std::shared_ptr<DoorJob>> all;
    {
        const std::lock_guard lock{mutex_};
        for (const auto& [id, job] : jobs_) {
            if (may_see_job(*job, caller)) {
                all.push_back(job);
            }
        }
    }
    nlohmann::json data = nlohmann::json::array();
    for (const std::shared_ptr<DoorJob>& job : all) {
        data.push_back(job->record());
    }
    std::sort(data.begin(), data.end(), [](const nlohmann::json& a, const nlohmann::json& b) {
        return a.at("started").get<std::string>() > b.at("started").get<std::string>();
    });
    return json_response(200, nlohmann::json{{"object", "list"}, {"data", data}});
}

HttpResponse CommandDoor::get_job(const std::string& id) const {
    return get_job(id, secrets::DeviceView{});
}

HttpResponse CommandDoor::get_job(const std::string& id, const secrets::DeviceView& caller) const {
    const std::shared_ptr<DoorJob> job = find(id, caller);
    if (job == nullptr) {
        return error_response(404, "no job '" + id + "' on this server", kNotFoundError);
    }
    return json_response(200, job->record());
}

HttpResponse CommandDoor::job_events(const HttpRequest& request, const std::string& id) const {
    return job_events(request, id, secrets::DeviceView{});
}

HttpResponse CommandDoor::job_events(const HttpRequest& request, const std::string& id,
                                     const secrets::DeviceView& caller) const {
    const std::shared_ptr<DoorJob> job = find(id, caller);
    if (job == nullptr) {
        return error_response(404, "no job '" + id + "' on this server", kNotFoundError);
    }
    std::string cursor = request.query_value("after");
    if (cursor.empty()) {
        cursor = request.header("last-event-id");
    }
    std::int64_t after = 0;
    if (!cursor.empty()) {
        try {
            std::size_t used = 0;
            after = std::stoll(cursor, &used);
            if (used != cursor.size() || after < 0) {
                throw std::invalid_argument{"after"};
            }
        } catch (const std::exception&) {
            return error_response(400, "after must be a seq, 0 or more");
        }
    }
    HttpResponse response;
    response.status = 200;
    response.content_type = "text/event-stream";
    response.headers["Cache-Control"] = "no-cache";
    response.headers["X-Accel-Buffering"] = "no";
    response.stream = [job, after](const WriteFn& write) { job->stream(after, write); };
    return response;
}

HttpResponse CommandDoor::cancel_job(const std::string& id) {
    return cancel_job(id, secrets::DeviceView{});
}

HttpResponse CommandDoor::cancel_job(const std::string& id, const secrets::DeviceView& caller) {
    const std::shared_ptr<DoorJob> job = find(id, caller);
    if (job == nullptr) {
        return error_response(404, "no job '" + id + "' on this server", kNotFoundError);
    }
    job->cancel();
    log("job " + id + " (" + job->verdict().words + ") cancelled");
    return json_response(200, job->record());
}

HttpResponse CommandDoor::commands() const {
    return json_response(200, nlohmann::json{{"object", "list"}, {"data", options_.commands}});
}

HttpResponse CommandDoor::commands(const secrets::DeviceView& caller) const {
    return json_response(200, nlohmann::json{{"object", "list"}, {"data", commands_for(caller)}});
}

nlohmann::json CommandDoor::commands_for(const secrets::DeviceView& caller) const {
    nlohmann::json rows = nlohmann::json::array();
    // Whether each row would run for this caller (62g): an administering row
    // for a device its owner marked alone, said with the refusal it meets.
    // A session row runs at its own door, and a task row when tasks are served.
    const auto runs = [this](std::string_view door) {
        return door != "refused" && (door != "task" || options_.task);
    };
    if (!caller.scope.has_value()) {
        for (nlohmann::json row : options_.commands) {
            const std::string door = row.value("door", std::string{});
            if (door == to_string(DoorKind::Administer)) {
                const std::string refused =
                    administer_refusal(row.value("words", std::string{}), caller);
                row["runs"] = refused.empty();
                if (!refused.empty()) {
                    row["reason"] = refused;
                }
            } else {
                row["runs"] = runs(door);
            }
            rows.push_back(std::move(row));
        }
        return rows;
    }
    // The app's own classification (59f): what its scope keeps from it is
    // refused, said in the words a run would refuse it with.
    const secrets::AppScope scope = caller.scope.value_or(secrets::AppScope{});
    for (nlohmann::json row : options_.commands) {
        const std::string door = row.value("door", std::string{});
        row["runs"] = runs(door);
        if (door == to_string(DoorKind::Administer)) {
            row["runs"] = false;
            row["reason"] = administer_refusal(row.value("words", std::string{}), caller);
        } else if (door == "command" || door == "job") {
            std::vector<std::string> words;
            std::istringstream in{row.value("words", std::string{})};
            for (std::string word; in >> word;) {
                words.push_back(word);
            }
            if (const std::string refused = scope::command_refusal(
                    words, scope, caller.is_app() ? caller.name : std::string{},
                    caller.person_name);
                !refused.empty()) {
                row["door"] = std::string{to_string(DoorKind::Refused)};
                row["reason"] = refused;
                row["runs"] = false;
                row.erase("stream");
            }
        } else if (door == "task" && scope.tasks.empty()) {
            row["door"] = std::string{to_string(DoorKind::Refused)};
            row["reason"] = caller.is_app()
                                ? scope::scope_refused("a task", caller.name, "task:goal")
                                : scope::access_refused("a task", caller.person_name, "task:goal");
            row["runs"] = false;
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

void CommandDoor::stop_all() {
    std::vector<std::shared_ptr<DoorJob>> all;
    {
        const std::lock_guard lock{mutex_};
        for (const auto& [id, job] : jobs_) {
            all.push_back(job);
        }
    }
    for (const std::shared_ptr<DoorJob>& job : all) {
        job->cancel();
    }
    for (const std::shared_ptr<DoorJob>& job : all) {
        job->join();
    }
}

}  // namespace apogee::httpserver
