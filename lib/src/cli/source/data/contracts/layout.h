#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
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

/// Whose a row is on a server with several people (63b). The one place that
/// says it: seeding a person, `check`, `reset` and removing a person
/// enumerate it, and no second list of personal folders exists anywhere.
enum class LayoutScope : std::uint8_t {
    /// Each person's own: the owner's at the root, a member's under
    /// `people/<id>/` (`person_home`). Read through `personal_home()`.
    Personal,
    /// One for everyone the server serves: models, stores, recipes.
    Shared,
    /// The server's own: its config, logs, audit -- the owner's to run.
    Admin,
};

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

    /// Whose it is (63b). Deliberately without a default: every row states
    /// its scope, and a row that left it out is a compiler warning on every
    /// CI compiler (`-Wmissing-field-initializers`).
    LayoutScope scope;
};

/// Every directory `~/.apogee/` must contain, in creation order.
[[nodiscard]] std::span<const LayoutEntry> data_directories() noexcept;

/// The personal rows (`LayoutScope::Personal`), in the declaration's order.
[[nodiscard]] std::vector<LayoutEntry> personal_rows();

struct SeedResult;

// --- People (63b) -----------------------------------------------------------
//
// A member's personal rows live under `<APOGEE_HOME>/people/<id>/`; the
// owner's stay at the root, where they always were. `people/` is declared
// here and never seeded: a fresh install's tree is unchanged, and only a
// member's first kept record makes it.

/// `people`, the folder every member's root sits in.
inline constexpr std::string_view kPeopleDir = "people";

/// What a member's root holds besides the personal rows: their own vector
/// stores and their own folder for the served file tools (63f's).
[[nodiscard]] std::span<const std::string_view> person_extras() noexcept;

/// `<APOGEE_HOME>/people/<id>`. Throws `std::invalid_argument` for an id
/// that is empty, `.`/`..`, or holds anything but letters, digits, `_` and
/// `-`: a person id is a name, never a path.
[[nodiscard]] std::filesystem::path person_home(std::string_view id);

/// The root of `person`'s personal rows: `apogee_home()` for the owner (an
/// empty person), else `person_home(person)`.
[[nodiscard]] std::filesystem::path home_of(std::string_view person);

/// `person`'s `sessions/` and `tasks/`, from any process (the server's own,
/// which stores a member's served sessions and runs their served tasks).
[[nodiscard]] std::filesystem::path sessions_dir_of(std::string_view person);
[[nodiscard]] std::filesystem::path tasks_dir_of(std::string_view person);
/// `person`'s `notes/` (63f): what a served request's notes tools work in.
[[nodiscard]] std::filesystem::path notes_dir_of(std::string_view person);

/// Where the task slots sit for the ledgers under `tasks_root` (63e): the
/// install's `<home>/tasks` for a member's `<home>/people/<id>/tasks`, else
/// `tasks_root` itself -- the owner's first slot its `task.lock`, every other
/// under its `slots/`, so one install's slots are counted in one place.
[[nodiscard]] std::filesystem::path task_lock_dir(const std::filesystem::path& tasks_root);

/// Creates `id`'s root and every personal row under it, plus
/// `person_extras()`, each `0700` (the root and `people/` too). Idempotent.
/// Only a member whose records are kept is seeded -- never by
/// `seed_data_directory`.
[[nodiscard]] SeedResult seed_person(std::string_view id);

/// `person`'s own folder for the served file tools (63f): `files/` under
/// their root, where a member's file tools, shell and git start. The owner's
/// requests keep `tools.fs_root`, so the owner has no such folder.
[[nodiscard]] std::filesystem::path files_dir_of(std::string_view person);

/// `person`'s own vector stores (63f): `embeddings/` under a member's root,
/// the install's `embeddings_dir()` for the owner (an empty person). A
/// member's own collections are files here, never config entries.
[[nodiscard]] std::filesystem::path embeddings_dir_of(std::string_view person);

// --- Whose collections a run reaches (63f) ----------------------------------
//
// A collection is the install's (shared, `embeddings/`) or one member's own
// (`people/<id>/embeddings/`). With no reach in force -- every standalone
// run, the owner's every request -- a name resolves at the install's root,
// as it always did. A member's run carries a reach: their person and the
// shared names their access hands out (computed by the `scope` module's
// `visible_collections`, a named graph among them only when every collection
// it spans is). Every reader of a store resolves its name here, so no door
// keeps its own idea of whose a collection is.

/// A member's reach.
struct CollectionReach {
    /// The member's id (`p_…`).
    std::string person{};
    /// The shared collections (and named graphs) handed out to them.
    std::vector<std::string> shared{};
    /// Whether anything of theirs is kept (false for a Limited guest).
    bool keeps = true;
};

/// The reach in force on this thread (a served request's), else the
/// process's (a member's child), else none.
[[nodiscard]] std::optional<CollectionReach> collection_reach();

