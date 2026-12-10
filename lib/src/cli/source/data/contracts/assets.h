#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "contracts/config.h"

/// The bundled agents: three review workflows compiled into the binary --
/// `security-review`, `release-notes`, `merge-request` -- and materialised
/// as files under the data directory by the ONE seeding path, so both
/// installers get them for free and a user's edits survive an update.
///
/// **Compiled in, like the config template.** Nothing has to be found on
/// disk for `apogee analyze --agent security-review` to run: the prompt and
/// schema texts are here, byte-identical to the shipped files under
/// `lib/src/cli/assets/`, and a test fails the build if they drift.
///
/// **Seeded skip-if-present.** `seed_bundled_assets` writes each file only
/// when it is absent, which is what makes the on-disk copy the user's: an
/// edited prompt is read back on the next run and never overwritten by a
/// re-seed.
///
/// **A config entry of the same name wins.** The bundled definition is the
/// default the file may override -- to pin a model, say -- and a bundled
/// agent whose files are missing falls back to the compiled-in text rather
/// than failing, so a fresh `config init` with no `check --fix` still runs.
namespace apogee::harness {

struct BundledAgent {
    std::string_view name;
    std::string_view description;
    /// The shipped `prompts/<name>.txt`, byte for byte.
    std::string_view prompt;
    /// The shipped `schemas/<name>-output.json`, byte for byte.
    std::string_view schema;
};

/// The three, in the order `analyze --list` shows them.
[[nodiscard]] std::span<const BundledAgent> bundled_agents() noexcept;

[[nodiscard]] const BundledAgent* find_bundled_agent(std::string_view name) noexcept;

/// The entry a bundled agent runs as when the config does not override it:
/// its files by relative path, a read-only tool policy, and its own
/// `save_subdir`.
[[nodiscard]] AgentConfig bundled_agent_config(const BundledAgent& agent);

/// A shipped persona (41c): a session's standing system prompt, compiled in
/// and byte-identical to `assets/personas/<name>.txt` by test -- never
/// seeded, never saved into a conversation. `coder` is the one execute
/// carries in a project when no `-s` is given.
struct BundledPersona {
    std::string_view name;
    std::string_view text;
};

/// The personas, by name (`assets_agents.cpp`, written by
/// `scripts/generate_agent_assets.py`).
[[nodiscard]] std::span<const BundledPersona> bundled_personas() noexcept;

/// The persona `name` (exactly), or nullptr.
[[nodiscard]] const BundledPersona* find_bundled_persona(std::string_view name) noexcept;

/// `prompts/<name>.txt` and `schemas/<name>-output.json`, relative to the
/// data directory -- the paths the bundled entries and the scaffold write.
[[nodiscard]] std::string bundled_prompt_relative_path(std::string_view name);
[[nodiscard]] std::string bundled_schema_relative_path(std::string_view name);

/// The agent `name` resolves to: the config's entry when it has one, else
/// the bundled definition of that name, else nothing. `bundled_out`, when
/// non-null, receives the bundled definition the entry shadows or is, so a
/// caller can fall back to the compiled-in text for a missing file.
[[nodiscard]] std::optional<AgentConfig> resolve_agent(const Config& config, std::string_view name,
                                                       const BundledAgent** bundled_out = nullptr);

/// Every runnable agent by name: the bundled three first (unless the config
/// overrides one, in which case the entry is listed in its place), then the
/// rest of the config's entries in the map's order.
struct NamedAgent {
    std::string name;
    AgentConfig config;
    bool bundled = false;
    /// A config entry standing in for a bundled agent of the same name.
    bool overrides_bundled = false;
};

[[nodiscard]] std::vector<NamedAgent> all_agents(const Config& config);

/// Resolves an agent's prompt or schema path: `${ENV}` and `~` expanded,
/// and a relative path taken against `home` -- the data directory the
/// config lives in, so a `--config` temp tree stays hermetic.
[[nodiscard]] std::filesystem::path resolve_agent_path(const std::filesystem::path& home,
                                                       std::string_view path);

/// Whether `file` under `root` is a bundled asset -- a prompt, a schema, a
/// kit, a script -- whose bytes are still exactly the shipped text: Apogee's,
/// not the user's. A DIRECTORY answers true when everything beneath it does
/// (a fresh install's `training/kits/`). `uninstall` asks this so a fresh
/// install's seeded files do not read as user data; an edited one does.
[[nodiscard]] bool is_unmodified_bundled_asset(const std::filesystem::path& root,
                                               const std::filesystem::path& file);

/// A bundled training kit -- one skill's teacher synthesis spec and inline
/// eval suite -- compiled in like the agents, byte-identical to the shipped
/// `assets/training/kits/<name>.yaml`, and seeded skip-if-present under
/// `training/kits/`. Four ship; the two tool kits wait for the in-text tool
/// protocol (user decision, 2026-09-19).
struct BundledKit {
    std::string_view name;
    std::string_view text;
};

/// The eight (the four general ones, and since 42b the four role-chore
/// kits), in the order `apogee datasets kits` shows them.
[[nodiscard]] std::span<const BundledKit> bundled_kits();

/// A shipped regime spec (42a): kits and tuning, never a teacher or a
/// student, compiled in byte-identical to `assets/training/regimes/<name>.yaml`
/// and seeded skip-if-present under `training/regimes/` -- the seeded copy
/// the user's once it exists, the compiled-in text standing in while it is
/// absent, as a kit's.
struct BundledRegime {
    std::string_view name;
    std::string_view text;
};

/// The shipped regimes, by name.
[[nodiscard]] std::span<const BundledRegime> bundled_regimes();

/// The regime `name` (exactly), or nullptr.
[[nodiscard]] const BundledRegime* find_bundled_regime(std::string_view name) noexcept;

/// `training/regimes/<name>.yaml`, relative to the data directory.
[[nodiscard]] std::string bundled_regime_relative_path(std::string_view name);

/// A bundled protocol suite (61b): `apogee-protocol`, the steps the protocol
/// eval scores any model on with no personal data -- product text only,
/// written against the product's own definitions and denial text --
/// compiled in byte-identical to `assets/training/suites/<name>.jsonl` and
/// seeded skip-if-present under `training/suites/`, the compiled-in text
/// standing in while no file is there, as a kit's.
struct BundledSuite {
    std::string_view name;
    std::string_view text;
};

/// The bundled protocol suites, by name.
[[nodiscard]] std::span<const BundledSuite> bundled_protocol_suites();

/// The suite `name` (exactly), or nullptr.
[[nodiscard]] const BundledSuite* find_bundled_protocol_suite(std::string_view name) noexcept;

/// `training/suites/<name>.jsonl`, relative to the data directory.
[[nodiscard]] std::string bundled_suite_relative_path(std::string_view name);

/// A bundled Python driver -- `prepare_dataset.py`, `train_mlx.py`,
/// `train_peft.py` -- compiled in, byte-identical to `assets/training/<name>`,
/// and seeded skip-if-present under `training/scripts/` so a user's edit
/// survives an update and `check` can show the drift.
struct BundledScript {
    /// The path under `training/scripts/`.
    std::string_view name;
    std::string_view text;
};

/// The three drivers, in listing order.
[[nodiscard]] std::span<const BundledScript> bundled_training_scripts();

/// The MLX drivers -- the backend's `mlx_generate.py` (27a), `models
/// convert --mlx`'s `mlx_convert.py` (27b) and the embedding backend's
/// `mlx_embed.py` (53h) -- compiled in from `assets/mlx/`,
/// byte-identical to it by test, and seeded skip-if-present beside the
/// trainers under `training/scripts/`: they run under the same Python
/// environment, a user's edit survives an update, and `check` shows the
/// drift. What runs is the seeded copy.
[[nodiscard]] std::span<const BundledScript> bundled_mlx_scripts();

/// `training/scripts/mlx_generate.py`, relative to the data directory.
[[nodiscard]] std::string bundled_mlx_driver_relative_path();

/// `training/scripts/mlx_convert.py`, relative to the data directory.
[[nodiscard]] std::string bundled_mlx_converter_relative_path();

/// `training/scripts/mlx_embed.py` (53h), relative to the data directory.
[[nodiscard]] std::string bundled_mlx_embedder_relative_path();

/// The code-execution server (47b): `code_exec_server.py`, an MCP server on
/// stdio that runs Python in a throwaway per-session directory. Compiled in
/// from `assets/mcp/`, byte-identical to it by test, and seeded
/// skip-if-present beside the drivers under `training/scripts/` -- it runs
/// under the same Python environment when there is one, and a stale copy
/// refreshes by the same retired digests. Registered by hand through
/// `mcp create --command`, like any server; what runs is the seeded copy.
[[nodiscard]] std::span<const BundledScript> bundled_mcp_scripts();

/// `training/scripts/code_exec_server.py`, relative to the data directory.
[[nodiscard]] std::string bundled_code_exec_server_relative_path();

/// The video driver (49b): `video_generate.py`, which runs one diffusion
/// pipeline from the store on a request and writes its frames. Compiled in
/// from `assets/video/`, byte-identical to it by test, and seeded
/// skip-if-present beside the drivers under `training/scripts/` -- it runs
/// under the same Python environment, and a stale copy refreshes by the
/// same retired digests. What runs is the seeded copy.
[[nodiscard]] std::span<const BundledScript> bundled_video_scripts();

/// `training/scripts/video_generate.py`, relative to the data directory.
[[nodiscard]] std::string bundled_video_driver_relative_path();

/// `training/scripts/video_generate_mlx.py` (53l), the MLX engine's video
/// driver over mlx-video's Wan generator -- one of `bundled_video_scripts`,
/// seeded beside the PyTorch one.
[[nodiscard]] std::string bundled_video_mlx_driver_relative_path();

/// `training/scripts/voice_say.py` (50a), the speech driver -- one of
/// `bundled_video_scripts`, seeded beside the video driver.
[[nodiscard]] std::string bundled_voice_driver_relative_path();

/// `training/scripts/voice_say_mlx.py` (53m), the MLX engine's speech driver
/// over mlx-audio's Kokoro -- one of `bundled_video_scripts`, seeded beside
/// the PyTorch one.
[[nodiscard]] std::string bundled_voice_mlx_driver_relative_path();

/// Every version of a seeded driver -- the trainers' and the MLX ones -- an
/// earlier Apogee shipped and this one does not, as `<name> <sha256>` with
/// the name as in `BundledScript::name`, sorted. From
/// `assets/retired-scripts.txt`, which `scripts/generate_training_assets.py`
/// extends with the committed copy of every driver it finds changed (27c).
///
/// Why it exists, the converter tree's reason one level up: seeding is
/// skip-if-present, so without it an install keeps the driver an earlier
/// Apogee seeded -- 27a's `mlx_generate.py`, which cannot read a picture, on
/// the very install that upgraded to read them. A seeded driver matching an
/// entry is that Apogee's copy, not the user's edit, and is safe to replace.
[[nodiscard]] std::span<const std::string_view> bundled_scripts_retired();

/// How a seeded driver stands against this build's copy.
enum class SeededScript : std::uint8_t {
    /// Byte-identical to this build's.
    Current,
    /// An earlier Apogee's copy, unedited: `check --fix` updates it.
    Stale,
    /// Anything else: the user's, kept, and reported as drift.
    Edited,
    /// Not seeded.
    Missing,
};

/// The driver `name` (a `bundled_training_scripts`, `bundled_mlx_scripts`,
/// `bundled_mcp_scripts` or `bundled_video_scripts` name) under `root`'s
/// `training/scripts/`. `retired` is
/// `bundled_scripts_retired()` but for tests.
[[nodiscard]] SeededScript inspect_seeded_script(
    const std::filesystem::path& root, std::string_view name,
    std::span<const std::string_view> retired = bundled_scripts_retired());

/// llama.cpp's HuggingFace -> GGUF converter, vendored verbatim at the
/// pinned revision (`third_party/llama.cpp-convert/`, its README naming
/// the revision): the entry script, its `conversion/` package and the chat
/// templates it reads by path. Compiled in like the drivers and seeded
/// under `training/scripts/convert/`; `apogee train promote` runs it under
/// the environment's interpreter. Names are paths under `training/scripts/`.
[[nodiscard]] std::span<const BundledScript> bundled_converter_files();

/// `training/scripts/convert`, relative to the data directory -- the tree
/// the converter files seed into, which the doctor checks as one row.
[[nodiscard]] std::string bundled_converter_relative_dir();

/// Every converter file version an earlier Apogee shipped and this one does
/// not, as `<name> <sha256>` with the name as in `bundled_converter_files`,
/// sorted. From `third_party/llama.cpp-convert/retired-digests.txt`, which
/// `scripts/vendor_llama_convert.py` extends before each re-vendor.
///
/// Why it exists: seeding is skip-if-present, so after a pin bump every
/// existing install would keep converting with the old llama.cpp's converter
/// -- which knows neither the new models nor the tensors the new runtime
/// expects (2026-09-23: Gemma 4 "unified" refused by the old one). A seeded
/// file matching an entry is an earlier Apogee's copy, not the user's edit,
/// and is safe to replace.
[[nodiscard]] std::span<const std::string_view> bundled_converter_retired();

/// A seeded converter tree, file by file, against this build's.
struct ConverterTreeState {
    /// Files this build ships that are not there.
    std::size_t missing = 0;
    /// Files an earlier Apogee shipped, unedited: to be updated, or removed
    /// when this build no longer ships them.
    std::size_t stale = 0;
    /// Anything else that differs: the user's, kept, and reported as drift.
    std::size_t edited = 0;

