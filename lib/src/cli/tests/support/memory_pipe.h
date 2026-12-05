#pragma once

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

#include "backends/model_channel_protocol.h"
#include "platform/child_process.h"

/// A pipe pair in memory (59c): what the model channel's two sides read and
/// write in a test, with no process and no descriptor.
namespace apogee::testing {

/// One direction: bytes written at one end, read at the other.
class MemoryStream {
public:
    bool write(std::string_view bytes) {
        const std::lock_guard lock{mutex_};
        if (closed_) {
            return false;
        }
        buffer_ += bytes;
        changed_.notify_all();
        return true;
    }

    platform::ReadStatus read(std::string& out, std::chrono::milliseconds timeout) {
        std::unique_lock lock{mutex_};
        changed_.wait_for(lock, timeout, [this] { return !buffer_.empty() || closed_; });
        out.clear();
        if (!buffer_.empty()) {
            out.swap(buffer_);
            return platform::ReadStatus::Data;
        }
        return closed_ ? platform::ReadStatus::Eof : platform::ReadStatus::Timeout;
    }

    void close() {
        const std::lock_guard lock{mutex_};
        closed_ = true;
        changed_.notify_all();
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::string buffer_;
    bool closed_ = false;
};

/// Both directions, and each side's `Pipe` over them.
struct MemoryPipe {
    std::shared_ptr<MemoryStream> down = std::make_shared<MemoryStream>();
    std::shared_ptr<MemoryStream> up = std::make_shared<MemoryStream>();

    /// The parent's side: writes down, reads up.
    [[nodiscard]] backends::channel::Pipe parent() const {
        return {.write = [stream = down](std::string_view bytes) { return stream->write(bytes); },
                .read =
                    [stream = up](std::string& out, std::chrono::milliseconds timeout) {
                        return stream->read(out, timeout);
                    }};
    }

    /// The child's side: writes up, reads down.
    [[nodiscard]] backends::channel::Pipe child() const {
        return {.write = [stream = up](std::string_view bytes) { return stream->write(bytes); },
                .read =
                    [stream = down](std::string& out, std::chrono::milliseconds timeout) {
                        return stream->read(out, timeout);
                    }};
    }

    /// Either side gone.
    void close() const {
        down->close();
        up->close();
    }
};

}  // namespace apogee::testing