/// Sets the process's reach -- `adopt_scope_file`'s one call; `nullopt` lets
/// go of it.
void set_process_reach(std::optional<CollectionReach> reach);

/// Puts `reach` in force on this thread for the scope's lifetime: a served
/// request's turn runs under its person's.
class CollectionReachScope {
public:
    explicit CollectionReachScope(std::optional<CollectionReach> reach);
    ~CollectionReachScope();

    CollectionReachScope(const CollectionReachScope&) = delete;
    CollectionReachScope& operator=(const CollectionReachScope&) = delete;
    CollectionReachScope(CollectionReachScope&&) = delete;
    CollectionReachScope& operator=(CollectionReachScope&&) = delete;

private:
    std::optional<CollectionReach> reach_;
    const std::optional<CollectionReach>* previous_ = nullptr;
};

/// Whether the shared collection (or graph) `name` is reached: always with no
/// reach, else when it is handed out.
[[nodiscard]] bool shared_reached(std::string_view name);

/// Where a read of the collection `name` opens: with no reach the install's
/// `embeddings/<name>.db`; for a member their own first, then a shared one
/// handed to them, else their own spelling (which a read finds absent) --
/// never a shared one outside their reach, never another member's.
[[nodiscard]] std::filesystem::path collection_store_path(std::string_view name);

/// Where a capture writes `name`: the reach's own (a member's), else the
/// install's.
[[nodiscard]] std::filesystem::path own_collection_path(std::string_view name);

/// The install's shared `embeddings/<name>.db`, whoever asks: `knowledge
/// share`'s target.
[[nodiscard]] std::filesystem::path shared_collection_path(std::string_view name);

/// `collection_store_path`'s rule for a built graph, under `graphs/`.
[[nodiscard]] std::filesystem::path graph_store_path(std::string_view name);

/// The collections a run reaches, sorted and once each: the stores on disk at
/// the install's root with no reach; a member's own and the shared ones
/// handed out that exist.
[[nodiscard]] std::vector<std::string> reachable_collection_names();

/// The names of `person`'s own collections on disk, sorted (empty for the
/// owner, whose are the install's).
[[nodiscard]] std::vector<std::string> own_collection_names(std::string_view person);

/// Removes `id`'s root whole: each personal row and extra it declares, then
/// whatever else is left of it. Empty on success (absent is success), else
/// what could not be removed.
[[nodiscard]] std::string remove_person_home(std::string_view id);

/// Makes `folder` and every folder above it that is missing, each owner-only
/// (0700) from its first instant (63g): how a writer of a person's file makes
/// the folders it needs, so a personal row is private by the code that
/// writes it, never only once `check --fix` has run. A folder already there
/// keeps its mode. The error, or empty. Windows makes them plainly.
[[nodiscard]] std::string create_private_folders(const std::filesystem::path& folder);

/// `<home>/people/<id>/datasets-consent` (63g): present while the member
/// `id` has turned on `datasets consent`, so their chats may join a dataset
/// the owner names them for. A file of their root, never an entry in the
/// shared config, and gone with the person.
[[nodiscard]] std::filesystem::path datasets_consent_path(std::string_view id);

/// The person whose work this thread is doing (63g): a served request's
/// member (its collection reach), else the process's person
/// (`process_person`), else empty -- the owner's.
[[nodiscard]] std::string person_in_force();

/// `<home>/people/<id>/cache/prompt/chats` (63g): where a member's per-chat
/// prompt-cache files live -- disposable as the install's, and gone with
/// the person.
[[nodiscard]] std::filesystem::path prompt_chats_dir_of(std::string_view id);

/// Every member's prompt-cache chat folder that exists, for the install's
/// one cap (63g).
[[nodiscard]] std::vector<std::filesystem::path> member_prompt_chat_dirs();

// --- Resolved paths ---------------------------------------------------------
//
// One accessor per entry. They exist so callers name a concept rather than
// concatenating a string: a literal "sessions" spelled in three files is the
// same drift this file exists to prevent, one level down.

/// The personal accessors -- `sessions_dir`, `attachments_dir`,
/// `memory_dir` (and with it the recall index and its pending markers),
/// `notes_dir`, `analyses_dir`, `knowledge_dir` and `tasks_dir` -- resolve
/// through `personal_home()` (63b): the owner's at the root, a member's
/// process's under their own root. Every other row is the install's.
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
/// `<root>/usage` (63c): the usage ledger's month files, `0700`, each
/// `0600` -- the server's own, never under a person's root.
[[nodiscard]] std::filesystem::path usage_dir();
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
/// `training/staged` -- exports of the person's own sessions awaiting their
/// review (61a), one folder each, owner-only: no trainer, pipeline, regime or
/// cycle lists it, and only `datasets review --accept` moves one into
/// `training/datasets`.
[[nodiscard]] std::filesystem::path training_staged_dir();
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
/// looks here. Seeded since 61b with the bundled `apogee-protocol` suite;
/// `datasets holdout` writes a split's `<name>.protocol.jsonl` here.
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
