#include "platform/child_process.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <filesystem>
#include <random>
#include <string>
#include <system_error>

#include "support/env_guard.h"

#if !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>
#endif

/// The child-process seam, against real processes.
///
/// These use `/bin/sh` and `/bin/cat` rather than a fake, deliberately: the
/// whole value of this layer is that it drives a real OS mechanism correctly,
/// and a fake would only prove the interface compiles. They stay hermetic —
/// no network, no writes outside a pipe — and every one of them finishes in
/// milliseconds.
namespace {

using apogee::platform::ChildCommand;
using apogee::platform::ReadStatus;

/// Reads until EOF or the budget runs out.
[[nodiscard]] std::string drain(apogee::platform::ChildProcess& child,
                                std::chrono::milliseconds budget) {
    const auto deadline = std::chrono::steady_clock::now() + budget;
    std::string all;
    std::string chunk;
    while (std::chrono::steady_clock::now() < deadline) {
        const ReadStatus status = child.read_stdout(chunk, std::chrono::milliseconds{50});
        if (status == ReadStatus::Data) {
            all += chunk;
            continue;
        }
        if (status == ReadStatus::Eof || status == ReadStatus::Error) {
            break;
        }
    }
    return all;
}

}  // namespace

TEST_CASE("a child echoes what it is given on stdin", "[platform][child]") {
    if (!apogee::platform::supports_child_processes()) {
        SUCCEED("no child-process support on this platform");
        return;
    }

    ChildCommand command;
    command.program = "cat";

    std::string error;
    auto child = apogee::platform::start_child(command, error);
    REQUIRE(child != nullptr);
    INFO(error);

    REQUIRE(child->write_stdin("hello\nworld\n"));
    // Closing stdin is how a stream-fed child is told to finish -- the same
    // mechanism the CLI backend uses so the child can emit its terminal event.
    child->close_stdin();

    CHECK(drain(*child, std::chrono::seconds{3}) == "hello\nworld\n");
}

TEST_CASE("stdout and stderr stay separate", "[platform][child]") {
    // The rule that keeps diagnostics out of the JSONL stream. Merged, a
    // warning printed mid-turn lands inside the event stream and breaks the
    // parser at the worst possible moment.
    if (!apogee::platform::supports_child_processes()) {
        SUCCEED("no child-process support on this platform");
        return;
    }

    ChildCommand command;
    command.program = "sh";
    command.arguments = {"-c", "echo to-stdout; echo to-stderr 1>&2"};

    std::string error;
    auto child = apogee::platform::start_child(command, error);
    REQUIRE(child != nullptr);
    child->close_stdin();

    const std::string out = drain(*child, std::chrono::seconds{3});

    std::string err;
    std::string chunk;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{3};
    while (std::chrono::steady_clock::now() < deadline) {
        const ReadStatus status = child->read_stderr(chunk, std::chrono::milliseconds{50});
        if (status == ReadStatus::Data) {
            err += chunk;
            continue;
        }
        if (status == ReadStatus::Eof || status == ReadStatus::Error) {
            break;
        }
    }

    CHECK(out.find("to-stdout") != std::string::npos);
    CHECK(out.find("to-stderr") == std::string::npos);
    CHECK(err.find("to-stderr") != std::string::npos);
}

TEST_CASE("a read on a quiet child times out rather than blocking", "[platform][child]") {
    // What lets a reader loop notice a cancellation flag. Without a timeout,
    // cancelling a turn would mean killing the child -- losing the terminal
    // event where the session id and cost live.
    if (!apogee::platform::supports_child_processes()) {
        SUCCEED("no child-process support on this platform");
        return;
    }

    ChildCommand command;
    command.program = "sh";
    command.arguments = {"-c", "sleep 5"};

    std::string error;
    auto child = apogee::platform::start_child(command, error);
    REQUIRE(child != nullptr);

    std::string out;
    const auto started = std::chrono::steady_clock::now();
    const ReadStatus status = child->read_stdout(out, std::chrono::milliseconds{100});
    const auto elapsed = std::chrono::steady_clock::now() - started;

    CHECK(status == ReadStatus::Timeout);
    CHECK(elapsed < std::chrono::seconds{2});
    child->terminate();
}

