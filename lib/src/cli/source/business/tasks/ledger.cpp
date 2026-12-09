#include "tasks/ledger.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <compare>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "contracts/config_edit.h"
#include "contracts/layout.h"
#include "contracts/suggested_command.h"
#include "platform/platform.h"

namespace apogee::tasks {

std::filesystem::path task_dir(const std::filesystem::path& root, std::string_view id) {
    return root / std::string{id};
}

std::filesystem::path ledger_path(const std::filesystem::path& root, std::string_view id) {
    return task_dir(root, id) / kLedgerFileName;
}

namespace {

/// An id's place in time: its `YYYYMMDD-HHMMSS` and then its suffix, the
/// first task of a second being 1. An id not of the minted shape sorts by its
/// text after every minted one of the same second.
struct IdOrder {
    std::string time;
    unsigned long long suffix = 0;
    std::string text;

    auto operator<=>(const IdOrder&) const = default;
};

IdOrder id_order(const std::string& id) {
    static constexpr std::size_t kTimeLength = 15;  // YYYYMMDD-HHMMSS
    const std::string_view prefix = kTaskIdPrefix;
    if (id.size() < prefix.size() + kTimeLength || id.compare(0, prefix.size(), prefix) != 0) {
        return {.time = {}, .suffix = 0, .text = id};
    }
    std::string time = id.substr(prefix.size(), kTimeLength);
    const std::string rest = id.substr(prefix.size() + kTimeLength);
    if (rest.empty()) {
        return {.time = std::move(time), .suffix = 1, .text = id};
    }
    if (rest.size() < 2 || rest[0] != '-' || rest.size() > 20 ||
        !std::ranges::all_of(rest.substr(1), [](char c) { return c >= '0' && c <= '9'; })) {
        return {.time = std::move(time), .suffix = 0, .text = id};
    }
    return {.time = std::move(time), .suffix = std::stoull(rest.substr(1)), .text = id};
}

/// Whether `dir` holds a `request` or a writer lock and nothing else: a
/// stop sent to a new run still starting, which ended before it wrote its
/// ledger -- killed during its setup, before its signal handlers were up
/// (57u) -- or (63e) the writer lock such a run left.
[[nodiscard]] bool holds_only_a_request(const std::filesystem::path& dir) {
    std::error_code code;
    bool request = false;
    for (std::filesystem::directory_iterator it{dir, code}, end; !code && it != end;
         it.increment(code)) {
        const std::string name = it->path().filename().string();
        if (name != kRequestFileName && name != kWriterLockFileName) {
            return false;
        }
        request = true;
    }
    return request && !code;
}

}  // namespace

std::string new_task_id(const std::filesystem::path& root,
                        std::chrono::system_clock::time_point now) {
    const std::string base = std::string{kTaskIdPrefix} + platform::utc_time(now, "%Y%m%d-%H%M%S");
    std::string id = base;
    std::error_code code;
    for (int suffix = 2; std::filesystem::exists(task_dir(root, id), code); ++suffix) {
        id = base + "-" + std::to_string(suffix);
    }
    return id;
}

bool valid_task_id(std::string_view id) noexcept {
    if (id.empty() || id.size() > 64) {
        return false;
    }
    return std::ranges::all_of(id, [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               c == '-' || c == '_';
    });
}

std::string now_timestamp() {
    return timestamp(std::chrono::system_clock::now());
}

std::string timestamp(std::chrono::system_clock::time_point at) {
    return platform::utc_time(at, "%Y-%m-%dT%H:%M:%SZ");
}

std::string save_task(const std::filesystem::path& root, const Task& task) {
    if (!valid_task_id(task.id)) {
        return "not a task id: '" + task.id + "'";
    }
    // A ledger names its goal, plan and checks (63g): its folders made
    // owner-only, the ledger 0600 before its first byte.
    if (const std::string made = harness::create_private_folders(task_dir(root, task.id));
        !made.empty()) {
        return "could not create " + task_dir(root, task.id).string() + ": " + made;
    }
    try {
        harness::write_file_atomically(ledger_path(root, task.id),
                                       task_to_json(task).dump(2) + "\n", /*private_mode=*/true);
    } catch (const std::exception& e) {
        return e.what();
    }
    return {};
}

std::optional<Task> load_task(const std::filesystem::path& root, std::string_view id,
                              std::string& error) {
    error.clear();
    if (!valid_task_id(id)) {
        error = "not a task id: '" + std::string{id} + "'";
        return std::nullopt;
    }
    const std::filesystem::path path = ledger_path(root, id);
    std::ifstream in{path, std::ios::binary};
    if (!in) {
        error = "no task '" + std::string{id} + "'";
        return std::nullopt;
    }
    const nlohmann::json json = nlohmann::json::parse(in, nullptr, false);
    if (json.is_discarded()) {
        error = path.string() + " is not JSON";
        return std::nullopt;
    }
    try {
        return task_from_json(json);
    } catch (const std::exception& e) {
        error = path.string() + ": " + e.what();
        return std::nullopt;
    }
}

std::vector<Task> list_tasks(const std::filesystem::path& root,
                             std::vector<std::string>* problems) {
    std::vector<Task> tasks;
    std::error_code code;
    for (std::filesystem::directory_iterator it{root, code}, end; !code && it != end;
         it.increment(code)) {
        if (!it->is_directory(code)) {
            continue;
        }
        const std::string id = it->path().filename().string();
        if (!id.starts_with(kTaskIdPrefix)) {
            continue;
        }
        // No ledger yet, and a stop sent while the run started made the
        // directory (57u): the run is still starting -- the lock's live holder
        // names it -- or it ended before it read the stop, which is then all
        // the directory holds. Neither is a task yet, nor a problem; any other
        // directory without a ledger is still named.
        if (!ledger_written(root, id) &&
            (task_running(root, id) || holds_only_a_request(it->path()))) {
            continue;
        }
        std::string error;
        std::optional<Task> task = load_task(root, id, error);
        if (task.has_value()) {
            tasks.push_back(std::move(*task));
        } else if (problems != nullptr) {
            problems->push_back(error);
        }
    }
    // Newest first: by when each was created, then -- inside one second -- by
    // the id, whose time and suffix say which came later. A ledger written
    // before the id and `created_at` shared a clock reading can carry an
    // earlier second's id (`...-115959-2`) beside a later one's (`...-120000`),
    // so the id's own time decides before its suffix does.
    std::ranges::sort(tasks, [](const Task& a, const Task& b) {
        if (a.created_at != b.created_at) {
            return a.created_at > b.created_at;
        }
        return id_order(a.id) > id_order(b.id);
    });
    return tasks;
}

std::string_view to_string(Request request) noexcept {
    switch (request) {
        case Request::Halt:
            return "halt";
        case Request::Cancel:
            return "cancel";
        case Request::None:
            break;
    }
    return "none";
}

std::string write_request(const std::filesystem::path& root, std::string_view id, Request request,
                          const std::optional<Actor>& by) {
    if (!valid_task_id(id)) {
        return "not a task id: '" + std::string{id} + "'";
    }
    std::string text = std::string{to_string(request)} + "\n";
    if (by.has_value()) {
        text +=
            nlohmann::json{{"person", by->person}, {"name", by->name}, {"device", by->device}}.dump(
                -1, ' ', false, nlohmann::json::error_handler_t::replace) +
            "\n";
    }
    try {
        harness::write_file_atomically(task_dir(root, id) / kRequestFileName, text,
                                       /*private_mode=*/true);
    } catch (const std::exception& e) {
        return e.what();
    }
    return {};
}

Request read_request(const std::filesystem::path& root, std::string_view id) {
    std::ifstream in{task_dir(root, id) / kRequestFileName};
    std::string word;
    if (!(in >> word)) {
        return Request::None;
    }
    if (word == to_string(Request::Cancel)) {
        return Request::Cancel;
    }
    if (word == to_string(Request::Halt)) {
        return Request::Halt;
    }
    return Request::None;
}

std::optional<Actor> read_stopper(const std::filesystem::path& root, std::string_view id) {
    if (!valid_task_id(id)) {
        return std::nullopt;
    }
    std::ifstream in{task_dir(root, id) / kRequestFileName};
    std::string word;
    std::string line;
    if (!std::getline(in, word) || !std::getline(in, line)) {
        return std::nullopt;
    }
    const nlohmann::json json = nlohmann::json::parse(line, nullptr, false);
    if (json.is_discarded() || !json.is_object()) {
        return std::nullopt;
    }
    return Actor{.person = json.value("person", std::string{}),
                 .name = json.value("name", std::string{}),
                 .device = json.value("device", std::string{})};
}

void clear_request(const std::filesystem::path& root, std::string_view id) {
    if (!valid_task_id(id)) {
        return;  // a directory name, never a path out of `tasks/`
    }
    std::error_code code;
    std::filesystem::remove(task_dir(root, id) / kRequestFileName, code);
}

bool ledger_written(const std::filesystem::path& root, std::string_view id) {
    std::error_code code;
    return valid_task_id(id) && std::filesystem::exists(ledger_path(root, id), code);
}

void discard_unread_request(const std::filesystem::path& root, std::string_view id) {
    if (!valid_task_id(id)) {
        return;
    }
    clear_request(root, id);
    // `remove` takes a directory only when it is empty: a ledger, or anything
    // else in it, keeps it.
    std::error_code code;
    std::filesystem::remove(task_dir(root, id), code);
}

std::optional<LockHolder> lock_holder(const std::filesystem::path& root) {
    const std::optional<platform::PidLock::Holder> holder =
        platform::PidLock::holder(harness::task_lock_dir(root) / kLockFileName);
    if (!holder.has_value()) {
        return std::nullopt;
    }
    return LockHolder{.pid = holder->pid, .task_id = holder->label, .running = holder->running};
}

std::optional<std::string> running_task(const std::filesystem::path& root) {
    const std::optional<LockHolder> holder = lock_holder(root);
    if (!holder.has_value() || !holder->running || holder->task_id.empty()) {
        return std::nullopt;
    }
    return holder->task_id;
}

namespace {

/// The words a busy owner slot refuses a terminal's start in -- today's,
/// byte for byte (63e's anti-goal).
[[nodiscard]] std::string busy_words(const std::filesystem::path& root,
                                     const platform::PidLock::Holder& holder) {
    if (holder.label.empty()) {
        return "another task holds the lock " +
               (harness::task_lock_dir(root) / kLockFileName).string() +
               " -- one task runs at a time. If none is running, remove the file";
    }
    // Another person's run holds the slot: said as the server being busy,
    // never that task's id or goal (63b).
    std::error_code mine;
    if (harness::task_lock_dir(root) != root &&
        !std::filesystem::exists(task_dir(root, holder.label), mine)) {
        return "the server is running another task -- one task runs at a time; start yours "
               "once it ends";
    }
    return "task " + holder.label + " is running (process " + std::to_string(holder.pid) +
           ") -- one task runs at a time. '" +
           harness::render(
               {.verbs = {"task", "status"}, .parts = {harness::operand(holder.label)}}) +
           "' shows it; '" + harness::printed_program() + " task halt' or '" +
           harness::printed_program() + " task cancel' stops it";
}

/// `slots/<kind>-<n>.lock`, or `task.lock` for the owner's first.
[[nodiscard]] std::filesystem::path slot_path(const std::filesystem::path& lock_dir, bool owner,
                                              int number) {
    if (owner && number == 1) {
        return lock_dir / kLockFileName;
    }
    return lock_dir / kSlotsDirName /
           ((owner ? std::string{"owner-"} : std::string{"member-"}) + std::to_string(number) +
            ".lock");
}

/// A slot file's holder, its label read: `<id>` or `<id> <person>`.
[[nodiscard]] std::optional<LockHolder> read_slot(const std::filesystem::path& path) {
    const std::optional<platform::PidLock::Holder> holder = platform::PidLock::holder(path);
    if (!holder.has_value()) {
        return std::nullopt;
    }
    LockHolder out{.pid = holder->pid,
                   .task_id = holder->label,
                   .running = holder->running,
                   .person = {},
                   .slot = path.filename().string()};
    if (const std::size_t space = out.task_id.find(' '); space != std::string::npos) {
        out.person = out.task_id.substr(space + 1);
        out.task_id.resize(space);
    }
    return out;
}

/// The number in `owner-<n>.lock` / `member-<n>.lock`, or 0.
[[nodiscard]] int slot_number(std::string_view name, std::string_view kind) {
    if (!name.starts_with(kind) || !name.ends_with(".lock")) {
        return 0;
    }
    const std::string_view digits = name.substr(kind.size(), name.size() - kind.size() - 5);
    if (digits.empty() || digits.size() > 4 ||
        !std::ranges::all_of(digits, [](char c) { return c >= '0' && c <= '9'; })) {
        return 0;
    }
    return std::stoi(std::string{digits});
}

/// One process asks for slots one at a time (63e): `per_member` is counted
/// and a slot taken as one step within `serve`.
std::mutex& slot_mutex() {
    static std::mutex mutex;
    return mutex;
}

}  // namespace

std::vector<LockHolder> slot_holders(const std::filesystem::path& root) {
    const std::filesystem::path lock_dir = harness::task_lock_dir(root);
    std::vector<LockHolder> out;
    if (std::optional<LockHolder> first = read_slot(lock_dir / kLockFileName)) {
        out.push_back(std::move(*first));
    }
    std::vector<std::pair<std::pair<int, int>, std::filesystem::path>> others;
    std::error_code code;
    for (std::filesystem::directory_iterator it{lock_dir / kSlotsDirName, code}, end;
         !code && it != end; it.increment(code)) {
        const std::string name = it->path().filename().string();
        if (const int owner = slot_number(name, "owner-"); owner > 1) {
            others.push_back({{0, owner}, it->path()});
        } else if (const int member = slot_number(name, "member-"); member > 0) {
            others.push_back({{1, member}, it->path()});
        }
    }
    std::ranges::sort(others);
    for (const auto& [order, path] : others) {
        if (std::optional<LockHolder> holder = read_slot(path)) {
            if (order.first == 0) {
                holder->person.clear();  // an owner slot is the owner's
            }
            out.push_back(std::move(*holder));
        }
    }
    return out;
}

std::vector<LockHolder> running_tasks(const std::filesystem::path& root) {
    std::vector<LockHolder> out = slot_holders(root);
    std::erase_if(
        out, [](const LockHolder& holder) { return !holder.running || holder.task_id.empty(); });
    return out;
}

std::string person_of_root(const std::filesystem::path& root) {
    if (harness::task_lock_dir(root) == root) {
        return {};
    }
    return root.parent_path().filename().string();
}

bool task_running(const std::filesystem::path& root, std::string_view id) {
    if (!valid_task_id(id)) {
        return false;
    }
    if (const std::optional<platform::PidLock::Holder> writer =
            platform::PidLock::holder(task_dir(root, id) / kWriterLockFileName);
        writer.has_value() && writer->running) {
        return true;
    }
    const std::string person = person_of_root(root);
    return std::ranges::any_of(running_tasks(root), [&](const LockHolder& holder) {
        return holder.task_id == id && holder.person == person;
    });
}

SlotLimits slot_limits(const harness::TasksConfig& config) noexcept {
    return SlotLimits{.owner_slots = config.owner_slots,
                      .member_slots = config.member_slots,
                      .per_member = config.per_member,
                      .queue_per_member = config.queue_per_member};
}

std::filesystem::path ledgers_of(const std::filesystem::path& root, std::string_view person) {
    const std::filesystem::path lock_dir = harness::task_lock_dir(root);
    if (person.empty()) {
        return lock_dir;
    }
    return lock_dir.parent_path() / harness::kPeopleDir / std::string{person} / "tasks";
}

QueueState gather_queue(const std::filesystem::path& root) {
    QueueState state;
    const std::filesystem::path lock_dir = harness::task_lock_dir(root);
    std::vector<std::pair<std::string, std::filesystem::path>> folders{{std::string{}, lock_dir}};
    if (lock_dir.filename() == "tasks") {
        std::error_code code;
        for (std::filesystem::directory_iterator
                 it{lock_dir.parent_path() / harness::kPeopleDir, code},
             end;
             !code && it != end; it.increment(code)) {
            const std::string person = it->path().filename().string();
            if (!person.starts_with("p_") || !valid_task_id(person)) {
                continue;
            }
            folders.emplace_back(person, it->path() / "tasks");
        }
    }
    for (const auto& [person, folder] : folders) {
        for (const Task& task : list_tasks(folder)) {
            if (task.status == kQueued) {
                state.waiting.push_back(
                    Waiting{.person = person, .id = task.id, .queued_at = task.queued_at});
            }
            for (const Transition& transition : task.transitions) {
                if (transition.event == kStartedEvent || transition.event == kResumedEvent) {
                    std::string& last = state.last_started[person];
                    last = std::max(last, transition.at);
                }
            }
        }
    }
    for (const LockHolder& holder : running_tasks(lock_dir)) {
        state.running.push_back(Holding{.person = holder.person, .id = holder.task_id});
    }
    return state;
}

SlotOutcome acquire_slot(const std::filesystem::path& root, std::string_view task_id,
                         std::string_view person, const SlotLimits& limits, bool served) {
    const std::lock_guard guard{slot_mutex()};
    const std::filesystem::path lock_dir = harness::task_lock_dir(root);
    const bool owner = person.empty();
    SlotOutcome out;
    if (!owner && limits.member_slots <= 0) {
        out.reason =
            "this server runs no member's tasks: tasks.member_slots is 0 -- the owner sets it";
        return out;
    }
    if (!owner) {
        const std::vector<LockHolder> running = running_tasks(root);
        const auto theirs = std::ranges::count_if(
            running, [&](const LockHolder& holder) { return holder.person == person; });
        if (theirs >= limits.per_member) {
            out.verdict = served ? SlotVerdict::Wait : SlotVerdict::Refuse;
            out.reason = "you have " + std::to_string(theirs) + " task" + (theirs == 1 ? "" : "s") +
                         " running, the most tasks.per_member allows";
            return out;
        }
    }
    const int count = owner ? limits.owner_slots : limits.member_slots;
    // `slots/` is made owner-only before a lock file is written in it, and
    // only once a slot past `task.lock` is asked for: an install with no
    // members and one owner slot never has one.
    if (!owner || count > 1) {
        if (const std::string made = harness::create_private_folders(lock_dir / kSlotsDirName);
            !made.empty()) {
            out.reason = "could not create " + (lock_dir / kSlotsDirName).string() + ": " + made;
            return out;
        }
    }
    const std::string label =
        owner ? std::string{task_id} : std::string{task_id} + " " + std::string{person};
    std::optional<platform::PidLock::Holder> first_holder;
    for (int number = 1; number <= count; ++number) {
        platform::PidLock::Refusal refusal;
        std::optional<platform::PidLock> lock = platform::PidLock::acquire(
            slot_path(lock_dir, owner, number), label, /*take_stale=*/true, refusal);
        if (lock.has_value()) {
            clear_request(root, task_id);
            out.verdict = SlotVerdict::Held;
            out.lock.emplace(std::move(*lock));
            return out;
        }
        if (!refusal.holder.has_value()) {
            out.reason = refusal.error;
            return out;
        }
        if (number == 1) {
            first_holder = refusal.holder;
        }
    }
    if (served) {
        out.verdict = SlotVerdict::Wait;
        out.reason = owner ? "every one of the owner's task slots is busy"
                           : "every member task slot is busy";
        return out;
    }
    out.reason = owner && first_holder.has_value()
                     ? busy_words(root, *first_holder)
                     : "every task slot is busy -- start yours once one frees";
    return out;
}

std::optional<WriterLock> WriterLock::acquire(const std::filesystem::path& root,
                                              std::string_view task_id, std::string& error) {
    error.clear();
    if (!valid_task_id(task_id)) {
        error = "not a task id: '" + std::string{task_id} + "'";
        return std::nullopt;
    }
    const std::filesystem::path dir = task_dir(root, task_id);
    if (const std::string made = harness::create_private_folders(dir); !made.empty()) {
        error = "could not create " + dir.string() + ": " + made;
        return std::nullopt;
    }
    platform::PidLock::Refusal refusal;
    std::optional<platform::PidLock> lock = platform::PidLock::acquire(
        dir / kWriterLockFileName, task_id, /*take_stale=*/true, refusal);
    if (lock.has_value()) {
        return WriterLock{std::move(*lock)};
    }
    if (!refusal.holder.has_value()) {
        error = refusal.error;
        return std::nullopt;
    }
    error = "task " + std::string{task_id} + " is running (process " +
            std::to_string(refusal.holder->pid) + ") -- '" +
            harness::render(
                {.verbs = {"task", "status"}, .parts = {harness::operand(std::string{task_id})}}) +
            "' shows it";
    return std::nullopt;
}

TaskLock::TaskLock(platform::PidLock lock) : lock_{std::move(lock)} {}

std::optional<TaskLock> TaskLock::acquire(const std::filesystem::path& root,
                                          std::string_view task_id, std::string& error) {
    error.clear();
    platform::PidLock::Refusal refusal;
    std::optional<platform::PidLock> lock =
        platform::PidLock::acquire(harness::task_lock_dir(root) / kLockFileName, task_id,
                                   /*take_stale=*/true, refusal);
    if (lock.has_value()) {
        // The lock is this process's now: a request standing was left for a
        // process that ended before reading it. One written from here on is
        // for this run, which reads it before any model call (57u).
        clear_request(root, task_id);
        return TaskLock{std::move(*lock)};
    }
    if (!refusal.holder.has_value()) {
        error = refusal.error;
        return std::nullopt;
    }
    error = busy_words(root, *refusal.holder);
    return std::nullopt;
}

}  // namespace apogee::tasks
