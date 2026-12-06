#include "scope/scope.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <iterator>
#include <optional>
#include <sstream>
#include <utility>

#include "contracts/layout.h"
#include "contracts/paths.h"
#include "contracts/suggested_command.h"
#include "harness/roles.h"

namespace apogee::scope {
namespace {

std::string lower(std::string_view text) {
    std::string out{text};
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

bool same(std::string_view lhs, std::string_view rhs) {
    return lower(lhs) == lower(rhs);
}

bool contains(const std::vector<std::string>& list, std::string_view item) {
    return std::any_of(list.begin(), list.end(),
                       [&](const std::string& entry) { return same(entry, item); });
}

std::vector<std::string> words_of(std::string_view text) {
    std::vector<std::string> out;
    std::istringstream in{std::string{text}};
    std::string word;
    while (in >> word) {
        out.push_back(word);
    }
    return out;
}

std::string joined(const std::vector<std::string>& words, std::size_t count) {
    std::string out;
    for (std::size_t i = 0; i < std::min(count, words.size()); ++i) {
        out += (out.empty() ? "" : " ") + words[i];
    }
    return out;
}

/// The words of `argv` that name a command: up to the first that is a flag.
std::vector<std::string> command_words(const std::vector<std::string>& argv) {
    std::vector<std::string> out;
    for (const std::string& word : argv) {
        if (word.starts_with("-")) {
            break;
        }
        out.push_back(word);
    }
    return out;
}

bool starts_with_words(const std::vector<std::string>& words,
                       const std::vector<std::string>& prefix) {
    if (prefix.empty() || prefix.size() > words.size()) {
        return false;
    }
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (words[i] != prefix[i]) {
            return false;
        }
    }
    return true;
}

bool is_never_an_apps(std::string_view family) {
    return contains(never_an_apps_families(), family);
}

std::string list_words(const std::vector<std::string>& items) {
    std::string out;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i > 0) {
            out += i + 1 == items.size() ? (items.size() > 2 ? ", and " : " and ") : ", ";
        }
        out += items[i];
    }
    return out;
}

std::string quoted_list(const std::vector<std::string>& items, std::string_view noun,
                        std::string_view plural) {
    std::vector<std::string> quoted;
    quoted.reserve(items.size());
    for (const std::string& item : items) {
        quoted.push_back("'" + item + "'");
    }
    return std::string{items.size() == 1 ? noun : plural} + " " + list_words(quoted);
}

std::string or_list(const std::vector<std::string>& items) {
    std::string out;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i > 0) {
            out += i + 1 == items.size() ? " or " : ", ";
        }
        out += items[i];
    }
    return out;
}

}  // namespace

const std::vector<std::string>& tool_classes() {
    // `shell` since 63c: split from `write`, granted by name alone.
    static const std::vector<std::string> classes{"read",     "edit",   "write", "shell",
                                                  "outbound", "listed", "client"};
    return classes;
}

const std::vector<std::string>& administer_families() {
    // Who may do what (`apps`, `devices`, `auth`, `config`), and the owner's
    // record of it (`audit`, 62g): an app that could edit them could widen
    // its own ceiling.
    // `people` since 63a: who is a member, and what they may use.
    static const std::vector<std::string> families{"apps",   "audit",   "auth",
                                                   "config", "devices", "people"};
    return families;
}

const std::vector<std::string>& never_an_apps_families() {
    // The administering families, then the verbs that reset, remove or run
    // the server itself -- built from the one list, never a second.
    static const std::vector<std::string> families = [] {
        std::vector<std::string> out = administer_families();
        out.insert(out.end(), {"reset", "uninstall", "serve", "train"});
        return out;
    }();
    return families;
}

const std::vector<std::string>& never_a_members_families() {
    return never_an_apps_families();
}

const std::vector<std::string>& own_acts() {
    // 63d: a person's own standing answers, read and forgotten.
    static const std::vector<std::string> kOwn{"datasets consent", "people grants"};
    return kOwn;
}

AppScope default_scope(const harness::Config& config) {
    AppScope scope;
    // Written out by name: changing `models.default` later never widens
    // what an app reaches.
    const std::string key = harness::resolve_chat_backend(config, {});
    if (!key.empty()) {
        scope.backends.push_back(key);
    }
    // An app may offer its own tools (60c): they reach nothing of the
    // server's, and Apogee never runs them. The person may withhold it.
    scope.tools.emplace_back("client");
    return scope;
}

std::string apply_scope_items(AppScope& scope, const std::vector<std::string>& allow,
                              const std::vector<std::string>& deny) {
    AppScope next = scope;
    const auto part = [&](std::string_view kind) -> std::vector<std::string>* {
        if (kind == "backend") {
            return &next.backends;
        }
        if (kind == "collection") {
            return &next.collections;
        }
        if (kind == "tools") {
            return &next.tools;
        }
        if (kind == "command") {
            return &next.commands;
        }
        if (kind == "task") {
            return &next.tasks;
        }
        return nullptr;
    };
    const auto split = [&](const std::string& item, std::vector<std::string>*& into,
                           std::string& name) -> std::string {
        const std::size_t colon = item.find(':');
        const std::string kind = colon == std::string::npos ? item : item.substr(0, colon);
        into = part(kind);
        if (into == nullptr || colon == std::string::npos) {
            return "'" + item +
                   "' is not a scope item -- write backend:NAME, collection:NAME, tools:CLASS, "
                   "command:WORDS or task:goal|recipe:NAME|agent:NAME";
        }
        name = item.substr(colon + 1);
        if (kind == "command") {
            name = joined(words_of(name), words_of(name).size());
        }
        if (name.empty()) {
            return "'" + item + "' names nothing after '" + kind + ":'";
        }
        return {};
    };
    for (const std::string& item : allow) {
        std::vector<std::string>* into = nullptr;
        std::string name;
        if (std::string error = split(item, into, name); !error.empty()) {
            return error;
        }
        if (!contains(*into, name)) {
            into->push_back(name);
        }
    }
    for (const std::string& item : deny) {
        std::vector<std::string>* into = nullptr;
        std::string name;
        if (std::string error = split(item, into, name); !error.empty()) {
            return error;
        }
        std::erase_if(*into, [&](const std::string& entry) { return same(entry, name); });
    }
    scope = std::move(next);
    return {};
}

