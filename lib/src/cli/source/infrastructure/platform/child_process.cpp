#include "platform/child_process.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#if defined(__APPLE__)
#include <Availability.h>
#endif

#if !defined(_WIN32)
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;
#endif

namespace apogee::platform {
namespace {

#if !defined(_WIN32)

/// A pipe pair, closed exactly once.
///
/// The Code Style rule for C handles, applied to file descriptors: the raw int
/// never escapes a wrapper that owns it, so no error path can leak one.
class Fd {
public:
    Fd() = default;

    explicit Fd(int fd) : fd_{fd} {}

    ~Fd() {
        close();
    }

    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;

    Fd(Fd&& other) noexcept : fd_{other.fd_} {
        other.fd_ = -1;
    }

    Fd& operator=(Fd&& other) noexcept {
        if (this != &other) {
            close();
            fd_ = other.fd_;
            other.fd_ = -1;
        }
        return *this;
    }

    [[nodiscard]] int get() const noexcept {
        return fd_;
    }

    [[nodiscard]] bool valid() const noexcept {
        return fd_ >= 0;
    }

    void close() noexcept {
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }

private:
    int fd_ = -1;
};

/// Stops a write to a dead child from killing US.
///
/// Found by a test, and it is the failure that matters most here: when a child
/// dies mid-conversation, the very next `write` raises SIGPIPE, whose default
/// disposition terminates the process. Apogee would die trying to talk to a
/// crashed `claude` -- in the exact code path that exists to RECOVER from a
/// crashed `claude`.
///
/// Two mechanisms, because the platforms differ:
///   * BSD/macOS has `F_SETNOSIGPIPE`, which is per-descriptor and therefore
///     the polite answer: nothing outside this pipe changes.
///   * Linux has no such flag for pipes, so the signal is ignored
///     process-wide, once. That is a global change and is called out here
///     rather than buried: the alternative is `pthread_sigmask` around every
///     write plus draining a pending signal, which is a lot of machinery for a
///     signal essentially no program wants delivered.
/// Either way `write` then returns EPIPE, which is an ordinary `false`.
void suppress_sigpipe(int fd) {
#if defined(F_SETNOSIGPIPE)
    ::fcntl(fd, F_SETNOSIGPIPE, 1);
#else
    (void)fd;
    static std::once_flag once;
    std::call_once(once, [] { ::signal(SIGPIPE, SIG_IGN); });
#endif
}

/// Adds "change into `folder`" to a spawn's actions (56a), by the call the
/// platform has: POSIX 2024's on a macOS 26 target, where the older `_np`
/// spelling is deprecated, and that spelling before it and on glibc 2.29 and
/// later. Elsewhere it fails, and the start is refused saying so.
[[nodiscard]] int add_chdir(posix_spawn_file_actions_t& actions, const char* folder) {
#if defined(__APPLE__) && defined(__MAC_OS_X_VERSION_MIN_REQUIRED) && \
    __MAC_OS_X_VERSION_MIN_REQUIRED >= 260000
    return posix_spawn_file_actions_addchdir(&actions, folder);
#elif defined(__APPLE__) || \
    (defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 29)))
    return posix_spawn_file_actions_addchdir_np(&actions, folder);
#else
    (void)actions;
    (void)folder;
    return ENOSYS;
#endif
}

/// Reads what is available on `fd`, waiting up to `timeout`.
[[nodiscard]] ReadStatus poll_and_read(const Fd& fd, std::string& out,
                                       std::chrono::milliseconds timeout) {
    out.clear();
    if (!fd.valid()) {
        return ReadStatus::Eof;
    }

    struct pollfd descriptor{fd.get(), POLLIN, 0};
    const int ready = ::poll(&descriptor, 1, static_cast<int>(timeout.count()));
    if (ready == 0) {
        // Not an error: the timeout is what lets a reader loop notice a
        // cancellation flag instead of blocking forever on a quiet child.
        return ReadStatus::Timeout;
    }
    if (ready < 0) {
        return errno == EINTR ? ReadStatus::Timeout : ReadStatus::Error;
    }

    std::array<char, 16 * 1024> buffer{};
    const ssize_t got = ::read(fd.get(), buffer.data(), buffer.size());
    if (got > 0) {
        out.assign(buffer.data(), static_cast<std::size_t>(got));
        return ReadStatus::Data;
    }
    if (got == 0) {
        return ReadStatus::Eof;
    }
    if (errno == EAGAIN || errno == EINTR) {
        return ReadStatus::Timeout;
    }
    return ReadStatus::Error;
}

