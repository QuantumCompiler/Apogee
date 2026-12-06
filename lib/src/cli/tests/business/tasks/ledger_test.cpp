#include "tasks/ledger.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "platform/platform.h"
#include "support/env_guard.h"
#include "support/temp_mode_watch.h"
#include "tasks/view.h"

/// The ledger on disk: written whole through a temp file, read back, listed
/// newest first with an unreadable one named and skipped; ids that cannot
/// leave `tasks/`; the halt and cancel requests another process leaves; and
/// the one-task lock -- a live holder refused by name, one whose process is
/// gone taken over, as a killed task's resume needs.
namespace {

namespace t = apogee::tasks;

struct Fixture {
    apogee::testing::TempDir dir{"task-ledger-" + std::to_string(std::random_device{}())};
    std::filesystem::path root = dir.path() / "tasks";
};

t::Task make(const std::string& id, const std::string& created) {
    t::Task task;
    task.id = id;
    task.goal = "goal of " + id;
    task.created_at = created;
    return task;
}

}  // namespace

TEST_CASE("a ledger is written whole and read back", "[tasks][ledger]") {
    const Fixture fixture;
    t::Task task = make("task-20261004-120000", "2026-10-04T12:00:00Z");
    task.checks.push_back({t::CheckKind::Require, "42"});
    REQUIRE(t::save_task(fixture.root, task).empty());
    CHECK(std::filesystem::is_regular_file(fixture.root / task.id / "task.json"));
    // Nothing left beside it but the ledger: the temp file was renamed.
    int entries = 0;
    for (const auto& entry : std::filesystem::directory_iterator(fixture.root / task.id)) {
        (void)entry;
        ++entries;
    }
    CHECK(entries == 1);

    std::string error;
    const std::optional<t::Task> back = t::load_task(fixture.root, task.id, error);
    REQUIRE(back.has_value());
    CHECK(error.empty());
    CHECK(back->goal == task.goal);
    CHECK(back->checks.size() == 1);
}

TEST_CASE("a missing, unreadable or misnamed ledger says so", "[tasks][ledger]") {
    const Fixture fixture;
    std::string error;
    CHECK_FALSE(t::load_task(fixture.root, "task-nope", error).has_value());
    CHECK(error == "no task 'task-nope'");
    CHECK_FALSE(t::load_task(fixture.root, "../escape", error).has_value());
    CHECK(error == "not a task id: '../escape'");
    t::Task bad = make("../escape", "");
    CHECK_FALSE(t::save_task(fixture.root, bad).empty());

    std::filesystem::create_directories(fixture.root / "task-broken");
    std::ofstream{fixture.root / "task-broken" / "task.json"} << "{not json";
    CHECK_FALSE(t::load_task(fixture.root, "task-broken", error).has_value());
    CHECK(error.find("is not JSON") != std::string::npos);
}

TEST_CASE("tasks list newest first, an unreadable one named and skipped", "[tasks][ledger]") {
    const Fixture fixture;
    REQUIRE(
        t::save_task(fixture.root, make("task-20261004-100000", "2026-10-04T10:00:00Z")).empty());
    REQUIRE(
        t::save_task(fixture.root, make("task-20261004-120000", "2026-10-04T12:00:00Z")).empty());
    REQUIRE(
        t::save_task(fixture.root, make("task-20261004-120000-2", "2026-10-04T12:00:00Z")).empty());
    std::filesystem::create_directories(fixture.root / "task-broken");
    std::ofstream{fixture.root / "task-broken" / "task.json"} << "[]";
    std::filesystem::create_directories(fixture.root / "not-a-task");

    std::vector<std::string> problems;
    const std::vector<t::Task> all = t::list_tasks(fixture.root, &problems);
    REQUIRE(all.size() == 3);
    CHECK(all[0].id == "task-20261004-120000-2");
    CHECK(all[1].id == "task-20261004-120000");
    CHECK(all[2].id == "task-20261004-100000");
    REQUIRE(problems.size() == 1);
    CHECK(problems[0].find("task-broken") != std::string::npos);
    CHECK(t::list_tasks(fixture.dir.path() / "absent").empty());
}