std::string scope_refusal_on_approve(const AppScope& scope, const ApproveContext& context) {
    const harness::Config* config = context.config;
    for (const std::string& backend : scope.backends) {
        const harness::BackendConfig* entry =
            config == nullptr ? nullptr : config->find_backend(backend);
        if (entry == nullptr) {
            return "backend:" + backend + " -- the config has no backend named '" + backend + "'";
        }
        if (harness::is_vendor_cli(entry->type)) {
            return "backend:" + backend + " -- '" + backend +
                   "' runs through a vendor CLI on a personal subscription, which serve never "
                   "serves";
        }
    }
    for (const std::string& tool_class : scope.tools) {
        if (!contains(tool_classes(), tool_class)) {
            return "tools:" + tool_class +
                   " -- not a tool class (read, edit, write, outbound, "
                   "listed, client)";
        }
    }
    for (const std::string& command : scope.commands) {
        const std::vector<std::string> words = words_of(command);
        if (!words.empty() && is_never_an_apps(words.front())) {
            return "command:" + command + " -- '" + words.front() +
                   "' decides who may do what on this server, or runs the server itself: never "
                   "an app's";
        }
        if (context.is_command && !context.is_command(command)) {
            return "command:" + command + " -- no command family '" + command + "'";
        }
    }
    if (context.ceiling != nullptr) {
        // Within the person's access (63a): the first item beyond it,
        // named with the line that would widen the person.
        const AppScope over = beyond(scope, *context.ceiling);
        const auto first = [&](const std::vector<std::string>& items,
                               std::string_view kind) -> std::string {
            if (items.empty()) {
                return {};
            }
            const std::string item = std::string{kind} + ":" + items.front();
            const std::string who =
                context.person.empty() ? std::string{"this person"} : context.person;
            return item + " -- beyond " + who +
                   "'s access; the owner widens it first: " + access_line(context.person, item);
        };
        for (const std::string& said :
             {first(over.backends, "backend"), first(over.collections, "collection"),
              first(over.tools, "tools"), first(over.commands, "command"),
              first(over.tasks, "task")}) {
            if (!said.empty()) {
                return said;
            }
        }
    }
    for (const std::string& task : scope.tasks) {
        if (task == "goal") {
            continue;
        }
        if (task.starts_with("recipe:")) {
            const std::string name = task.substr(7);
            if (name.empty() || (context.recipe_exists && !context.recipe_exists(name))) {
                return "task:" + task + " -- no recipe named '" + name + "'";
            }
            continue;
        }
        if (task.starts_with("agent:")) {
            const std::string name = task.substr(6);
            if (name.empty() || config == nullptr || !config->agents.contains(name)) {
                return "task:" + task + " -- the config has no agent named '" + name + "'";
            }
            continue;
        }
        return "task:" + task + " -- not a kind of task (goal, recipe:NAME, agent:NAME)";
    }
    return {};
}

bool has_backend(const AppScope& scope, std::string_view key) {
    return contains(scope.backends, key);
}

bool has_collection(const AppScope& scope, std::string_view name) {
    return contains(scope.collections, name);
}

bool has_tool_class(const AppScope& scope, std::string_view tool_class) {
    return contains(scope.tools, tool_class);
}

bool still_covers(const AppScope& now, const AppScope& granted) {
    const auto all_in = [](const std::vector<std::string>& wanted,
                           const std::vector<std::string>& held) {
        return std::all_of(wanted.begin(), wanted.end(),
                           [&](const std::string& item) { return contains(held, item); });
    };
    return all_in(granted.backends, now.backends) && all_in(granted.collections, now.collections) &&
           all_in(granted.tools, now.tools) && all_in(granted.commands, now.commands) &&
           all_in(granted.tasks, now.tasks);
}

AppScope asks_for(const AppScope& requested, const AppScope& scope) {
    const auto beyond = [](const std::vector<std::string>& asked,
                           const std::vector<std::string>& held) {
        std::vector<std::string> out;
        for (const std::string& item : asked) {
            if (!contains(held, item) && !contains(out, item)) {
                out.push_back(item);
            }
        }
        return out;
    };
    return AppScope{.backends = beyond(requested.backends, scope.backends),
                    .collections = beyond(requested.collections, scope.collections),
                    .tools = beyond(requested.tools, scope.tools),
                    .commands = beyond(requested.commands, scope.commands),
                    .tasks = beyond(requested.tasks, scope.tasks)};
}

