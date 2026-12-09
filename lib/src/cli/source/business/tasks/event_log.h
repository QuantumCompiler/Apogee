#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/// A task's event log (59e): every line of its machine-mode stream, kept
/// beside its ledger so a late reader can follow it from a cursor.
///
/// **`tasks/<id>/events.jsonl`**, one stream line per line, in the order the
/// run wrote them -- the line's bytes exactly as the stream carried them,
/// never re-serialised, so the log equals the stream line for line. A line's
/// number, its `seq`, is its place in the file from 1: a resumed run appends
/// after the lines the earlier runs left, so one cursor runs across every
/// run of the task. The numbering is the file's own and no field is added to
/// a line here; `task attach` adds `seq` as it serves one.
///
/// **One writer.** The log is written only by the process holding the
/// task's writer lock (`ledger.h`'s `WriterLock`, 63e; the one task lock
/// before it), so it has one writer and needs no lock of its own. A line is written whole, with its
/// newline, and a reader serves only lines that end in one: a `kill -9` mid-write leaves a torn
/// last line that is never served, and the next writer cuts it off before it appends.
///
/// The log keeps exactly what the stream carries. A declared answer is in
/// no event, so it is in no line here.
namespace apogee::tasks {

inline constexpr std::string_view kEventLogFileName = "events.jsonl";

/// `tasks/<id>/events.jsonl`.
[[nodiscard]] std::filesystem::path event_log_path(const std::filesystem::path& root,
                                                   std::string_view id);

/// `<dir>/events.jsonl`: the log kept in a directory of its own -- a
/// pipeline's, `training/pipelines/<id>/` (65c), under the same rules: one
/// writer (the pipeline lock's holder), a whole line per write, a torn last
/// line cut off by the next writer and never served, a line's `seq` its
/// place in the file.
[[nodiscard]] std::filesystem::path event_log_path(const std::filesystem::path& dir);

/// One line of the log and its number.
struct LoggedLine {
    std::int64_t seq = 0;
    std::string line{};
};

/// The log's writer, for the lock's holder.
class EventLogWriter {
public:
    /// Opens task `id`'s log for appending, creating it when there is none:
    /// a torn last line is cut off, and the lines kept are counted, so the
    /// next line's `seq` follows them. nullopt with `error` set when the file
    /// cannot be opened.
    [[nodiscard]] static std::optional<EventLogWriter> open(const std::filesystem::path& root,
                                                            std::string_view id,
                                                            std::string& error);

    /// The same for the log in `dir` (65c), which must exist: a pipeline's
    /// directory, made by its run before its lock is taken.
    [[nodiscard]] static std::optional<EventLogWriter> open(const std::filesystem::path& dir,
                                                            std::string& error);

    /// Appends `line` (no newline in it; one is added) as one write, and
    /// returns its `seq`; 0 when the write failed, which is said once in
    /// `failure()` and never ends the run.
    std::int64_t append(std::string_view line);

    /// The last `seq` written, or 0.
    [[nodiscard]] std::int64_t last_seq() const noexcept {
        return last_seq_;
    }

    /// Why a write failed, or empty.
    [[nodiscard]] const std::string& failure() const noexcept {
        return failure_;
    }

private:
    EventLogWriter(std::filesystem::path path, std::int64_t last_seq);
    std::filesystem::path path_;
    std::int64_t last_seq_ = 0;
    std::string failure_{};
};

/// What a read of the log found.
struct LogRead {
    /// Whether the task has a log at all: a task run before 59e has none.
    bool exists = false;
    /// The complete lines after the cursor, in order.
    std::vector<LoggedLine> lines{};
    /// The `seq` of the last complete line, or 0.
    std::int64_t last_seq = 0;
};

/// The complete lines of task `id`'s log after `after`: every line from
/// `after + 1` on, a torn last line left out.
[[nodiscard]] LogRead read_after(const std::filesystem::path& root, std::string_view id,
                                 std::int64_t after);

/// The same for the log in `dir` (65c).
[[nodiscard]] LogRead read_after(const std::filesystem::path& dir, std::int64_t after);

/// A logged line as a reader serves it (59e): `"seq":N` added last to the
/// line's own bytes, never re-serialised; a line that is not an object is
/// served as it is.
[[nodiscard]] std::string with_seq(std::string_view line, std::int64_t seq);

/// Whether a log line is a task's last event, `task_finished`.
[[nodiscard]] bool is_task_finished(std::string_view line);

/// How a follow ended.
enum class FollowEnd : std::uint8_t {
    /// The stream reached its last event: `task_finished`, or the caller's
    /// `finished` line.
    Finished,
    /// The task no longer runs, and every line it left was served.
    NotRunning,
    /// The caller stopped it: `stop` said so, or `emit` refused a line.
    Stopped,
};

struct FollowRequest {
    std::filesystem::path root{};
    std::string id{};
    /// The log's own path, when it is not a task's (65c: a pipeline's);
    /// empty, task `id`'s under `root`.
    std::filesystem::path path{};
    /// The last `seq` the reader holds.
    std::int64_t after = 0;
    /// One line; false stops the follow.
    std::function<bool(const LoggedLine&)> emit{};
    /// Whether a process runs the task now. Unset, `task_running` says so --
    /// or (63e) the task waits for a slot, `queued`.
    std::function<bool()> running{};
    /// Whether a line is the stream's last (65c). Unset, `is_task_finished`.
    std::function<bool(std::string_view)> finished{};
    /// Polled between reads: true stops the follow. Unset, never.
    std::function<bool()> stop{};
    /// How often the log is looked at for new lines.
    std::chrono::milliseconds poll{100};
};

/// Serves the log's lines after `request.after` as they are written: the
/// ones already there, then each new one, until a `task_finished` line (or
/// the caller's `finished` one),
/// until the task no longer runs and its last line was served, or until the
/// caller stops it.
FollowEnd follow_log(const FollowRequest& request);

}  // namespace apogee::tasks
