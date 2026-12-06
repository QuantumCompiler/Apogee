#pragma once

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

/// **The on-disk contract.** One declaration of what `~/.apogee/` contains,
/// read by every path that creates it and by the one that validates it.
///
/// This exists to prevent *silent install drift*: `make install` seeding one
/// thing, `install.sh` another, the updater a third, and `check` validating a
/// fourth list — each correct when written, and diverging one commit at a
/// time. Nothing fails loudly; a fresh install simply lacks a directory some
/// command needs months later.
///
/// The fix is structural rather than procedural. The layout is declared **once,
/// here**, and every consumer enumerates it instead of restating it:
///
///   - `seed_data_directory()` creates exactly these entries (both installers
///     call the binary to do it, so neither shell script owns a copy of the
///     list),
///   - `apogee check` validates exactly these entries,
///   - `apogee reset` plans its removals from exactly these entries, and its
///     `--keep` accepts and completes exactly them,
///   - the CI parity gate diffs two installs against each other.
///
/// Adding a directory means adding one row below. A contributor cannot forget
/// to teach the installer or the doctor about it, because neither one knows
/// anything the row does not say.
namespace apogee::harness {

/// One directory in the contract.
struct LayoutEntry {
    /// Path relative to `apogee_home()`.
    std::string_view relative_path;

    /// What lives here. Printed by `apogee check` and by `--explain`, so it is
    /// written for a user reading diagnostic output, not for a maintainer.
    std::string_view purpose;

    /// Whether the directory may hold secrets, and so must not be group- or
    /// world-readable. POSIX only; Windows has no equivalent and the mode
    /// check reports as skipped there rather than silently passing.
    bool private_mode = false;