namespace {

/// Whether the command family `family` is covered by one of `held`: a held
/// family that is a word prefix of it (or equal).
bool family_covered(const std::vector<std::string>& held, std::string_view family) {
    const std::vector<std::string> words = words_of(family);
    return std::any_of(held.begin(), held.end(), [&](const std::string& entry) {
        return starts_with_words(words, words_of(entry));
    });
}

/// The read-only families Family's access holds (63a): reads of the models,
/// the collections and the graphs, and searching them -- nothing that reads
/// a person's records (`chats`, `knowledge`, `task list`) until 63b.
const std::vector<std::string>& family_commands() {
    static const std::vector<std::string> families{"models list", "models status", "embed list",
                                                   "embed query", "graph list",    "graph query"};
    return families;
}

/// Full's (63a): Family's, then the families that use or build what the
/// server holds, written out against the network door's table -- never a
/// family on the never list, nor one in no preset (`models pull|delete|
/// convert|quantize`, `mcp create`, `review`), nor one reading a person's
/// records until 63b.
const std::vector<std::string>& full_commands() {
    static const std::vector<std::string> families = [] {
        std::vector<std::string> out = family_commands();
        out.insert(out.end(),
                   {"models info",     "embed info",      "embed ingest",   "graph build",
                    "graph update",    "graph show",      "graph stats",    "graph report",
                    "graph neighbors", "graph path",      "graph explain",  "graph communities",
                    "complete",        "execute",         "reason",         "agents list",
                    "symphonies list", "symphonies show", "datasets list",  "mcp list",
                    "task recipes",    "voice say",       "video generate", "version"});
        return out;
    }();
    return families;
}

bool is_local(const harness::Config& config, const std::string& key, const MeteredCheck& metered) {
    const harness::BackendConfig* entry = config.find_backend(key);
    if (entry == nullptr || harness::is_vendor_cli(entry->type)) {
        return false;
    }
    return metered ? !metered(key) : false;
}

std::vector<std::string> kept_items(const std::vector<std::string>& scope,
                                    const std::vector<std::string>& access) {
    std::vector<std::string> out;
    for (const std::string& item : scope) {
        if (contains(access, item) && !contains(out, item)) {
            out.push_back(item);
        }
    }
    return out;
}

}  // namespace

AppScope preset_access(std::string_view preset, const harness::Config& config,
                       const MeteredCheck& metered, const std::vector<std::string>& recipes) {
    AppScope access;
    if (preset == "limited") {
        // The default backend only, and only when it is local.
        const std::string key = harness::resolve_chat_backend(config, {});
        if (!key.empty() && is_local(config, key, metered)) {
            access.backends.push_back(key);
        }
        return access;
    }
    if (preset != "family" && preset != "full") {
        return access;
    }
    for (const auto& [key, entry] : config.backends) {
        if (is_local(config, key, metered)) {
            access.backends.push_back(key);
        }
    }
    for (const auto& [name, collection] : config.embeddings) {
        access.collections.push_back(name);
    }
    access.tasks.emplace_back("goal");
    if (preset == "family") {
        access.tools = {"read", "outbound"};
        access.commands = family_commands();
        return access;
    }
    access.tools = {"read", "edit", "write", "outbound"};
    access.commands = full_commands();
    for (const std::string& recipe : recipes) {
        access.tasks.push_back("recipe:" + recipe);
    }
    for (const auto& [name, agent] : config.agents) {
        access.tasks.push_back("agent:" + name);
    }
    return access;
}

bool preset_keeps(std::string_view preset) {
    return preset != "limited";
}

std::string access_refusal(const AppScope& access, const harness::Config& config,
                           const MeteredCheck& metered, const ApproveContext& context) {
    for (const std::string& command : access.commands) {
        const std::vector<std::string> words = words_of(command);
        if (!words.empty() && contains(never_a_members_families(), words.front())) {
            return "command:" + command + " -- '" + words.front() +
                   "' decides who may do what on this server, or runs or spends on the server "
                   "itself: it is never a member's, whatever their access";
        }
    }
    for (const std::string& backend : access.backends) {
        const harness::BackendConfig* entry = config.find_backend(backend);
        if (entry == nullptr || harness::is_vendor_cli(entry->type)) {
            continue;  // said by the approval below, in its words
        }
        if (!metered || metered(backend)) {
            // 63c: a metered backend reaches a member only through the cloud
            // grant, and always with a limit.
            return "backend:" + backend +
                   " -- a member uses this server's local models; a metered backend is "
                   "granted with --cloud and a limit: " +
                   cloud_line(context.person, backend);
        }
    }
    ApproveContext plain = context;
    plain.ceiling = nullptr;
    plain.config = &config;
    return scope_refusal_on_approve(access, plain);
}

AppScope compose(const AppScope& access, const AppScope& scope) {
    AppScope out{.backends = kept_items(scope.backends, access.backends),
                 .collections = kept_items(scope.collections, access.collections),
                 .tools = kept_items(scope.tools, access.tools),
                 .commands = {},
                 .tasks = kept_items(scope.tasks, access.tasks)};
    if (contains(scope.tools, "client") && !contains(out.tools, "client")) {
        out.tools.emplace_back("client");
    }
    // The narrower of two families that nest: `models` within `models list`
    // is `models list`, and `models list` within `models` is itself.
    const auto add = [&](const std::string& family) {
        if (!contains(out.commands, family)) {
            out.commands.push_back(family);
        }
    };
    for (const std::string& family : scope.commands) {
        if (family_covered(access.commands, family)) {
            add(family);
            continue;
        }
        for (const std::string& held : access.commands) {
            if (family_covered({family}, held)) {
                add(held);
            }
        }
    }
    return out;
}