TEST_CASE("inside one second, the id's own time and then its suffix order the list",
          "[tasks][ledger]") {
    // A ledger whose `created_at` was read after its id was minted can carry
    // an earlier second's suffixed id beside a later second's: the later
    // second is the newer task, whatever the ids' lengths (found at 27t's
    // boundary: the task e2e's newest-task lookup returned the older one).
    const Fixture fixture;
    const std::string second = "2026-10-04T12:00:00Z";
    for (const char* id : {"task-20261004-115959-2", "task-20261004-120000",
                           "task-20261004-120000-9", "task-20261004-120000-10"}) {
        REQUIRE(t::save_task(fixture.root, make(id, second)).empty());
    }
    const std::vector<t::Task> all = t::list_tasks(fixture.root);
    REQUIRE(all.size() == 4);
    CHECK(all[0].id == "task-20261004-120000-10");
    CHECK(all[1].id == "task-20261004-120000-9");
    CHECK(all[2].id == "task-20261004-120000");
    CHECK(all[3].id == "task-20261004-115959-2");
}

TEST_CASE("a new task's id and created_at come from one reading of the clock", "[tasks][ledger]") {
    const Fixture fixture;
    const auto at = std::chrono::sys_days{std::chrono::year{2026} / 10 / 4} +
                    std::chrono::hours{11} + std::chrono::minutes{59} + std::chrono::seconds{59} +
                    std::chrono::milliseconds{999};
    CHECK(t::new_task_id(fixture.root, at) == "task-20261004-115959");
    CHECK(t::timestamp(at) == "2026-10-04T11:59:59Z");
    CHECK(t::timestamp(std::chrono::system_clock::now()).size() ==
          std::string{"YYYY-MM-DDTHH:MM:SSZ"}.size());
}

TEST_CASE("a new task's id is its start in UTC, suffixed past one that exists", "[tasks][ledger]") {
    const Fixture fixture;
    const auto when = std::chrono::system_clock::time_point{std::chrono::seconds{1791117296}};
    CHECK(t::new_task_id(fixture.root, when) == "task-20261004-123456");
    std::filesystem::create_directories(fixture.root / "task-20261004-123456");
    CHECK(t::new_task_id(fixture.root, when) == "task-20261004-123456-2");
    std::filesystem::create_directories(fixture.root / "task-20261004-123456-2");
    CHECK(t::new_task_id(fixture.root, when) == "task-20261004-123456-3");
    CHECK(t::valid_task_id("task-20261004-123456-3"));
    CHECK_FALSE(t::valid_task_id(""));
    CHECK_FALSE(t::valid_task_id("a/b"));
    CHECK_FALSE(t::valid_task_id(".."));
    CHECK_FALSE(t::valid_task_id(std::string(65, 'a')));
}

TEST_CASE("a halt or cancel is left for the running task and read back", "[tasks][ledger]") {
    const Fixture fixture;
    const std::string id = "task-20261004-120000";
    CHECK(t::read_request(fixture.root, id) == t::Request::None);
    REQUIRE(t::write_request(fixture.root, id, t::Request::Halt).empty());
    CHECK(t::read_request(fixture.root, id) == t::Request::Halt);
    REQUIRE(t::write_request(fixture.root, id, t::Request::Cancel).empty());
    CHECK(t::read_request(fixture.root, id) == t::Request::Cancel);
    t::clear_request(fixture.root, id);
    CHECK(t::read_request(fixture.root, id) == t::Request::None);
    CHECK_FALSE(t::write_request(fixture.root, "../x", t::Request::Halt).empty());
}

