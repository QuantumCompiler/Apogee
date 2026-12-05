#include "tasks/event_log.h"

#include <nlohmann/json.hpp>

#include <fstream>
#include <ios>
#include <iterator>
#include <system_error>
#include <thread>
#include <utility>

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

EventLogWriter::EventLogWriter(std::filesystem::path path, std::int64_t last_seq)
    : path_{std::move(path)}, last_seq_{last_seq} {}

std::optional<EventLogWriter> EventLogWriter::open(const std::filesystem::path& root,
                                                   std::string_view id, std::string& error) {
    const std::filesystem::path path = event_log_path(root, id);
    std::error_code code;
    std::filesystem::create_directories(path.parent_path(), code);
    if (code) {
        error = "could not create " + path.parent_path().string() + ": " + code.message();
        return std::nullopt;
    }
    std::int64_t last = 0;
    if (std::filesystem::exists(path, code)) {
        const std::string bytes = read_bytes(path);
        const std::size_t whole = split_lines(bytes, 1, 0, nullptr, last);
        if (whole != bytes.size()) {
            // A torn last line, from a run killed mid-write: cut off, so the
            // next line starts on a line of its own.
            std::filesystem::resize_file(path, whole, code);
            if (code) {
                error = "could not repair " + path.string() + ": " + code.message();
                return std::nullopt;
            }
        }
    } else {
        const std::ofstream create{path, std::ios::binary | std::ios::app};
        if (!create) {
            error = "could not create " + path.string();
            return std::nullopt;
        }
    }
    return EventLogWriter{path, last};
}

std::int64_t EventLogWriter::append(std::string_view line) {
    std::string whole{line};
    whole += '\n';
    std::ofstream out{path_, std::ios::binary | std::ios::app};
    out.write(whole.data(), static_cast<std::streamsize>(whole.size()));
    out.flush();
    if (!out) {
        if (failure_.empty()) {
            failure_ = "could not append to " + path_.string();
        }
        return 0;
    }
    return ++last_seq_;
}

LogRead read_after(const std::filesystem::path& root, std::string_view id, std::int64_t after) {
    LogRead read;
    const std::filesystem::path path = event_log_path(root, id);
    std::error_code code;
    if (!std::filesystem::exists(path, code)) {
        return read;
    }
    read.exists = true;
    (void)split_lines(read_bytes(path), 1, after, &read.lines, read.last_seq);
    return read;
}

bool is_task_finished(std::string_view line) {
    if (line.find("task_finished") == std::string_view::npos) {
        return false;  // cheap: most lines are not
    }
    const nlohmann::json parsed = nlohmann::json::parse(line, nullptr, false);
    return parsed.is_object() && parsed.value("type", std::string{}) == "task_finished";
}

FollowEnd follow_log(const FollowRequest& request) {
    const std::filesystem::path path = event_log_path(request.root, request.id);
    const auto running = [&request]() {
        if (request.running) {
            return request.running();
        }
        return running_task(request.root) == request.id;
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
            if (is_task_finished(line.line)) {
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
