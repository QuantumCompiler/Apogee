#pragma once

#include <string>

#include "audit/audit.h"

namespace CLI {
class App;
}

/// The CLI root's half of the audit (62f): whose acts this process's are,
/// and the recorder they go to.
///
/// The root calls `open_process_audit` once a run's flags are read: it opens
/// the recorder on the install's `audit/` (the root the run resolved), points
/// the config editor's observer at it -- so every config change, from every
/// verb, is recorded where it already passes -- and sets the process's scope:
/// the actor (the OS user, `via` a terminal, a pipe or the machine mode; or
/// the app or device `serve` started this child for, read from its
/// `--scope-file`), the door (`cli`, or the child's door) and the action (the
/// command's words, never its arguments). `serve`'s requests open their own
/// scopes beneath it.
namespace apogee::commands {

/// The chosen command's words, without arguments or flags: `config
/// set-permission`.
[[nodiscard]] std::string command_words(const CLI::App& root);

/// How the person reached this run: `machine` under the machine mode (a
/// JSON or stream input or output format), `terminal` when stdin and stdout
/// are both terminals, else `pipe`.
[[nodiscard]] std::string local_via(const CLI::App& root);

/// The process's actor: the caller `serve` named in this child's scope file,
/// else the OS user with `via`.
[[nodiscard]] audit::Actor process_actor(const CLI::App& root);

/// Opens the recorder, installs the observer and sets the process scope.
/// `config_path` is the run's `--config` as given (empty: the root's own),
/// read for `audit.keep_days` only when a new day prunes.
void open_process_audit(const CLI::App& root, const std::string& config_path);

/// Closes the recorder at the run's end, saying any refusals still counted.
void close_process_audit() noexcept;

}  // namespace apogee::commands
