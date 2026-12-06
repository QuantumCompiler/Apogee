#include "tools/toolsets.h"

#include <array>
#include <chrono>
#include <functional>
#include <map>
#include <system_error>

#include "agent/fetch_url.h"
#include "agent/web_search.h"
#include "agentloop/tool_selection.h"
#include "contracts/layout.h"
#include "platform/platform.h"
#include "tools/consult.h"
#include "tools/delegate.h"
#include "tools/environment.h"
#include "tools/fs.h"
#include "tools/graph_nav.h"
#include "tools/notes.h"
#include "tools/rag_query.h"
#include "tools/shell.h"
#include "tools/todo.h"

namespace apogee::tools {
namespace {

constexpr std::array<std::string_view, 6> kToolsetNames{
    kFsToolset, kShellToolset, kGitToolset, kNotesToolset, kRagToolset, kGraphToolset};

bool disabled(const ToolsetOptions& options, std::string_view toolset) {
    for (const std::string& name : options.disabled) {
        if (name == toolset) {
            return true;
        }
    }
    return false;
}

std::filesystem::path effective_cwd(const ToolsetOptions& options) {
    if (!options.working_directory.empty()) {
        return options.working_directory;
    }
    std::error_code code;
    return std::filesystem::current_path(code);
}

}  // namespace

FsRoot effective_fs_root(const std::filesystem::path& configured) {
    if (!configured.empty()) {
        return FsRoot{configured, true};
    }
    // The folder Apogee was started in (2026-09-25; it was the home
    // directory): a chat started in a project works in that project, and a
    // model cannot read the rest of the home directory without being given
    // it. Nothing in Apogee changes the working directory after startup, so
    // the current one is the launch folder -- and a resumed chat works where
    // it was resumed: the folder is the process's, not the transcript's.
    std::error_code code;
    return FsRoot{std::filesystem::current_path(code), false};
}

std::span<const std::string_view> toolset_names() noexcept {
    return kToolsetNames;
}

std::span<const std::string_view> destructive_tool_names() noexcept {
    // Read once off the definitions: the names held for the program's life,
    // and the views into them.
    static const std::vector<std::string> names = [] {
        agent::ToolRegistry registry;
        register_every_native_tool(registry);
        std::vector<std::string> out;
        for (const std::string& name : registry.names_as_added()) {
            const agent::ToolPermission permission = agent::permission_class(*registry.find(name));
            if (permission == agent::ToolPermission::Edit ||
                permission == agent::ToolPermission::Write) {
                out.push_back(name);
            }
        }
        return out;
    }();
    static const std::vector<std::string_view> views(names.begin(), names.end());
    return views;
}

void register_every_native_tool(agent::ToolRegistry& registry) {
    ToolsetOptions every;
    every.child_processes = true;
    register_native_toolsets(registry, every);
    registry.add(agent::make_fetch_url_tool([](std::string_view) { return agent::FetchResult{}; }));
    registry.add(agent::make_web_search_tool(
        [](const agent::SearchRequest&) { return agent::SearchResponse{}; }, "search.invalid", 1));
    register_todo_tool(registry);
    registry.add(make_consult_tool(nullptr, {}, harness::ConsultLimits{}));
    register_delegate_tool(registry);
}

std::vector<agent::ToolDefinition> native_tool_definitions() {
    agent::ToolRegistry registry;
    register_every_native_tool(registry);
    return registry.tool_definitions();
}

void register_native_toolsets(agent::ToolRegistry& registry, const ToolsetOptions& options) {
    if (!disabled(options, kFsToolset)) {
        register_fs_tools(registry, effective_fs_root(options.fs_root).path, options.read_limit);
    }
    // Shell and git start programs: where this build cannot, they are not
    // offered at all (57k), as web_search is not without an instance.
    if (options.child_processes && !disabled(options, kShellToolset)) {
        register_shell_tool(registry, effective_cwd(options), options.shell_timeout);
    }
    if (options.child_processes && !disabled(options, kGitToolset)) {
        GitOptions git;
        git.timeout = options.git_timeout;
        git.working_directory = effective_cwd(options);
        // The file tools' root bounds a repository the model names (57o).
        git.fs_root = effective_fs_root(options.fs_root).path;
        git.review = options.review;
        git.live_review = options.live_review;
        register_git_tools(registry, git);
    }
    if (!disabled(options, kNotesToolset)) {
        register_notes_tools(registry,
                             options.notes_dir.empty() ? harness::notes_dir() : options.notes_dir);
    }
    if (!disabled(options, kRagToolset)) {
        register_rag_tools(registry, options.harness, options.config);
    }
    if (!disabled(options, kGraphToolset)) {
        // Read-only (27l): ungated, and served by `mcp serve` with the rest.
        register_graph_tools(registry, GraphToolsOptions{.config = options.config, .scope = {}});
    }

    // Set whatever is switched off: fetch_url and MCP tools ride the same
    // registry, and a model with any tool needs the date as much as one
    // with all of them.
    Environment environment;
    environment.working_directory = effective_cwd(options);
    if (options.child_processes && !disabled(options, kShellToolset)) {
        environment.shell = std::string{shell_program()};
    }
    if (!disabled(options, kFsToolset)) {
        environment.fs_root = effective_fs_root(options.fs_root).path;
    }
    // The policy is read off the registry asking (26p), so it names only
    // what that registry holds: fetch_url and web_search are registered
    // beside these, and a read-only agent's copy keeps them.
    registry.set_environment([environment](const agent::ToolRegistry& tools) {
        std::string note = render_environment_note(
            environment, platform::local_date(std::chrono::system_clock::now()));
        if (const std::string policy = render_tool_use_policy(tool_reach(tools)); !policy.empty()) {
            note += "\n\n" + policy;
        }
        // When to hand work off (41e) -- only where `delegate` is registered,
        // so a delegate's own kit, which lacks it, is never told to.
        if (tools.find(agentloop::kDelegateToolName) != nullptr) {
            note += "\n\n" + delegate_policy();
        }
        return note;
    });
}

agent::ToolRegistry with_person_folders(const agent::ToolRegistry& registry,
                                        const PersonFolders& folders, ToolsetOptions base) {
    base.fs_root = folders.files;
    base.working_directory = folders.files;
    base.notes_dir = folders.notes;
    // Only the toolsets that work in a folder are made again; retrieval
    // follows the person through the layout's reach instead.
    base.disabled.emplace_back(kRagToolset);
    base.disabled.emplace_back(kGraphToolset);
    agent::ToolRegistry fresh;
    register_native_toolsets(fresh, base);
    agent::ToolRegistry out;
    out.set_environment(fresh.environment_source());
    for (const std::string& name : registry.names_as_added()) {
        const agent::Tool* tool = registry.find(name);
        if (tool == nullptr) {
            continue;
        }
        const agent::Tool* own = fresh.find(name);
        if (own == nullptr) {
            out.add(*tool);
        } else if (folders.keeps) {
            out.add(*own);
        }
    }
    return out;
}

std::string toolset_of(std::string_view tool) {
    if (tool == agent::kFetchUrlToolName || tool == agent::kWebSearchToolName) {
        return "web";
    }
    if (tool.starts_with("mcp__")) {
        return "mcp";
    }
    // Each native toolset's names, read off the registration itself -- one
    // toolset switched on at a time -- so a tool added to a set is filed
    // under it without a list here to forget.
    static const std::map<std::string, std::string, std::less<>> by_tool = [] {
        std::map<std::string, std::string, std::less<>> out;
        for (const std::string_view toolset : kToolsetNames) {
            ToolsetOptions options;
            // Every set's names, whether or not this build can run them: a
            // tool's toolset is a fact about the tool, not the host (57k).
            options.child_processes = true;
            for (const std::string_view other : kToolsetNames) {
                if (other != toolset) {
                    options.disabled.emplace_back(other);
                }
            }
            for (std::string& name : native_tool_names(options)) {
                out.emplace(std::move(name), std::string{toolset});
            }
        }
        return out;
    }();
    const auto it = by_tool.find(tool);
    return it == by_tool.end() ? std::string{} : it->second;
}

std::string why_not_offered(std::string_view tool, bool child_processes) {
    if (child_processes) {
        return {};
    }
    const std::string toolset = toolset_of(tool);
    if (toolset != kShellToolset && toolset != kGitToolset) {
        return {};
    }
    // The words `check`'s Tools section and `start_child` use (57k).
    return "'" + std::string{tool} + "' is a " + toolset +
           " tool, and this build cannot start other programs on Windows yet, so it offers no "
           "shell or git tools";
}

std::vector<std::string> native_tool_names(const ToolsetOptions& options) {
    agent::ToolRegistry registry;
    register_native_toolsets(registry, options);
    return registry.names();
}

}  // namespace apogee::tools
