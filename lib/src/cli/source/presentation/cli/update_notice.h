#pragma once

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "releases/host.h"
#include "releases/notifier.h"

namespace CLI {
class App;
}  // namespace CLI

/// What runs after a command ends (64a): the update notifier's one pass,
/// and on Windows the removal of a binary an earlier update renamed aside.
///
/// The notifier's rules are `releases/notifier.h`'s; this is where a run's
/// facts are read -- the build's channel, the program's own name, the three
/// streams, the variable, the command and its words, the root's `cache/` --
/// and where the one line is said, through `say_note`, as `apogee update:
/// <latest> is out (<installed> is installed) -- run: apogee update`. Any
/// closed gate returns before the config is read or a host is made.
namespace apogee::commands {

/// This process's facts for a run that chose `path` (its commands, outermost
/// first) from `words` (every argument).
[[nodiscard]] releases::NoticeFacts notice_facts(const std::vector<std::string>& path,
                                                 const std::vector<std::string>& words);

/// One pass's seams, each filled by the root's hook in a real run.
struct NoticeSeams {
    releases::NoticeFacts facts{};
    /// `harness::update_check_path()`.
    std::filesystem::path record{};
    /// This binary's version.
    std::string installed{};
    /// The config's `update.check`, read only once every gate is open.
    std::function<bool()> enabled{};
    /// The host, made only for a lookup that is due.
    std::function<std::unique_ptr<releases::ReleaseHost>()> host{};
    std::function<std::chrono::system_clock::time_point()> now{};
};

/// One pass: the gates, the day's cadence, the setting; then one lookup of
/// the latest release, recorded whatever it answered; and, when it is newer,
/// its line said and returned. Empty when nothing was said.
[[nodiscard]] std::string notice_after_command(const NoticeSeams& seams);

/// The notifier's host: GitHub's API, one attempt, bounded in seconds so a
/// slow network costs a command at most a moment once a day.
[[nodiscard]] std::unique_ptr<releases::ReleaseHost> notice_host();

/// The root's hook, after a command parsed from `argv` ran in `app`: the
/// leftover removal on Windows, then the notifier's pass over this
/// process's facts with `host` as its host.
void after_command(const CLI::App& app, int argc, const char* const* argv,
                   const std::function<std::unique_ptr<releases::ReleaseHost>()>& host);

}  // namespace apogee::commands