    /// Whether the directory holds the user's own data — models they supplied,
    /// conversations they had. `apogee uninstall` and `apogee reset` prompt
    /// before removing a tree containing any of these, and never delete one
    /// under `--yes` without having said so.
    bool user_data = false;
};

/// Every directory `~/.apogee/` must contain, in creation order.
[[nodiscard]] std::span<const LayoutEntry> data_directories() noexcept;

// --- Resolved paths ---------------------------------------------------------
//
// One accessor per entry. They exist so callers name a concept rather than
// concatenating a string: a literal "sessions" spelled in three files is the
// same drift this file exists to prevent, one level down.

[[nodiscard]] std::filesystem::path sessions_dir();
/// `<APOGEE_HOME>/attachments` -- each chat's attachment index,
/// `<chat id>.db`, deleted with the chat (26d). Private, like the sessions.
[[nodiscard]] std::filesystem::path attachments_dir();
/// `<APOGEE_HOME>/memory` -- recall's summaries of past chats (26l), and
/// `pending/`, one marker per chat due a summary, naming the process that
/// has it open. Private, like the sessions.
[[nodiscard]] std::filesystem::path memory_dir();
/// `memory/chats.db` -- the summaries' index, one source per chat id.
[[nodiscard]] std::filesystem::path recall_index_path();
[[nodiscard]] std::filesystem::path logs_dir();
/// `<root>/audit` (62f): the audit log's day files, `0700`, each `0600`.
[[nodiscard]] std::filesystem::path audit_dir();
[[nodiscard]] std::filesystem::path models_dir();
[[nodiscard]] std::filesystem::path embeddings_dir();

/// `<APOGEE_HOME>/notes` -- the notes toolset's directory.
[[nodiscard]] std::filesystem::path notes_dir();

/// `<APOGEE_HOME>/mcp` -- scaffolded MCP servers, one directory each.
[[nodiscard]] std::filesystem::path mcp_servers_dir();

/// `<APOGEE_HOME>/prompts` -- agents' system prompts (`apogee analyze --agent`).
[[nodiscard]] std::filesystem::path prompts_dir();

/// `<APOGEE_HOME>/schemas` -- agents' output schemas.
[[nodiscard]] std::filesystem::path schemas_dir();

/// `<APOGEE_HOME>/analyses` -- saved `analyze` reports, one directory per agent.
[[nodiscard]] std::filesystem::path analyses_dir();

/// `<APOGEE_HOME>/knowledge` -- the knowledge layer's own files: the raw
/// conversations behind captured records live in `raw/` beneath it. Private:
/// a raw conversation may hold anything the user typed.
[[nodiscard]] std::filesystem::path knowledge_dir();

/// `<APOGEE_HOME>/knowledge/raw` -- one `<record id>.md` per archived
/// conversation. Created by the first capture, never seeded, never exported.
[[nodiscard]] std::filesystem::path knowledge_raw_dir();

/// `<APOGEE_HOME>/training` -- the training track's own files: prepared
/// datasets, the kits and Python drivers seeding materialises, and the
/// virtual environment Apogee owns. Private: a dataset mined from the user's
/// sessions holds their own words. The subdirectories are created by first
/// use or by seeding, never restated as rows.
[[nodiscard]] std::filesystem::path training_dir();
/// `training/datasets` -- trainer-ready JSONL, one file per dataset.
[[nodiscard]] std::filesystem::path training_datasets_dir();
/// `training/datasets/raw` -- downloaded dataset files, for `prepare`.
[[nodiscard]] std::filesystem::path training_raw_datasets_dir();
/// `training/kits` -- the seeded training kits, plus the user's own.
[[nodiscard]] std::filesystem::path training_kits_dir();
/// `training/regimes` -- regime spec files (42a): the shipped ones seeded
/// skip-if-present, and any the user drops beside them, run by name.
[[nodiscard]] std::filesystem::path training_regimes_dir();
/// `training/scripts` -- the seeded Python drivers.
[[nodiscard]] std::filesystem::path training_scripts_dir();
/// `training/venv` -- the Python environment `apogee train setup` creates.
[[nodiscard]] std::filesystem::path training_venv_dir();
/// `training/runs` -- one directory per fine-tuning run: the manifest, the
/// adapter, the fused checkpoint while it exists. Created by the first run.
[[nodiscard]] std::filesystem::path training_runs_dir();
/// `training/versions` -- one ledger per backend (`<backend>.json`) and its
/// adapter versions (53b: `<backend>/v<N>.lora.gguf`, or the directory
/// `<backend>/v<N>.lora`); a merged version lives in the model store.
/// Created by the first promote.
[[nodiscard]] std::filesystem::path training_versions_dir();
/// `training/suites` -- hand-written eval suites; `train eval --suite <name>`
/// looks here. Created by first use, never seeded.
[[nodiscard]] std::filesystem::path training_suites_dir();
/// `training/pipelines` -- one directory per pipeline run holding its
/// manifest; the stage runs themselves live under `training/runs`. Created
/// by the first `train pipeline run`.
[[nodiscard]] std::filesystem::path training_pipelines_dir();
/// `training/regime` -- one work directory per regime run: the synthesised
/// dataset and the materialised eval suite per kit. Created by the first
/// `train regime run`.
[[nodiscard]] std::filesystem::path training_regime_dir();
/// `training/cycle` -- the continuous cycle's state: `history.json`,
/// `cycle.lock`, the `queue/` the directory source reads (and its
/// `consumed/`), and `work/` for the merged dataset. Created by the first
/// `train cycle run`.
[[nodiscard]] std::filesystem::path training_cycle_dir();
/// `<APOGEE_HOME>/tasks` -- the task runner's state (27h): one directory
/// per task holding its ledger, `task.json`, rewritten on every transition,
/// and a halt or cancel request another process left for the running one;
/// `task.lock`, the PID lock one running task holds. Private: a ledger
/// names the goal and the plan.
[[nodiscard]] std::filesystem::path tasks_dir();
/// `<APOGEE_HOME>/symphonies` -- symphony spec files (27q): the shipped
/// starters, seeded skip-if-present, and any the user drops beside them, each
/// played by its file's name.
[[nodiscard]] std::filesystem::path symphonies_dir();
/// `<APOGEE_HOME>/recipes` -- task recipe files (40c): the shipped starters,
/// seeded skip-if-present, and any the user drops beside them, each run by
/// its file's name (`task run --recipe <name>`).
[[nodiscard]] std::filesystem::path recipes_dir();
/// `<APOGEE_HOME>/review-skills` -- review skills (48b): the shipped lenses,
/// seeded skip-if-present, and any markdown file the user drops beside them,
/// each run by its file's name.
[[nodiscard]] std::filesystem::path review_skills_dir();
/// `<APOGEE_HOME>/review` -- a review sweep's state (48d): `watermarks.json`
/// (each target's newest merge request handled), `sweep.lock` (the one
/// sweep at a time) and `sweeps/` (each sweep's document). Private: it holds
/// findings about code that may not be public.
[[nodiscard]] std::filesystem::path review_dir();
[[nodiscard]] std::filesystem::path cache_dir();
/// `cache/prompt` -- a local model's attention cache kept between processes
/// (26j): `models/<model>/` holds each model's prefix files (the state after
/// a system prompt and tools) with the model file they were made with, and
/// `chats/` one private file per saved chat. Capped, the least recently used
/// evicted; safe to delete like the rest of `cache/`. Created by the first
/// cached prompt.
[[nodiscard]] std::filesystem::path prompt_cache_dir();

/// `cache/video` -- the throwaway working directories a video generation
/// writes its request, its frames and its assembled clip into (49b),
/// `run-<pid>-<random>/` each, removed when the run ends and swept by the
/// next run when the process that made one is gone. Safe to delete like the
/// rest of `cache/`; created by the first generation.
[[nodiscard]] std::filesystem::path video_work_dir();

/// `cache/providers.json` -- what the last provider scan found (28a): each
/// provider's tier and evidence, the binary fingerprints its version probes
/// were asked for, and the date each provider last answered a real turn.
/// A file, not a row: created by the first scan, never seeded, and safe to
/// delete like the rest of `cache/` -- the next scan rebuilds it.
[[nodiscard]] std::filesystem::path provider_cache_path();

/// `cache/model-rosters.json` -- each cloud provider type's live model
/// roster as its vendor last listed it (M13), with the date it was fetched.
/// A file like the provider cache: created by a registration or an explicit
/// refresh, never seeded, disposable, rebuilt on the next fetch.
[[nodiscard]] std::filesystem::path roster_cache_path();

/// `cache/weight-hashes.json` -- the sha256 of each set of base weights an
/// adapter is pinned to (53a), remembered by the file's identity (its path,
/// size and modification time, the prompt cache's own rule), so a base of
/// gigabytes is read once per change rather than at every load. A file like
/// the provider cache: written by the first check, never seeded, safe to
/// delete -- the next load reads the weights again.
[[nodiscard]] std::filesystem::path weight_hash_cache_path();

/// `cache/update-check.json` -- the update notifier's last check (64a): when
/// it looked and the latest release it saw. A file like the provider cache:
/// written by the notifier only where `cache/` already is, never seeded,
/// safe to delete -- the next check after it looks again -- and taken by
/// `reset` and `uninstall` with the rest of the tree.
[[nodiscard]] std::filesystem::path update_check_path();

/// What `seed_data_directory()` did.
struct SeedResult {
    /// Directories -- and bundled asset files -- that did not exist and were
    /// created, relative to the root.
    std::vector<std::string> created;
    /// Converter files an earlier Apogee seeded, brought up to this build's
    /// (`seed_bundled_assets`), or removed when it no longer ships them.
    std::vector<std::string> updated;
    std::vector<std::string> removed;

