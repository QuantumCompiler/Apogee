#include "httpserver/machine_link.h"

#include <utility>

namespace apogee::httpserver {

QueuedSender::QueuedSender(std::function<bool(const std::string&)> write, std::size_t max_bytes,
                           std::function<void()> on_overflow)
    : write_{std::move(write)}, max_bytes_{max_bytes}, on_overflow_{std::move(on_overflow)} {
    thread_ = std::thread{[this] { run(); }};
}

QueuedSender::~QueuedSender() {
    stop();
    if (thread_.joinable()) {
        thread_.join();
    }
}

bool QueuedSender::push(std::string_view line) {
    bool overflow = false;
    {
        const std::lock_guard lock{mutex_};
        if (stopped_) {
            return false;
        }
        if (queued_bytes_ + line.size() > max_bytes_ && !queue_.empty()) {
            // A device that stopped reading: drop the backlog, and let it come
            // back from its cursor rather than hold the session's events here.
            stopped_ = true;
            queue_.clear();
            queued_bytes_ = 0;
            overflow = true;
        } else {
            queue_.emplace_back(line);
            queued_bytes_ += line.size();
        }
    }
    changed_.notify_all();
    if (overflow && on_overflow_) {
        on_overflow_();
    }
    return !overflow;
}

void QueuedSender::stop() {
    {
        const std::lock_guard lock{mutex_};
        stopped_ = true;
        queue_.clear();
        queued_bytes_ = 0;
    }
    changed_.notify_all();
}

void QueuedSender::drain(std::chrono::milliseconds budget) {
    std::unique_lock lock{mutex_};
    (void)changed_.wait_for(lock, budget,
                            [this] { return stopped_ || (queue_.empty() && !writing_); });
}

bool QueuedSender::stopped() const {
    const std::lock_guard lock{mutex_};
    return stopped_;
}

void QueuedSender::run() {
    std::unique_lock lock{mutex_};
    for (;;) {
        changed_.wait(lock, [this] { return stopped_ || !queue_.empty(); });
        if (stopped_) {
            writing_ = false;
            changed_.notify_all();
            return;
        }
        std::string line = std::move(queue_.front());
        queue_.pop_front();
        queued_bytes_ -= line.size();
        writing_ = true;
        lock.unlock();
        const bool sent = write_(line);
        lock.lock();
        writing_ = false;
        if (!sent) {
            stopped_ = true;
            queue_.clear();
            queued_bytes_ = 0;
        }
        changed_.notify_all();
    }
}

}  // namespace apogee::httpserver
