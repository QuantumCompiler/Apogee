#include "httpserver/served_tasks.h"

#include <cstddef>
#include <streambuf>
#include <string_view>
#include <thread>
#include <utility>

namespace apogee::httpserver {

namespace {

/// The most of a run's diagnostics kept: a refusal is said in its last lines.
constexpr std::size_t kTailBytes = std::size_t{64} * 1024;

/// A stream buffer keeping the last `kTailBytes` written to it.
class TailBuf final : public std::streambuf {
public:
    [[nodiscard]] std::string text() const {
        const std::lock_guard lock{mutex_};
        return tail_;
    }

protected:
    int_type overflow(int_type c) override {
        if (!traits_type::eq_int_type(c, traits_type::eof())) {
            const char byte = traits_type::to_char_type(c);
            (void)xsputn(&byte, 1);
        }
        return traits_type::not_eof(c);
    }

    std::streamsize xsputn(const char* data, std::streamsize count) override {
        const std::lock_guard lock{mutex_};
        tail_.append(data, static_cast<std::size_t>(count));
        if (tail_.size() > kTailBytes) {
            tail_.erase(0, tail_.size() - kTailBytes);
        }
        return count;
    }

private:
    mutable std::mutex mutex_;
    std::string tail_;
};

}  // namespace

/// One run: its thread, its stop, and what it has said so far.
class ServedRun {
public:
    ServedRun() : stop_{harness::CancellationToken::create()}, diagnostics_{&tail_} {}