TEST_CASE("exit status is reported", "[platform][child]") {
    if (!apogee::platform::supports_child_processes()) {
        SUCCEED("no child-process support on this platform");
        return;
    }

    ChildCommand command;
    command.program = "sh";
    command.arguments = {"-c", "exit 3"};

    std::string error;
    auto child = apogee::platform::start_child(command, error);
    REQUIRE(child != nullptr);
    child->close_stdin();

    const std::optional<int> status = child->wait_for_exit(std::chrono::seconds{5});
    REQUIRE(status.has_value());
    CHECK(*status == 3);
}

TEST_CASE("writing to a dead child fails rather than throwing", "[platform][child]") {
    // A child dying mid-conversation is a state this backend is REQUIRED to
    // recover from, so it has to be an ordinary false, not an exception.
    if (!apogee::platform::supports_child_processes()) {
        SUCCEED("no child-process support on this platform");
        return;
    }

    ChildCommand command;
    command.program = "sh";
    command.arguments = {"-c", "exit 0"};

    std::string error;
    auto child = apogee::platform::start_child(command, error);
    REQUIRE(child != nullptr);
    (void)child->wait_for_exit(std::chrono::seconds{5});

    // The first write may land in the pipe buffer; a subsequent one cannot.
    bool ever_failed = false;
    for (int attempt = 0; attempt < 200 && !ever_failed; ++attempt) {
        if (!child->write_stdin(std::string(4096, 'x'))) {
            ever_failed = true;
        }
    }
    CHECK(ever_failed);
}

TEST_CASE("a missing program is refused by name", "[platform][child]") {
    // Naming what was not found beats a numeric errno the user cannot act on.
    if (!apogee::platform::supports_child_processes()) {
        // The refusal there names the platform, not the program (recorded skip).
        SUCCEED("no child-process support on this platform");
        return;
    }
    std::string error;
    ChildCommand command;
    command.program = "apogee-definitely-not-a-real-program";

    CHECK(apogee::platform::start_child(command, error) == nullptr);
    CHECK(error.find("apogee-definitely-not-a-real-program") != std::string::npos);
}

TEST_CASE("PATH resolution finds real programs and rejects invented ones", "[platform][child]") {
    using apogee::platform::find_on_path;

    CHECK_FALSE(find_on_path("sh").empty());
    CHECK(find_on_path("apogee-definitely-not-a-real-program").empty());
    CHECK(find_on_path("").empty());
    // An explicit path is honoured as given, and checked: the one just found,
    // which exists wherever this runs (`/bin/sh` is not a path on Windows).
    const std::string sh = find_on_path("sh");
    CHECK(find_on_path(sh) == sh);
    CHECK(find_on_path("/nonexistent/binary").empty());
}

TEST_CASE("a large stream survives the pipe in whatever chunks it arrives", "[platform][child]") {
    // The reason this layer exists: a pipe hands over bytes in sizes nobody
    // chose. Far more than one buffer's worth, so several reads are guaranteed.
    if (!apogee::platform::supports_child_processes()) {
        SUCCEED("no child-process support on this platform");
        return;
    }

    ChildCommand command;
    command.program = "sh";
    command.arguments = {"-c", "for i in $(seq 1 2000); do echo line-$i; done"};

    std::string error;
    auto child = apogee::platform::start_child(command, error);
    REQUIRE(child != nullptr);
    child->close_stdin();

    const std::string all = drain(*child, std::chrono::seconds{10});
    CHECK(all.find("line-1\n") != std::string::npos);
    CHECK(all.find("line-2000\n") != std::string::npos);
}

