#pragma once

#include <nlohmann/json_fwd.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "cli/command.h"
#include "cli/uninstall.h"
#include "contracts/cancellation.h"
#include "contracts/paths.h"
#include "platform/platform.h"
#include "releases/host.h"
#include "releases/release.h"

/// `apogee update` (64a): the installed binary brought to the latest release
/// -- or the one `--version` names -- the third install path beside
/// `install.sh` and `install.ps1` (ADR 0005).
///
/// **It mirrors the installers' steps and seeds nothing itself.** It
/// resolves the release, finds this target's archive among its assets,
/// downloads it into staging, checks it against the sha256 GitHub publishes,
/// unpacks the binary, replaces the running one in place (`platform::
/// replace_binary`), refreshes the completion stubs an installer already put
/// down, and hands off to the NEW binary's `check --fix` -- a failure fatal,
/// as both installers make it -- and then its `bootstrap`, a failure a note.
/// Where this build starts no program (Windows, 57k) it names those two
/// commands instead of running them. The layout is the new binary's to
/// create: nothing here makes a folder or file of the install.
///
/// **Refused first, before anything changes**: a dev or test channel's build
/// (its update is `make install MODE=<channel>`); a program that is not this
/// channel's own installed binary (a test binary, a renamed copy); a binary
/// in a folder this user cannot write; a release that does not exist, has no
/// archive for this target, or publishes no sha256; an older release nobody
/// confirmed. A stop before the replacement removes the staging and exits
/// 130 (143 for SIGTERM), the installed binary untouched.
///
/// `--check` says the installed and the latest version and whether an
/// update is out, changing nothing; `--output-format json` makes it one
/// document, `apogee.update`.
namespace apogee::commands {

/// What a run is asked.
struct UpdateRequest {
    /// `--check`: say, change nothing.
    bool check = false;
    /// `--version`: the release asked for, as typed (`0.2.1`, `v0.2.1`);
    /// empty for the latest.
    std::string version{};
    /// `--yes`: an older release confirmed.
    bool yes = false;
    /// `--minimal`: the new binary's bootstrap skipped, as
    /// `APOGEE_MINIMAL_INSTALL` skips it.
    bool minimal = false;
    /// `--output-format json` (with `--check`).
    bool json = false;
    /// The hidden `--release-folder` was given: the host is a folder, and no
    /// lookup leaves the machine.
    bool offline_host = false;
};

/// The steps, in order, each announced before it runs -- a test's hook.
enum class UpdateStep : std::uint8_t { Lookup, Download, Unpack, Replace, Completions, Repair };

/// Everything a run reaches outside itself, each a seam a test fills.
struct UpdateSeams {
    /// The build's channel.
    harness::Channel channel = harness::Channel::Release;
    /// This binary's version (`version::semantic()`).
    std::string installed{};
    /// The running binary (`platform::executable_path()`).
    std::filesystem::path binary{};
    /// This target's archive (`releases::archive_name()`), and the binary
    /// it holds (`releases::binary_name`).
    std::string archive{};
    std::string binary_name{"apogee"};
    /// Where releases come from.
    releases::ReleaseHost* host = nullptr;
    /// Where the staging folder is made (`releases::staging_parent`).
    std::filesystem::path staging_parent{};
    /// Where an installer's completion stubs would be.
    CompletionRoots completion_roots{};
    /// Whether someone at a terminal can be asked.
    bool interactive = false;
    std::istream* in = nullptr;
    /// Whether this build starts programs (`platform::supports_child_processes`).
    bool starts_programs = true;
    /// Runs the NEW binary as `apogee <words...>`, each line it writes
    /// handed on; its exit code.
    std::function<int(const std::filesystem::path& binary, const std::vector<std::string>& words,
                      const std::function<void(std::string)>& line)>
        run{};
    /// Puts the staged binary at the installed path (`platform::replace_binary`).
    std::function<platform::BinaryReplacement(const std::filesystem::path& installed,
                                              const std::filesystem::path& staged)>
        replace{};
    /// The run's stop.
    harness::CancellationToken cancellation{};
    /// Hears each step before it runs.
    std::function<void(UpdateStep)> step{};
    /// Now, for a rate limit's "try again".
    std::function<std::chrono::system_clock::time_point()> now{};
};

/// One run: its exit code, everything it says written to `out` (the plan,
/// the steps, the outcome) and `err` (a refusal, the last line there); a
/// non-fatal note through `say_note`.
[[nodiscard]] int run_update(const UpdateRequest& request, UpdateSeams& seams, std::ostream& out,
                             std::ostream& err);

/// `--check --output-format json`: `{"object": "apogee.update", "channel",
/// "installed", "latest", "tag", "update_available"}`.
[[nodiscard]] nlohmann::json update_document(harness::Channel channel, std::string_view installed,
                                             const releases::Release& latest);

/// Which archive stub refreshes the installed stub at `path`: `apogee.bash`
/// for bash's `apogee`, `_apogee`, `apogee.fish`, `apogee.ps1` -- by the
/// file names the installers write.
[[nodiscard]] std::string completion_stub_for(const std::filesystem::path& path);

class UpdateCommand final : public Command {
public:
    [[nodiscard]] std::string_view name() const noexcept override;
    [[nodiscard]] std::string_view summary() const noexcept override;
    void bind(CLI::App& root, const RootContext& context) override;
};

}  // namespace apogee::commands