TEST_CASE("a request standing when the lock is taken is cleared; one written after it stays",
          "[tasks][ledger][lock][57u]") {
    // 27h's rule, its point moved to the lock changing hands: a request left
    // for a process that ended is stale once a new one holds the lock, and
    // one written after that is addressed to the holder.
    const Fixture fixture;
    const std::string id = "task-20261004-120000";
    REQUIRE(t::write_request(fixture.root, id, t::Request::Cancel).empty());
    std::string error;
    std::optional<t::TaskLock> lock = t::TaskLock::acquire(fixture.root, id, error);
    REQUIRE(lock.has_value());
    CHECK(t::read_request(fixture.root, id) == t::Request::None);

    REQUIRE(t::write_request(fixture.root, id, t::Request::Halt).empty());
    CHECK(t::read_request(fixture.root, id) == t::Request::Halt);
    // A second acquire, refused by the live holder, clears nothing.
    CHECK_FALSE(t::TaskLock::acquire(fixture.root, id, error).has_value());
    CHECK(t::read_request(fixture.root, id) == t::Request::Halt);
    lock->release();

    // Another task's lock never touches this task's request.
    const std::optional<t::TaskLock> other =
        t::TaskLock::acquire(fixture.root, "task-20261004-130000", error);
    REQUIRE(other.has_value());
    CHECK(t::read_request(fixture.root, id) == t::Request::Halt);
}

TEST_CASE("a run still starting is no task yet, and what its refusal leaves is removed",
          "[tasks][ledger][lock][57u]") {
    const Fixture fixture;
    const std::string id = "task-20261004-120000";
    std::string error;
    std::optional<t::TaskLock> lock = t::TaskLock::acquire(fixture.root, id, error);
    REQUIRE(lock.has_value());
    CHECK_FALSE(t::ledger_written(fixture.root, id));
    // A stop sent while the run starts makes its directory before its ledger.
    REQUIRE(t::write_request(fixture.root, id, t::Request::Cancel).empty());
    std::vector<std::string> problems;
    CHECK(t::list_tasks(fixture.root, &problems).empty());
    CHECK(problems.empty());  // not a task yet, and not a problem either

    // Refused before it ran: the request and the then-empty directory go.
    t::discard_unread_request(fixture.root, id);
    CHECK(t::read_request(fixture.root, id) == t::Request::None);
    CHECK_FALSE(std::filesystem::exists(t::task_dir(fixture.root, id)));
    lock->release();

    // The run ended before it read the stop -- killed during its setup -- so
    // the stop is all its directory holds: no task, and no problem either.
    REQUIRE(t::write_request(fixture.root, id, t::Request::Cancel).empty());
    problems.clear();
    CHECK(t::list_tasks(fixture.root, &problems).empty());
    CHECK(problems.empty());
    // A directory with no ledger and anything else in it is named, as
    // before -- and so is an empty one.
    std::ofstream{t::task_dir(fixture.root, id) / "stray"} << "x\n";
    const std::string empty = "task-20261004-110000";
    std::filesystem::create_directories(t::task_dir(fixture.root, empty));
    problems.clear();
    CHECK(t::list_tasks(fixture.root, &problems).empty());
    CHECK(problems.size() == 2);
    CHECK(std::ranges::count(problems, "no task '" + id + "'") == 1);
    CHECK(std::ranges::count(problems, "no task '" + empty + "'") == 1);
    std::filesystem::remove(t::task_dir(fixture.root, id) / "stray");
    std::filesystem::remove(t::task_dir(fixture.root, empty));

    // A ledger keeps its directory: only the request goes.
    REQUIRE(t::save_task(fixture.root, make(id, "2026-10-04T12:00:00Z")).empty());
    CHECK(t::ledger_written(fixture.root, id));
    t::discard_unread_request(fixture.root, id);
    CHECK(t::read_request(fixture.root, id) == t::Request::None);
    CHECK(t::ledger_written(fixture.root, id));
    // Never a path out of `tasks/`.
    t::discard_unread_request(fixture.root, "..");
    CHECK(std::filesystem::exists(fixture.root));
    CHECK_FALSE(t::ledger_written(fixture.root, "../x"));
}