/// Writes all of `bytes` to `fd`; false once it is closed or broken.
[[nodiscard]] bool write_all(const Fd& fd, std::string_view bytes) {
    if (!fd.valid()) {
        return false;
    }
    std::size_t written = 0;
    while (written < bytes.size()) {
        const ssize_t wrote = ::write(fd.get(), bytes.data() + written, bytes.size() - written);
        if (wrote < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        written += static_cast<std::size_t>(wrote);
    }
    return true;
}

/// The descriptors a child's channel lands on (59c): it reads the first and
/// writes the second.
constexpr int kChannelRead = 3;
constexpr int kChannelWrite = 4;

class PosixInheritedChannel final : public InheritedChannel {
public:
    PosixInheritedChannel(Fd read_end, Fd write_end)
        : read_{std::move(read_end)}, write_{std::move(write_end)} {}

    [[nodiscard]] bool write(std::string_view bytes) override {
        return write_all(write_, bytes);
    }

    [[nodiscard]] ReadStatus read(std::string& out, std::chrono::milliseconds timeout) override {
        return poll_and_read(read_, out, timeout);
    }

    void close() override {
        read_.close();
        write_.close();
    }

private:
    Fd read_;
    Fd write_;
};

class PosixChild final : public ChildProcess {
public:
    PosixChild(const PosixChild&) = delete;
    PosixChild& operator=(const PosixChild&) = delete;
    PosixChild(PosixChild&&) = delete;
    PosixChild& operator=(PosixChild&&) = delete;

    PosixChild(pid_t pid, Fd stdin_write, Fd stdout_read, Fd stderr_read, Fd channel_write = Fd{},
               Fd channel_read = Fd{})
        : pid_{pid},
          stdin_{std::move(stdin_write)},
          stdout_{std::move(stdout_read)},
          stderr_{std::move(stderr_read)},
          channel_write_{std::move(channel_write)},
          channel_read_{std::move(channel_read)} {}

    ~PosixChild() override {
        // A destructor must not leave a process running. Close stdin first so
        // the child can finish cleanly, then reap; terminate only if it will
        // not go. Its channel closes with it.
        close_stdin();
        channel_write_.close();
        if (!reaped_) {
            if (!wait_for_exit(std::chrono::seconds{2}).has_value()) {
                terminate();
                (void)wait_for_exit(std::chrono::seconds{2});
            }
        }
    }

    [[nodiscard]] bool write_stdin(std::string_view bytes) override {
        // EPIPE: the child is gone. The caller respawns; it is not an
        // exception, because a dead child mid-conversation is a state this
        // backend is required to recover from.
        return write_all(stdin_, bytes);
    }

    [[nodiscard]] bool write_channel(std::string_view bytes) override {
        return write_all(channel_write_, bytes);
    }

    [[nodiscard]] ReadStatus read_channel(std::string& out,
                                          std::chrono::milliseconds timeout) override {
        return poll_and_read(channel_read_, out, timeout);
    }

    void close_stdin() override {
        stdin_.close();
    }

    [[nodiscard]] ReadStatus read_stdout(std::string& out,
                                         std::chrono::milliseconds timeout) override {
        return poll_and_read(stdout_, out, timeout);
    }

    [[nodiscard]] ReadStatus read_stderr(std::string& out,
                                         std::chrono::milliseconds timeout) override {
        return poll_and_read(stderr_, out, timeout);
    }

    [[nodiscard]] bool exited() override {
        if (reaped_) {
            return true;
        }
        int status = 0;
        const pid_t result = ::waitpid(pid_, &status, WNOHANG);
        if (result == pid_) {
            reaped_ = true;
            exit_status_ = status;
        }
        return reaped_;
    }

    [[nodiscard]] std::optional<int> wait_for_exit(std::chrono::milliseconds timeout) override {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        // From 1 ms, doubling to 20 (57z): a child that closed its pipes is
        // usually a moment from being reaped, and a fixed 20 ms first sleep
        // cost every short-lived child -- each git call a tool makes -- that
        // much again. A slow one is checked no more often than before.
        useconds_t pause = 1000;
        for (;;) {
            if (exited()) {
                return WIFEXITED(exit_status_) ? WEXITSTATUS(exit_status_) : -1;
            }
            if (std::chrono::steady_clock::now() >= deadline) {
                return std::nullopt;
            }
            // Polling rather than blocking in waitpid: the caller wants a
            // budget, and SIGCHLD handling would be a process-wide change for
            // one backend's benefit.
            ::usleep(pause);
            pause = std::min<useconds_t>(pause * 2, 20 * 1000);
        }
    }

    void terminate() override {
        if (!reaped_) {
            ::kill(pid_, SIGTERM);
        }
    }

    void interrupt() override {
        if (!reaped_) {
            ::kill(pid_, SIGINT);
        }
    }

private:
    pid_t pid_ = -1;
    Fd stdin_;
    Fd stdout_;
    Fd stderr_;
    Fd channel_write_;
    Fd channel_read_;
    bool reaped_ = false;
    int exit_status_ = 0;
};

#endif  // !_WIN32

}  // namespace