    /// Non-empty on failure. Seeding is all-or-nothing from the caller's point
    /// of view: a partial layout is exactly the state the parity rule exists to
    /// prevent, so a failure is reported rather than half-applied silently.
    std::string error;

    [[nodiscard]] bool ok() const noexcept {
        return error.empty();
    }
};

/// Creates every directory in the contract under `root`, with the right modes.
/// Idempotent.
///
/// **This is the only implementation.** `apogee check --fix` calls it, and both
/// installers call `check --fix` -- so there is exactly one piece of code that
/// knows how to build the tree. An earlier version had a second copy inside the
/// doctor, and a deliberate drift injected into this one went completely
/// undetected: the copy the installers actually reached was still correct. Two
/// implementations of the layout is the bug, even when both are right.
///
/// **Deliberately does not write the config file.** That is `apogee config
/// init`'s job and goes through the one config mutation path; a second writer
/// here would be the same mistake in the one place the repo already has an
/// invariant about it.
///
/// It DOES materialise the bundled agents' prompt and schema files (see
/// `harness/assets.h`), skip-if-present: they are assets landing under the
/// data directory, and the parity rule says every install path seeds them
/// identically -- which is true by construction only when the one seeding
/// implementation does it.
[[nodiscard]] SeedResult seed_data_directory(const std::filesystem::path& root);

/// Seeds the tree at `apogee_home()`.
[[nodiscard]] SeedResult seed_data_directory();

/// Whether this platform can express "private to this user" as a file mode.
///
/// False on Windows, whose ACL model has no `0700`. Callers use it to report a
/// mode check as *skipped on this platform* rather than passing it vacuously —
/// a check that silently succeeds where it cannot run is worse than one that
/// says it did not run.
[[nodiscard]] bool supports_private_modes() noexcept;

}  // namespace apogee::harness