TEST_CASE("a run killed in its setup leaves its unread stop: no task, no problem, its id kept",
          "[tasks][ledger][lock][57u]") {
    // A new run held the lock, a stop sent while it started made its
    // directory, and the run was killed there -- before its signal handlers
    // were up, so nothing of its own cleaned up.
    const Fixture fixture;
    const auto when = std::chrono::system_clock::time_point{std::chrono::seconds{1791117296}};
    const std::string killed = t::new_task_id(fixture.root, when);
    REQUIRE(t::write_request(fixture.root, killed, t::Request::Cancel).empty());
    std::ofstream{fixture.root / "task.lock"} << "999999999\n" << killed << "\n";
    std::vector<std::string> problems;
    CHECK(t::list_tasks(fixture.root, &problems).empty());
    CHECK(problems.empty());

    // The next run takes the dead holder's lock over and leaves another
    // task's directory be: still no problem, and the id never minted again
    // -- the next run of that second is `-2`, the one after `-3`, listed in
    // the order they began.
    const std::string second = t::new_task_id(fixture.root, when);
    CHECK(second == killed + "-2");
    std::string error;
    std::optional<t::TaskLock> lock = t::TaskLock::acquire(fixture.root, second, error);
    REQUIRE(lock.has_value());
    CHECK(t::read_request(fixture.root, killed) == t::Request::Cancel);
    REQUIRE(t::save_task(fixture.root, make(second, "2026-10-04T12:34:56Z")).empty());
    lock->release();
    const std::string third = t::new_task_id(fixture.root, when);
    CHECK(third == killed + "-3");
    REQUIRE(t::save_task(fixture.root, make(third, "2026-10-04T12:34:56Z")).empty());
    problems.clear();
    const std::vector<t::Task> listed = t::list_tasks(fixture.root, &problems);
    CHECK(problems.empty());
    REQUIRE(listed.size() == 2);
    CHECK(listed.at(0).id == third);
    CHECK(listed.at(1).id == second);
}

TEST_CASE("one task runs at a time: the lock refuses a second, naming the first",
          "[tasks][ledger][lock]") {
    const Fixture fixture;
    std::string error;
    {
        std::optional<t::TaskLock> first =
            t::TaskLock::acquire(fixture.root, "task-20261004-120000", error);
        REQUIRE(first.has_value());
        CHECK(t::running_task(fixture.root) == "task-20261004-120000");
        const std::optional<t::LockHolder> holder = t::lock_holder(fixture.root);
        REQUIRE(holder.has_value());
        CHECK(holder->pid == apogee::platform::current_process_id());

        const std::optional<t::TaskLock> second =
            t::TaskLock::acquire(fixture.root, "task-20261004-130000", error);
        CHECK_FALSE(second.has_value());
        CHECK(error.find("task task-20261004-120000 is running (process ") == 0);
        CHECK(error.find("one task runs at a time") != std::string::npos);
        CHECK(error.find("'apogee task cancel'") != std::string::npos);
    }
    CHECK_FALSE(t::running_task(fixture.root).has_value());
    CHECK_FALSE(t::lock_holder(fixture.root).has_value());
}

TEST_CASE("a lock a killed task left is taken over; one naming nothing is refused",
          "[tasks][ledger][lock]") {
    const Fixture fixture;
    std::filesystem::create_directories(fixture.root);
    std::ofstream{fixture.root / "task.lock"} << "999999999\ntask-dead\n";
    CHECK_FALSE(t::running_task(fixture.root).has_value());
    REQUIRE(t::lock_holder(fixture.root).has_value());
    CHECK_FALSE(t::lock_holder(fixture.root)->running);

    std::string error;
    std::optional<t::TaskLock> taken = t::TaskLock::acquire(fixture.root, "task-dead", error);
    REQUIRE(taken.has_value());
    CHECK(t::running_task(fixture.root) == "task-dead");
    taken->release();

    std::ofstream{fixture.root / "task.lock"} << "garbage\n";
    CHECK_FALSE(t::TaskLock::acquire(fixture.root, "task-new", error).has_value());
    CHECK(error.find("another task holds the lock") == 0);
}