harness::Config effective(const harness::Config& config, const AppScope* access,
                          const AppScope* scope) {
    harness::Config out = access == nullptr ? config : narrow_config(config, *access);
    return scope == nullptr ? out : narrow_config(out, *scope);
}

AppScope beyond(const AppScope& scope, const AppScope& access) {
    const auto outside = [](const std::vector<std::string>& items,
                            const std::vector<std::string>& held) {
        std::vector<std::string> out;
        for (const std::string& item : items) {
            if (!contains(held, item) && !contains(out, item)) {
                out.push_back(item);
            }
        }
        return out;
    };
    AppScope out{.backends = outside(scope.backends, access.backends),
                 .collections = outside(scope.collections, access.collections),
                 .tools = outside(scope.tools, access.tools),
                 .commands = {},
                 .tasks = outside(scope.tasks, access.tasks)};
    // An app's own tools reach nothing of the server's: never beyond.
    std::erase_if(out.tools, [](const std::string& item) { return item == "client"; });
    for (const std::string& family : scope.commands) {
        if (!family_covered(access.commands, family) && !contains(out.commands, family)) {
            out.commands.push_back(family);
        }
    }
    return out;
}

bool any(const AppScope& scope) {
    return !scope.backends.empty() || !scope.collections.empty() || !scope.tools.empty() ||
           !scope.commands.empty() || !scope.tasks.empty();
}

std::string access_line(std::string_view person, std::string_view item) {
    return harness::render(harness::SuggestedCommand{
        .verbs = {"people", "access"},
        .parts = {harness::operand(person.empty() ? std::string_view{"NAME"} : person),
                  harness::option("--allow", std::string{item})}});
}

harness::Config narrow_config(const harness::Config& config, const AppScope& scope,
                              const std::vector<std::string>& own) {
    harness::Config out = config;
    std::erase_if(out.backends,
                  [&](const auto& entry) { return !has_backend(scope, entry.first); });
    const auto in_scope = [&](const std::string& key) {
        return !key.empty() && out.find_backend(key) != nullptr;
    };
    if (!in_scope(out.models.default_backend)) {
        // The default re-pointed to the first of the scope's backends the
        // config holds.
        out.models.default_backend.clear();
        for (const std::string& backend : scope.backends) {
            if (const harness::BackendConfig* entry = out.find_backend(backend); entry != nullptr) {
                out.models.default_backend = out.backends.find(backend)->first;
                break;
            }
        }
    }
    for (std::string* role : {&out.models.default_embedding, &out.models.default_extraction,
                              &out.models.default_vision, &out.models.default_transcription,
                              &out.models.default_utility, &out.models.default_video}) {
        if (!in_scope(*role)) {
            role->clear();
        }
    }
    std::erase_if(out.embeddings,
                  [&](const auto& entry) { return !has_collection(scope, entry.first); });
    for (auto& [name, embedding] : out.embeddings) {
        if (!embedding.backend.empty() && !in_scope(embedding.backend)) {
            embedding.backend.clear();
        }
        if (!embedding.rerank.empty() && !in_scope(embedding.rerank)) {
            embedding.rerank.clear();
        }
    }
    std::erase_if(out.graphs, [&](const auto& entry) {
        const std::vector<std::string>& over = entry.second.collections;
        return over.empty() || !std::all_of(over.begin(), over.end(), [&](const std::string& name) {
                   return has_collection(scope, name);
               });
    });
    if (!has_collection(scope, out.auto_rag) && !contains(own, out.auto_rag)) {
        out.auto_rag.clear();
    }
    std::erase_if(out.agents, [&](const auto& entry) {
        return !contains(scope.tasks, "agent:" + entry.first);
    });
    std::erase_if(out.suites, [&](const auto& entry) {
        return std::any_of(entry.second.members.begin(), entry.second.members.end(),
                           [&](const auto& member) { return !in_scope(member.second.backend); });
    });
    if (!out.models.default_suite.empty() && !out.suites.contains(out.models.default_suite)) {
        out.models.default_suite.clear();
    }
    // A symphony plays member calls on backends a scope does not name.
    out.symphonies.clear();
    // The person's earlier chats never enter an app's context.
    out.memory.recall = false;
    return out;
}

VisibleCollections visible_collections(std::string_view person, const harness::Config& config,
                                       const AppScope* access) {
    VisibleCollections out;
    const bool owner = person.empty() || access == nullptr;
    const auto handed = [&](const std::string& name) {
        return owner || has_collection(*access, name);
    };
    const auto add = [&out](const std::string& name) {
        if (!contains(out.shared, name)) {
            out.shared.push_back(name);
        }
    };
    {
        // The shared stores as the install holds them: what the owner reaches.
        const harness::CollectionReachScope none{std::nullopt};
        for (const std::string& name : harness::reachable_collection_names()) {
            if (handed(name)) {
                add(name);
            }
        }
    }
    for (const auto& [name, unused] : config.embeddings) {
        if (handed(name)) {
            add(name);
        }
    }
    if (!owner) {
        // Named in the access, whether or not it exists yet.
        for (const std::string& name : access->collections) {
            add(name);
        }
    }
    for (const auto& [name, graph] : config.graphs) {
        const std::vector<std::string>& over = graph.collections;
        if (owner || (!over.empty() && std::ranges::all_of(over, handed))) {
            add(name);
        }
    }
    std::ranges::sort(out.shared);
    if (!person.empty()) {
        out.own = harness::own_collection_names(person);
    }
    return out;
}