bool supports_child_processes() noexcept {
#if defined(_WIN32)
    return false;
#else
    return true;
#endif
}

std::string find_on_path(std::string_view program) {
    if (program.empty()) {
        return {};
    }

    const std::filesystem::path candidate{program};
    std::error_code code;
    if (candidate.has_parent_path()) {
        // An explicit path: use it as given, but confirm it is really there so
        // the error names the path rather than an errno.
        return std::filesystem::exists(candidate, code) ? candidate.string() : std::string{};
    }

    const char* path = std::getenv("PATH");
    if (path == nullptr) {
        return {};
    }

    // The separator and the spellings tried are the platform's. Windows joins
    // PATH with ';' -- splitting on ':' cuts every drive letter in half, which
    // is how this found nothing at all there (2026-09-20) -- and a bare name
    // resolves through PATHEXT, so `git` is `git.exe`. POSIX joins with ':'
    // and takes the name as given.
#if defined(_WIN32)
    constexpr char separator = ';';
    std::vector<std::string> spellings{std::string{program}};
    if (!candidate.has_extension()) {
        const char* pathext = std::getenv("PATHEXT");
        std::string_view extensions = pathext != nullptr ? pathext : ".COM;.EXE;.BAT;.CMD";
        while (!extensions.empty()) {
            const std::size_t cut = extensions.find(';');
            const std::string_view extension = extensions.substr(0, cut);
            if (!extension.empty()) {
                spellings.push_back(std::string{program} + std::string{extension});
            }
            if (cut == std::string_view::npos) {
                break;
            }
            extensions.remove_prefix(cut + 1);
        }
    }
#else
    constexpr char separator = ':';
    const std::vector<std::string> spellings{std::string{program}};
#endif

    std::string_view remaining{path};
    while (!remaining.empty()) {
        const std::size_t cut = remaining.find(separator);
        const std::string_view entry = remaining.substr(0, cut);
        if (!entry.empty()) {
            for (const std::string& spelling : spellings) {
                const std::filesystem::path full = std::filesystem::path{entry} / spelling;
                if (std::filesystem::exists(full, code) &&
                    std::filesystem::is_regular_file(full, code)) {
                    return full.string();
                }
            }
        }
        if (cut == std::string_view::npos) {
            break;
        }
        remaining.remove_prefix(cut + 1);
    }
    return {};
}

namespace {

/// Bytes of a child's stderr kept for an error message.
constexpr std::size_t kStderrTail = 8 * 1024;

/// The last line in `tail` with anything on it.
[[nodiscard]] std::string last_line(std::string_view tail) {
    while (!tail.empty() && (tail.back() == '\n' || tail.back() == '\r' || tail.back() == ' ')) {
        tail.remove_suffix(1);
    }
    const std::size_t start = tail.find_last_of('\n');
    return std::string{start == std::string_view::npos ? tail : tail.substr(start + 1)};
}

}  // namespace