TEST_CASE("a ledger, its request and its folders are its owner's alone", "[tasks][ledger][63g]") {
    // 63g: a ledger names the goal, the plan and the checks -- written 0600,
    // in folders made 0700, whatever the umask.
#if defined(_WIN32)
    SKIP("no file modes on Windows");
#else
    const apogee::testing::UmaskGuard umask;
    const Fixture fixture;
    const t::Task task = make("task-20261206-120000", "2026-12-06T12:00:00Z");
    REQUIRE(t::save_task(fixture.root, task).empty());
    REQUIRE(t::write_request(fixture.root, task.id, t::Request::Halt).empty());
    const auto mode = [](const std::filesystem::path& path) {
        return std::filesystem::status(path).permissions() & std::filesystem::perms::all;
    };
    CHECK(mode(fixture.root) == std::filesystem::perms::owner_all);
    CHECK(mode(fixture.root / task.id) == std::filesystem::perms::owner_all);
    for (const auto& entry : std::filesystem::directory_iterator(fixture.root / task.id)) {
        INFO(entry.path().string());
        CHECK(mode(entry.path()) ==
              (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));
    }
#endif
}

TEST_CASE("a stop names who sent it, and the ledger keeps who stopped and who answered",
          "[tasks][ledger][63d]") {
    const Fixture fixture;
    const std::string id = "task-20261206-120000";
    // A request with no sender reads as before: one word, no one named.
    REQUIRE(t::write_request(fixture.root, id, t::Request::Halt).empty());
    CHECK(t::read_request(fixture.root, id) == t::Request::Halt);
    CHECK_FALSE(t::read_stopper(fixture.root, id).has_value());
    const t::Actor alice{.person = "p_a11ce", .name = "Alice", .device = "Alice's iPhone"};
    REQUIRE(t::write_request(fixture.root, id, t::Request::Cancel, alice).empty());
    CHECK(t::read_request(fixture.root, id) == t::Request::Cancel);
    const std::optional<t::Actor> stopper = t::read_stopper(fixture.root, id);
    REQUIRE(stopper.has_value());
    CHECK(stopper->person == "p_a11ce");
    CHECK(stopper->name == "Alice");
    CHECK(stopper->device == "Alice's iPhone");
    CHECK(t::said(*stopper) == "Alice on Alice's iPhone");

    t::Task task = make(id, "2026-12-06T12:00:00Z");
    task.stopped_by = alice;
    t::Round round;
    round.kind = "execute";
    round.index = 1;
    round.allowed.push_back(t::Permit{.tool = "write_file",
                                      .target = "a",
                                      .by = std::string{t::kByPerson},
                                      .answered_by = alice});
    round.denied.push_back(t::Denial{.tool = "write_file", .target = "b", .by = "config"});
    round.answered.push_back(t::Answered{
        .question = "q", .answer = "Green", .by = std::string{t::kByPerson}, .answered_by = alice});
    task.rounds.push_back(round);
    REQUIRE(t::save_task(fixture.root, task).empty());
    std::string error;
    const std::optional<t::Task> back = t::load_task(fixture.root, id, error);
    REQUIRE(back.has_value());
    REQUIRE(back->stopped_by.has_value());
    CHECK(back->stopped_by->name == "Alice");
    REQUIRE(back->rounds.size() == 1);
    REQUIRE(back->rounds[0].allowed[0].answered_by.has_value());
    CHECK(back->rounds[0].allowed[0].answered_by->device == "Alice's iPhone");
    CHECK_FALSE(back->rounds[0].denied[0].answered_by.has_value());
    REQUIRE(back->rounds[0].answered[0].answered_by.has_value());
    CHECK(back->rounds[0].answered[0].answered_by->person == "p_a11ce");

    // A ledger without them writes no key, and reads as the owner's.
    t::Task plain = make("task-20261206-120001", "2026-12-06T12:00:01Z");
    REQUIRE(t::save_task(fixture.root, plain).empty());
    std::ifstream in{fixture.root / plain.id / "task.json"};
    const std::string text{std::istreambuf_iterator<char>{in}, {}};
    CHECK(text.find("stopped_by") == std::string::npos);
    CHECK(text.find("answered_by") == std::string::npos);
}