harness::CollectionReach reach_for(std::string_view person, const harness::Config& config,
                                   const AppScope& access, bool keeps) {
    return harness::CollectionReach{.person = std::string{person},
                                    .shared = visible_collections(person, config, &access).shared,
                                    .keeps = keeps};
}

std::string collection_name_clash(std::string_view name, std::string_view person,
                                  const harness::Config& config) {
    const std::string quoted = "'" + std::string{name} + "'";
    if (!person.empty()) {
        const harness::CollectionReachScope none{std::nullopt};
        std::error_code code;
        if (config.find_embedding(name) != nullptr ||
            std::filesystem::exists(harness::shared_collection_path(name), code)) {
            return quoted +
                   " is already a shared collection on this server -- choose another "
                   "name for your own";
        }
        return {};
    }
    // Every member's own folder, by the layout's shape; none at all on an
    // install with no members.
    std::error_code code;
    const std::filesystem::path people = harness::apogee_home() / harness::kPeopleDir;
    if (!std::filesystem::is_directory(people, code)) {
        return {};
    }
    for (const auto& entry : std::filesystem::directory_iterator{people, code}) {
        if (code) {
            break;
        }
        std::error_code exists;
        if (entry.is_directory(exists) &&
            std::filesystem::exists(entry.path() / "embeddings" / (std::string{name} + ".db"),
                                    exists)) {
            return quoted +
                   " is already the name of a member's own collection -- choose "
                   "another name";
        }
    }
    return {};
}

std::string tool_class(const agent::Tool& tool) {
    if (tool.runs == agent::ToolRuns::Client) {
        // An app's own tool (60c): its own class, granted by default.
        return "client";
    }
    if (tool.outbound) {
        return "outbound";
    }
    if (tool.kind == "execute") {
        // Starts a process (63c): it runs as the server's account and no
        // folder confines it, so it is never `write`'s.
        return "shell";
    }
    if (tool.edits) {
        return "edit";
    }
    if (tool.writes) {
        return "write";
    }
    return "read";
}

agent::ToolRegistry narrow_tools(const agent::ToolRegistry& registry, const AppScope& scope) {
    agent::ToolRegistry out;
    for (const std::string& name : registry.names()) {
        const agent::Tool* tool = registry.find(name);
        if (tool != nullptr && has_tool_class(scope, tool_class(*tool))) {
            out.add(*tool);
        }
    }
    if (registry.environment_source()) {
        out.set_environment(registry.environment_source());
    }
    return out;
}

agent::PermissionChecker scoped_permission(agent::PermissionChecker base, const AppScope& scope) {
    const bool outbound = has_tool_class(scope, "outbound");
    return [base = std::move(base), outbound](const agent::GateRequest& request) {
        const agent::Permission level = base ? base(request) : agent::Permission::Ask;
        if (level == agent::Permission::Deny) {
            return agent::Permission::Deny;
        }
        if (request.outbound) {
            // A host the config already lists; nobody can be asked.
            return outbound && level == agent::Permission::Allow ? agent::Permission::Allow
                                                                 : agent::Permission::Deny;
        }
        // Offered at all means its class is granted: a standing grant.
        return agent::Permission::Allow;
    };
}

agent::PermissionChecker offered_permission(agent::PermissionChecker base, const AppScope& access) {
    const bool outbound = has_tool_class(access, "outbound");
    return [base = std::move(base), outbound](const agent::GateRequest& request) {
        if (request.outbound && !outbound) {
            return agent::Permission::Deny;
        }
        return base ? base(request) : agent::Permission::Ask;
    };
}

agent::PermissionChecker with_grants(agent::PermissionChecker base,
                                     std::shared_ptr<const secrets::GrantsStore> grants) {
    if (grants == nullptr) {
        return base;
    }
    return [base = std::move(base), grants = std::move(grants)](const agent::GateRequest& request) {
        const agent::Permission level = base ? base(request) : agent::Permission::Ask;
        if (level != agent::Permission::Ask) {
            return level;
        }
        const secrets::PersonGrants held = grants->load();
        const bool granted =
            request.outbound ? held.has_host(request.target) : held.has_tool(request.tool);
        return granted ? agent::Permission::Allow : agent::Permission::Ask;
    };
}

std::string grant_line(std::string_view app, std::string_view item) {
    return harness::render(harness::SuggestedCommand{
        .verbs = {"apps", "scope"},
        .parts = {harness::operand(app.empty() ? std::string_view{"NAME"} : app),
                  harness::option("--allow", std::string{item})}});
}

std::string scope_refused(std::string_view what, std::string_view app, std::string_view item) {
    return std::string{what} + " is outside " +
           (app.empty() ? std::string{"this app's"} : "app '" + std::string{app} + "''s") +
           " scope -- the person grants it on the server: " + grant_line(app, item);
}

std::string access_refused(std::string_view what, std::string_view person, std::string_view item) {
    return std::string{what} + " is outside " +
           (person.empty() ? std::string{"this person"} : std::string{person}) +
           "'s access -- the owner grants it on the server: " + access_line(person, item);
}

