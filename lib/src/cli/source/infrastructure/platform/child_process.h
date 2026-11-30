#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

/// Spawning and talking to a long-lived child process.
///
/// The mechanism the platform header has been reserving for "the vendor-CLI
/// backends' persistent children". It lives here, behind a first-party
/// interface, because the three platforms do genuinely different things and the
/// alternative is `#ifdef` blocks in feature code.
///
/// Two shape decisions come straight from this item's design notes, and both
/// are about a failure that is invisible until it is not:
///
/// **Raw file descriptors, never a `FILE*`.** A pipe wrapped in a fully
/// buffered stdio stream holds up to 4 KiB before handing anything over —
/// reintroducing exactly the chunking that token-level streaming exists to
/// remove. `read_stdout` reads the fd.
///
/// **stdout and stderr stay separate.** Merging them puts the child's
/// diagnostics inside the JSONL stream, which breaks the parser at the worst
/// possible moment. stderr is drained separately and kept as a bounded tail so
/// a spawn failure can be reported with what the child actually said.
namespace apogee::platform {

/// What to run.
struct ChildCommand {
    /// Executable, resolved from PATH when it contains no separator.
    std::string program;
    std::vector<std::string> arguments;

    /// The child inherits the parent environment wholesale. That is a Core
    /// constraint of the vendor-CLI family, not a convenience: a harness that
    /// injects credentials of its own can silently redirect a user's
    /// subscription plan to per-token billing.
    std::vector<std::pair<std::string, std::string>> extra_environment;

    /// Variables the child does not inherit (57x), each matched by its whole
    /// name and dropped before `extra_environment` is added. The caller's
    /// explicit choice, like an added one: the git tools drop `GIT_CONFIG`
    /// from their own `git config` reads -- `git config` is the one git
    /// command that honours it -- so those reads list what every other git
    /// command reads; and they drop the person's `GIT_NO_LAZY_FETCH` before
    /// adding their own, since a child reading a variable takes the first of
    /// two entries for one name, and an added one comes after the inherited.
    std::vector<std::string> unset_environment{};

    /// The folder the child starts in (56a), applied in the spawn; empty
    /// starts it where this process stands, as every child started before.
    /// Everything the child starts in turn inherits it. A folder that does not
    /// exist fails the start, naming it.
    std::string working_directory{};

    /// When set, a pipe pair of the child's own beside its three (59c, the
    /// model channel): the child reads descriptor 3 and writes descriptor 4,
    /// named to it by this variable as `3,4`; the parent reaches them through
    /// `write_channel` and `read_channel`. Inherited by the child alone --
    /// closed on exec for anything it starts (`open_inherited_channel`).
    std::string channel_variable{};
};

/// Why a read stopped.
enum class ReadStatus : std::uint8_t {
    /// Bytes were produced.
    Data,
    /// The poll timed out with nothing available. Not an error — it is what
    /// lets a reader loop notice a cancellation flag.
    Timeout,
    /// The child closed this stream.
    Eof,
    /// The read failed.
    Error,
};

/// A running child.
class ChildProcess {
public:
    ChildProcess() = default;
    virtual ~ChildProcess() = default;
    ChildProcess(const ChildProcess&) = delete;
    ChildProcess& operator=(const ChildProcess&) = delete;
    ChildProcess(ChildProcess&&) = delete;
    ChildProcess& operator=(ChildProcess&&) = delete;

    /// Writes to the child's stdin and flushes. Returns false once the pipe is
    /// closed or broken.
    ///
    /// Callers must serialise their writes; this does not lock. One writer is
    /// the design, and a mutex here would hide a second one rather than
    /// prevent it.
    [[nodiscard]] virtual bool write_stdin(std::string_view bytes) = 0;

    /// Closes stdin, which is how a turn-stream child is told to finish.
    ///
    /// Preferred over killing: a clean close lets the child emit its terminal
    /// event, which is where the session id and cost accounting live.
    virtual void close_stdin() = 0;

    /// Reads whatever is available from stdout, waiting up to `timeout`.
    [[nodiscard]] virtual ReadStatus read_stdout(std::string& out,
                                                 std::chrono::milliseconds timeout) = 0;

    /// Reads whatever is available from stderr, waiting up to `timeout`.
    [[nodiscard]] virtual ReadStatus read_stderr(std::string& out,
                                                 std::chrono::milliseconds timeout) = 0;

    /// Whether the child has exited, without blocking.
    [[nodiscard]] virtual bool exited() = 0;

    /// Waits up to `timeout` for exit and returns the status, or nullopt on
    /// timeout.
    ///
    /// The budget matters: the CLI drains queued output before exiting rather
    /// than truncating, scaling its wait with the backlog up to roughly 30
    /// seconds. A 5-second kill cuts off tail output under load.
    [[nodiscard]] virtual std::optional<int> wait_for_exit(std::chrono::milliseconds timeout) = 0;

    /// Terminates the child. Last resort — see close_stdin.
    virtual void terminate() = 0;

    /// Writes to the child's channel (`ChildCommand::channel_variable`).
    /// False when it has none, or it is closed. Callers serialise their
    /// writes, as with stdin.
    [[nodiscard]] virtual bool write_channel(std::string_view bytes) {
        (void)bytes;
        return false;
    }