namespace {

constexpr std::string_view kAlice = "p_a11ce00000000001";
constexpr std::string_view kBob = "p_b0b0000000000001";

/// A home with the owner's `tasks/` and two members' folders, as 63b lays
/// them out.
struct PeopleFixture {
    apogee::testing::TempDir dir{"task-slots-" + std::to_string(std::random_device{}())};
    std::filesystem::path owner = dir.path() / "tasks";
    std::filesystem::path alice = dir.path() / "people" / std::string{kAlice} / "tasks";
    std::filesystem::path bob = dir.path() / "people" / std::string{kBob} / "tasks";
};

}  // namespace

TEST_CASE("with no members the owner's one slot is task.lock, refused in today's words",
          "[63e][tasks][ledger][lock]") {
    const PeopleFixture fixture;
    const t::SlotLimits limits;
    t::SlotOutcome first = t::acquire_slot(fixture.owner, "task-20261206-120000", "", limits,
                                           /*served=*/false);
    REQUIRE(first.verdict == t::SlotVerdict::Held);
    REQUIRE(first.lock.has_value());
    CHECK(first.lock->slot() == "task.lock");
    // Nothing beside it: one owner slot never makes `slots/`.
    CHECK_FALSE(std::filesystem::exists(fixture.owner / "slots"));
    // An older binary reads the same file the same way.
    REQUIRE(t::lock_holder(fixture.owner).has_value());
    CHECK(t::lock_holder(fixture.owner)->task_id == "task-20261206-120000");

    // A second start at a terminal: refused exactly as TaskLock refuses it.
    const t::SlotOutcome second =
        t::acquire_slot(fixture.owner, "task-20261206-130000", "", limits, /*served=*/false);
    CHECK(second.verdict == t::SlotVerdict::Refuse);
    std::string today;
    CHECK_FALSE(t::TaskLock::acquire(fixture.owner, "task-20261206-130000", today).has_value());
    CHECK(second.reason == today);
    CHECK(second.reason == "task task-20261206-120000 is running (process " +
                               std::to_string(apogee::platform::current_process_id()) +
                               ") -- one task runs at a time. 'apogee task status "
                               "task-20261206-120000' shows it; 'apogee task halt' or 'apogee "
                               "task cancel' stops it");
    // Served, the owner's start waits instead.
    const t::SlotOutcome served =
        t::acquire_slot(fixture.owner, "task-20261206-130000", "", limits, /*served=*/true);
    CHECK(served.verdict == t::SlotVerdict::Wait);

    first.lock->release();
    CHECK_FALSE(t::lock_holder(fixture.owner).has_value());
}