CapturedRun run_captured(const ChildCommand& command, const CapturedLimits& limits,
                         const std::function<void(std::string_view)>& on_line) {
    CapturedRun out;
    const std::string& program = command.program;
    std::string error;
    const std::unique_ptr<ChildProcess> child = start_child(command, error);
    if (child == nullptr) {
        out.error = "could not start " + program + (error.empty() ? "" : ": " + error);
        return out;
    }
    child->close_stdin();

    const auto deadline = std::chrono::steady_clock::now() + limits.timeout;
    std::string pending;  // a stderr line not yet ended
    const auto take_stderr = [&](std::string_view piece) {
        out.tail += piece;
        if (out.tail.size() > kStderrTail) {
            out.tail.erase(0, out.tail.size() - kStderrTail);
        }
        if (!on_line) {
            return;
        }
        pending += piece;
        for (std::size_t end = pending.find('\n'); end != std::string::npos;
             end = pending.find('\n')) {
            on_line(std::string_view{pending}.substr(0, end));
            pending.erase(0, end + 1);
        }
    };
    const auto stop = [&](std::string why) {
        child->terminate();
        (void)child->wait_for_exit(std::chrono::seconds{2});
        out.error = std::move(why);
    };

    bool out_open = true;
    bool err_open = true;
    std::string piece;
    while (out_open || err_open) {
        if (limits.stopped && limits.stopped()) {
            stop("stopped");
            return out;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            stop(program + " took longer than " +
                 std::to_string(
                     std::chrono::duration_cast<std::chrono::seconds>(limits.timeout).count()) +
                 " seconds");
            return out;
        }
        if (out_open) {
            switch (child->read_stdout(piece, std::chrono::milliseconds{50})) {
                case ReadStatus::Data:
                    out.out += piece;
                    if (out.out.size() > limits.max_output) {
                        stop(program + " wrote more than " +
                             std::to_string(limits.max_output / (1024 * 1024)) + " MB");
                        return out;
                    }
                    break;
                case ReadStatus::Timeout:
                    break;
                case ReadStatus::Eof:
                case ReadStatus::Error:
                    out_open = false;
                    break;
            }
        }
        if (err_open) {
            switch (child->read_stderr(piece, std::chrono::milliseconds{out_open ? 0 : 50})) {
                case ReadStatus::Data:
                    take_stderr(piece);
                    break;
                case ReadStatus::Timeout:
                    break;
                case ReadStatus::Eof:
                case ReadStatus::Error:
                    err_open = false;
                    break;
            }
        }
    }
    if (!pending.empty() && on_line) {
        on_line(pending);
    }
    const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline - std::chrono::steady_clock::now());
    const std::optional<int> status =
        child->wait_for_exit(std::max(remaining, std::chrono::milliseconds{1000}));
    if (!status.has_value()) {
        stop(program + " did not exit");
        return out;
    }
    out.status = status;
    if (*status != 0) {
        const std::string said = last_line(out.tail);
        out.error = program + " failed" + (said.empty() ? "" : ": " + said);
    }
    return out;
}

#if defined(_WIN32)

std::unique_ptr<ChildProcess> start_child(const ChildCommand& command, std::string& error) {
    (void)command;
    // A recorded per-item skip, said out loud. A CreateProcess implementation
    // with overlapped I/O on the pipes is not written yet; until it exists,
    // refusing with a message beats a silent gap. Platform-neutral (57k): it
    // reaches a model's tool and a direct-API turn as well as a vendor CLI,
    // and the vendor backends say their own advice before they get here.
    error = "this build cannot start other programs on Windows yet";
    return nullptr;
}

std::optional<int> run_foreground(const ChildCommand& command, std::string& error) {
    (void)command;
    error = "running a foreground program is not implemented on Windows yet";
    return std::nullopt;
}

std::unique_ptr<InheritedChannel> open_inherited_channel(std::string_view variable,
                                                         std::string& error) {
    (void)variable;
    error = "this build starts no child on Windows yet, so it has no channel";
    return nullptr;
}

#else

std::optional<int> run_foreground(const ChildCommand& command, std::string& error) {
    const std::string resolved = find_on_path(command.program);
    if (resolved.empty()) {
        error = "'" + command.program + "' was not found on PATH";
        return std::nullopt;
    }
    std::vector<std::string> storage;
    storage.push_back(resolved);
    for (const std::string& argument : command.arguments) {
        storage.push_back(argument);
    }
    std::vector<char*> argv;
    argv.reserve(storage.size() + 1);
    for (std::string& value : storage) {
        argv.push_back(value.data());
    }
    argv.push_back(nullptr);

    // No file actions: every standard stream is the terminal's own.
    pid_t pid = -1;
    const int status =
        ::posix_spawn(&pid, resolved.c_str(), nullptr, nullptr, argv.data(), environ);
    if (status != 0) {
        error = "could not start '" + resolved + "': " + std::strerror(status);
        return std::nullopt;
    }
    int wait_status = 0;
    while (::waitpid(pid, &wait_status, 0) < 0) {
        if (errno != EINTR) {
            error = std::string{"waiting for '"} + resolved + "': " + std::strerror(errno);
            return std::nullopt;
        }
    }
    if (WIFEXITED(wait_status)) {
        return WEXITSTATUS(wait_status);
    }
    if (WIFSIGNALED(wait_status)) {
        return 128 + WTERMSIG(wait_status);
    }
    return -1;
}

