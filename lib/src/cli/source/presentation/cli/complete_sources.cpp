#include "cli/complete_sources.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <initializer_list>
#include <map>
#include <optional>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "backends/mlx_local.h"
#include "cli/apps_cmd.h"
#include "cli/complete.h"
#include "cli/config_cmd.h"
#include "cli/embed.h"
#include "cli/graph.h"
#include "cli/helpers.h"
#include "cli/models_pull.h"
#include "cli/permissions.h"
#include "cli/provider_offer.h"
#include "cli/providers_cmd.h"
#include "cli/remote_parity.h"
#include "cli/symphonies_cmd.h"
#include "cli/task_cmd.h"
#include "contracts/assets.h"
#include "contracts/cancellation.h"
#include "contracts/collection_name.h"
#include "contracts/config.h"
#include "contracts/config_edit.h"
#include "contracts/host.h"
#include "contracts/layout.h"
#include "contracts/mcp_serve.h"
#include "contracts/paths.h"
#include "contracts/review_skill.h"
#include "knowledge/store.h"
#include "logger/session.h"
#include "models/quantize.h"
#include "models/source_ollama.h"
#include "modelstore/kv_cache.h"
#include "modelstore/mlx_info.h"
#include "modelstore/snapshot.h"
#include "modelstore/store.h"
#include "modelstore/voice_info.h"
#include "operations/backend_fields.h"
#include "operations/collections.h"
#include "operations/knowledge_core.h"
#include "operations/renames.h"
#include "operations/session_export_core.h"
#include "platform/child_process.h"
#include "scope/scope.h"
#include "secrets/devices.h"
#include "secrets/grants.h"
#include "secrets/people.h"
#include "symphony/definition.h"
#include "tasks/ledger.h"
#include "tasks/recipe.h"
#include "tasks/task.h"
#include "tools/toolsets.h"
#include "training/convert.h"
#include "training/datasets.h"
#include "training/kit.h"
#include "training/mlx_convert.h"
#include "training/pipeline.h"
#include "training/python_env.h"
#include "training/regime_specs.h"
#include "training/script_runner.h"
#include "training/store.h"
#include "usage/ledger.h"

