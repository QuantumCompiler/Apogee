#include "tasks/event_log.h"

#include <nlohmann/json.hpp>

#include <fstream>
#include <ios>
#include <iterator>
#include <system_error>
#include <thread>
#include <utility>

#include "contracts/layout.h"
#include "platform/platform.h"
#include "tasks/ledger.h"

namespace apogee::tasks {

namespace {

/// The file's bytes, or empty when it cannot be read.
[[nodiscard]] std::string read_bytes(const std::filesystem::path& path, std::uintmax_t from = 0) {
    std::ifstream in{path, std::ios::binary};
    if (!in) {
        return {};
    }
    in.seekg(static_cast<std::streamoff>(from));
    return std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

/// The complete lines of `bytes`, from `first_seq` on, appended to `out`;
/// returns how many bytes they took -- a torn last line is not counted.
std::size_t split_lines(std::string_view bytes, std::int64_t first_seq, std::int64_t after,
                        std::vector<LoggedLine>* out, std::int64_t& last_seq) {
    std::size_t taken = 0;
    std::int64_t seq = first_seq;
    while (taken < bytes.size()) {
        const std::size_t end = bytes.find('\n', taken);
        if (end == std::string_view::npos) {
            break;  // torn: never served
        }
        if (seq > after && out != nullptr) {
            out->push_back(
                LoggedLine{.seq = seq, .line = std::string{bytes.substr(taken, end - taken)}});
        }
        last_seq = seq;
        ++seq;
        taken = end + 1;
    }
    return taken;
}

}  // namespace

std::filesystem::path event_log_path(const std::filesystem::path& root, std::string_view id) {
    return task_dir(root, id) / kEventLogFileName;
}

std::filesystem::path event_log_path(const std::filesystem::path& dir) {
    return dir / kEventLogFileName;
}

namespace {

/// Opens the log at `path` for appending (59e, 65c): a torn last line cut
/// off, the lines kept counted -- and the file proven appendable, so a log
/// that cannot be written is said when it is opened, never found at the
/// first line.
bool open_log(const std::filesystem::path& path, std::string& error, std::int64_t& last) {
    std::error_code code;
    last = 0;
    if (std::filesystem::exists(path, code)) {
        if (!std::filesystem::is_regular_file(path, code)) {
            error = "could not open " + path.string() + ": not a file";
            return false;
        }
        const std::string bytes = read_bytes(path);
        const std::size_t whole = split_lines(bytes, 1, 0, nullptr, last);
        if (whole != bytes.size()) {
            // A torn last line, from a run killed mid-write: cut off, so the
            // next line starts on a line of its own.
            std::filesystem::resize_file(path, whole, code);
            if (code) {
                error = "could not repair " + path.string() + ": " + code.message();
                return false;
            }
        }
    }
    // Made owner-only from its first instant (63g): the log carries the
    // task's turns. One already there keeps its mode.
    if (std::string why; !platform::append_private(path, {}, why)) {
        error = "could not open " + path.string() + " for writing: " + why;
        return false;
    }
    return true;
}

}  // namespace

EventLogWriter::EventLogWriter(std::filesystem::path path, std::int64_t last_seq)
    : path_{std::move(path)}, last_seq_{last_seq} {}

std::optional<EventLogWriter> EventLogWriter::open(const std::filesystem::path& root,
                                                   std::string_view id, std::string& error) {
    const std::filesystem::path path = event_log_path(root, id);
    if (const std::string made = harness::create_private_folders(path.parent_path());
        !made.empty()) {
        error = "could not create " + path.parent_path().string() + ": " + made;
        return std::nullopt;
    }
    return open(path.parent_path(), error);
}

std::optional<EventLogWriter> EventLogWriter::open(const std::filesystem::path& dir,
                                                   std::string& error) {
    const std::filesystem::path path = event_log_path(dir);
    std::int64_t last = 0;
    if (!open_log(path, error, last)) {
        return std::nullopt;
    }
    return EventLogWriter{path, last};
}

std::int64_t EventLogWriter::append(std::string_view line) {
    std::string whole{line};
    whole += '\n';
    // One write, owner-only should the file be made again (63g).
    if (std::string why; !platform::append_private(path_, whole, why)) {
        if (failure_.empty()) {
            failure_ = "could not append to " + path_.string() + ": " + why;
        }
        return 0;
    }
    return ++last_seq_;
}

LogRead read_after(const std::filesystem::path& root, std::string_view id, std::int64_t after) {
    return read_after(task_dir(root, id), after);
}

LogRead read_after(const std::filesystem::path& dir, std::int64_t after) {
    LogRead read;
    const std::filesystem::path path = event_log_path(dir);
    std::error_code code;
    if (!std::filesystem::exists(path, code)) {
        return read;
    }
    read.exists = true;
    (void)split_lines(read_bytes(path), 1, after, &read.lines, read.last_seq);
    return read;
}

std::string with_seq(std::string_view line, std::int64_t seq) {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
        line.remove_suffix(1);
    }
    if (line.empty() || line.back() != '}') {
        return std::string{line};
    }
    std::string_view head = line.substr(0, line.size() - 1);
    std::string_view inner = head;
    while (!inner.empty() && (inner.back() == ' ' || inner.back() == '\t')) {
        inner.remove_suffix(1);
    }
    const bool empty_object = !inner.empty() && inner.back() == '{';
    return std::string{head} + (empty_object ? "" : ",") + "\"seq\":" + std::to_string(seq) + "}";
}

bool is_task_finished(std::string_view line) {
    if (line.find("task_finished") == std::string_view::npos) {
        return false;  // cheap: most lines are not
    }
    const nlohmann::json parsed = nlohmann::json::parse(line, nullptr, false);
    return parsed.is_object() && parsed.value("type", std::string{}) == "task_finished";
}

FollowEnd follow_log(const FollowRequest& request) {
    const std::filesystem::path path =
        request.path.empty() ? event_log_path(request.root, request.id) : request.path;
    const auto finished = [&request](std::string_view line) {
        return request.finished ? request.finished(line) : is_task_finished(line);
    };
    const auto running = [&request]() {
        if (request.running) {
            return request.running();
        }
        // A run of it -- or (63e) its wait for a slot, whose place is
        // re-told here and whose run's lines follow once a slot frees.
        if (task_running(request.root, request.id)) {
            return true;
        }
        std::string error;
        const std::optional<Task> task = load_task(request.root, request.id, error);
        return task.has_value() && task->status == kQueued;
    };
    std::int64_t next_seq = 1;
    std::uintmax_t offset = 0;
    // One pass over what is new: each whole line from `offset` on served
    // once, past the cursor.
    const auto pass = [&]() -> std::optional<FollowEnd> {
        const std::string bytes = read_bytes(path, offset);
        std::vector<LoggedLine> lines;
        std::int64_t last = next_seq - 1;
        offset += split_lines(bytes, next_seq, request.after, &lines, last);
        next_seq = last + 1;
        for (const LoggedLine& line : lines) {
            if (!request.emit(line)) {
                return FollowEnd::Stopped;
            }
            if (finished(line.line)) {
                return FollowEnd::Finished;
            }
        }
        return std::nullopt;
    };
    for (;;) {
        if (request.stop && request.stop()) {
            return FollowEnd::Stopped;
        }
        // Asked before the read: a run that ended after this answer left
        // every line it wrote on disk by the time the read below runs.
        const bool live = running();
        if (const std::optional<FollowEnd> ended = pass()) {
            return *ended;
        }
        if (!live) {
            return FollowEnd::NotRunning;
        }
        std::this_thread::sleep_for(request.poll);
    }
}

}  // namespace apogee::tasks