std::string command_refusal(const std::vector<std::string>& words, const AppScope& scope,
                            std::string_view app, std::string_view person) {
    const std::vector<std::string> named = command_words(words);
    if (named.empty()) {
        return "a command is required";
    }
    const bool member = app.empty() && !person.empty();
    // A member's own say over their own data (63g, 63d), never the owner's
    // to grant or withhold -- first: `people grants` sits in a family that is
    // otherwise never a member's.
    if (member) {
        for (const std::string& own : own_acts()) {
            if (starts_with_words(named, words_of(own))) {
                return {};
            }
        }
    }
    if (member && contains(never_a_members_families(), named.front())) {
        return "'" + named.front() +
               "' decides who may do what on this server, or runs or spends on the server "
               "itself: it is never a member's, whatever their access";
    }
    if (is_never_an_apps(named.front())) {
        return "'" + named.front() +
               "' decides who may do what on this server, or runs the server itself: it is never "
               "an app's, whatever its scope";
    }
    for (const std::string& family : scope.commands) {
        if (starts_with_words(named, words_of(family))) {
            return {};
        }
    }
    const std::string family = joined(named, 2);
    if (member) {
        return access_refused("the command '" + family + "'", person, "command:" + family);
    }
    return scope_refused("the command '" + family + "'", app, "command:" + family);
}

std::string task_refusal(const TaskAsk& asked, const AppScope& scope,
                         const tasks::GrantScope* ceiling, std::string_view app,
                         std::string_view person) {
    // A member's device is refused in its person's words (63a).
    const auto scope_refused = [&](const std::string& what, std::string_view who,
                                   const std::string& item) {
        return app.empty() && !person.empty() ? access_refused(what, person, item)
                                              : scope::scope_refused(what, who, item);
    };
    if (!asked.recipe.empty()) {
        if (!contains(scope.tasks, "recipe:" + asked.recipe)) {
            return scope_refused("the recipe '" + asked.recipe + "'", app,
                                 "task:recipe:" + asked.recipe);
        }
    } else if (!contains(scope.tasks, "goal") && asked.agent.empty()) {
        return scope_refused("a task", app, "task:goal");
    }
    if (!asked.agent.empty() && !contains(scope.tasks, "agent:" + asked.agent)) {
        return scope_refused("the agent '" + asked.agent + "'", app, "task:agent:" + asked.agent);
    }
    if (!asked.model.empty() && !has_backend(scope, asked.model)) {
        return scope_refused("backend '" + asked.model + "'", app, "backend:" + asked.model);
    }
    if (ceiling == nullptr) {
        return {};
    }
    // Each grant's class must be the scope's: said by the class, so the
    // refusal names the line that would grant it.
    if (ceiling->available != nullptr) {
        for (const std::string& grant : asked.grants) {
            if (const agent::Tool* tool = ceiling->available->find(grant);
                tool != nullptr && !has_tool_class(scope, tool_class(*tool))) {
                const std::string granted = tool_class(*tool);
                return scope_refused("the tool '" + grant + "' (class " + granted + ")", app,
                                     "tools:" + granted);
            }
        }
    }
    // Then the grants held to the config and the agent by the task's own
    // ceiling, over the registries the scope leaves.
    std::optional<agent::ToolRegistry> available;
    std::optional<agent::ToolRegistry> offered;
    tasks::GrantScope narrowed = *ceiling;
    if (ceiling->available != nullptr) {
        available = narrow_tools(*ceiling->available, scope);
        narrowed.available = &*available;
    }
    if (ceiling->offered != nullptr) {
        offered = narrow_tools(*ceiling->offered, scope);
        narrowed.offered = &*offered;
    }
    return tasks::grant_refusal(asked.grants, narrowed);
}

namespace {

/// `<subject> may use … <They> may not …`, shared by an app's scope and a
/// person's access.
std::string may_sentence(const std::string& subject, std::string_view pronoun,
                         const AppScope& scope, std::string_view folder) {
    std::vector<std::string> may;
    std::vector<std::string> may_not;
    if (!scope.backends.empty()) {
        may.push_back(quoted_list(scope.backends, "backend", "backends") + " for completions");
    }
    const bool offers_own = has_tool_class(scope, "client");
    std::vector<std::string> server_classes;
    std::ranges::copy_if(scope.tools, std::back_inserter(server_classes),
                         [](const std::string& tool_class) { return tool_class != "client"; });
    if (server_classes.empty()) {
        may_not.emplace_back("use tools");
    } else {
        std::vector<std::string> classes;
        for (const std::string& tool_class : server_classes) {
            if (tool_class == "read") {
                classes.push_back("read files under " + std::string{folder});
            } else if (tool_class == "edit") {
                classes.push_back("edit files and notes under " + std::string{folder});
            } else if (tool_class == "write") {
                classes.push_back("write files and notes under " + std::string{folder});
            } else if (tool_class == "shell") {
                classes.push_back(
                    "run shell commands as this server's own account, which "
                    "can reach anything that account can, not only " +
                    std::string{folder});
            } else if (tool_class == "outbound") {
                classes.emplace_back("reach the hosts in tools.allowed_hosts");
            } else {
                classes.push_back("use '" + tool_class + "' tools");
            }
        }
        may.push_back("tools that " + list_words(classes) + ", without asking");
    }
    if (scope.collections.empty()) {
        may_not.emplace_back("read collections");
    } else {
        may.push_back("retrieval over " +
                      quoted_list(scope.collections, "collection", "collections"));
    }
    if (scope.commands.empty()) {
        may_not.emplace_back("run commands");
    } else {
        may.push_back("the commands " + quoted_list(scope.commands, "", "").substr(1));
    }
    if (scope.tasks.empty()) {
        may_not.emplace_back("start tasks");
    } else {
        may.push_back("tasks of kind " + list_words(scope.tasks));
    }
    std::string out = subject;
    out += may.empty() ? " may use nothing." : " may use " + list_words(may) + ".";
    if (!may_not.empty()) {
        out += " " + std::string{pronoun} + " may not " + or_list(may_not) + ".";
    }
    if (offers_own) {
        // 60c: the approval says it plainly.
        out += " It may offer its own tools; Apogee never runs them.";
    }
    return out;
}

}  // namespace