std::unique_ptr<ChildProcess> start_child(const ChildCommand& command, std::string& error) {
    const std::string resolved = find_on_path(command.program);
    if (resolved.empty()) {
        error = "'" + command.program + "' was not found on PATH";
        return nullptr;
    }
    if (!command.working_directory.empty()) {
        // Said here, by name, rather than as the spawn's errno: a folder that
        // is not there is the caller's to report.
        std::error_code code;
        if (!std::filesystem::is_directory(command.working_directory, code)) {
            error = "could not start '" + resolved + "' in " + command.working_directory +
                    ": no such folder";
            return nullptr;
        }
    }

    // Three pipes: to the child's stdin, from its stdout, from its stderr.
    std::array<int, 2> in{-1, -1};
    std::array<int, 2> out{-1, -1};
    std::array<int, 2> err{-1, -1};
    if (::pipe(in.data()) != 0 || ::pipe(out.data()) != 0 || ::pipe(err.data()) != 0) {
        error = std::string{"could not create pipes: "} + std::strerror(errno);
        return nullptr;
    }

    Fd child_in{in[0]};
    Fd parent_in{in[1]};
    Fd parent_out{out[0]};
    Fd child_out{out[1]};
    Fd parent_err{err[0]};
    Fd child_err{err[1]};

    // The model channel (59c): a pair of the child's own, landing on 3 and
    // 4. Its child ends are moved above the numbers they land on first, so
    // one dup2 never overwrites the next one's source.
    const bool channel = !command.channel_variable.empty();
    Fd parent_channel_write;
    Fd parent_channel_read;
    Fd child_channel_read;
    Fd child_channel_write;
    if (channel) {
        std::array<int, 2> down{-1, -1};
        std::array<int, 2> up{-1, -1};
        if (::pipe(down.data()) != 0 || ::pipe(up.data()) != 0) {
            error = std::string{"could not create the channel's pipes: "} + std::strerror(errno);
            return nullptr;
        }
        Fd down_read{down[0]};
        parent_channel_write = Fd{down[1]};
        parent_channel_read = Fd{up[0]};
        Fd up_write{up[1]};
        child_channel_read = Fd{::fcntl(down_read.get(), F_DUPFD_CLOEXEC, 10)};
        child_channel_write = Fd{::fcntl(up_write.get(), F_DUPFD_CLOEXEC, 10)};
        if (!child_channel_read.valid() || !child_channel_write.valid()) {
            error = std::string{"could not place the channel's pipes: "} + std::strerror(errno);
            return nullptr;
        }
        ::fcntl(parent_channel_write.get(), F_SETFD, FD_CLOEXEC);
        suppress_sigpipe(parent_channel_write.get());
        ::fcntl(parent_channel_read.get(), F_SETFD, FD_CLOEXEC);
    }

    // CLOEXEC on the ends the parent keeps, so a later spawn from elsewhere in
    // the process does not inherit them and hold a pipe open forever -- which
    // shows up as a reader that never sees EOF.
    ::fcntl(parent_in.get(), F_SETFD, FD_CLOEXEC);
    suppress_sigpipe(parent_in.get());
    ::fcntl(parent_out.get(), F_SETFD, FD_CLOEXEC);
    ::fcntl(parent_err.get(), F_SETFD, FD_CLOEXEC);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, child_in.get(), STDIN_FILENO);
    posix_spawn_file_actions_adddup2(&actions, child_out.get(), STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, child_err.get(), STDERR_FILENO);
    if (channel) {
        posix_spawn_file_actions_adddup2(&actions, child_channel_read.get(), kChannelRead);
        posix_spawn_file_actions_adddup2(&actions, child_channel_write.get(), kChannelWrite);
    }

    // Its three pipes are ALL a child gets. Anything else this process holds
    // without CLOEXEC would otherwise be held open for the child's whole life:
    // a served connection's socket (cpp-httplib's accept sets none on macOS),
    // another child's pipe ends mid-spawn on another thread. Found by the
    // served mlx turn's sample (27c): the driver, spawned on the first served
    // request, held that client's connection.
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
#if defined(__APPLE__)
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_CLOEXEC_DEFAULT);
#elif defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 34))
    posix_spawn_file_actions_addclosefrom_np(&actions,
                                             channel ? kChannelWrite + 1 : STDERR_FILENO + 1);