    [[nodiscard]] bool current() const noexcept {
        return missing == 0 && stale == 0 && edited == 0;
    }
};

/// `dir` is the tree (`<home>/training/scripts/convert`). `retired` is
/// `bundled_converter_retired()` but for tests.
[[nodiscard]] ConverterTreeState inspect_converter_tree(
    const std::filesystem::path& dir,
    std::span<const std::string_view> retired = bundled_converter_retired());

/// A shipped symphony starter (27q): a spec file compiled in, byte-identical
/// to `assets/symphonies/<name>.yaml` by test, and seeded skip-if-present
/// under `symphonies/` -- so, as a kit's, the seeded copy is the user's once
/// it exists and is what plays by the starter's name, the compiled-in text
/// standing in only while the file is absent. Seven ship, each showing a
/// stage feature: `summarize-verify` (output threading), `extract-facts` (a
/// grammar-held stage), `describe-answer` (a vision stage given the input's
/// image), and since 40b `redact-text` (a schema stage feeding a prose one),
/// `extract-actions`, `critique-revise` and `digest` (a chain, 27r).
struct BundledSymphony {
    std::string_view name;
    std::string_view text;
};

/// The starters, by name.
[[nodiscard]] std::span<const BundledSymphony> bundled_symphonies() noexcept;

/// The starter `name` (exactly), or nullptr.
[[nodiscard]] const BundledSymphony* find_bundled_symphony(std::string_view name) noexcept;

/// `symphonies/<name>.yaml`, relative to the data directory.
[[nodiscard]] std::string bundled_symphony_relative_path(std::string_view name);

/// A shipped task recipe (40c): a recipe file compiled in, byte-identical to
/// `assets/recipes/<name>.yaml` by test, and seeded skip-if-present under
/// `recipes/` -- the seeded copy is the user's once it exists, the
/// compiled-in text standing in only while it is absent, as a starter's.
struct BundledRecipe {
    std::string_view name;
    std::string_view text;
};

/// The recipes, by name (`assets_recipes.cpp`, written by
/// `scripts/generate_recipe_assets.py`).
[[nodiscard]] std::span<const BundledRecipe> bundled_recipes() noexcept;

/// The recipe `name` (exactly), or nullptr.
[[nodiscard]] const BundledRecipe* find_bundled_recipe(std::string_view name) noexcept;

/// `recipes/<name>.yaml`, relative to the data directory.
[[nodiscard]] std::string bundled_recipe_relative_path(std::string_view name);

/// A shipped review skill (48b): one lens a review runs -- a markdown file
/// with its description and applies-to hints in a front matter and its hunt
/// prompt below -- compiled in, byte-identical to
/// `assets/review-skills/<name>.md` by test, and seeded skip-if-present under
/// `review-skills/`. As a recipe's, the seeded copy is the user's once it
/// exists, the compiled-in text standing in only while it is absent.
struct BundledReviewSkill {
    std::string_view name;
    std::string_view text;
};

/// The seven, by name (`assets_review_skills.cpp`, written by
/// `scripts/generate_review_skill_assets.py`).
[[nodiscard]] std::span<const BundledReviewSkill> bundled_review_skills() noexcept;

/// The skill `name` (exactly), or nullptr.
[[nodiscard]] const BundledReviewSkill* find_bundled_review_skill(std::string_view name) noexcept;

/// `review-skills/<name>.md`, relative to the data directory.
[[nodiscard]] std::string bundled_review_skill_relative_path(std::string_view name);

/// The diff-exclusion list (48c): globs of the files a review leaves out --
/// lockfiles, generated, vendored -- compiled in byte-identical to
/// `assets/review-skills/exclude.txt` and seeded skip-if-present at
/// `review-skills/exclude.txt`, where an edited copy is the user's.
[[nodiscard]] std::string_view bundled_review_exclusions() noexcept;

/// `review-skills/exclude.txt`, relative to the data directory.
[[nodiscard]] std::string bundled_review_exclusions_relative_path();

/// `training/kits/<name>.yaml` and `training/scripts/<name>`, relative to the
/// data directory -- the paths seeding writes and the commands read.
[[nodiscard]] std::string bundled_kit_relative_path(std::string_view name);
[[nodiscard]] std::string bundled_script_relative_path(std::string_view name);

/// Every file seeding materialises: the agents' prompts and schemas, the
/// kits, the symphony starters, the drivers (the trainers' and the mlx
/// backend's), the converter. ONE list, so the seeder,
/// the unmodified check and the doctor's drift row cannot disagree about what Apogee ships.
struct BundledFile {
    std::string relative_path;
    std::string_view content;
};

[[nodiscard]] std::vector<BundledFile> bundled_files();

struct AssetSeedResult {
    /// Files written, relative to the root. Absent files only.
    std::vector<std::string> created;
    /// Converter files and drivers an earlier Apogee seeded, replaced by
    /// this build's.
    std::vector<std::string> updated;
    /// Converter files an earlier Apogee seeded that this build no longer ships.
    std::vector<std::string> removed;
    std::string error;

