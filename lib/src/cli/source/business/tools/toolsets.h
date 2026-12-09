#pragma once

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "agent/tool.h"
#include "contracts/config.h"
#include "harness/harness.h"
#include "platform/child_process.h"
#include "tools/git.h"

/// The native toolsets, registered as one set.
///
/// Every surface that builds tools calls `register_native_toolsets` once;
/// nothing else decides which tools exist. Enablement is `tools.disabled` in
/// the config; safety is the permission gate, which every destructive tool
/// here declares itself into with `writes`.
namespace apogee::tools {

struct ToolsetOptions {
    /// The filesystem sandbox. Empty means the folder Apogee was started in.
    std::filesystem::path fs_root{};
    /// Where the shell runs and where the git walk starts. Empty means the
    /// process's working directory.
    std::filesystem::path working_directory{};
    /// Empty means the layout's `notes/`.
    std::filesystem::path notes_dir{};
    std::chrono::milliseconds shell_timeout{30000};
    std::chrono::milliseconds git_timeout{30000};
    std::size_t read_limit = 64 * 1024;
    /// The review defaults for `git_diff` and `git_log`, set by flags.
    ReviewDefaults review{};
    /// A live review the git tools read at call time instead; see
    /// `GitOptions::live_review`.
    std::shared_ptr<const ReviewDefaults> live_review{};
    /// For the RAG tools' embedder. Null means lexical-only searches.
    const harness::Harness* harness = nullptr;
    /// The RAG tools' collections and the graph tools' graphs (27l) -- must
    /// outlive the registry. Null reads as an empty config.
    const harness::Config* config = nullptr;
    /// Toolsets switched off, by name.
    std::vector<std::string> disabled;
    /// Whether this build can start other programs (57k). Without it no
    /// `run_command`, no git tools, and no shell in the environment note: a
    /// model is never offered a tool that can only fail (25e's rule), and no
    /// one is asked to approve a command that cannot run. The `shell` and
    /// `git` names stay valid toolset names -- the registry lacks them as it
    /// lacks `web_search` without an instance. The platform's answer by
    /// default; a test sets it to see either side on any host.
    bool child_processes = platform::supports_child_processes();
};

/// Where the filesystem tools are sandboxed, and whether the config said so.
struct FsRoot {
    std::filesystem::path path;
    /// `tools.fs_root` set it; otherwise it is the launch folder.
    bool from_config = false;
};

/// `configured` (`tools.fs_root`, already `${ENV}`-expanded) when set, else
/// the folder Apogee was started in. The one answer the toolsets and `check`
/// share.
[[nodiscard]] FsRoot effective_fs_root(const std::filesystem::path& configured);

/// Each native toolset's name, the one spelling: what `tools.disabled`
/// switches off, a suite's `toolset:` pins and `mcp serve`'s profiles (58c)
/// keep or drop.
inline constexpr std::string_view kFsToolset = "fs";
inline constexpr std::string_view kShellToolset = "shell";
inline constexpr std::string_view kGitToolset = "git";
inline constexpr std::string_view kNotesToolset = "notes";
inline constexpr std::string_view kRagToolset = "rag";
inline constexpr std::string_view kGraphToolset = "graph";

/// The toolset names `tools.disabled` accepts, in registration order: fs,
/// shell, git, notes, rag, graph.
[[nodiscard]] std::span<const std::string_view> toolset_names() noexcept;

/// The word of `harness::suite_toolset_names()` a registered tool falls
/// under (27d) -- its native toolset, `web` or `mcp` -- or empty for one none
/// of them names.
[[nodiscard]] std::string toolset_of(std::string_view tool);

/// Why the native tool `tool` is never offered by this build, or empty: a
/// `shell` or `git` tool where no program can be started (57k) -- what a
/// refusal of `--allow`, `--deny`, `/allow` or a task's grant naming it says,
/// rather than that the name is no tool. `child_processes` is the platform's
/// answer by default; a test sets it to see either side on any host.
[[nodiscard]] std::string why_not_offered(
    std::string_view tool, bool child_processes = platform::supports_child_processes());

/// The tools that declare `writes` -- the `permissions:` keys a config may
/// carry, and what the shipped template lists: read off the native
/// definitions whose class is `edit` or `write` (60a), in the order the
/// tools are made, so no list of names is kept beside the tools.
[[nodiscard]] std::span<const std::string_view> destructive_tool_names() noexcept;

/// Registers every native tool into `registry` (60a), for its definitions
/// alone: the native toolsets, the shell and git ones whatever this host can
/// run, and the loop's own -- `fetch_url`, `web_search`, `todo_write`,
/// `consult` and `delegate` -- each over inert parts. Never dispatched.
void register_every_native_tool(agent::ToolRegistry& registry);

/// Every native tool's definition (60a), in name order: the one table ACP's
/// kinds, `check`'s writers and the machine schema's conformance read.
[[nodiscard]] std::vector<agent::ToolDefinition> native_tool_definitions();

/// The names of the tools a set of options would register, in registry order,
/// without registering them -- what `check` and a listing use.
[[nodiscard]] std::vector<std::string> native_tool_names(const ToolsetOptions& options);

void register_native_toolsets(agent::ToolRegistry& registry, const ToolsetOptions& options);

/// A member's own folders for the tools that work in one (63f).
struct PersonFolders {
    /// Where the file tools are sandboxed and the shell and git start:
    /// `people/<id>/files/`.
    std::filesystem::path files{};
    /// Their `notes/`.
    std::filesystem::path notes{};
    /// Whether anything of theirs is kept: a guest's (false) is offered none
    /// of these tools at all.
    bool keeps = true;
};

/// `registry` with its file, shell, git and notes tools bound to a member's
/// own folders (63f): each such tool it holds replaced by the same tool
/// registered over `folders` (with `base`'s limits and switches), every other
/// tool as it was, and the environment note naming their folder. One served
/// registry so serves every person, as the todo board does. A guest's copy
/// holds none of them.
[[nodiscard]] agent::ToolRegistry with_person_folders(const agent::ToolRegistry& registry,
                                                      const PersonFolders& folders,
                                                      ToolsetOptions base);

}  // namespace apogee::tools