TEST_CASE("a child inherits its three pipes and nothing else the parent holds",
          "[platform][child]") {
    // 27c: a served mlx turn's driver was found holding the client's
    // connection -- spawned while serve had it open, with no CLOEXEC on it.
    // A descriptor opened without CLOEXEC stands in for that socket here,
    // moved high so no shell's own descriptors can be mistaken for it.
#if defined(_WIN32)
    SUCCEED("descriptor inheritance is a POSIX question");
#else
    if (!apogee::platform::supports_child_processes()) {
        SUCCEED("no child-process support on this platform");
        return;
    }
    std::array<int, 2> held{-1, -1};
    REQUIRE(::pipe(held.data()) == 0);
    const int high = ::fcntl(held[0], F_DUPFD, 213);
    REQUIRE(high >= 213);
    REQUIRE((::fcntl(high, F_GETFD) & FD_CLOEXEC) == 0);

    ChildCommand command;
    command.program = "sh";
    command.arguments = {"-c", "if [ -e /dev/fd/" + std::to_string(high) +
                                   " ]; then echo inherited; else echo closed; fi; "
                                   "[ -e /dev/fd/2 ] && echo stderr"};
    std::string error;
    auto child = apogee::platform::start_child(command, error);
    INFO(error);
    REQUIRE(child != nullptr);
    child->close_stdin();
    // Its own three are there; the parent's other one is not.
    CHECK(drain(*child, std::chrono::seconds{3}) == "closed\nstderr\n");
    ::close(high);
    ::close(held[0]);
    ::close(held[1]);
#endif
}

TEST_CASE("a child inherits no variable it is told to drop, and every other one as it stands",
          "[platform][child][57x]") {
    // 57x: the git tools' own `git config` reads drop GIT_CONFIG, which
    // makes `git config` read one file alone where every other git command
    // reads the repository's config.
    if (!apogee::platform::supports_child_processes()) {
        SUCCEED("no child-process support on this platform");
        return;
    }
    const apogee::testing::EnvGuard dropped{"APOGEE_CHILD_DROPPED", "here"};
    const apogee::testing::EnvGuard longer{"APOGEE_CHILD_DROPPED_NOT", "longer"};
    const apogee::testing::EnvGuard kept{"APOGEE_CHILD_KEPT", "kept"};
    const auto said = [](const ChildCommand& command) {
        std::string error;
        auto child = apogee::platform::start_child(command, error);
        INFO(error);
        REQUIRE(child != nullptr);
        child->close_stdin();
        return drain(*child, std::chrono::seconds{5});
    };

    ChildCommand command;
    command.program = "sh";
    command.arguments = {"-c",
                         "printf '%s %s %s %s' \"${APOGEE_CHILD_DROPPED-unset}\" "
                         "\"${APOGEE_CHILD_DROPPED_NOT-unset}\" \"${APOGEE_CHILD_KEPT-unset}\" "
                         "\"${APOGEE_CHILD_ADDED-unset}\""};
    // The control: every variable inherited as it stands.
    CHECK(said(command) == "here longer kept unset");

    // Dropped by its whole name alone, with nothing added...
    command.unset_environment = {"APOGEE_CHILD_DROPPED"};
    CHECK(said(command) == "unset longer kept unset");

    // ...and with a variable added beside it.
    command.extra_environment = {{"APOGEE_CHILD_ADDED", "added"}};
    CHECK(said(command) == "unset longer kept added");
}

TEST_CASE("a child starts in the folder it is given, and where this process stands without one",
          "[platform][child]") {
    // 56a: an ACP session's apogee runs in the host's project folder, and
    // everything it starts inherits that folder -- while this process's own
    // never moves.
    if (!apogee::platform::supports_child_processes()) {
        SUCCEED("no child-process support on this platform");
        return;
    }
    std::error_code code;
    const std::filesystem::path here = std::filesystem::current_path(code);
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() /
        ("apogee-child-folder-" + std::to_string(std::random_device{}()) + " with a space");
    std::filesystem::create_directories(folder);

    const auto pwd_of = [](const ChildCommand& command) {
        std::string error;
        auto child = apogee::platform::start_child(command, error);
        INFO(error);
        REQUIRE(child != nullptr);
        child->close_stdin();
        std::string out = drain(*child, std::chrono::seconds{5});
        while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) {
            out.pop_back();
        }
        return out;
    };

    ChildCommand command;
    command.program = "sh";
    command.arguments = {"-c", "pwd -P"};
    CHECK(pwd_of(command) == std::filesystem::canonical(here).string());

    command.working_directory = folder.string();
    CHECK(pwd_of(command) == std::filesystem::canonical(folder).string());
    CHECK(std::filesystem::current_path(code) == here);

    // A folder that is not there is refused by name, before anything starts.
    command.working_directory = (folder / "missing").string();
    std::string error;
    CHECK(apogee::platform::start_child(command, error) == nullptr);
    CHECK(error.find((folder / "missing").string()) != std::string::npos);
    CHECK(error.find("no such folder") != std::string::npos);

    std::filesystem::remove_all(folder, code);
}