    ~ServedRun() {
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    ServedRun(const ServedRun&) = delete;
    ServedRun& operator=(const ServedRun&) = delete;
    ServedRun(ServedRun&&) = delete;
    ServedRun& operator=(ServedRun&&) = delete;

    void launch(const ServedTasksOptions& options, ServedTaskRequest request,
                std::function<void()> ended) {
        thread_ =
            std::thread{[this, &options, request = std::move(request), ended = std::move(ended)]() {
                ServedTaskHooks hooks;
                hooks.stop = stop_;
                hooks.diagnostics = &diagnostics_;
                hooks.started = [this](const std::string& id) {
                    const std::lock_guard lock{mutex_};
                    task_id_ = id;
                    changed_.notify_all();
                };
                int code = 1;
                try {
                    // Every model call of the run is its person's (63c).
                    const harness::CallGateScope gated{request.gate};
                    code = options.run(request, hooks);
                } catch (const std::exception& e) {
                    diagnostics_ << "apogee task: " << e.what() << "\n";
                }
                diagnostics_.flush();
                std::string id;
                {
                    const std::lock_guard lock{mutex_};
                    exit_ = code;
                    ended_ = true;
                    id = task_id_;
                    changed_.notify_all();
                }
                if (options.on_log && !id.empty()) {
                    options.on_log("task " + id + " ended -> exit " + std::to_string(code));
                }
                // A slot may have freed (63e).
                if (ended) {
                    ended();
                }
            }};
    }

    /// Waits until the run has begun or ended.
    [[nodiscard]] ServedTaskStart wait_started() {
        std::unique_lock lock{mutex_};
        changed_.wait(lock, [this] { return !task_id_.empty() || ended_; });
        if (!task_id_.empty()) {
            return ServedTaskStart{.task_id = task_id_, .exit = 0, .stderr_tail = {}};
        }
        return ServedTaskStart{.task_id = {}, .exit = exit_, .stderr_tail = tail_.text()};
    }

    [[nodiscard]] bool ended() const {
        const std::lock_guard lock{mutex_};
        return ended_;
    }

    void stop() const noexcept {
        stop_.cancel();
    }

    void join() {
        if (thread_.joinable()) {
            thread_.join();
        }
    }

private:
    harness::CancellationToken stop_;
    TailBuf tail_;
    std::ostream diagnostics_;
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::string task_id_;
    int exit_ = 0;
    bool ended_ = false;
    std::thread thread_;
};

ServedTasks::ServedTasks(ServedTasksOptions options) : options_{std::move(options)} {
    if (options_.waiting) {
        dispatcher_ = std::thread{[this] { dispatch_loop(); }};
    }
}

ServedTasks::~ServedTasks() {
    stop_all();
}

void ServedTasks::reap() {
    std::vector<std::shared_ptr<ServedRun>> done;
    {
        const std::lock_guard lock{mutex_};
        for (auto it = runs_.begin(); it != runs_.end();) {
            if ((*it)->ended()) {
                done.push_back(*it);
                it = runs_.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (const std::shared_ptr<ServedRun>& run : done) {
        run->join();
    }
}

ServedTaskStart ServedTasks::start(const ServedTaskRequest& request) {
    ServedTaskStart started = start_run(request);
    // A start that waited may be startable at once by the fair order, and
    // one that began changes every waiting task's place (63e).
    kick();
    return started;
}

void ServedTasks::kick() {
    {
        const std::lock_guard lock{dispatch_mutex_};
        kicked_ = true;
    }
    dispatch_changed_.notify_all();
}

void ServedTasks::dispatch_loop() {
    std::unique_lock lock{dispatch_mutex_};
    for (;;) {
        dispatch_changed_.wait_for(lock, options_.poll,
                                   [this] { return kicked_ || dispatch_stopping_; });
        if (dispatch_stopping_) {
            return;
        }
        kicked_ = false;
        lock.unlock();
        dispatch_once();
        lock.lock();
    }
}

void ServedTasks::dispatch_once() {
    std::vector<ServedTaskRequest> next;
    try {
        next = options_.waiting();
    } catch (const std::exception& e) {
        if (options_.on_log) {
            options_.on_log(std::string{"the task queue could not be read: "} + e.what());
        }
        return;
    }
    for (const ServedTaskRequest& request : next) {
        {
            const std::lock_guard lock{mutex_};
            if (stopping_) {
                return;
            }
        }
        const ServedTaskStart started = start_run(request);
        if (started.task_id.empty() && started.exit != 0 && options_.on_queue_refused) {
            {
                // A server stopping refused it, not its task: it waits on.
                const std::lock_guard lock{mutex_};
                if (stopping_) {
                    return;
                }
            }
            options_.on_queue_refused(request, started);
        }
    }
}

ServedTaskStart ServedTasks::start_run(const ServedTaskRequest& request) {
    reap();
    auto run = std::make_shared<ServedRun>();
    {
        const std::lock_guard lock{mutex_};
        if (stopping_ || !options_.run) {
            return ServedTaskStart{.task_id = {},
                                   .exit = 1,
                                   .stderr_tail =
                                       "apogee task: this server is stopping -- no "
                                       "task starts now\n"};
        }
        runs_.push_back(run);
    }
    run->launch(options_, request, [this] { kick(); });
    ServedTaskStart started = run->wait_started();
    if (options_.on_log && !(started.task_id.empty() && started.exit == 0)) {
        options_.on_log(started.task_id.empty()
                            ? "device " + request.device + " was refused a task -> exit " +
                                  std::to_string(started.exit)
                            : "device " + request.device + " started task " + started.task_id);
    }
    return started;
}

std::size_t ServedTasks::running() const {
    const std::lock_guard lock{mutex_};
    std::size_t count = 0;
    for (const std::shared_ptr<ServedRun>& run : runs_) {
        if (!run->ended()) {
            ++count;
        }
    }
    return count;
}

void ServedTasks::stop_all() {
    std::vector<std::shared_ptr<ServedRun>> runs;
    {
        const std::lock_guard lock{mutex_};
        stopping_ = true;
        runs.swap(runs_);
    }
    for (const std::shared_ptr<ServedRun>& run : runs) {
        run->stop();
    }
    // The dispatcher next: no start begins once `stopping_` is set, and one
    // it began just before was among the runs stopped above.
    {
        const std::lock_guard lock{dispatch_mutex_};
        dispatch_stopping_ = true;
    }
    dispatch_changed_.notify_all();
    if (dispatcher_.joinable() && dispatcher_.get_id() != std::this_thread::get_id()) {
        dispatcher_.join();
    }
    for (const std::shared_ptr<ServedRun>& run : runs) {
        run->join();
    }
}

}  // namespace apogee::httpserver