namespace apogee::commands {
namespace {

[[nodiscard]] bool has_space(std::string_view text) {
    return text.find_first_of(" \t") != std::string_view::npos;
}

/// The stems of `dir`'s files ending in `suffix`, the suffix removed.
[[nodiscard]] std::vector<std::string> stems(const std::filesystem::path& dir,
                                             std::string_view suffix) {
    std::vector<std::string> out;
    std::error_code code;
    for (const auto& entry : std::filesystem::directory_iterator(dir, code)) {
        const std::string name = entry.path().filename().string();
        if (entry.is_regular_file(code) && name.size() > suffix.size() && name.ends_with(suffix)) {
            out.push_back(name.substr(0, name.size() - suffix.size()));
        }
    }
    return out;
}

/// The store the `models` verbs use: GGUFs under the data directory, and
/// SafeTensors sets under `paths.hf_dir` when the config sets it.
[[nodiscard]] models::StoreRoots store_roots(const harness::Config& config) {
    const std::filesystem::path models = harness::models_dir();
    return models::StoreRoots{
        .models = models,
        .safetensors =
            config.paths.hf_dir.empty()
                ? models
                : std::filesystem::path{harness::expand_env_and_home(config.paths.hf_dir)}};
}

/// One format's models and their handles (`<model>/<format>/<id>`), each
/// model before its handles, the models in the one order (45a).
void push_format(std::vector<std::string>& out,
                 std::vector<std::pair<std::string, std::string>> found) {
    std::vector<std::string> models;
    for (const auto& [model, handle] : found) {
        models.push_back(model);
    }
    order_names(models);
    for (const std::string& model : models) {
        out.push_back(model);
        std::vector<std::string> handles;
        for (const auto& [owner, handle] : found) {
            if (owner == model) {
                handles.push_back(handle);
            }
        }
        order_names(handles);
        out.insert(out.end(), handles.begin(), handles.end());
    }
}

/// What a menu shows beside the store's names (45b): each under its format,
/// a GGUF handle by its file -- the family and quantization its name carries
/// -- and its size.
void note_store(const models::StoreRoots& roots, NameList& list) {
    const auto size_of = [](const std::filesystem::path& file) {
        std::error_code code;
        const std::uintmax_t bytes = std::filesystem::file_size(file, code);
        return code ? std::string{} : " · " + models::mib(static_cast<std::int64_t>(bytes));
    };
    for (const models::StoredSnapshot& stored : models::list_store_snapshots(roots)) {
        list.notes.try_emplace(stored.model, CandidateNote{.group = "SafeTensors"});
        list.notes[models::weights_handle(stored.model, models::kSafetensorsFormat, stored.id)] = {
            .group = "SafeTensors", .description = "a SafeTensors set"};
    }
    for (const models::StoredGguf& stored : models::list_store_ggufs(roots)) {
        list.notes.try_emplace(stored.model, CandidateNote{.group = "GGUF"});
        list.notes[models::weights_handle(stored.model, models::kGgufFormat, stored.id)] = {
            .group = "GGUF", .description = stored.file.filename().string() + size_of(stored.file)};
    }
    for (const models::StoredMlx& stored : models::list_store_mlx(roots)) {
        list.notes.try_emplace(stored.model, CandidateNote{.group = "MLX"});
        list.notes[models::weights_handle(stored.model, models::kMlxFormat, stored.id)] = {
            .group = "MLX", .description = "an MLX directory"};
    }
    for (const models::StoredPipeline& stored : models::list_store_pipelines(roots)) {
        list.notes.try_emplace(stored.model, CandidateNote{.group = "Pipelines"});
        list.notes[models::weights_handle(stored.model, models::kPipelineFormat, stored.id)] = {
            .group = "Pipelines", .description = "a diffusion pipeline"};
    }
    for (const models::StoredVoice& stored : models::list_store_voices(roots)) {
        list.notes.try_emplace(stored.model, CandidateNote{.group = "Voices"});
        list.notes[models::weights_handle(stored.model, models::kVoiceFormat, stored.id)] = {
            .group = "Voices", .description = "a voice model"};
    }
}

/// Models in the store, and each set of their weights by handle
/// (`<model>/<format>/<id>`), for the formats asked -- by format, then name
/// (45a), the formats in `models list`'s order: SafeTensors, GGUF, MLX,
/// pipelines (49a).
[[nodiscard]] std::vector<std::string> stored_models(const models::StoreRoots& roots, bool ggufs,
                                                     bool snapshots, bool mlx = false,
                                                     bool pipelines = false, bool voices = false) {
    std::vector<std::string> out;
    if (snapshots) {
        std::vector<std::pair<std::string, std::string>> found;
        for (const models::StoredSnapshot& stored : models::list_store_snapshots(roots)) {
            found.emplace_back(
                stored.model,
                stored.model + "/" + std::string{models::kSafetensorsFormat} + "/" + stored.id);
        }
        push_format(out, std::move(found));
    }
    if (ggufs) {
        std::vector<std::pair<std::string, std::string>> found;
        for (const models::StoredGguf& stored : models::list_store_ggufs(roots)) {
            found.emplace_back(stored.model, stored.model + "/" + std::string{models::kGgufFormat} +
                                                 "/" + stored.id);
        }
        push_format(out, std::move(found));
    }
    if (mlx) {
        std::vector<std::pair<std::string, std::string>> found;
        for (const models::StoredMlx& stored : models::list_store_mlx(roots)) {
            found.emplace_back(stored.model,
                               models::weights_handle(stored.model, models::kMlxFormat, stored.id));
        }
        push_format(out, std::move(found));
    }
    if (pipelines) {
        std::vector<std::pair<std::string, std::string>> found;
        for (const models::StoredPipeline& stored : models::list_store_pipelines(roots)) {
            found.emplace_back(stored.model, models::weights_handle(
                                                 stored.model, models::kPipelineFormat, stored.id));
        }
        push_format(out, std::move(found));
    }
    if (voices) {
        std::vector<std::pair<std::string, std::string>> found;
        for (const models::StoredVoice& stored : models::list_store_voices(roots)) {
            found.emplace_back(stored.model, models::weights_handle(
                                                 stored.model, models::kVoiceFormat, stored.id));
        }
        push_format(out, std::move(found));
    }
    return out;
}

/// The stored GGUFs no backend points at, by the name `models list` notes
/// under each -- its file's stem; one a backend already has is no new name.
[[nodiscard]] std::vector<std::string> unregistered_gguf_names(const harness::Config& config) {
    std::vector<models::StoredGguf> pointed_at;
    const std::vector<models::StoredGguf> ggufs = models::list_store_ggufs(store_roots(config));
    for (const auto& [name, backend] : config.backends) {
        if (!backend.model_path.empty()) {
            if (const std::optional<models::StoredGguf> stored = models::stored_gguf_at(
                    ggufs, harness::expand_env_and_home(backend.model_path))) {
                pointed_at.push_back(*stored);
            }
        }
    }
    const std::vector<std::string> taken = config.backend_names();
    std::vector<std::string> out;
    for (const models::StoredGguf& stored : ggufs) {
        const std::string stem = stored.file.stem().string();
        const bool registered = std::ranges::any_of(
            pointed_at,
            [&stored](const models::StoredGguf& other) { return other.dir == stored.dir; });
        if (!registered && std::ranges::find(taken, stem) == taken.end()) {
            out.push_back(stem);
        }
    }
    // The stored MLX models the same way, by the name add-backend fills (27b).
    const std::vector<models::StoredMlx> mlx = models::list_store_mlx(store_roots(config));
    for (const models::StoredMlx& stored : mlx) {
        const bool registered = std::ranges::any_of(config.backends, [&stored](const auto& entry) {
            return !entry.second.model_path.empty() &&
                   models::stored_mlx_at({stored},
                                         harness::expand_env_and_home(entry.second.model_path))
                       .has_value();
        });
        const std::string name = models::stored_mlx_name(stored);
        if (!registered && std::ranges::find(taken, name) == taken.end()) {
            out.push_back(name);
        }
    }
    return out;
}

/// The ids of the model the command's first positional names.
[[nodiscard]] NameList weight_ids(const CompletionContext& context, bool ggufs) {
    NameList list;
    if (context.positionals.empty() || context.config == nullptr) {
        list.none = "name the model first";
        return list;
    }
    const models::StoreRoots roots = store_roots(*context.config);
    const models::StoreTarget target =
        models::resolve_store_target(roots, context.positionals.front());
    if (!target.error.empty() || target.outside) {
        return list;
    }
    if (ggufs) {
        for (const models::StoredGguf& stored : models::list_store_ggufs(roots, target.model)) {
            list.names.push_back(stored.id);
        }
    } else {
        for (const models::StoredSnapshot& stored :
             models::list_store_snapshots(roots, target.model)) {
            list.names.push_back(stored.id);
        }
    }
    list.none =
        std::string{"no "} + (ggufs ? "GGUFs" : "SafeTensors sets") + " stored for " + target.model;
    return list;
}

/// The lines `git <arguments>` prints in the working directory, or nothing
/// outside a repository.
[[nodiscard]] std::vector<std::string> git_lines(std::vector<std::string> arguments) {
    platform::ChildCommand command;
    command.program = "git";
    command.arguments = std::move(arguments);
    const training::CommandResult result =
        training::run_command(command, harness::CancellationToken{});
    std::vector<std::string> out;
    if (!result.ok()) {
        return out;
    }
    std::istringstream lines{result.out};
    for (std::string line; std::getline(lines, line);) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (!line.empty()) {
            out.push_back(line);
        }
    }
    return out;
}

/// Whether the set the command's first positional names is a draft head
/// (53i): what `models convert` takes to MLX alone, as a drafter.
[[nodiscard]] bool draft_head_on_line(const CompletionContext& context) {
    if (context.positionals.empty() || context.config == nullptr) {
        return false;
    }
    const SnapshotChoice set =
        choose_snapshot(store_roots(*context.config), context.positionals.front(), {}, true);
    return !set.path.empty() && models::snapshot_draft_head(set.path).has_value();
}

/// Whether the set the command's first positional names is Wan's original
/// layout that `models convert --mlx` takes (53k): whole, with mlx-video
/// installed -- the door's own choice, so what completes is what it accepts.
[[nodiscard]] bool video_set_on_line(const CompletionContext& context) {
    if (context.positionals.empty() || context.config == nullptr) {
        return false;
    }
    const SnapshotChoice set =
        choose_snapshot(store_roots(*context.config), context.positionals.front(), {}, true, true);
    return !set.path.empty() && models::snapshot_wan_layout(set.path).has_value();
}

/// The stored voice model the command's first positional names for an MLX
/// conversion (53m): what `models convert --mlx` takes through mlx-audio --
/// the door's own choice, so what completes is what it accepts.
[[nodiscard]] bool voice_set_on_line(const CompletionContext& context) {
    if (context.positionals.empty() || context.config == nullptr) {
        return false;
    }
    const std::optional<VoiceSetChoice> set =
        locate_voice_set(store_roots(*context.config), context.positionals.front());
    return set.has_value() && !set->path.empty();
}

/// The store's voice models by model then handle, with their notes: each as
/// Kokoro publishes it (50a) and, since 53m, each MLX build of one -- by its
/// record's kind -- which is what `voice say` resolves.
void voice_models(const models::StoreRoots& roots, NameList& list) {
    std::vector<std::pair<std::string, std::string>> found;
    for (const models::StoredVoice& stored : models::list_store_voices(roots)) {
        found.emplace_back(stored.model,
                           models::weights_handle(stored.model, models::kVoiceFormat, stored.id));
    }
    for (const models::StoredMlx& stored : models::list_store_mlx(roots)) {
        if (models::read_mlx_kind(stored.dir).word == models::kMlxVoice) {
            found.emplace_back(stored.model,
                               models::weights_handle(stored.model, models::kMlxFormat, stored.id));
        }
    }
    push_format(list.names, std::move(found));
}

/// The value the line gave the first of `spellings` it holds before the
/// cursor (`-m` and `--model` are kept apart), or empty.
[[nodiscard]] std::string flag_value(const CompletionContext& context,
                                     std::initializer_list<std::string_view> spellings) {
    for (const std::string_view spelling : spellings) {
        if (const auto found = context.flags.find(std::string{spelling});
            found != context.flags.end()) {
            return found->second;
        }
    }
    return {};
}

/// The native tools a session registers on this build under the config --
/// no shell or git tool where no program can be started (57k), none of a
/// toolset `tools.disabled` switches off -- registered as a session
/// registers them: the registration is the test, so no rule is copied. The
/// configured MCP servers' tools are never here: listing them would start
/// the servers.
[[nodiscard]] agent::ToolRegistry native_registry(bool child_processes,
                                                  const std::vector<std::string>& disabled) {
    tools::ToolsetOptions options;
    options.child_processes = child_processes;
    options.disabled = disabled;
    agent::ToolRegistry registry;
    tools::register_native_toolsets(registry, options);
    return registry;
}

/// The writers `registry` holds, in `destructive_tool_names`' order.
[[nodiscard]] std::vector<std::string> writers_in(const agent::ToolRegistry& registry) {
    std::vector<std::string> out;
    for (const std::string_view tool : tools::destructive_tool_names()) {
        if (registry.find(tool) != nullptr) {
            out.emplace_back(tool);
        }
    }
    return out;
}

/// The tools chat-style `--allow` and `--deny` take (`OFFERED_TOOL`): the
/// writers a session's registry holds -- and on `complete`, whose suite pin
/// is fixed for its one run, those the pin keeps on the backend it runs on
/// (`one_shot_backend`), or under `--all-backends` those every backend's pin
/// keeps. A session verb checks its flags against the unpinned registry,
/// since `/suite` and `/model` can move the pin mid-session (CLI-M36).
[[nodiscard]] std::vector<std::string> session_tool_names(const CompletionContext& context,
                                                          const harness::Config& config) {
    const agent::ToolRegistry registry =
        native_registry(context.child_processes, config.tools.disabled);
    if (context.command != std::vector<std::string>{"complete"}) {
        return writers_in(registry);
    }
    if (!context.flags.contains("--all-backends")) {
        return writers_in(pin_toolset(
            registry, config, one_shot_backend(config, flag_value(context, {"-m", "--model"}))));
    }
    std::vector<std::string> kept = writers_in(registry);
    for (const std::string& backend : config.backend_names()) {
        const std::vector<std::string> pinned = writers_in(pin_toolset(registry, config, backend));
        std::erase_if(kept, [&pinned](const std::string& tool) {
            return std::ranges::find(pinned, tool) == pinned.end();
        });
    }
    return kept;
}

/// What `--deny` takes from a closed set (`TOOL_OR_WEBSITE`): the tools
/// chat-style flags take, then each host the gate lists that `name_gated`
/// reads as a website -- by its canonical name, once, a listed name shaped
/// like a tool (`side_door`) included, since the verb takes a known host
/// whatever its shape (CLI-M39). A URL and any other entry the verb refuses
/// are left out; a host no list names is typed (CLI-M36).
[[nodiscard]] std::vector<std::string> tool_or_website_names(const CompletionContext& context,
                                                             const harness::Config& config) {
    std::vector<std::string> names = session_tool_names(context, config);
    const std::vector<std::string> tools = names;
    const std::vector<std::string> listed = listed_hosts(config);
    for (const std::string& entry : listed) {
        const GatedName name = name_gated(entry, tools, listed, true, context.child_processes);
        // Offered by its canonical name only when the verb takes that name as
        // the same website: a listed `write_file.` is a website, but
        // `write_file` names the tool.
        const GatedName offered =
            name.host ? name_gated(name.key, tools, listed, true, context.child_processes)
                      : GatedName{};
        if (name.error.empty() && name.host && offered.host && offered.key == name.key &&
            std::ranges::find(names, name.key) == names.end()) {
            names.push_back(name.key);
        }
    }
    return names;
}

/// What a task's grant takes (`TASK_GRANT_TOOL`): each writer the task's
/// own ceiling (`task_grant_refusal`) leaves unrefused, over the registry
/// `drive` would compose for the line so far -- the backend `task run`
/// chooses from `-m` and `--suite` (`task_chat_backend`), the suite's pin on
/// it, and the agent's policy: `--agent`, else the `--recipe`'s, else none.
/// A filter whose input the config does not know is dropped: completion
/// never errors, and the verb says why (CLI-M36).
[[nodiscard]] NameList task_grant_names(const CompletionContext& context,
                                        const harness::Config& config) {
    NameList list;
    const std::string suite = flag_value(context, {"--suite"});
    harness::Config probe = config;
    if (!suite.empty()) {
        (void)select_suite(probe, suite);  // one it does not name leaves the config's own
    }
    const std::string backend =
        task_chat_backend(config, flag_value(context, {"-m", "--model"}), suite);
    std::string agent_name = flag_value(context, {"--agent"});
    if (agent_name.empty()) {
        if (const std::string recipe = flag_value(context, {"--recipe"}); !recipe.empty()) {
            const tasks::RecipeBook book = tasks::recipe_book(harness::recipes_dir());
            if (const tasks::RecipeEntry* entry = book.find(recipe); entry != nullptr) {
                agent_name = entry->recipe.agent;
            }
        }
    }
    std::optional<harness::AgentConfig> agent;
    if (!agent_name.empty()) {
        agent = harness::resolve_agent(probe, agent_name);
        if (!agent.has_value()) {
            agent_name.clear();
        }
    }
    const agent::ToolRegistry available =
        pin_toolset(native_registry(context.child_processes, probe.tools.disabled), probe, backend);
    const agent::ToolRegistry offered =
        agent.has_value() ? apply_tool_policy(available, agent->tools) : available;
    for (const std::string_view tool : tools::destructive_tool_names()) {
        if (task_grant_refusal(probe, {std::string{tool}}, available, offered, agent_name,
                               agent.has_value() ? &*agent : nullptr, context.child_processes)
                .empty()) {
            list.names.emplace_back(tool);
        }
    }
    // Why nothing is left, by the rule that leaves it so.
    const std::optional<std::vector<std::string>> pinned =
        harness::suite_pins(probe, backend).toolset;
    if (agent.has_value() && writers_in(offered).empty() && !writers_in(available).empty()) {
        list.none = "the agent '" + agent_name +
                    "' runs with tools: " + std::string{harness::to_string(agent->tools)} +
                    ", so a task under it is granted nothing";
    } else if (pinned.has_value() && writers_in(available).empty()) {
        std::string toolsets;
        for (const std::string& toolset : *pinned) {
            toolsets += (toolsets.empty() ? "" : ", ") + toolset;
        }
        list.none = "the suite '" + probe.models.default_suite + "' gives " + backend +
                    (toolsets.empty() ? std::string{" no tools"} : " only " + toolsets);
    } else {
        list.none =
            "every tool that writes is denied by the config or switched off -- a task's grant "
            "is never wider than the config";
    }
    return list;
}

/// Leaves out of a collection or graph kind's names each one the verb
/// would not read as that one name (CLI-M45, ADR 0007): one the read rule
/// refuses (a hand-made `a\b.db` on POSIX), one holding a line break, which
/// a stub would offer as two candidates, and -- unless the line has reached
/// `--` -- one starting with a dash, which the parser would take for a flag.
/// A comma list's split is the protocol's, for every list. Whether any name
/// was there at all is the caller's to say: `none` is for no store.
void drop_misread_names(std::vector<std::string>& names, const CompletionContext& context) {
    std::erase_if(names, [&context](const std::string& name) {
        return harness::name_leaves_folder(name) ||
               name.find_first_of("\r\n") != std::string::npos ||
               (!context.options_ended && name.starts_with('-'));
    });
}

/// A table of words a kind of entry's `mcp_serve:` may list, as names.
[[nodiscard]] std::vector<std::string> table_words(std::span<const std::string_view> words) {
    return {words.begin(), words.end()};
}

/// The number the line gave `spelling`, or none -- a word that is not one is
/// the parser's to refuse.
[[nodiscard]] std::optional<std::size_t> count_flag(const CompletionContext& context,
                                                    std::string_view spelling) {
    const auto given = context.flags.find(std::string{spelling});
    if (given == context.flags.end()) {
        return std::nullopt;
    }
    std::size_t value = 0;
    const std::string& text = given->second;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

/// What `graph build --mcp-serve` takes (`SERVED_GRAPH_CALL`, CLI-M64):
/// `update` for the graph the line names -- the first positional, else
/// `--graph` -- where the verb's own rules leave it (`graph_build_refusal`,
/// with whether `--source` is on the line), else nothing and those rules'
/// words. A line naming no graph yet offers the table's word: the verb
/// judges the graph the line goes on to name.
[[nodiscard]] NameList served_graph_calls(const CompletionContext& context,
                                          const harness::Config& config) {
    NameList list;
    const std::string name = !context.positionals.empty() ? context.positionals.front()
                                                          : flag_value(context, {"--graph"});
    if (name.empty()) {
        list.names = table_words(harness::mcp_serve_graph_names());
        return list;
    }
    list.none = graph_build_refusal(config, name, context.flags.contains("--source"),
                                    std::vector<std::string>{std::string{harness::kServedUpdate}});
    if (list.none.empty()) {
        list.names.emplace_back(harness::kServedUpdate);
    }
    return list;
}

/// What `embed ingest --mcp-serve` takes (`SERVED_COLLECTION_CALL`,
/// CLI-M64): `ingest` for the collection the line names, as the run would
/// leave it -- the write the verb plans (`ingest_write` with the line's
/// chunking, through `plan_collection_write`), then the embedder's own word
/// on that entry (`ingest_embedder_answer`, `collection_embedder_probe`,
/// which builds that one provider). A plan the verb refuses says its words;
/// an embedder that bills, or cannot be asked, says the rule's. A line
/// naming no collection yet offers the table's word.
[[nodiscard]] NameList served_collection_calls(const CompletionContext& context,
                                               const harness::Config& config) {
    NameList list;
    if (context.positionals.empty()) {
        list.names = table_words(harness::mcp_serve_collection_names());
        return list;
    }
    const std::string& name = context.positionals.front();
    const CollectionWrite write = ingest_write(
        name, &config, context.config_path,
        ingest_chunking(config.find_embedding(name), count_flag(context, "--chunk-size"),
                        count_flag(context, "--chunk-overlap")));
    if (const CollectionWritePlan plan = plan_collection_write(write); plan.refused()) {
        list.none = plan.words;
        return list;
    }
    const CollectionEmbedderAnswer answer =
        ingest_embedder_answer(config, write, collection_embedder_probe(context.config_path));
    if (answer.eligible()) {
        list.names.emplace_back(harness::kServedIngest);
    } else {
        list.none = harness::mcp_serve_collection_ineligible(name, answer.embedder, answer.metered,
                                                             answer.unknown);
    }
    return list;
}

/// What `config set-backend --mcp-serve` takes (`SERVED_BACKEND_CALL`,
/// CLI-M64): `complete` for the backend the line names, as the line's other
/// field flags before the cursor would leave its entry (`backend_as_edited`,
/// over the file's text, in the verb's order), where 54b's rule
/// (`backend_serve_refusal`) leaves it -- its one provider built through
/// `provider_metered_probe` -- else nothing and the rule's words. An entry
/// the line's edits leave unreadable cannot be asked, and unknown counts as
/// billed. A line naming no backend yet offers the table's word.
[[nodiscard]] NameList served_backend_calls(const CompletionContext& context,
                                            const harness::Config& config) {
    NameList list;
    if (context.positionals.empty()) {
        list.names = table_words(harness::mcp_serve_tool_names());
        return list;
    }
    const std::string& name = context.positionals.front();
    const std::vector<std::string> calls{std::string{harness::kServedComplete}};
    try {
        // The fields the line sets, keyed as the verb keys them -- so
        // applied in its order -- the listing itself left out: it is the
        // word under the cursor.
        std::map<std::string, std::string> fields;
        for (const std::string_view field : harness::backend_editable_fields()) {
            const auto given = context.flags.find(set_backend_flag(field));
            if (field != "mcp_serve" && given != context.flags.end()) {
                fields.emplace(field, given->second);
            }
        }
        std::vector<BackendFieldEdit> edits;
        for (const auto& [field, value] : fields) {
            edits.push_back({.field = field, .value = value});
        }
        const harness::Config judged =
            edits.empty() || context.config_path.empty()
                ? config
                : backend_as_edited(
                      harness::read_config_file(harness::config_edit_target(context.config_path)),
                      name, edits);
        list.none =
            backend_serve_refusal(judged, name, calls, provider_metered_probe(context.config_path));
    } catch (const std::exception& e) {
        list.none = harness::mcp_serve_ineligible(name, calls, true, e.what());
    }
    if (list.none.empty()) {
        list.names = calls;
    }
    return list;
}

[[nodiscard]] std::vector<std::string> kit_names() {
    std::vector<std::string> out;
    for (const harness::BundledKit& kit : harness::bundled_kits()) {
        out.emplace_back(kit.name);
    }
    for (const training::KitSummary& kit : training::list_kits(harness::training_kits_dir())) {
        out.push_back(kit.name);
    }
    return out;
}

}  // namespace

NameList list_names(std::string_view kind, const CompletionContext& context) {
    const harness::Config empty;
    const harness::Config& config = context.config != nullptr ? *context.config : empty;
    NameList list;

    if (kind == kCollectionValue || kind == kCollectionListValue) {
        list.names = collection_names();
        if (list.names.empty()) {
            list.none = "none yet -- 'apogee embed ingest <name> <path>' makes one";
        }
        drop_misread_names(list.names, context);
    } else if (kind == kGraphValue) {
        list.names = config.graph_names();
        for (std::string& name : collection_names()) {
            list.names.push_back(std::move(name));
        }
        if (list.names.empty()) {
            list.none = "no named graphs or collections yet";
        }
        drop_misread_names(list.names, context);
    } else if (kind == kModelSuiteValue) {
        list.names = config.suite_names();
        list.none = "no suites -- 'apogee config add-suite' makes one";
    } else if (kind == kModelSuiteOrOffValue) {
        list.names = config.suite_names();
        list.names.emplace_back(harness::kSuiteOff);
    } else if (kind == kNamedGraphValue) {
        list.names = config.graph_names();
        list.none = "no named graphs -- 'apogee config add-graph' makes one";
    } else if (kind == kSourcedGraphValue) {
        for (const auto& [name, graph] : config.graphs) {
            if (graph_updatable(graph)) {
                list.names.push_back(name);
            }
        }
        list.none =
            "no named graph has source trees -- 'apogee graph build --source <dir> --graph "
            "<name>' adds one";
    } else if (kind == kAgentValue) {
        for (const harness::NamedAgent& agent : harness::all_agents(config)) {
            list.names.push_back(agent.name);
        }
    } else if (kind == kChatValue) {
        for (const logger::Session& session : logger::list_sessions()) {
            // What `chats list` shows of it, for a menu (45b).
            const std::string said = session.updated_at.substr(0, 10) + " · " +
                                     std::to_string(session.turns) +
                                     (session.turns == 1 ? " turn" : " turns");
            list.names.push_back(session.chat_id);
            list.notes[session.chat_id] = {.group = {},
                                           .description = session.display_name() + " · " + said};
            // A name with a space cannot be one word on a command line.
            if (!session.custom_name.empty() && !has_space(session.custom_name)) {
                list.names.push_back(session.custom_name);
                list.notes[session.custom_name] = {.group = {},
                                                   .description = session.chat_id + " · " + said};
            }
        }
        list.none = "no saved conversations yet";
        list.as_listed = true;  // newest first (45a), never alphabetical
    } else if (kind == kServerValue) {
        list.names = config.mcp_server_names();
        list.none = "no MCP servers configured -- 'apogee mcp create'";
    } else if (kind == kDatasetValue || kind == kDatasetNameValue) {
        for (const training::DatasetInfo& dataset :
             training::DatasetStore{harness::training_datasets_dir()}.list()) {
            // A listed file the read rule refuses (`back\slash`, a
            // `...jsonl` listed as `..`) is one both verbs refuse (CLI-M55).
            if (training::dataset_read_error(dataset.name).empty()) {
                list.names.push_back(dataset.name);
            }
        }
        // `train run --dataset` also takes a `.jsonl` path; `datasets info`
        // and `delete` take a name only, so no file names there -- and their
        // positional reads a dash-led word as a flag until `--`.
        list.paths = kind == kDatasetValue;
        if (kind == kDatasetNameValue) {
            drop_misread_names(list.names, context);
        }
    } else if (kind == kStagedExportValue) {
        list.names = staged_exports();
        list.none = "no staged exports -- 'apogee datasets export' stages one";
        drop_misread_names(list.names, context);
    } else if (kind == kKitValue) {
        list.names = kit_names();
        list.paths = true;
    } else if (kind == kSuiteValue) {
        list.names = stems(harness::training_suites_dir(), ".jsonl");
        for (std::string& name : stems(harness::training_datasets_dir(), ".eval.jsonl")) {
            list.names.push_back(std::move(name));
        }
        for (std::string& name : kit_names()) {
            list.names.push_back(std::move(name));
        }
        list.paths = true;
    } else if (kind == kRunValue) {
        for (const training::RunSummary& run :
             training::TrainingStore{harness::training_dir()}.list_runs()) {
            list.names.push_back(run.id);
        }
        list.none = "no training runs yet -- 'apogee train run'";
    } else if (kind == kPipelineRunValue) {
        for (const training::PipelineSummary& run :
             training::TrainingStore{harness::training_dir()}.list_pipelines()) {
            list.names.push_back(run.id);
        }
        list.none = "no pipeline runs yet -- 'apogee train pipeline run'";
    } else if (kind == kResumablePipelineRunValue) {
        // The runs `pipeline status` lists, each read as resume reads it and
        // held to resume's own test: no live holder (57g), not complete, no
        // cycle pass (57h), its snapshot still there.
        const training::TrainingStore store{harness::training_dir()};
        for (const training::PipelineSummary& run : store.list_pipelines()) {
            std::string unread;
            const std::optional<training::PipelineRunManifest> manifest =
                store.get_pipeline(run.id, unread);
            if (manifest.has_value() && unread.empty() &&
                training::resume_refusal(*manifest, harness::training_dir()).empty()) {
                list.names.push_back(run.id);
            }
        }
        list.none =
            "no pipeline run 'train pipeline resume' takes -- 'apogee train pipeline status' "
            "shows where each stands";
    } else if (kind == kTaskValue) {
        for (const tasks::Task& task : tasks::list_tasks(harness::tasks_dir())) {
            list.names.push_back(task.id);
        }
        list.none = "no tasks yet -- 'apogee task run'";
    } else if (kind == kHaltableTaskValue || kind == kCancellableTaskValue) {
        // The ledgers `task list` reads -- the read the TASK kind makes --
        // each held to the verb's own test.
        const tasks::Request request =
            kind == kHaltableTaskValue ? tasks::Request::Halt : tasks::Request::Cancel;
        for (const tasks::Task& task : tasks::list_tasks(harness::tasks_dir())) {
            if (task_stoppable(task, request, tasks::task_running(harness::tasks_dir(), task.id))) {
                list.names.push_back(task.id);
            }
        }
        list.none = "no task 'task " + std::string{tasks::to_string(request)} +
                    "' takes -- 'apogee task list' shows where each stands";
    } else if (kind == kResumableTaskValue) {
        // The same ledgers, held to resume's own test from the folder TAB
        // runs in -- the one `task resume` compares against.
        std::error_code code;
        const std::filesystem::path here = std::filesystem::current_path(code);
        if (!code) {
            for (const tasks::Task& task : tasks::list_tasks(harness::tasks_dir())) {
                if (task_resume_refusal(task, here).empty()) {
                    list.names.push_back(task.id);
                }
            }
        }
        list.none =
            "no task resumes here -- one that is not finished, in the folder it was started in";
    } else if (kind == kSymphonyValue || kind == kSymphonyNameValue) {
        for (const symphony::Definition& definition :
             symphony::catalog(config, harness::symphonies_dir()).definitions) {
            list.names.push_back(definition.spec.name);
        }
        // `edit` takes a name alone: a spec file is edited in place.
        list.paths = kind == kSymphonyValue;
    } else if (kind == kSymphonyStageValue || kind == kSymphonyStageCapValue ||
               kind == kSymphonyStageSchemaValue) {
        // The stages the verb would make from the line, by its own reading
        // (APG-32); a setting written NAME=VALUE offered up to its `=`.
        const std::string suffix = kind == kSymphonyStageValue ? "" : "=";
        for (const std::string& name :
             create_stage_names(context.given, config, harness::symphonies_dir())) {
            list.names.push_back(name + suffix);
        }
        list.as_listed = true;  // play order
        list.none = "no stage yet -- give --stage or --play first";
    } else if (kind == kRecipeValue) {
        for (const tasks::RecipeEntry& entry : tasks::recipe_book(harness::recipes_dir()).recipes) {
            list.names.push_back(entry.recipe.name);
        }
        list.none = "no recipes -- 'apogee check --fix' seeds the shipped ones";
    } else if (kind == kReviewSkillValue) {
        for (const harness::ReviewSkillEntry& entry :
             harness::review_skill_book(harness::review_skills_dir()).skills) {
            list.names.push_back(entry.skill.name);
        }
        list.none = "no review skills -- 'apogee check --fix' seeds the shipped ones";
    } else if (kind == kDeviceValue) {
        // The registry beside the config, read as `devices list` reads it:
        // names only, never a hash (59a).
        if (!context.config_path.empty()) {
            const secrets::DeviceRegistry registry{secrets::devices_path(context.config_path)};
            for (const secrets::DeviceView& device : registry.list()) {
                // A name with a space cannot be one word on a command line.
                if (!has_space(device.name)) {
                    list.names.push_back(device.name);
                }
            }
        }
        list.none = "no paired devices -- 'apogee devices pair' pairs one";
    } else if (kind == kPairedDeviceValue) {
        // A device the owner may mark (62g): never an app's row.
        if (!context.config_path.empty()) {
            const secrets::DeviceRegistry registry{secrets::devices_path(context.config_path)};
            for (const secrets::DeviceView& device : registry.list()) {
                if (!device.is_app() && !has_space(device.name)) {
                    list.names.push_back(device.name);
                }
            }
        }
        list.none = "no paired devices -- 'apogee devices pair' pairs one";
    } else if (kind == kAppValue) {
        // The registry's apps (59f), by name, as `apps list` reads them.
        if (!context.config_path.empty()) {
            const secrets::DeviceRegistry registry{secrets::devices_path(context.config_path)};
            for (const secrets::DeviceView& app : registry.list()) {
                if (app.is_app() && !has_space(app.name)) {
                    list.names.push_back(app.name);
                }
            }
        }
        list.none = "no paired apps -- 'apogee apps pair --name NAME' pairs one";
    } else if (kind == kPendingPairingValue) {
        // The codes still waiting (62h), by id alone -- never a code.
        if (!context.config_path.empty()) {
            const secrets::DeviceRegistry registry{secrets::devices_path(context.config_path)};
            for (const secrets::PendingView& pending : registry.pairings()) {
                if (pending.state == secrets::kPairingWaiting) {
                    list.names.push_back(pending.id);
                }
            }
        }
        list.none = "no pairing is waiting -- 'apogee devices pair' begins one";
    } else if (kind == kPersonValue || kind == kMemberValue || kind == kPersonOrAllValue ||
               kind == kUsagePersonValue) {
        // The people (63a): `owner`, then each member, as `people list`
        // names them -- and, for the owner's metadata reads, `all` (63b);
        // for `usage`, `anonymous` too (63c). A verb that refuses the owner
        // (`people remove`, `people access`) is offered the members alone.
        if (kind == kPersonOrAllValue || kind == kUsagePersonValue) {
            list.names.emplace_back("all");
        }
        if (kind != kMemberValue) {
            list.names.emplace_back(secrets::kOwnerWord);
        }
        if (kind == kUsagePersonValue) {
            list.names.emplace_back(usage::kAnonymousPerson);
        }
        if (!context.config_path.empty()) {
            const secrets::PeopleRegistry people{secrets::people_path(context.config_path)};
            for (const secrets::Person& person : people.list()) {
                if (!has_space(person.name)) {
                    list.names.push_back(person.name);
                }
            }
        }
        if (kind == kMemberValue) {
            list.none = "no members -- 'apogee people add NAME' adds one";
        }
    } else if (kind == kScopeItemValue) {
        // Each part of a scope from live state (59f): the backends serve
        // could serve, the collections, the classes, the command families
        // an app may be granted, and the kinds of task.
        for (const auto& [name, entry] : config.backends) {
            if (!harness::is_vendor_cli(entry.type)) {
                list.names.push_back("backend:" + name);
            }
        }
        for (const auto& [name, embedding] : config.embeddings) {
            list.names.push_back("collection:" + name);
        }
        for (const std::string& tool_class : scope::tool_classes()) {
            list.names.push_back("tools:" + tool_class);
        }
        std::vector<std::string> families;
        for (const RemoteRow& row : remote_rows()) {
            const std::string words{row.words};
            const std::string family = words.substr(0, words.find(' '));
            if (row.kind != httpserver::DoorKind::Refused &&
                row.kind != httpserver::DoorKind::Administer &&
                std::ranges::find(scope::never_an_apps_families(), family) ==
                    scope::never_an_apps_families().end() &&
                std::ranges::find(families, family) == families.end()) {
                families.push_back(family);
            }
        }
        for (const std::string& family : families) {
            list.names.push_back("command:" + family);
        }
        list.names.emplace_back("task:goal");
        for (const tasks::RecipeEntry& entry : tasks::recipe_book(harness::recipes_dir()).recipes) {
            list.names.push_back("task:recipe:" + entry.recipe.name);
        }
        for (const auto& [name, agent] : config.agents) {
            list.names.push_back("task:agent:" + name);
        }
    } else if (kind == kReviewTargetValue) {
        for (const auto& [name, target] : config.review_targets) {
            list.names.push_back(name);
        }
        list.none = "no review targets -- 'apogee review targets add' adds one";
    } else if (kind == kSymphonyEntryValue) {
        for (const auto& [name, spec] : config.symphonies) {
            list.names.push_back(name);
        }
        list.none =
            "no symphonies in the config -- a starter or a spec file has no entry to delete";
    } else if (kind == kPipelineValue) {
        for (const auto& [name, spec] : config.training.pipelines) {
            list.names.push_back(name);
        }
        list.paths = true;
    } else if (kind == kRegimeValue) {
        // Every regime a run can name (42a): the config's entries, the specs
        // under training/regimes/, the shipped ones.
        for (const training::RegimeEntry& entry :
             training::regime_book(config, harness::training_regimes_dir()).regimes) {
            list.names.push_back(entry.spec.name);
        }
        list.paths = true;
    } else if (kind == kModelValue) {
        list.names = stored_models(store_roots(config), true, true, true, true, true);
        list.none = "the model store is empty -- 'apogee models pull'";
        list.as_listed = true;  // by format, then name (45a)
        note_store(store_roots(config), list);
    } else if (kind == kModelNameValue) {
        // A model by the name its backends share (the user's request), as the
        // BACKEND column shows them without their level.
        list.names = model_names(config, store_roots_of(config));
        list.none = "no models -- 'apogee models pull' stores one";
    } else if (kind == kSnapshotValue) {
        list.names = stored_models(store_roots(config), false, true);
        // And with --mlx, the voice models mlx-audio converts where it is
        // installed (53m) -- what `models convert --mlx` takes.
        if (context.flags.contains("--mlx") && installed_mlx_audio()) {
            for (std::string& name :
                 stored_models(store_roots(config), false, false, false, false, true)) {
                if (std::ranges::find(list.names, name) == list.names.end()) {
                    list.names.push_back(std::move(name));
                }
            }
        }
        list.paths = true;
        list.as_listed = true;
        note_store(store_roots(config), list);
    } else if (kind == kGgufValue) {
        list.names = stored_models(store_roots(config), true, false);
        list.paths = true;
        list.as_listed = true;
        note_store(store_roots(config), list);
    } else if (kind == kBackendOrWeightsValue) {
        // The configured first, then the store's weights by format (45a).
        list.names = config.backend_names();
        order_names(list.names);
        for (const std::string& name :
             stored_models(store_roots(config), true, true, true, true, true)) {
            if (name.find('/') != std::string::npos) {
                list.names.push_back(name);  // a handle; a bare model name is no weights
            }
        }
        list.none = "no backends configured and the model store is empty";
        list.as_listed = true;
    } else if (kind == kModelOrBackendValue) {
        // The configured backends that point into the store first, then the
        // store by format (45a).
        const models::StoreRoots roots = store_roots(config);
        const std::vector<models::StoredGguf> ggufs = models::list_store_ggufs(roots);
        const std::vector<models::StoredMlx> mlx = models::list_store_mlx(roots);
        for (const auto& [name, backend] : config.backends) {
            if (backend.model_path.empty()) {
                continue;
            }
            const std::string path = harness::expand_env_and_home(backend.model_path);
            if (models::stored_gguf_at(ggufs, path).has_value() ||
                models::stored_mlx_at(mlx, path).has_value()) {
                list.names.push_back(name);
            }
        }
        order_names(list.names);
        for (std::string& name : stored_models(roots, true, true, true, true, true)) {
            list.names.push_back(std::move(name));
        }
        list.none = "the model store is empty -- 'apogee models pull'";
        list.as_listed = true;
    } else if (kind == kVideoPipelineValue) {
        // The store's video models, by model then handle: its pipelines
        // (49c) and, since 53l, its MLX video models -- by their records'
        // kind -- which is what the resolver takes.
        const models::StoreRoots roots = store_roots(config);
        std::vector<std::pair<std::string, std::string>> found;
        for (const models::StoredPipeline& stored : models::list_store_pipelines(roots)) {
            found.emplace_back(stored.model, models::weights_handle(
                                                 stored.model, models::kPipelineFormat, stored.id));
        }
        for (const models::StoredMlx& stored : models::list_store_mlx(roots)) {
            if (models::read_mlx_kind(stored.dir).word == models::kMlxVideo) {
                found.emplace_back(stored.model, models::weights_handle(
                                                     stored.model, models::kMlxFormat, stored.id));
            }
        }
        push_format(list.names, std::move(found));
        list.none =
            "no pipeline or MLX video model in the store -- 'apogee models pull <owner>/<repo>' "
            "stores a pipeline";
        list.as_listed = true;
        note_store(roots, list);
    } else if (kind == kVoiceModelValue) {
        // The store's voice models, by model then handle (50a) -- and their
        // MLX builds (53m).
        voice_models(store_roots(config), list);
        list.none = "no voice model in the store -- 'apogee models pull hexgrad/Kokoro-82M'";
        list.as_listed = true;
        note_store(store_roots(config), list);
    } else if (kind == kRegisterLevelValue) {
        // Each engine's own (M16): what `--mlx`, earlier on the line, chose --
        // and none for a draft head, which registers as nothing (53i).
        if (draft_head_on_line(context)) {
            list.none = "a draft head's MLX build is a drafter, which no backend runs";
            return list;
        }
        // Nor Wan's original layout, whose MLX build is a video model (53k).
        if (context.flags.contains("--mlx") && video_set_on_line(context)) {
            list.none = "Wan's original layout's MLX build is a video model, which no backend runs";
            return list;
        }
        // Nor a voice model, whose MLX build is a voice model (53m).
        if (context.flags.contains("--mlx") && voice_set_on_line(context)) {
            list.none = "a voice model's MLX build is a voice model, which no backend runs";
            return list;
        }
        list.names = context.flags.contains("--mlx") ? training::mlx_precision_names()
                                                     : models::quant_type_names();
    } else if (kind == kMlxModelTypeValue) {
        // M15: the types the converter the line's set routes to builds, read
        // from its files -- mlx-vlm's for a set with towers, unless
        // --text-only came earlier on the line (53f); mlx-lm's otherwise.
        training::MlxConverterKind converter = training::MlxConverterKind::MlxLm;
        if (!context.positionals.empty() && context.config != nullptr) {
            if (draft_head_on_line(context)) {
                // A draft head converts as the drafter its config names (53i):
                // the flag is refused on one, so nothing is offered.
                list.none =
                    "a draft head converts as the drafter its config.json names -- "
                    "--model-type does not apply";
                return list;
            }
            if (video_set_on_line(context)) {
                // mlx-video converts Wan's original layout by its own config
                // (53k): the flag is refused on one.
                list.none =
                    "mlx-video converts Wan's original layout by its own config.json -- "
                    "--model-type does not apply";
                return list;
            }
            if (voice_set_on_line(context)) {
                // mlx-audio converts a voice model as Kokoro (53m): the flag
                // is refused on one.
                list.none =
                    "mlx-audio converts a voice model as Kokoro -- --model-type does not "
                    "apply";
                return list;
            }
            const SnapshotChoice set =
                choose_snapshot(store_roots(*context.config), context.positionals.front());
            if (!set.path.empty()) {
                converter = mlx_route(set.path, context.flags.contains("--text-only")).converter;
            }
        }
        list.names = training::mlx_model_types(training::find_site_package(
            harness::training_venv_dir(), training::mlx_converter_package(converter)));
        list.none = "no " + std::string{training::to_string(converter)} +
                    " in Apogee's Python environment -- 'apogee train setup --with " +
                    std::string{training::to_string(training::mlx_converter_set(converter))} + "'";
    } else if (kind == kDrafterValue) {
        // 53i: the store's drafters the entry on the line pairs with -- its
        // model, or the one `--model-path` gives it on the same line -- asked
        // as the editor asks (`probe_mlx_draft`), so none offered is refused.
        list.paths = true;
        list.as_listed = true;
        const harness::BackendConfig* entry =
            context.positionals.empty() ? nullptr
                                        : config.find_backend(context.positionals.front());
        const auto moved = context.flags.find("--model-path");
        const std::string base = moved != context.flags.end() ? moved->second
                                 : entry != nullptr           ? entry->model_path
                                                              : std::string{};
        if (base.empty()) {
            list.none = "name an mlx backend over a model first -- its drafter runs beside it";
            return list;
        }
        const std::filesystem::path base_dir{harness::expand_env_and_home(base)};
        const backends::MlxHost host = backends::MlxHost::current();
        const models::StoreRoots roots = store_roots(config);
        for (const models::StoredMlx& stored : models::list_store_mlx(roots)) {
            if (models::read_mlx_drafter(stored.dir).has_value() &&
                backends::probe_mlx_draft(base_dir, stored.dir.string(), host).pairs()) {
                const std::string handle =
                    models::weights_handle(stored.model, models::kMlxFormat, stored.id);
                list.names.push_back(handle);
                list.notes[handle] = {.group = "MLX", .description = "a drafter"};
            }
        }
        list.none = "no stored drafter pairs with " + base_dir.filename().string() +
                    " -- 'apogee models convert <its draft head> --mlx' makes one";
    } else if (kind == kVoiceValue) {
        // Every voice the store's voice models carry, each with its language
        // -- and since 53m every voice their MLX builds carry.
        const models::StoreRoots roots = store_roots(config);
        std::vector<models::VoicePack> voices;
        for (const models::StoredVoice& stored : models::list_store_voices(roots)) {
            for (models::VoicePack& voice : models::read_voice_info(stored.dir).voices) {
                voices.push_back(std::move(voice));
            }
        }
        for (const models::StoredMlx& stored : models::list_store_mlx(roots)) {
            if (models::read_mlx_kind(stored.dir).word == models::kMlxVoice) {
                for (models::VoicePack& voice : models::read_mlx_voice_info(stored.dir).voices) {
                    voices.push_back(std::move(voice));
                }
            }
        }
        for (const models::VoicePack& voice : voices) {
            if (std::ranges::find(list.names, voice.name) == list.names.end()) {
                list.names.push_back(voice.name);
                list.notes[voice.name] = {.group = voice.language, .description = {}};
            }
        }
        std::ranges::sort(list.names);
        list.none = "no voice model in the store -- its voices complete here once one is";
    } else if (kind == kNewBackendValue) {
        list.names = unregistered_gguf_names(config);
    } else if (kind == kSnapshotIdValue) {
        list = weight_ids(context, false);
    } else if (kind == kGgufIdValue) {
        list = weight_ids(context, true);
    } else if (kind == kConvertPrecisionValue) {
        // `--mlx` after `--type` cannot be seen: the line is read up to the
        // cursor.
        // A draft head converts with --mlx alone (53i): its precisions only.
        // Wan's original layout, whole with mlx-video installed, takes the
        // precisions mlx-video's converter writes (53k).
        if (context.flags.contains("--mlx") && video_set_on_line(context)) {
            list.names = training::mlx_precision_names(training::MlxConverterKind::MlxVideo);
        } else if (context.flags.contains("--mlx") || draft_head_on_line(context)) {
            list.names = training::mlx_precision_names();
        } else {
            list.names = training::converter_out_types();
        }
    } else if (kind == kPullRefValue) {
        for (const models::OllamaEntry& entry : models::list_store(models::ollama_store_root())) {
            list.names.push_back(entry.ref);
        }
    } else if (kind == kRecordValue) {
        const auto db = context.flags.find("--db");
        const std::string name =
            knowledge_collection(config, db == context.flags.end() ? "" : db->second);
        const std::filesystem::path path = collection_path(name);
        std::error_code code;
        // Never a `--db` written as a path (CLI-M45): opening writes the
        // schema into whatever it opens.
        if (!harness::name_leaves_folder(name) &&
            std::filesystem::is_regular_file(path, code)) {  // opening would create it
            for (const knowledge::Record& record : knowledge::Store{path, {}}.list()) {
                list.names.push_back(record.id);
            }
        }
        list.none = "no records in '" + name + "' yet -- 'apogee knowledge capture'";
    } else if (kind == kGitRefValue) {
        list.names = git_lines({"for-each-ref", "--format=%(refname:short)", "refs/heads",
                                "refs/remotes", "refs/tags"});
        list.none = "not in a git repository";
    } else if (kind == kGitRemoteValue) {
        list.names = git_lines({"remote"});
        list.none = "no remotes, or not in a git repository";
    } else if (kind == kConfigKeyValue) {
        list.names = config_keys(config);
    } else if (kind == kToolValue) {
        for (const std::string_view tool : tools::destructive_tool_names()) {
            list.names.emplace_back(tool);
        }
    } else if (kind == kOfferedToolValue) {
        list.names = session_tool_names(context, config);
    } else if (kind == kToolOrWebsiteValue) {
        list.names = tool_or_website_names(context, config);
    } else if (kind == kGrantValue) {
        // `people grants [NAME] --forget` (63d): the named member's tools --
        // never a website, which only its person forgets by name -- or, no
        // member named, the owner's own, websites too.
        std::string whose{secrets::kOwnerWord};
        bool own = true;
        if (!context.positionals.empty() && !secrets::is_owner_word(context.positionals.front())) {
            const secrets::PeopleRegistry people{secrets::people_path(context.config_path)};
            const std::optional<secrets::Person> person =
                people.by_name(context.positionals.front());
            whose = person.has_value() ? person->id : std::string{};
            own = false;
        }
        if (!context.config_path.empty() && !whose.empty()) {
            const secrets::GrantsStore store{secrets::grants_path(context.config_path, whose)};
            const secrets::PersonGrants grants = store.load();
            for (const secrets::Grant& grant : grants.tools) {
                list.names.push_back(grant.name);
            }
            if (own) {
                for (const secrets::Grant& grant : grants.hosts) {
                    list.names.push_back(grant.name);
                }
            }
        }
        list.none = "no standing answers to forget";
    } else if (kind == kTaskGrantToolValue) {
        list = task_grant_names(context, config);
    } else if (kind == kAllowedHostValue) {
        // What `delete-allowed-host` removes, by its own match
        // (`allowed_host_matches`, CLI-M40): a host offered canonical, once,
        // for every spelling of it (CLI-M36), and a malformed entry as
        // written, which the verb removes by that spelling. Each name is
        // held to the verb's predicate, so the offer cannot drift from what
        // the verb takes (ADR 0007). An empty entry is no word a shell can
        // insert.
        const std::vector<std::string>& entries = config.tools.allowed_hosts;
        for (const std::string& entry : entries) {
            std::string name = harness::canonical_host(entry).value_or(entry);
            if (!name.empty() && !harness::allowed_host_matches(entries, name).empty() &&
                std::ranges::find(list.names, name) == list.names.end()) {
                list.names.push_back(std::move(name));
            }
        }
        list.none = entries.empty()
                        ? "no allowed hosts yet -- 'apogee config add-allowed-host'"
                        : "no entry to offer -- each one left is empty, and 'apogee check' "
                          "names it";
    } else if (kind == kServedGraphCallValue) {
        list = served_graph_calls(context, config);
    } else if (kind == kServedCollectionCallValue) {
        list = served_collection_calls(context, config);
    } else if (kind == kServedBackendCallValue) {
        list = served_backend_calls(context, config);
    } else if (kind == kProviderValue) {
        // What the last scan found to register (M33), read from the provider
        // cache -- never a scan -- each with what the scan's row says of it.
        const std::vector<backends::ProviderStatus> statuses = last_provider_scan();
        const std::vector<ProviderRow> rows = provider_rows(statuses, &config);
        for (std::size_t i = 0; i < statuses.size() && i < rows.size(); ++i) {
            if (offerable(statuses[i])) {
                list.names.push_back(rows[i].provider);
                list.notes[rows[i].provider] = {.group = {}, .description = rows[i].backend};
            }
        }
        list.as_listed = true;  // the knowledge table's order, as the scan lists them
        list.none = "no provider the last scan found to register -- 'apogee providers scan' looks";
    } else {
        // A kind declared in `kNameValues` with no branch here: a test calls
        // every kind, so this is a failure there, never a silent nothing.
        throw std::invalid_argument("no source for the name kind '" + std::string{kind} + "'");
    }
    return list;
}

std::vector<std::string> offered_tool_names(bool child_processes,
                                            const std::vector<std::string>& disabled) {
    return writers_in(native_registry(child_processes, disabled));
}

CompletionSources default_completion_sources() {
    return [](std::string_view kind, const CompletionContext& context) {
        return list_names(kind, context);
    };
}

}  // namespace apogee::commands