TEST_CASE("a child's channel is a pipe pair of its own on 3 and 4, named by its variable",
          "[platform][child][channel]") {
    // 59c: the model channel between serve and a session child.
#if defined(_WIN32)
    std::string error;
    CHECK(apogee::platform::open_inherited_channel("APOGEE_TEST_CHANNEL", error) == nullptr);
    CHECK_FALSE(error.empty());
#else
    if (!apogee::platform::supports_child_processes()) {
        SUCCEED("no child-process support on this platform");
        return;
    }
    ChildCommand command;
    command.program = "sh";
    command.arguments = {"-c",
                         "echo \"$APOGEE_TEST_CHANNEL\"; read line <&3; "
                         "echo \"got:$line\" >&4; [ -e /dev/fd/5 ] || echo nothing-else"};
    command.channel_variable = "APOGEE_TEST_CHANNEL";
    std::string error;
    auto child = apogee::platform::start_child(command, error);
    INFO(error);
    REQUIRE(child != nullptr);
    REQUIRE(child->write_channel("hello\n"));
    std::string answer;
    std::string chunk;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{3};
    while (answer.find('\n') == std::string::npos && std::chrono::steady_clock::now() < deadline) {
        if (child->read_channel(chunk, std::chrono::milliseconds{50}) == ReadStatus::Data) {
            answer += chunk;
        }
    }
    CHECK(answer == "got:hello\n");
    child->close_stdin();
    CHECK(drain(*child, std::chrono::seconds{3}) == "3,4\nnothing-else\n");
    // A child started without one has none.
    ChildCommand plain;
    plain.program = "true";
    auto bare = apogee::platform::start_child(plain, error);
    REQUIRE(bare != nullptr);
    CHECK_FALSE(bare->write_channel("x"));
#endif
}

TEST_CASE("an inherited channel opens from its variable, close-on-exec, and refuses a bad one",
          "[platform][child][channel]") {
#if defined(_WIN32)
    SUCCEED("no channel on Windows yet");
#else
    std::array<int, 2> down{-1, -1};
    std::array<int, 2> up{-1, -1};
    REQUIRE(::pipe(down.data()) == 0);
    REQUIRE(::pipe(up.data()) == 0);
    {
        const apogee::testing::EnvGuard guard{
            "APOGEE_TEST_CHANNEL", std::to_string(down[0]) + "," + std::to_string(up[1])};
        std::string error;
        auto channel = apogee::platform::open_inherited_channel("APOGEE_TEST_CHANNEL", error);
        INFO(error);
        REQUIRE(channel != nullptr);
        CHECK((::fcntl(down[0], F_GETFD) & FD_CLOEXEC) != 0);
        CHECK((::fcntl(up[1], F_GETFD) & FD_CLOEXEC) != 0);
        REQUIRE(::write(down[1], "ping", 4) == 4);
        std::string got;
        CHECK(channel->read(got, std::chrono::seconds{1}) == ReadStatus::Data);
        CHECK(got == "ping");
        CHECK(channel->write("pong"));
        std::array<char, 8> buffer{};
        CHECK(::read(up[0], buffer.data(), buffer.size()) == 4);
        channel->close();
    }
    ::close(down[1]);
    ::close(up[0]);
    for (const std::string bad : {"", "7", "x,y", "900,901"}) {
        const apogee::testing::EnvGuard guard{"APOGEE_TEST_CHANNEL", bad};
        std::string error;
        CHECK(apogee::platform::open_inherited_channel("APOGEE_TEST_CHANNEL", error) == nullptr);
        CHECK_FALSE(error.empty());
    }
#endif
}
