#include "contracts/layout.h"

#include <algorithm>
#include <array>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <system_error>

#include "contracts/assets.h"
#include "contracts/paths.h"
#include "platform/platform.h"

namespace apogee::harness {
namespace {

/// THE list. Everything else in this file, and every install path, reads it.
///
/// Order matters only for readability -- `create_directories` handles nesting
/// -- but keeping it stable keeps `apogee check` output stable, and diffing
/// two installs is easier when both enumerate in the same order.
constexpr std::array<LayoutEntry, 22> kDirectories{{
    // `config` is a row like any other, even though `config_dir()` is the
    // accessor callers use. Leaving it out was the first version, and it
    // immediately produced the bug this whole file exists to prevent: seeding
    // created it as a special case, `check --fix` enumerated the rows and did
    // not, and the two install paths disagreed by one directory. It is private
    // because a config may carry an inline API key.
    {"config", "config.json and anything else the config engine owns", true, true,
     LayoutScope::Admin},
    {"logs", "operational log, one file per day", false, true, LayoutScope::Admin},
    {"sessions", "persisted chat transcripts", true, true, LayoutScope::Personal},
    // As private as the chats they belong to: an attachment's text is
    // whatever the user attached to a conversation (26d).
    {"attachments", "each chat's attached files, indexed; deleted with the chat", true, true,
     LayoutScope::Personal},
    // Summaries of the chats themselves, as private as they are (26l).
    {"memory", "summaries of past chats, searched by recall; a chat's goes with it", true, true,
     LayoutScope::Personal},
    {"models",
     "the model store: <model>/gguf and <model>/safetensors, one directory per set of weights "
     "(models/store.h)",
     false, true, LayoutScope::Shared},
    {"embeddings", "vector stores for RAG", false, true, LayoutScope::Shared},
    // A note is the person's own words, as private as their chats (63g).
    {"notes", "notes the model keeps for you (the write_note / read_note tools)", true, true,
     LayoutScope::Personal},
    {"mcp", "MCP servers scaffolded by 'apogee mcp create', one directory each", false, true,
     LayoutScope::Admin},
    {"prompts", "agents' system prompts, loaded by 'apogee analyze --agent'", false, true,
     LayoutScope::Shared},
    {"schemas", "agents' output schemas (JSON Schema), loaded beside the prompts", false, true,
     LayoutScope::Shared},
    // A report is about whatever its person handed the agent (63g).
    {"analyses", "reports saved by 'apogee analyze', one directory per agent", true, true,
     LayoutScope::Personal},
    // The shipped starters seed here, and a spec file the user drops beside
    // them plays by its name too (27q).
    {"symphonies",
     "symphony spec files -- the shipped starters and any of your own, played by "
     "name ('apogee symphonies')",
     false, true, LayoutScope::Shared},
    {"knowledge", "captured decision records' raw conversations (knowledge/raw)", true, true,
     LayoutScope::Personal},
    {"training",
     "training datasets, kits, scripts and the Python environment ('apogee datasets' / 'apogee "
     "train')",
     true, true, LayoutScope::Admin},
    // A task's ledger names its goal, its plan and its checks -- the user's
    // own words, and the model's -- so it is as private as the chat it
    // drives (27h).
    {"tasks", "task ledgers ('apogee task'), one directory per task, and the task slots' locks",
     true, true, LayoutScope::Personal},
    // The shipped recipes seed here, and a recipe file the user drops beside
    // them runs by its name too (40c).
    {"recipes",
     "task recipes -- the shipped starters and any of your own, run by name ('apogee task run "
     "--recipe')",
     false, true, LayoutScope::Shared},
    // The shipped review skills seed here, and a skill the user drops beside
    // them is a lens the review runs by its name too (48b).
    {"review-skills",
     "review skills -- the shipped lenses and any of your own, each a markdown file ('apogee "
     "review skills')",
     false, true, LayoutScope::Shared},
    // What a review sweep keeps between runs (48d): a target's watermark,
    // the one lock, and each sweep's documents -- findings about code the
    // user may not have published, so as private as the tasks.
    {"review",
     "review sweep state -- each target's watermark, the sweep lock, and each sweep's documents "
     "('apogee review sweep')",
     true, true, LayoutScope::Admin},
    // Who changed, approved or used what (62f): actors, peers, actions and
    // the names they touched -- metadata about the people and apps that use
    // this install, so private, and user data that reset and uninstall ask
    // before removing.
    {"audit", "who changed, approved or used what, one file per day, kept audit.keep_days", true,
     true, LayoutScope::Admin},
    // What each person served used (63c): requests, model calls, tokens and
    // estimated spend per person, credential, backend and day -- metadata
    // about the people this server serves, so private, and the server's own
    // record (never a member's), kept 13 months.
    {"usage", "what each person served used, one file per month ('apogee usage')", true, true,
     LayoutScope::Admin},
    {"cache", "downloads and scratch state, safe to delete", false, false, LayoutScope::Shared},
}};

/// What a member's root holds besides the personal rows (63b): their own
/// vector stores and their folder for the served file tools (63f's).
constexpr std::array<std::string_view, 2> kPersonExtras{"embeddings", "files"};

/// A person id is a name: letters, digits, `_` and `-`, never `.`/`..`.
[[nodiscard]] bool plain_person_id(std::string_view id) {
    if (id.empty() || id == "." || id == "..") {
        return false;
    }
    return std::ranges::all_of(id, [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               c == '_' || c == '-';
    });
}

#if !defined(_WIN32)
[[nodiscard]] bool make_private(const std::filesystem::path& path, SeedResult& result) {
    std::error_code code;
    std::filesystem::permissions(path, std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace, code);
    if (code) {
        result.error = "could not set permissions on " + path.string() + ": " + code.message();
        return false;
    }
    return true;
}
#endif

}  // namespace

std::span<const LayoutEntry> data_directories() noexcept {
    return kDirectories;
}

std::vector<LayoutEntry> personal_rows() {
    std::vector<LayoutEntry> rows;
    for (const LayoutEntry& entry : kDirectories) {
        if (entry.scope == LayoutScope::Personal) {
            rows.push_back(entry);
        }
    }
    return rows;
}

std::span<const std::string_view> person_extras() noexcept {
    return kPersonExtras;
}

std::filesystem::path person_home(std::string_view id) {
    if (!plain_person_id(id)) {
        throw std::invalid_argument("'" + std::string{id} + "' is not a person id");
    }
    return apogee_home() / kPeopleDir / std::string{id};
}

std::filesystem::path home_of(std::string_view person) {
    return person.empty() ? apogee_home() : person_home(person);
}

std::filesystem::path sessions_dir_of(std::string_view person) {
    return home_of(person) / "sessions";
}

std::filesystem::path tasks_dir_of(std::string_view person) {
    return home_of(person) / "tasks";
}

std::filesystem::path notes_dir_of(std::string_view person) {
    return home_of(person) / "notes";
}

std::filesystem::path task_lock_dir(const std::filesystem::path& tasks_root) {
    // <home>/people/<id>/tasks -> <home>/tasks: the shape `person_home`
    // declares, read back.
    const std::filesystem::path person = tasks_root.parent_path();
    const std::filesystem::path people = person.parent_path();
    if (tasks_root.filename() == "tasks" && people.filename() == kPeopleDir &&
        plain_person_id(person.filename().string())) {
        return people.parent_path() / "tasks";
    }
    return tasks_root;
}

SeedResult seed_person(std::string_view id) {
    SeedResult result;
    std::filesystem::path root;
    try {
        root = person_home(id);
    } catch (const std::exception& e) {
        result.error = e.what();
        return result;
    }
    std::vector<std::filesystem::path> made{root.parent_path(), root};
    for (const LayoutEntry& entry : personal_rows()) {
        made.push_back(root / entry.relative_path);
    }
    for (const std::string_view extra : kPersonExtras) {
        made.push_back(root / extra);
    }
    for (const std::filesystem::path& path : made) {
        std::error_code code;
        if (!std::filesystem::exists(path, code)) {
            std::filesystem::create_directories(path, code);
            if (code) {
                result.error = "could not create " + path.string() + ": " + code.message();
                return result;
            }
            result.created.push_back(path.lexically_relative(apogee_home()).generic_string());
        }
#if !defined(_WIN32)
        // People's folders are private, whatever the umask: each holds what
        // one person kept.
        if (!make_private(path, result)) {
            return result;
        }
#endif
    }
    return result;
}

std::filesystem::path files_dir_of(std::string_view person) {
    return person_home(person) / "files";
}

std::filesystem::path embeddings_dir_of(std::string_view person) {
    return person.empty() ? embeddings_dir() : person_home(person) / "embeddings";
}

namespace {

/// The process's reach: set once by a member's child.
struct ReachSlot {
    std::mutex mutex;
    std::optional<CollectionReach> reach;
};

ReachSlot& reach_slot() {
    static ReachSlot slot;
    return slot;
}

/// The reach bound to this thread, or none.
thread_local const std::optional<CollectionReach>* thread_reach = nullptr;

[[nodiscard]] std::string store_file(std::string_view name) {
    return std::string{name} + ".db";
}

/// The `.db` stems in `dir`, unsorted.
void stems_in(const std::filesystem::path& dir, std::vector<std::string>& out) {
    std::error_code code;
    if (!std::filesystem::is_directory(dir, code)) {
        return;
    }
    for (const auto& entry : std::filesystem::directory_iterator{dir, code}) {
        if (code) {
            break;
        }
        std::error_code kind;
        if (entry.is_regular_file(kind) && entry.path().extension() == ".db") {
            out.push_back(entry.path().stem().string());
        }
    }
}

/// `name`'s store under `folder` (`""` or `graphs`) by the read rule.
[[nodiscard]] std::filesystem::path reached_store(std::string_view name, std::string_view folder) {
    const std::string file = store_file(name);
    const std::filesystem::path shared =
        folder.empty() ? embeddings_dir() / file : embeddings_dir() / folder / file;
    const std::optional<CollectionReach> reach = collection_reach();
    if (!reach.has_value() || reach->person.empty()) {
        return shared;
    }
    const std::filesystem::path own_dir = embeddings_dir_of(reach->person);
    const std::filesystem::path own = folder.empty() ? own_dir / file : own_dir / folder / file;
    std::error_code code;
    if (std::filesystem::exists(own, code)) {
        return own;
    }
    if (std::ranges::find(reach->shared, name) != reach->shared.end()) {
        return shared;
    }
    return own;
}

}  // namespace

std::optional<CollectionReach> collection_reach() {
    if (thread_reach != nullptr) {
        return *thread_reach;
    }
    ReachSlot& slot = reach_slot();
    const std::scoped_lock lock{slot.mutex};
    return slot.reach;
}

void set_process_reach(std::optional<CollectionReach> reach) {
    ReachSlot& slot = reach_slot();
    const std::scoped_lock lock{slot.mutex};
    slot.reach = std::move(reach);
}

CollectionReachScope::CollectionReachScope(std::optional<CollectionReach> reach)
    : reach_{std::move(reach)}, previous_{thread_reach} {
    thread_reach = &reach_;
}

CollectionReachScope::~CollectionReachScope() {
    thread_reach = previous_;
}

bool shared_reached(std::string_view name) {
    const std::optional<CollectionReach> reach = collection_reach();
    return !reach.has_value() || reach->person.empty() ||
           std::ranges::find(reach->shared, name) != reach->shared.end();
}

std::filesystem::path collection_store_path(std::string_view name) {
    return reached_store(name, {});
}

std::filesystem::path own_collection_path(std::string_view name) {
    const std::optional<CollectionReach> reach = collection_reach();
    const std::string person = reach.has_value() ? reach->person : std::string{};
    return embeddings_dir_of(person) / store_file(name);
}

std::filesystem::path shared_collection_path(std::string_view name) {
    return embeddings_dir() / store_file(name);
}

std::filesystem::path graph_store_path(std::string_view name) {
    return reached_store(name, "graphs");
}

std::vector<std::string> reachable_collection_names() {
    std::vector<std::string> names;
    const std::optional<CollectionReach> reach = collection_reach();
    if (!reach.has_value() || reach->person.empty()) {
        stems_in(embeddings_dir(), names);
    } else {
        stems_in(embeddings_dir_of(reach->person), names);
        std::vector<std::string> shared;
        stems_in(embeddings_dir(), shared);
        for (std::string& name : shared) {
            if (std::ranges::find(reach->shared, name) != reach->shared.end()) {
                names.push_back(std::move(name));
            }
        }
    }
    std::ranges::sort(names);
    const auto [first, last] = std::ranges::unique(names);
    names.erase(first, last);
    return names;
}

std::vector<std::string> own_collection_names(std::string_view person) {
    std::vector<std::string> names;
    if (!person.empty()) {
        stems_in(embeddings_dir_of(person), names);
    }
    std::ranges::sort(names);
    return names;
}

std::string remove_person_home(std::string_view id) {
    std::filesystem::path root;
    try {
        root = person_home(id);
    } catch (const std::exception& e) {
        return e.what();
    }
    std::error_code code;
    if (!std::filesystem::exists(root, code)) {
        return {};
    }
    std::string failed;
    const auto take = [&failed](const std::filesystem::path& path) {
        std::error_code error;
        std::filesystem::remove_all(path, error);
        if (error) {
            failed += (failed.empty() ? "" : "; ") + path.string() + ": " + error.message();
        }
    };
    // The declaration first, so a row a person kept is named if it resists,
    // then whatever else their root still holds.
    for (const LayoutEntry& entry : personal_rows()) {
        take(root / entry.relative_path);
    }
    for (const std::string_view extra : kPersonExtras) {
        take(root / extra);
    }
    take(root);
    return failed;
}

std::string create_private_folders(const std::filesystem::path& folder) {
    std::string error;
    if (!platform::create_private_directories(folder, error)) {
        return error;
    }
    return {};
}

std::filesystem::path datasets_consent_path(std::string_view id) {
    return person_home(id) / "datasets-consent";
}

std::string person_in_force() {
    if (const std::optional<CollectionReach> reach = collection_reach();
        reach.has_value() && !reach->person.empty()) {
        return reach->person;
    }
    return process_person();
}

std::filesystem::path prompt_chats_dir_of(std::string_view id) {
    return person_home(id) / "cache" / "prompt" / "chats";
}

std::vector<std::filesystem::path> member_prompt_chat_dirs() {
    std::vector<std::filesystem::path> dirs;
    std::error_code code;
    const std::filesystem::path people = apogee_home() / kPeopleDir;
    if (!std::filesystem::is_directory(people, code)) {
        return dirs;
    }
    for (const auto& entry : std::filesystem::directory_iterator{people, code}) {
        const std::string id = entry.path().filename().string();
        if (!plain_person_id(id)) {
            continue;
        }
        std::filesystem::path chats = prompt_chats_dir_of(id);
        if (std::filesystem::is_directory(chats, code)) {
            dirs.push_back(std::move(chats));
        }
    }
    std::ranges::sort(dirs);
    return dirs;
}

std::filesystem::path sessions_dir() {
    return personal_home() / "sessions";
}

std::filesystem::path attachments_dir() {
    return personal_home() / "attachments";
}

std::filesystem::path memory_dir() {
    return personal_home() / "memory";
}

std::filesystem::path recall_index_path() {
    return memory_dir() / "chats.db";
}

std::filesystem::path logs_dir() {
    return apogee_home() / "logs";
}

std::filesystem::path audit_dir() {
    return apogee_home() / "audit";
}

std::filesystem::path usage_dir() {
    return apogee_home() / "usage";
}

std::filesystem::path models_dir() {
    return apogee_home() / "models";
}

std::filesystem::path embeddings_dir() {
    return apogee_home() / "embeddings";
}

std::filesystem::path notes_dir() {
    return personal_home() / "notes";
}

std::filesystem::path mcp_servers_dir() {
    return apogee_home() / "mcp";
}

std::filesystem::path cache_dir() {
    return apogee_home() / "cache";
}

std::filesystem::path prompt_cache_dir() {
    return cache_dir() / "prompt";
}

std::filesystem::path video_work_dir() {
    return cache_dir() / "video";
}

std::filesystem::path provider_cache_path() {
    return cache_dir() / "providers.json";
}

std::filesystem::path roster_cache_path() {
    return cache_dir() / "model-rosters.json";
}

std::filesystem::path weight_hash_cache_path() {
    return cache_dir() / "weight-hashes.json";
}

std::filesystem::path update_check_path() {
    return cache_dir() / "update-check.json";
}

std::filesystem::path training_dir() {
    return apogee_home() / "training";
}

std::filesystem::path training_datasets_dir() {
    return training_dir() / "datasets";
}

std::filesystem::path training_raw_datasets_dir() {
    return training_datasets_dir() / "raw";
}

std::filesystem::path training_staged_dir() {
    return training_dir() / "staged";
}

std::filesystem::path training_kits_dir() {
    return training_dir() / "kits";
}

std::filesystem::path training_regimes_dir() {
    return training_dir() / "regimes";
}

std::filesystem::path training_scripts_dir() {
    return training_dir() / "scripts";
}

std::filesystem::path training_venv_dir() {
    return training_dir() / "venv";
}

std::filesystem::path training_runs_dir() {
    return training_dir() / "runs";
}

std::filesystem::path training_versions_dir() {
    return training_dir() / "versions";
}

std::filesystem::path training_suites_dir() {
    return training_dir() / "suites";
}

std::filesystem::path training_pipelines_dir() {
    return training_dir() / "pipelines";
}

std::filesystem::path training_regime_dir() {
    return training_dir() / "regime";
}

std::filesystem::path training_cycle_dir() {
    return training_dir() / "cycle";
}

std::filesystem::path tasks_dir() {
    return personal_home() / "tasks";
}

std::filesystem::path symphonies_dir() {
    return apogee_home() / "symphonies";
}

std::filesystem::path recipes_dir() {
    return apogee_home() / "recipes";
}

std::filesystem::path review_skills_dir() {
    return apogee_home() / "review-skills";
}

std::filesystem::path review_dir() {
    return apogee_home() / "review";
}

std::filesystem::path prompts_dir() {
    return apogee_home() / "prompts";
}

std::filesystem::path schemas_dir() {
    return apogee_home() / "schemas";
}

std::filesystem::path analyses_dir() {
    return personal_home() / "analyses";
}

std::filesystem::path knowledge_dir() {
    return personal_home() / "knowledge";
}

std::filesystem::path knowledge_raw_dir() {
    return knowledge_dir() / "raw";
}

bool supports_private_modes() noexcept {
#if defined(_WIN32)
    return false;
#else
    return true;
#endif
}

SeedResult seed_data_directory() {
    try {
        return seed_data_directory(apogee_home());
    } catch (const std::exception& e) {
        SeedResult result;
        result.error = e.what();
        return result;
    }
}

SeedResult seed_data_directory(const std::filesystem::path& root) {
    SeedResult result;

    // Only the root is handled outside the rows -- it is the thing they are
    // relative to, not a member of the list.
    const auto make = [&result](const std::filesystem::path& path,
                                const std::string& label) -> bool {
        std::error_code code;
        const bool existed = std::filesystem::exists(path, code);
        if (!existed) {
            std::filesystem::create_directories(path, code);
            if (code) {
                result.error = "could not create " + path.string() + ": " + code.message();
                return false;
            }
            result.created.push_back(label);
        }
        return true;
    };

    if (!make(root, ".")) {
        return result;
    }

    for (const LayoutEntry& entry : data_directories()) {
        if (!make(root / entry.relative_path, std::string{entry.relative_path})) {
            return result;
        }
    }

#if !defined(_WIN32)
    // Tighten what may hold secrets. Done after creation rather than via a
    // umask dance so the result does not depend on the caller's environment --
    // an installer run under a permissive umask must still produce 0700.
    for (const LayoutEntry& entry : data_directories()) {
        if (!entry.private_mode) {
            continue;
        }
        std::error_code code;
        std::filesystem::permissions(root / entry.relative_path, std::filesystem::perms::owner_all,
                                     std::filesystem::perm_options::replace, code);
        if (code) {
            result.error = "could not set permissions on " + (root / entry.relative_path).string() +
                           ": " + code.message();
            return result;
        }
    }
#endif

    // The bundled agents' files, skip-if-present, through the one seeding
    // path -- so `check --fix` and both installers materialise them alike.
    AssetSeedResult assets = seed_bundled_assets(root);
    for (std::string& file : assets.created) {
        result.created.push_back(std::move(file));
    }
    result.updated = std::move(assets.updated);
    result.removed = std::move(assets.removed);
    if (!assets.ok()) {
        result.error = assets.error;
    }

    return result;
}

}  // namespace apogee::harness