TEST_CASE("members' slots are their own pool: per_member, member_slots, and 0 refusing",
          "[63e][tasks][ledger][lock]") {
    const PeopleFixture fixture;
    t::SlotLimits limits;
    limits.member_slots = 2;
    t::SlotOutcome alice = t::acquire_slot(fixture.alice, "task-a1", kAlice, limits, true);
    REQUIRE(alice.verdict == t::SlotVerdict::Held);
    CHECK(alice.lock->slot() == "member-1.lock");
    // The member slot is install-wide, beside task.lock, and private.
    CHECK(std::filesystem::exists(fixture.owner / "slots" / "member-1.lock"));
    // Alice at her cap waits; Bob takes the second slot.
    CHECK(t::acquire_slot(fixture.alice, "task-a2", kAlice, limits, true).verdict ==
          t::SlotVerdict::Wait);
    t::SlotOutcome bob = t::acquire_slot(fixture.bob, "task-b1", kBob, limits, true);
    REQUIRE(bob.verdict == t::SlotVerdict::Held);
    CHECK(bob.lock->slot() == "member-2.lock");
    // The pool is full: Bob's second waits too.
    limits.per_member = 2;
    CHECK(t::acquire_slot(fixture.bob, "task-b2", kBob, limits, true).verdict ==
          t::SlotVerdict::Wait);
    // The owner's slot is untouched by any of it.
    t::SlotOutcome owner = t::acquire_slot(fixture.owner, "task-o1", "", limits, false);
    CHECK(owner.verdict == t::SlotVerdict::Held);

    // Three holders, each with its person.
    const std::vector<t::LockHolder> running = t::running_tasks(fixture.bob);
    REQUIRE(running.size() == 3);
    CHECK(running[0].task_id == "task-o1");
    CHECK(running[0].person.empty());
    CHECK(running[1].task_id == "task-a1");
    CHECK(running[1].person == kAlice);
    CHECK(running[2].task_id == "task-b1");
    CHECK(running[2].person == kBob);

    limits.member_slots = 0;
    const t::SlotOutcome none = t::acquire_slot(fixture.bob, "task-b3", kBob, limits, true);
    CHECK(none.verdict == t::SlotVerdict::Refuse);
    CHECK(none.reason.find("tasks.member_slots is 0") != std::string::npos);
}

TEST_CASE("a stale slot is taken over, and the owner's second slot is the owner's alone",
          "[63e][tasks][ledger][lock]") {
    const PeopleFixture fixture;
    std::filesystem::create_directories(fixture.owner / "slots");
    std::ofstream{fixture.owner / "slots" / "member-1.lock"} << "999999999\ntask-dead " << kAlice
                                                             << "\n";
    CHECK(t::running_tasks(fixture.owner).empty());
    const t::SlotLimits limits;
    t::SlotOutcome taken = t::acquire_slot(fixture.bob, "task-b1", kBob, limits, true);
    REQUIRE(taken.verdict == t::SlotVerdict::Held);
    CHECK(taken.lock->slot() == "member-1.lock");

    t::SlotLimits two;
    two.owner_slots = 2;
    t::SlotOutcome first = t::acquire_slot(fixture.owner, "task-o1", "", two, false);
    t::SlotOutcome second = t::acquire_slot(fixture.owner, "task-o2", "", two, false);
    REQUIRE(first.verdict == t::SlotVerdict::Held);
    REQUIRE(second.verdict == t::SlotVerdict::Held);
    CHECK(second.lock->slot() == "owner-2.lock");
    const std::vector<t::LockHolder> running = t::running_tasks(fixture.owner);
    REQUIRE(running.size() == 3);
    CHECK(running[1].slot == "owner-2.lock");
    CHECK(running[1].person.empty());
}

