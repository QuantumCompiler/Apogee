#pragma once

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/// The update notifier's rules (64a): after a command on an interactive
/// terminal of the release channel, at most once in 24 hours, one lookup of
/// the latest release, and when it is newer one line on stderr naming it and
/// `apogee update`. It only says: it never installs anything.
///
/// **It is the one automatic network read Apogee makes** (the user's call,
/// 2026-11-26: on by default), so every gate is a plain fact read before it,
/// and any one closed keeps it silent and offline: the build's channel; the
/// program running being that channel's own binary (a test binary never
/// is); stdin, stdout and stderr all a terminal; `APOGEE_NO_UPDATE_CHECK`
/// unset; `update.check` not `false`; the command off the skip-list and out
/// of machine mode; and the install's root holding its `cache/`, where the
/// record lives -- the notifier never creates a folder of the install.
namespace apogee::releases {

/// Turns the notifier off: set to anything but empty, `0` or `false`.
inline constexpr std::string_view kNoUpdateCheckVar = "APOGEE_NO_UPDATE_CHECK";

/// How often it looks.
inline constexpr std::chrono::hours kCheckInterval{24};

/// The last check, kept in `cache/update-check.json` (`layout.h`'s
/// `update_check_path`): when it ran -- a failed lookup counts, so a machine
/// offline pays one attempt a day -- and the latest version it saw, empty
/// when it saw none.
struct CheckRecord {
    std::chrono::system_clock::time_point checked{};
    std::string latest{};
};

/// The record at `path`, or nullopt when there is none or it does not read.
[[nodiscard]] std::optional<CheckRecord> read_check_record(const std::filesystem::path& path);

/// Writes `record` to `path`, replacing it whole; false when it cannot.
bool write_check_record(const std::filesystem::path& path, const CheckRecord& record);

/// Every fact the notifier is gated by, read before it looks.
struct NoticeFacts {
    /// The build's baked channel is release.
    bool release_channel = false;
    /// The program running is that channel's own binary, `apogee`.
    bool release_binary = false;
    /// stdin, stdout and stderr are all a terminal.
    bool terminal = false;
    /// `APOGEE_NO_UPDATE_CHECK` turns it off.
    bool opted_out = false;
    /// The command is on the skip-list, or ran in machine mode.
    bool skipped_command = false;
    /// The root holds its `cache/`.
    bool cache_present = false;
};

/// Whether the facts let it look at all: every gate open.
[[nodiscard]] bool notice_allowed(const NoticeFacts& facts);

/// Whether a lookup is due at `now`: no record, or one older than the
/// interval (a record from the future -- a clock set back -- is due too).
[[nodiscard]] bool check_due(const std::optional<CheckRecord>& record,
                             std::chrono::system_clock::time_point now);

/// Whether the variable's value turns the notifier off.
[[nodiscard]] bool opts_out(std::optional<std::string_view> value);

/// Whether a run's words keep the notifier silent: `update`, `version`,
/// `serve`, `mcp serve` (and its hidden alias), `acp`, `uninstall` and every
/// hidden protocol (`__…`) by their command path; machine mode -- any
/// `--output-format` but `text`, any `--input-format` -- by the words.
/// `path` is the commands chosen, outermost first; `words` every argument.
[[nodiscard]] bool skipped_run(const std::vector<std::string>& path,
                               const std::vector<std::string>& words);

/// The one line's words, said in the house voice by the caller (`apogee
/// update: …`), with `update` the command a person types, rendered there:
/// `<latest> is out (<installed> is installed) -- run: <update>`. Empty
/// unless `latest` is newer than `installed`.
[[nodiscard]] std::string notice_line(std::string_view installed, std::string_view latest,
                                      std::string_view update);

}  // namespace apogee::releases