std::string describe_scope(std::string_view app, std::string_view device, const AppScope& scope,
                           std::string_view folder) {
    return may_sentence(std::string{app} + " on " + std::string{device}, "It", scope, folder);
}

std::string describe_access(std::string_view person, const AppScope& access, bool keeps,
                            std::string_view folder) {
    std::string out = may_sentence(std::string{person}, "They", access, folder);
    if (access.backends.empty()) {
        out += " No local model is in reach: a member uses this server's local models only.";
    }
    if (!keeps) {
        out +=
            " Nothing of theirs is kept: their sessions are never written, never recalled "
            "and never captured.";
    }
    return out;
}

// ---------------------------------------------------------------------------
// What each person may spend (63c)
// ---------------------------------------------------------------------------

namespace {

/// `1000`, `1,000`, `1_000`, `2.5` -- a positive number, or nullopt.
std::optional<double> limit_amount(std::string_view text) {
    std::string digits;
    bool dot = false;
    for (const char c : text) {
        if (c == ',' || c == '_') {
            continue;
        }
        if (c == '.' && !dot) {
            dot = true;
        } else if (c < '0' || c > '9') {
            return std::nullopt;
        }
        digits += c;
    }
    if (digits.empty() || digits == "." || digits.size() > 18) {
        return std::nullopt;
    }
    const double value = std::stod(digits);
    return value > 0.0 ? std::optional<double>{value} : std::nullopt;
}

/// `1000` as `1,000`.
std::string grouped(long long value) {
    std::string digits = std::to_string(value);
    for (int at = static_cast<int>(digits.size()) - 3; at > 0; at -= 3) {
        digits.insert(static_cast<std::size_t>(at), ",");
    }
    return digits;
}

/// Whether `inner` is `outer` or lies under it, by lexical path.
bool within(const std::filesystem::path& inner, const std::filesystem::path& outer) {
    const std::filesystem::path a = inner.lexically_normal();
    const std::filesystem::path b = outer.lexically_normal();
    auto it = a.begin();
    for (const auto& part : b) {
        if (part.empty()) {
            continue;
        }
        if (it == a.end() || *it != part) {
            return false;
        }
        ++it;
    }
    return true;
}

bool overlaps(const std::filesystem::path& a, const std::filesystem::path& b) {
    return within(a, b) || within(b, a);
}

/// The path as the filesystem resolves it where it can, else as written.
std::filesystem::path resolved(const std::filesystem::path& path) {
    std::error_code code;
    std::filesystem::path out = std::filesystem::weakly_canonical(path, code);
    return code ? path.lexically_normal() : out;
}

}  // namespace

std::optional<AllowanceLimit> parse_limit(std::string_view text, std::string& error) {
    const std::size_t colon = text.find(':');
    const std::size_t slash = text.rfind('/');
    const auto refuse = [&](std::string why) -> std::optional<AllowanceLimit> {
        error = "--limit " + std::string{text} + ": " + std::move(why) +
                " -- write tokens:N/PERIOD or cost:N/PERIOD, PERIOD day, week or month "
                "(tokens:500000/month)";
        return std::nullopt;
    };
    if (colon == std::string_view::npos || slash == std::string_view::npos || slash < colon) {
        return refuse("not a limit");
    }
    AllowanceLimit limit;
    limit.unit = std::string{text.substr(0, colon)};
    limit.period = std::string{text.substr(slash + 1)};
    if (limit.unit != "tokens" && limit.unit != "cost") {
        return refuse("'" + limit.unit + "' is neither tokens nor cost");
    }
    if (limit.period != "day" && limit.period != "week" && limit.period != "month") {
        return refuse("'" + limit.period + "' is not day, week or month");
    }
    const std::optional<double> amount = limit_amount(text.substr(colon + 1, slash - colon - 1));
    if (!amount.has_value()) {
        return refuse("the amount must be a number more than 0");
    }
    limit.amount = limit.unit == "tokens" ? std::floor(*amount) : *amount;
    if (limit.amount <= 0.0) {
        return refuse("the amount must be a number more than 0");
    }
    return limit;
}

std::string limit_text(const AllowanceLimit& limit) {
    std::ostringstream amount;
    if (limit.unit == "tokens") {
        amount << static_cast<long long>(limit.amount);
    } else {
        amount << limit.amount;
    }
    return limit.unit + ":" + amount.str() + "/" + limit.period;
}

std::string limit_words(const AllowanceLimit& limit, std::string_view currency) {
    const std::string per = limit.period == "day"    ? "a day"
                            : limit.period == "week" ? "a week"
                                                     : "a month";
    if (limit.unit == "tokens") {
        return grouped(static_cast<long long>(limit.amount)) + " tokens " + per;
    }
    std::ostringstream amount;
    amount.setf(std::ios::fixed);
    amount.precision(2);
    amount << limit.amount;
    return amount.str() + " " + std::string{currency} + " of estimated cost " + per;
}

