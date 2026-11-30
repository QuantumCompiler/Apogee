#pragma once

#include <CLI/CLI.hpp>
#include <nlohmann/json_fwd.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "httpserver/command_door.h"

/// The network door's classification (59d, ADR 0002's fifth door): every leaf
/// command of `apogee`, placed once, here, for a paired device that sends the
/// words a person types after `apogee` to `serve`'s command door -- run as a
/// short `Command`, as a long `Job`, or sent to its own door (59b's machine
/// session, 59e's served task), or `Refused` with its reason. The shell's
/// table (`tui_parity`) at the leaf's unit, and the door's one source of
/// refusals: a command the door will not run names the reason recorded here,
/// never a second list.
///
/// Read only by `serve`, which hands it to the door as values
/// (`remote_door`, `remote_commands_json`): no command behaves differently
/// because the classification exists.
namespace apogee::commands {

/// One row: the words a command answers to (a leaf, or a group whose own
/// callback runs, as `acp`), its door, and why -- what a refusal says, or for
/// a job whether it runs with `--output-format stream-json`.
struct RemoteRow {
    std::string_view words;
    httpserver::DoorKind kind;
    /// A refusal's reason, a session's or a task's door; a note otherwise.
    std::string_view detail{};
    /// A `Job` run with `--output-format stream-json`, its lines relayed
    /// verbatim; false relays its text lines as `notice`s.
    bool streams = false;
};

/// Every row, today's truth.
[[nodiscard]] std::span<const RemoteRow> remote_rows() noexcept;

/// The door's verdict on `argv`, the words after `apogee`: a word before the
/// first verb that is a flag (the root flags `--config`, `--custom`, the
/// channels) is refused, since a door command runs under serve's own root;
/// otherwise the longest row whose words begin `argv`, matched word by word
/// as the exec line matches (`exec_refusal`), and words no row begins are
/// refused naming no command.
[[nodiscard]] httpserver::DoorVerdict remote_door(const std::vector<std::string>& argv);

/// The same over `rows` in place of the table.
[[nodiscard]] httpserver::DoorVerdict remote_door(const std::vector<std::string>& argv,
                                                  std::span<const RemoteRow> rows);

/// `GET /v1/harness/commands`: every row as `{words, door, reason?, stream?}`,
/// so a device can say a refusal before it asks.
[[nodiscard]] nlohmann::json remote_commands_json();

/// What breaks the law over `root`'s live tree, one line each, naming the
/// words: a leaf with no row, a row naming words no command answers to, a
/// row twice, a refusal (or a session's or task's door) with nothing said, a
/// streamed job whose leaf takes no `--output-format stream-json` and a
/// relayed one whose leaf does, and a command the shell's exec line refuses
/// (`shell_refusals`) that the door would run. Empty when the law holds; a
/// root with no subcommands is itself a violation.
[[nodiscard]] std::vector<std::string> remote_law_violations(const CLI::App& root);

/// The same law over `rows` in place of the table: how a planted row is
/// shown to be named.
[[nodiscard]] std::vector<std::string> remote_law_violations(const CLI::App& root,
                                                             std::span<const RemoteRow> rows);

}  // namespace apogee::commands