TEST_CASE("the spike's probe: two running ledgers, neither interrupted, each resume refused",
          "[63e][tasks][ledger][lock]") {
    const PeopleFixture fixture;
    t::SlotLimits limits;
    limits.owner_slots = 2;
    // Two of the owner's tasks running, each in its own slot, each holding
    // its writer lock.
    t::Task a = make("task-20261114-200426", "2026-11-14T20:04:26Z");
    t::Task b = make("task-20261114-200500", "2026-11-14T20:05:00Z");
    a.status = std::string{t::kRunning};
    b.status = std::string{t::kRunning};
    REQUIRE(t::save_task(fixture.owner, a).empty());
    REQUIRE(t::save_task(fixture.owner, b).empty());
    t::SlotOutcome slot_a = t::acquire_slot(fixture.owner, a.id, "", limits, false);
    t::SlotOutcome slot_b = t::acquire_slot(fixture.owner, b.id, "", limits, false);
    REQUIRE(slot_a.verdict == t::SlotVerdict::Held);
    REQUIRE(slot_b.verdict == t::SlotVerdict::Held);
    std::string error;
    std::optional<t::WriterLock> writer_a = t::WriterLock::acquire(fixture.owner, a.id, error);
    std::optional<t::WriterLock> writer_b = t::WriterLock::acquire(fixture.owner, b.id, error);
    REQUIRE(writer_a.has_value());
    REQUIRE(writer_b.has_value());

    const std::vector<t::LockHolder> running = t::running_tasks(fixture.owner);
    const t::TaskListView list = t::make_task_list(t::list_tasks(fixture.owner), false, running);
    REQUIRE(list.shown.size() == 2);
    for (const t::TaskSummary& summary : list.shown) {
        CHECK_FALSE(summary.interrupted);
    }
    CHECK(t::task_running(fixture.owner, a.id));
    CHECK(t::task_running(fixture.owner, b.id));

    // A resume of either is refused by its writer lock, even with a slot free.
    limits.owner_slots = 3;
    CHECK(t::acquire_slot(fixture.owner, a.id, "", limits, false).verdict == t::SlotVerdict::Held);
    CHECK_FALSE(t::WriterLock::acquire(fixture.owner, a.id, error).has_value());
    CHECK(error.find("task task-20261114-200426 is running (process ") == 0);
    // The writer lock never makes a task appear: a folder holding only it is
    // passed over.
    writer_b->release();
    {
        std::optional<t::WriterLock> fresh =
            t::WriterLock::acquire(fixture.owner, "task-20261114-210000", error);
        REQUIRE(fresh.has_value());
        std::vector<std::string> problems;
        CHECK(t::list_tasks(fixture.owner, &problems).size() == 2);
        CHECK(problems.empty());
    }
}

TEST_CASE("the queue is gathered from every person's ledgers", "[63e][tasks][ledger]") {
    const PeopleFixture fixture;
    t::Task queued = make("task-20261206-120001", "2026-12-06T12:00:01Z");
    queued.status = std::string{t::kQueued};
    queued.queued_at = "2026-12-06T12:00:01Z";
    queued.policy.started_by = std::string{kBob};
    REQUIRE(t::save_task(fixture.bob, queued).empty());
    t::Task done = make("task-20261206-110000", "2026-12-06T11:00:00Z");
    done.status = std::string{t::kDone};
    t::record_transition(done, t::kStartedEvent, "2026-12-06T11:00:01Z");
    done.policy.started_by = std::string{kAlice};
    REQUIRE(t::save_task(fixture.alice, done).empty());
    const t::SlotOutcome held =
        t::acquire_slot(fixture.alice, "task-20261206-120000", kAlice, t::SlotLimits{}, true);
    REQUIRE(held.verdict == t::SlotVerdict::Held);

    const t::QueueState state = t::gather_queue(fixture.owner);
    REQUIRE(state.waiting.size() == 1);
    CHECK(state.waiting[0].person == kBob);
    CHECK(state.waiting[0].queued_at == "2026-12-06T12:00:01Z");
    REQUIRE(state.running.size() == 1);
    CHECK(state.running[0].person == kAlice);
    CHECK(state.last_started.at(std::string{kAlice}) == "2026-12-06T11:00:01Z");
    CHECK(t::ledgers_of(fixture.alice, kBob) == fixture.bob);
    CHECK(t::person_of_root(fixture.bob) == kBob);
    CHECK(t::person_of_root(fixture.owner).empty());
}