AppScope usable_access(const AppScope& access, const Allowance& allowance) {
    AppScope out = access;
    for (const std::string& backend : allowance.cloud) {
        if (!has_backend(out, backend)) {
            out.backends.push_back(backend);
        }
    }
    return out;
}

std::string cloud_line(std::string_view person, std::string_view backend) {
    return harness::render(harness::SuggestedCommand{
        .verbs = {"people", "access"},
        .parts = {harness::operand(person.empty() ? std::string_view{"NAME"} : person),
                  harness::option("--cloud", std::string{backend}),
                  harness::option("--limit", "tokens:N/day")}});
}

std::string allowance_refusal(const Allowance& allowance, const harness::Config& config,
                              const MeteredCheck& metered) {
    for (const std::string& backend : allowance.cloud) {
        const harness::BackendConfig* entry = config.find_backend(backend);
        if (entry == nullptr) {
            return "--cloud " + backend + " -- no backend is named '" + backend + "' here";
        }
        if (harness::is_vendor_cli(entry->type)) {
            return "--cloud " + backend +
                   " -- a vendor CLI runs on a personal subscription and is never served";
        }
        if (metered && !metered(backend)) {
            return "--cloud " + backend + " -- '" + backend +
                   "' is a local model that costs nothing; grant it with --allow backend:" +
                   backend;
        }
    }
    if (!allowance.cloud.empty() && !allowance.limit.has_value()) {
        return "--cloud needs --limit: a member's cloud use always has a ceiling "
               "(tokens:N/PERIOD or cost:N/PERIOD; set a large one if you like)";
    }
    if (allowance.limit.has_value() && allowance.limit->unit == "cost") {
        for (const std::string& backend : allowance.cloud) {
            const harness::BackendConfig* entry = config.find_backend(backend);
            if (entry != nullptr && !entry->price.has_value()) {
                return "--limit " + limit_text(*allowance.limit) + " -- '" + backend +
                       "' has no price, so its cost cannot be estimated: state it first with " +
                       harness::render(harness::SuggestedCommand{
                           .verbs = {"config", "set-backend"},
                           .parts = {harness::operand(backend),
                                     harness::option("--price", "INPUT/OUTPUT")}}) +
                       " (per million tokens), or limit tokens instead";
            }
        }
    }
    return {};
}

std::filesystem::path files_root_of(std::string_view person, const Allowance& allowance) {
    if (!allowance.files_root.empty()) {
        return std::filesystem::path{allowance.files_root};
    }
    return harness::files_dir_of(person);
}

std::string files_root_refusal(const std::filesystem::path& root, std::string_view person,
                               const std::vector<secrets::Person>& people,
                               const harness::Config& config) {
    const std::string said = "--files-root " + root.string();
    if (!root.is_absolute()) {
        return said + " -- name an absolute folder";
    }
    std::error_code code;
    if (!std::filesystem::is_directory(root, code)) {
        return said + " -- no such folder; make it first";
    }
    const std::filesystem::path wanted = resolved(root);
    const std::filesystem::path home = resolved(harness::apogee_home());
    const std::filesystem::path own = resolved(harness::person_home(person));
    if (within(home, wanted) || (within(wanted, home) && !within(wanted, own))) {
        return said + " -- it overlaps this install's own folder (" + home.string() +
               "), which holds the server's keys, settings and everyone's records";
    }
    for (const secrets::Person& other : people) {
        if (other.id == person) {
            continue;
        }
        if (overlaps(wanted, resolved(files_root_of(other.id, other.allowance))) ||
            overlaps(wanted, resolved(harness::person_home(other.id)))) {
            return said + " -- it overlaps another person's folder";
        }
    }
    if (!config.tools.fs_root.empty() &&
        overlaps(wanted, resolved(std::filesystem::path{config.tools.fs_root}))) {
        return said + " -- it overlaps the owner's files root (tools.fs_root)";
    }
    return {};
}

std::string describe_allowance(std::string_view person, const AppScope& access,
                               const Allowance& allowance, const std::filesystem::path& files_root,
                               const std::filesystem::path& notes_root, std::string_view currency) {
    std::string out;
    if (allowance.cloud.empty()) {
        out = std::string{person} + " has no cloud grant: no metered backend is theirs.";
    } else {
        out = std::string{person} + " may use " +
              quoted_list(allowance.cloud, "backend", "backends") + " up to " +
              (allowance.limit.has_value() ? limit_words(*allowance.limit, currency)
                                           : std::string{"no limit"}) +
              " in all, on the key " + (allowance.cloud.size() == 1 ? "that entry" : "each entry") +
              " resolves -- a separate key needs an entry of its own (its own \"api_key\")." +
              " Their local models are unlimited.";
        if (allowance.limit.has_value() && allowance.limit->unit == "cost") {
            out += " Cost is estimated from your prices, never a bill.";
        }
    }
    out += " Their files are under " + files_root.string() + "; their notes under " +
           notes_root.string() + ".";
    if (has_tool_class(access, "shell")) {
        out +=
            " Their shell (tools:shell) runs commands as this server's own account, which can "
            "reach anything that account can, not only " +
            files_root.string() + ".";
    }
    return out;
}

}  // namespace apogee::scope