    [[nodiscard]] bool ok() const noexcept {
        return error.empty();
    }
};

/// Writes every bundled prompt and schema under `root` that is not already
/// there. Called by `seed_data_directory`, so `apogee check --fix` -- and
/// through it both installers -- is the only path that materialises them.
///
/// The converter tree and the drivers first have their stale files brought
/// up to this build (`refresh_converter_tree`, `refresh_seeded_scripts`):
/// skip-if-present protects an edit, and an earlier Apogee's unedited copy
/// is not one.
[[nodiscard]] AssetSeedResult seed_bundled_assets(const std::filesystem::path& root);

/// Replaces each stale file under the converter tree `dir` (see
/// `ConverterTreeState`) with this build's copy, or removes it when this
/// build no longer ships it, recording each under `result` relative to
/// `root`. Edited and missing files are left: the first are the user's, the
/// second are seeding's. `retired` is `bundled_converter_retired()` but for
/// tests.
void refresh_converter_tree(
    const std::filesystem::path& root, const std::filesystem::path& dir, AssetSeedResult& result,
    std::span<const std::string_view> retired = bundled_converter_retired());

/// Replaces every stale seeded driver under `root` (see `SeededScript`) with
/// this build's copy, recording each under `result.updated` relative to
/// `root`. An edited one is left exactly as it is, a missing one to seeding.
/// `retired` is `bundled_scripts_retired()` but for tests.
void refresh_seeded_scripts(const std::filesystem::path& root, AssetSeedResult& result,
                            std::span<const std::string_view> retired = bundled_scripts_retired());

}  // namespace apogee::harness
