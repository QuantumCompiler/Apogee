#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

#include "secrets/devices.h"

/// One paired device's connection to a network machine session, as the relay
/// sees it (59b): a line out, a line in, closed, and who is at the far end.
///
/// **Socket-free.** `serve.cpp`'s WebSocket handler implements it over the
/// upgraded connection -- one WebSocket text message carries one JSONL line,
/// with no newline -- and the relay's tests implement it in memory, so drop,
/// replay, arbitration and revocation are tested with no port, as the
/// handlers are. Nothing here names a socket; `serve.cpp` stays the one file
/// that touches httplib's socket side.
namespace apogee::httpserver {

/// Why `MachineLink::receive` returned.
enum class LinkRead : std::uint8_t {
    /// A line arrived.
    Line,
    /// Nothing arrived in the time given; the link is still open.
    Timeout,
    /// The peer closed it, or it failed.
    Closed,
};

class MachineLink {
public:
    MachineLink() = default;
    virtual ~MachineLink() = default;
    MachineLink(const MachineLink&) = delete;
    MachineLink& operator=(const MachineLink&) = delete;
    MachineLink(MachineLink&&) = delete;
    MachineLink& operator=(MachineLink&&) = delete;

    /// Queues one line for the device. **Never blocks on the device**: a
    /// slow or absent device must not hold up the session's child, so an
    /// implementation hands the line to a writer of its own (`QueuedSender`).
    /// False once the link is closed.
    virtual bool send(std::string_view line) = 0;

    /// Waits up to `timeout` for one line from the device.
    [[nodiscard]] virtual LinkRead receive(std::string& line,
                                           std::chrono::milliseconds timeout) = 0;

    /// Closes the link, telling the device `reason`. Safe to call twice.
    virtual void close(std::string_view reason) = 0;

    /// The device's name, as 59a's registry names it -- never its token.
    [[nodiscard]] virtual std::string device() const = 0;

    /// Whether the device is still paired: 59a's gate asked again, so a
    /// device revoked while attached is shut out at its next line or event.
    [[nodiscard]] virtual bool admitted() = 0;

    /// Who the gate says this link is now (59f): the device's or app's view,
    /// asked again, its scope as it stands -- or nullopt when the link
    /// carries none (then it is the person's device, unscoped).
    [[nodiscard]] virtual std::optional<secrets::DeviceView> credential() {
        return std::nullopt;
    }
};

/// The writer side of a link: lines queued by any thread and written by one
/// thread of its own, in order, so `MachineLink::send` never waits on the
/// device. A backlog past `max_bytes` -- a device that stopped reading -- is
/// not kept growing: the sender stops and calls `on_overflow`, and the device
/// reconnects from its cursor.
class QueuedSender {
public:
    /// `write` sends one line and says whether it went; false stops the
    /// sender. It is only ever called from the sender's own thread.
    QueuedSender(std::function<bool(const std::string&)> write, std::size_t max_bytes,
                 std::function<void()> on_overflow);
    /// Writes nothing more and joins the thread.
    ~QueuedSender();

    QueuedSender(const QueuedSender&) = delete;
    QueuedSender& operator=(const QueuedSender&) = delete;
    QueuedSender(QueuedSender&&) = delete;
    QueuedSender& operator=(QueuedSender&&) = delete;

    /// Queues `line`; false once stopped.
    bool push(std::string_view line);

    /// Stops: lines still queued are dropped.
    void stop();

    /// Waits until the queue is empty (or the sender stopped), `budget` at
    /// most. For a close that should reach the device after what precedes it.
    void drain(std::chrono::milliseconds budget);

    [[nodiscard]] bool stopped() const;

private:
    void run();

    std::function<bool(const std::string&)> write_;
    std::size_t max_bytes_;
    std::function<void()> on_overflow_;
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<std::string> queue_;
    std::size_t queued_bytes_ = 0;
    bool writing_ = false;
    bool stopped_ = false;
    std::thread thread_;
};

}  // namespace apogee::httpserver