    /// Reads whatever the child wrote on its channel, waiting up to
    /// `timeout`; `Eof` when it has none.
    [[nodiscard]] virtual ReadStatus read_channel(std::string& out,
                                                  std::chrono::milliseconds timeout) {
        (void)timeout;
        out.clear();
        return ReadStatus::Eof;
    }

    /// Interrupts the child as Ctrl-C at its terminal would (SIGINT): a child
    /// that handles it ends on its own terms -- Apogee's own commands record a
    /// run as cancelled (37f). A child that cannot be interrupted is
    /// terminated.
    virtual void interrupt() {
        terminate();
    }
};

/// Starts `command`, or returns nullptr with `error` filled.
///
/// Returns nullptr on Windows: this mechanism has no implementation there yet.
/// A recorded per-item skip, surfaced as a clear message rather than a silent
/// gap — the same discipline the PTY tests and the `lsof` check follow.
[[nodiscard]] std::unique_ptr<ChildProcess> start_child(const ChildCommand& command,
                                                        std::string& error);

/// The channel a parent started this process with (59c): the pipe pair the
/// variable `variable` names (`<read>,<write>`), each end marked
/// close-on-exec at once so nothing this process starts inherits it.
class InheritedChannel {
public:
    InheritedChannel() = default;
    virtual ~InheritedChannel() = default;
    InheritedChannel(const InheritedChannel&) = delete;
    InheritedChannel& operator=(const InheritedChannel&) = delete;
    InheritedChannel(InheritedChannel&&) = delete;
    InheritedChannel& operator=(InheritedChannel&&) = delete;

    /// Writes all of `bytes`; false once the parent is gone. Callers
    /// serialise their writes.
    [[nodiscard]] virtual bool write(std::string_view bytes) = 0;
    /// Reads what the parent wrote, waiting up to `timeout`.
    [[nodiscard]] virtual ReadStatus read(std::string& out, std::chrono::milliseconds timeout) = 0;
    /// Closes both ends: the parent reads end of stream.
    virtual void close() = 0;
};

/// Opens the channel `variable` names, or returns nullptr with `error` saying
/// why: no such variable, a malformed one, or descriptors this process does
/// not hold. Always nullptr on Windows, which starts no child yet.
[[nodiscard]] std::unique_ptr<InheritedChannel> open_inherited_channel(std::string_view variable,
                                                                       std::string& error);

/// Whether this build can spawn a child process at all.
[[nodiscard]] bool supports_child_processes() noexcept;

/// Runs `command` in the FOREGROUND -- the terminal's stdin, stdout and
/// stderr inherited -- and waits for it. Returns its exit status, or nullopt
/// with `error` filled when it could not start (or on Windows).
///
/// The one deliberate exception to "a child's stderr is captured, never
/// inherited": the child is the user's own program -- their `$EDITOR`,
/// opened by `apogee agents edit` at their request -- and Apogee is not
/// running a turn while it has the screen, so there is nothing of Apogee's
/// on the terminal to protect. Nothing on an inference path may call this.
[[nodiscard]] std::optional<int> run_foreground(const ChildCommand& command, std::string& error);

/// Absolute path of `program` if it is executable on PATH, else empty.
///
/// Used to fail early with a message naming what was not found, rather than
/// letting a spawn fail with a numeric errno the user cannot act on.
[[nodiscard]] std::string find_on_path(std::string_view program);

/// Bounds on one captured run (`run_captured`).
struct CapturedLimits {
    std::chrono::milliseconds timeout{std::chrono::minutes{10}};
    /// The most stdout a run may produce; past it the child is stopped and the
    /// run fails, rather than holding an unbounded answer in memory.
    std::uint64_t max_output = std::uint64_t{256} * 1024 * 1024;
    /// Polled while it runs; true stops the child.
    std::function<bool()> stopped{};
};

/// What one captured run produced.
struct CapturedRun {
    /// Everything it wrote to stdout.
    std::string out{};
    /// The last bytes of its stderr (8 KiB), kept for an error message and
    /// never written anywhere.
    std::string tail{};
    /// Its exit status, when it exited by itself; nullopt when it could not
    /// start, ran past the bound, wrote too much, was stopped, or never exited.
    std::optional<int> status{};
    /// Why the run did not finish cleanly -- it could not start, was stopped,
    /// or exited non-zero (its stderr's last line said) -- or empty.
    std::string error{};
};

/// Runs `command` to completion under `limits`, as a captured child: stdin
/// closed at once, stdout read whole, stderr drained into a bounded tail,
/// a deadline and a cap on stdout. Each line of stderr goes to `on_line` as
/// it arrives, when given. The one bounded run the seam's probes share --
/// ffmpeg's (26e, 52e) and Xcode's command-line tools' (56d) -- so a child
/// a probe asks can neither reach the terminal nor hold its caller past the
/// bound ([⚠ A child's stderr is captured, never inherited]).
[[nodiscard]] CapturedRun run_captured(const ChildCommand& command, const CapturedLimits& limits,
                                       const std::function<void(std::string_view)>& on_line = {});

}  // namespace apogee::platform
