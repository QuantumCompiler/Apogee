#include "contracts/layout.h"

#include <array>
#include <system_error>

#include "contracts/assets.h"
#include "contracts/paths.h"

namespace apogee::harness {
namespace {

/// THE list. Everything else in this file, and every install path, reads it.
///
/// Order matters only for readability -- `create_directories` handles nesting
/// -- but keeping it stable keeps `apogee check` output stable, and diffing
/// two installs is easier when both enumerate in the same order.
constexpr std::array<LayoutEntry, 21> kDirectories{{
    // `config` is a row like any other, even though `config_dir()` is the
    // accessor callers use. Leaving it out was the first version, and it
    // immediately produced the bug this whole file exists to prevent: seeding
    // created it as a special case, `check --fix` enumerated the rows and did
    // not, and the two install paths disagreed by one directory. It is private
    // because a config may carry an inline API key.
    {"config", "config.json and anything else the config engine owns", true, true},
    {"logs", "operational log, one file per day", false, true},
    {"sessions", "persisted chat transcripts", true, true},
    // As private as the chats they belong to: an attachment's text is
    // whatever the user attached to a conversation (26d).
    {"attachments", "each chat's attached files, indexed; deleted with the chat", true, true},
    // Summaries of the chats themselves, as private as they are (26l).
    {"memory", "summaries of past chats, searched by recall; a chat's goes with it", true, true},
    {"models",
     "the model store: <model>/gguf and <model>/safetensors, one directory per set of weights "
     "(models/store.h)",
     false, true},
    {"embeddings", "vector stores for RAG", false, true},
    {"notes", "notes the model keeps for you (the write_note / read_note tools)", false, true},
    {"mcp", "MCP servers scaffolded by 'apogee mcp create', one directory each", false, true},
    {"prompts", "agents' system prompts, loaded by 'apogee analyze --agent'", false, true},
    {"schemas", "agents' output schemas (JSON Schema), loaded beside the prompts", false, true},
    {"analyses", "reports saved by 'apogee analyze', one directory per agent", false, true},
    // The shipped starters seed here, and a spec file the user drops beside
    // them plays by its name too (27q).
    {"symphonies",
     "symphony spec files -- the shipped starters and any of your own, played by "
     "name ('apogee symphonies')",
     false, true},
    {"knowledge", "captured decision records' raw conversations (knowledge/raw)", true, true},
    {"training",
     "training datasets, kits, scripts and the Python environment ('apogee datasets' / 'apogee "
     "train')",
     true, true},
    // A task's ledger names its goal, its plan and its checks -- the user's
    // own words, and the model's -- so it is as private as the chat it
    // drives (27h).
    {"tasks", "task ledgers ('apogee task'), one directory per task, and the one-task lock", true,
     true},
    // The shipped recipes seed here, and a recipe file the user drops beside
    // them runs by its name too (40c).
    {"recipes",
     "task recipes -- the shipped starters and any of your own, run by name ('apogee task run "
     "--recipe')",
     false, true},
    // The shipped review skills seed here, and a skill the user drops beside
    // them is a lens the review runs by its name too (48b).
    {"review-skills",
     "review skills -- the shipped lenses and any of your own, each a markdown file ('apogee "
     "review skills')",
     false, true},
    // What a review sweep keeps between runs (48d): a target's watermark,
    // the one lock, and each sweep's documents -- findings about code the
    // user may not have published, so as private as the tasks.
    {"review",
     "review sweep state -- each target's watermark, the sweep lock, and each sweep's documents "
     "('apogee review sweep')",
     true, true},
    // Who changed, approved or used what (62f): actors, peers, actions and
    // the names they touched -- metadata about the people and apps that use
    // this install, so private, and user data that reset and uninstall ask
    // before removing.
    {"audit", "who changed, approved or used what, one file per day, kept audit.keep_days", true,
     true},
    {"cache", "downloads and scratch state, safe to delete", false, false},
}};

}  // namespace

std::span<const LayoutEntry> data_directories() noexcept {
    return kDirectories;
}

std::filesystem::path sessions_dir() {
    return apogee_home() / "sessions";
}

std::filesystem::path attachments_dir() {
    return apogee_home() / "attachments";
}

std::filesystem::path memory_dir() {
    return apogee_home() / "memory";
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

std::filesystem::path models_dir() {
    return apogee_home() / "models";
}

std::filesystem::path embeddings_dir() {
    return apogee_home() / "embeddings";
}

std::filesystem::path notes_dir() {
    return apogee_home() / "notes";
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
    return apogee_home() / "tasks";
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
    return apogee_home() / "analyses";
}

std::filesystem::path knowledge_dir() {
    return apogee_home() / "knowledge";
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
