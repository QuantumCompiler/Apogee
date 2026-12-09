#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "cli/serve_reload.h"

/// The one seam for "applied on the spot" (62b): a config change reaches a
/// running server without a separate step.
///
/// The config file's content is hashed before a command runs (the root's
/// parse-complete hook) and compared after it (the root, after the command
/// -- the shell's exec line is a child of this binary, so it is covered).
/// When the file changed and a runtime record names a live server over this
/// config, that server is asked to reload once (`trigger: cli`) and one line
/// is said: `the running server applied this` (with what needs a restart, or
/// what a flag holds), or `the running server has not applied this: <why> --
/// apogee serve reload`. No record, a dead pid, or an unchanged file: nothing
/// is asked and nothing is said, so with no server running every command's
/// output is what it was. A permission answered "always" mid-run (chat, the
/// shell, machine mode) writes the config too: its own note carries the line,
/// and the baseline moves, so the command's end does not ask again.
///
/// Stdout and every `--output-format json` document are untouched: the root
/// says the line on stderr, and a mid-run note goes where the surface puts
/// its notes.
namespace apogee::commands {

/// Takes the baseline: `config_path`'s content now. A command that runs a
/// server (`serve`) takes none.
void notice_baseline(const std::filesystem::path& config_path);

/// Forgets the baseline: nothing is compared until the next.
void clear_notice_baseline();

/// When the file changed since the baseline, asks each live server for it
/// to reload, moves the baseline, and returns the line to say (without a
/// program prefix); empty when nothing is to be said. `probe.config_path` is
/// the baseline's own when left empty.
[[nodiscard]] std::string served_notice(ServeReloadProbe probe = {});

/// The line for these answers (the notice's words, given what came back).
[[nodiscard]] std::string notice_line(const std::vector<ServerReload>& answers);

}  // namespace apogee::commands