#endif
    // The child's folder (56a), changed into in the child before it runs, so
    // this process's own folder never moves -- every thread here reads it.
    if (!command.working_directory.empty() &&
        add_chdir(actions, command.working_directory.c_str()) != 0) {
        posix_spawn_file_actions_destroy(&actions);
        posix_spawnattr_destroy(&attributes);
        error = "could not start '" + resolved + "' in " + command.working_directory +
                ": this platform cannot start a child in another folder";
        return nullptr;
    }

    std::vector<std::string> storage;
    storage.push_back(resolved);
    for (const std::string& argument : command.arguments) {
        storage.push_back(argument);
    }
    std::vector<char*> argv;
    argv.reserve(storage.size() + 1);
    for (std::string& value : storage) {
        argv.push_back(value.data());
    }
    argv.push_back(nullptr);

    // The environment is INHERITED, less only what the caller explicitly
    // dropped and with only what it explicitly added layered on. Never
    // synthesised: see ChildCommand::extra_environment.
    std::vector<std::pair<std::string, std::string> > added = command.extra_environment;
    if (channel) {
        added.emplace_back(command.channel_variable,
                           std::to_string(kChannelRead) + "," + std::to_string(kChannelWrite));
    }
    std::vector<std::string> env_storage;
    std::vector<char*> envp;
    if (added.empty() && command.unset_environment.empty()) {
        envp.clear();
    } else {
        for (char** entry = environ; entry != nullptr && *entry != nullptr; ++entry) {
            const std::string_view inherited{*entry};
            const std::string_view name = inherited.substr(0, inherited.find('='));
            if (std::ranges::find(command.unset_environment, name) !=
                    command.unset_environment.end() ||
                (channel && name == command.channel_variable)) {
                continue;
            }
            env_storage.emplace_back(inherited);
        }
        for (const auto& [name, value] : added) {
            std::string entry = name;
            entry += "=";
            entry += value;
            env_storage.push_back(std::move(entry));
        }
        envp.reserve(env_storage.size() + 1);
        for (std::string& value : env_storage) {
            envp.push_back(value.data());
        }
        envp.push_back(nullptr);
    }

    pid_t pid = -1;
    const int status = ::posix_spawn(&pid, resolved.c_str(), &actions, &attributes, argv.data(),
                                     envp.empty() ? environ : envp.data());
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);

    if (status != 0) {
        error = "could not start '" + resolved + "': " + std::strerror(status);
        return nullptr;
    }

    // The child's ends belong to the child now.
    child_in.close();
    child_out.close();
    child_err.close();
    child_channel_read.close();
    child_channel_write.close();

    return std::make_unique<PosixChild>(pid, std::move(parent_in), std::move(parent_out),
                                        std::move(parent_err), std::move(parent_channel_write),
                                        std::move(parent_channel_read));
}

std::unique_ptr<InheritedChannel> open_inherited_channel(std::string_view variable,
                                                         std::string& error) {
    const std::string name{variable};
    const char* value = std::getenv(name.c_str());
    if (value == nullptr || *value == '\0') {
        error = name + " is not set: this process was not started with a channel";
        return nullptr;
    }
    const std::string_view text{value};
    const std::size_t comma = text.find(',');
    int read_fd = -1;
    int write_fd = -1;
    try {
        if (comma == std::string_view::npos) {
            throw std::invalid_argument("no comma");
        }
        read_fd = std::stoi(std::string{text.substr(0, comma)});
        write_fd = std::stoi(std::string{text.substr(comma + 1)});
    } catch (const std::exception&) {
        error = name + " is not two descriptors (<read>,<write>): " + std::string{text};
        return nullptr;
    }
    if (read_fd < 0 || write_fd < 0 || ::fcntl(read_fd, F_GETFD) == -1 ||
        ::fcntl(write_fd, F_GETFD) == -1) {
        error = name + " names descriptors this process does not hold";
        return nullptr;
    }
    // Nothing this process starts inherits them.
    ::fcntl(read_fd, F_SETFD, FD_CLOEXEC);
    ::fcntl(write_fd, F_SETFD, FD_CLOEXEC);
    suppress_sigpipe(write_fd);
    return std::make_unique<PosixInheritedChannel>(Fd{read_fd}, Fd{write_fd});
}

#endif  // _WIN32

}  // namespace apogee::platform
