#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "agent/tool.h"

/// What one turn's tools did (APG-34): how many calls ran, how many ended
/// failed, which files the turn changed and which commands it ran -- kept by
/// the loop as it dispatches, so a surface can say a turn that ran no tool
/// changed nothing, rather than leave the answer's own word for it.
///
/// Classified by the registry's own flags, never by a list of names: a file
/// is the target of a call whose tool edits a file (`Tool::edits`, the
/// `edit` permission class, whose target is a path -- `write_file`,
/// `edit_file`, `delete_file`, and a device's own); a command is the target
/// of a call whose ACP kind is `execute` (`run_command`, a device's shell).
namespace apogee::agentloop {

struct TurnTools {
    /// Calls that reached their tool and ran, whatever they returned.
    int ran = 0;
    /// Calls that ended `failed`, as their `tool_call` event says: an error
    /// result, or a call refused unrun -- by the gate, a path outside the
    /// root, a tool that does not exist. A refused call is failed and never
    /// ran.
    int failed = 0;
    /// The files the turn's edit-class calls changed, each once, in the order
    /// first changed: only a call that ran and did not fail.
    std::vector<std::string> files_changed{};
    /// The commands the turn ran, in order: every execute-class call that
    /// ran, a command that exited non-zero included -- it still ran.
    std::vector<std::string> commands{};

    /// Adds `other`'s calls after this one's: a turn's second attempt
    /// (59h's correction) is the same turn.
    void merge(const TurnTools& other);

    friend bool operator==(const TurnTools&, const TurnTools&) = default;
};

/// Counts one dispatched call: `tool` is the registry's tool it named, or
/// null for one that does not exist; `target` what the call named for the
/// gate; `ran` whether it reached its tool; `error` whether it ended failed.
void count_call(TurnTools& tools, const agent::Tool* tool, std::string_view target, bool ran,
                bool error);

/// Whether `registry` offers a tool that can change something -- a writer
/// (`Tool::writes`): the sessions whose turns say what their tools did. A
/// chat with no tools, or only readers, says nothing new.
[[nodiscard]] bool offers_writers(const agent::ToolRegistry& registry);

/// The turn's tools as one short clause, for a surface's end-of-turn line:
/// `no tools ran this turn; no files changed`, or `2 tools ran (1 failed);
/// changed Sources/App.swift; ran swift build`. At most three files and
/// three commands are named, the rest counted.
[[nodiscard]] std::string turn_tools_clause(const TurnTools& tools);

}  // namespace apogee::agentloop
