#pragma once

#include <nlohmann/json_fwd.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ansi/ansi.h"
#include "backends/provider_cache.h"
#include "backends/provider_status.h"
#include "cli/command.h"
#include "cli/suite_residency.h"
#include "contracts/config.h"
#include "modelstore/gguf_inspect.h"
#include "secrets/resolve.h"
#include "views/status_line.h"

/// `apogee models` — what this machine has, and which backend each role uses.
///
/// The read-only half of model management. Nothing here downloads, deletes, or
/// repairs anything; acquisition is its own item, and keeping the boundary at a
/// command level means the destructive verbs arrive as a reviewable addition
/// rather than as flags that grew on a listing command.
///
/// **Reporting is honest about uncertainty.** Under Apogee's open-model policy
/// there is no allowlist making any model a promise, so this display is the
/// only place a user learns what Apogee actually knows about a file: an
/// unprofiled model says *unprofiled*, an unreadable header says *why*, and a
/// check that could not run says *skipped* rather than passing.
namespace apogee::commands {

/// An `mlx` entry's drafter (M32), as `models info`'s `draft:` line says it
/// (53i): the ladder's own question (`backends::probe_mlx_draft`), asked once
/// for both.
struct ModelDraft {
    /// The drafter's directory, as the entry's `draft:` names it, `~` and
    /// `${VAR}` expanded.
    std::string path{};
    /// Whether it drafts beside the entry's model.
    bool can_draft = false;
    /// Why not, with its fix when one command is it; empty when it can.
    std::string refusal{};
};

/// One row of `apogee models list`.
struct ModelRow {
    /// The backend key from `backends:`.
    std::string backend;
    /// Its `type:` — "llamacpp", "anthropic", "gemini-cli", ….
    std::string type;
    /// The model name or the GGUF's basename, whichever the entry carries.
    std::string model;
    /// Which roles point at this backend, e.g. "chat, embedding". Empty when
    /// none do.
    std::string roles;
    /// Where the file came from, when it is a local one Apogee can see.
    /// "local" for a user-supplied path; "-" for a cloud backend.
    std::string provenance;
    /// `general.architecture` from the GGUF header — "llama", "qwen35". A
    /// **fact read out of the file**, and "-" for a backend with no local file.
    std::string architecture;

    /// The resolved behaviour profile.
    ///
    /// Deliberately NOT the architecture, though it is tempting to show one as
    /// the other: an architecture is what the file says it is, a profile is
    /// what Apogee knows about how that family behaves — its markers, its
    /// reasoning wrappers, its tool dialect. Until the model-profiles item
    /// lands there is no registry, so this reads "unprofiled" for everything,
    /// which is true and useful rather than an empty column. Showing the
    /// architecture here instead would claim knowledge Apogee does not have.
    std::string profile;
    /// Header state for a local model: "ok", "unreadable", or "missing".
    /// For an API-billing cloud backend, **where its key comes from** --
    /// "key: config", "key: store", "key: OPENAI_API_KEY" -- or "no key";
    /// asked of the one resolver, so this column and a build agree. Other
    /// cloud backends report "-".
    std::string state;

    /// What acquisition checked, from the model's sidecar — "size ok, digest
    /// ok, header ok", or "no digest published, header ok", and so on.
    ///
    /// "no record" for a model a user placed by hand: legitimate, and simply
    /// not something integrity can be rechecked against. Never the bare word
    /// "verified"; what was checked is the information.
    std::string verified;
    /// An advisory note — a missing file, a combined multimodal blob, an
    /// unreadable header's reason. Never fatal on its own.
    std::string note;

    /// What a local model is stored as -- `gguf`, `safetensors`, `mlx` --
    /// empty for a cloud backend. For an MLX model (27b) also its
    /// quantization and the window an entry over it gets, read from its
    /// `config.json`; the table carries them in the note, the JSONL as fields.
    std::string format;
    std::string quant;
    std::string window;
    /// For an MLX model (53e): what kind of directory it is -- `chat`,
    /// `vision`, `embedding`, `drafter`, `video`, `voice`, or a word this
    /// build does not know, as written -- from the store's one reader
    /// (`read_mlx_kind`). Empty for every other row, and then not in the JSON.
    std::string kind{};
    /// For an `mlx` backend whose entry names a drafter (M32): where it is
    /// and whether it drafts beside the entry's model. Absent for every other
    /// row, and then not in the JSON.
    std::optional<ModelDraft> draft{};
    /// A base (pretrained) model (APG-28): a chat or GGUF model whose files
    /// carry no chat template, by the store's one predicate
    /// (`models::is_base_model`). The table marks its model `(base)`, the
    /// JSON says `base_model: true`; false, and absent there, for every other
    /// row.
    bool base_model = false;
    /// For a diffusion pipeline (49a): its components counted and its size
    /// on disk, in bytes -- what it costs the disk, said as a number. Zero
    /// for every other row, and then not in the JSON.
    std::size_t components = 0;
    std::uintmax_t bytes = 0;

    /// A `backends:` entry, rather than something on disk no backend points at.
    bool configured = false;
    /// Something about it needs fixing -- a missing or unreadable file, no API
    /// key, a projector configured as a model, a damaged snapshot, the old
    /// layout. `note` says what.
    bool attention = false;
    /// A SafeTensors set a conversion has consumed -- a stored GGUF records
    /// (or, failing any record, the store's shape implies) that it was made
    /// from this -- with no backend on it and nothing needing attention. The
    /// table folds it unless asked for everything (M4); nothing else changes.
    bool consumed = false;
    /// A model an entry runs from its type's roster (M13) -- fetched, or
    /// built in for a CLI that prints none (35): a row named `<owner>:<id>`,
    /// shown under its entry.
    bool roster = false;
};

/// What the listing knows about provider backends (28c): the cheap checks'
/// view of the filesystem and the provider cache, so a vendor CLI's STATE
/// says whether its binary is there and VERIFIED when it last answered a
/// turn. A null `view` leaves provider rows as they were (`-`) -- what a test
/// of something else wants; `models list` and `models info` pass this
/// machine's.
struct ProviderLens {
    const backends::ExistenceView* view = nullptr;
    const backends::ProviderCache* cache = nullptr;
    /// The credential store an API backend's key may come from, for
    /// `models info` (the listing has its own, beside the config).
    const secrets::CredentialStore* store = nullptr;
};

/// Builds the listing: every configured backend, plus every model on disk.
///
/// **Both halves are needed and neither is enough.** A configured backend may
/// point anywhere on the filesystem, so scanning the models directory alone
/// would miss it. And a freshly pulled model is not in the config at all — a
/// listing built only from `backends:` reported "no backends configured"
/// immediately after a 460 MB download, which is how this was found.
///
/// Pure with respect to everything but reading headers and sidecars, so a test
/// drives it with a temp directory rather than the developer's installation.
/// `models_dir` empty skips the on-disk half. `config_path` locates the
/// credential store beside it (empty: no store is consulted), and `env` is
/// the snapshot the key column reports against (null: the process-wide one).
/// `progress` hears each header or snapshot as it is read, numbered against
/// the whole sweep (M1); a test passes none.
[[nodiscard]] std::vector<ModelRow> build_model_rows(const harness::Config& config,
                                                     const std::filesystem::path& models_dir = {},
                                                     const std::filesystem::path& config_path = {},
                                                     const secrets::EnvSnapshot* env = nullptr,
                                                     const BusyProgress& progress = {},
                                                     const ProviderLens& providers = {});

/// The rows `models list` reads -- the config's backends and the store's
/// models, each provider row through this machine's lens (28c) -- what the
/// listing and the full-screen shell's Models view (32d) both draw.
/// `config_path` locates the credential store and the provider cache's
/// verified records.
[[nodiscard]] std::vector<ModelRow> read_model_rows(const harness::Config& config,
                                                    const std::filesystem::path& config_path,
                                                    const BusyProgress& progress = {});

/// `models info`'s body for `name`, read as the command reads it -- the
/// provider lens and the credential store beside `config_path` -- for the
/// command and the shell's Models view alike. A whole stored model is its one
/// set's body, or a summary of each of its sets (APG-33); empty when `name`
/// names nothing to show.
[[nodiscard]] std::string read_model_info(const harness::Config& config, std::string_view name,
                                          const std::filesystem::path& config_path,
                                          const BusyProgress& progress = {});

/// `models info <name> --output-format json`'s document -- the body above
/// as records, named -- or null when there is nothing to show. A model with
/// one set is that set's document; one with several adds `data.model` and
/// `data.sets`, each set's own document (APG-33). What a
/// pull's stream ends with for each set it stored (52b), so the two can
/// never disagree.
[[nodiscard]] nlohmann::json model_info_document(const harness::Config& config,
                                                 std::string_view name,
                                                 const std::filesystem::path& config_path,
                                                 const BusyProgress& progress = {});

/// Renders rows as an aligned table. Empty input yields a single explanatory
/// line, never a bare header with nothing under it.
///
/// Where a row sits in `models list` (36): its section and its table, read
/// from the row alone -- a cloud provider's backend type, or what a local
/// model is stored as -- so the text table and the JSON group one way.
struct ModelGroup {
    /// `cloud` or `local`.
    std::string section;
    /// The table's stable id: a provider's backend type (`claude-cli`,
    /// `anthropic`), or `safetensors`, `gguf`, `mlx`, `pipeline`,
    /// `ollama-cli`, `other`.
    std::string id;
    /// Its heading: the provider's label (`Claude CLI`), or the format's.
    std::string title;
    /// Its place: cloud before local, providers in the provider table's
    /// order, then SafeTensors, GGUF, MLX, pipelines, the Ollama CLI,
    /// anything else.
    std::size_t order = 0;
};

[[nodiscard]] ModelGroup model_group(const ModelRow& row);

/// The listing in sections (36): "Cloud backends", one table per provider
/// present, and "Local backends", one per format -- each table sizing its
/// own columns, leaving out TYPE (its heading names it), ARCH and PROFILE on
/// the cloud side, and any column empty in every one of its rows.
///
/// Each row is coloured by what it is, with its note beneath in the same
/// colour: a configured backend in Apogee's cyan, anything needing attention
/// in the warning yellow, and what no backend points at dimmed. Alignment is
/// measured on the plain text, so a colourless `style` gives the same table.
///
/// A `consumed` snapshot is folded out unless `all`, and one line under the
/// SafeTensors table counts what was folded, so the fold is never silent
/// (M4).
[[nodiscard]] std::string render_model_table(const std::vector<ModelRow>& rows,
                                             const ansi::Style& style = {}, bool all = false);

/// Renders the listing as one JSON object per line, for `--output-format
/// stream-json`. A GUI listing models is the first consumer of machine mode
/// beyond chat, and the flag already exists.
[[nodiscard]] std::string render_model_jsonl(const std::vector<ModelRow>& rows);

/// One row as the JSONL line and the JSON document both carry it.
[[nodiscard]] nlohmann::json model_row_json(const ModelRow& row);

/// `models list --output-format json` (28h): `{"object": "list", "data":
/// [rows], "folded": N}` -- the table's rows, a consumed snapshot folded
/// unless `all`, as the table folds it.
[[nodiscard]] nlohmann::json render_model_document(const std::vector<ModelRow>& rows, bool all);

/// `models info` and `models status` as JSON (28h): their record of
/// `label: value` lines as `{"fields": [{"field", "value"}...]}`, in order,
/// labels as printed and a value's indented continuation joined to it.
[[nodiscard]] nlohmann::json render_record_document(std::string_view text);

/// The body of `apogee models info <name>`: a backend, or -- with
/// `models_dir` -- one set of weights in the store by its handle or id.
/// Empty when `name` is neither.
///
/// `info` is where a header read is reported in full, including the failure
/// reason when it did not parse — an unparseable header must never render as
/// an empty field, which is the reporting bug this whole surface exists to
/// avoid.
///
/// With `models_dir`, a local model also says where it came from (M4): the
/// chain back through its records -- quantized from an F16, converted from a
/// snapshot, pulled from its upstream -- each derivation marked recorded or
/// inferred, and a link that is gone named as gone. A snapshot says what was
/// converted from it, and whether the listing folds it.
[[nodiscard]] std::string render_model_info(const harness::Config& config, std::string_view name,
                                            const BusyProgress& progress = {},
                                            const std::filesystem::path& models_dir = {},
                                            const ProviderLens& providers = {});

/// The body of `apogee models status` — which backend each role resolves to,
/// and whether that backend is actually configured.
///
/// Every line here comes from `harness::resolve_backend_key`, never from a
/// local reimplementation of the chain. This command is the visible proof that
/// the resolver answers the same way the run path does.
///
/// With a suite active, the suite's footprint follows (27e): each member's
/// weights and cache at its window, or why unknown, and the set's total
/// against `machine` -- unknown when none is given. Nothing is loaded to say
/// it, so residency is a session's to tell (`/suite`).
[[nodiscard]] std::string render_role_status(const harness::Config& config,
                                             const BusyProgress& progress = {},
                                             const MachineBudgetSource& machine = {});

/// `models status --output-format json`: the record as `fields`, each label
/// as `render_role_status` prints it (28h); `roles`, the six roles in the
/// text's order as data (65b, `operations::role_entry`: backend, the rung's
/// word, configured, helper), from the same resolutions as the text -- and,
/// with a suite active, `suite`, its name, and its footprint typed beside
/// them (M31, `footprint_document`), from the same reading as the
/// `footprint` field's text, which stays word for word.
[[nodiscard]] nlohmann::json role_status_document(const harness::Config& config,
                                                  const BusyProgress& progress = {},
                                                  const MachineBudgetSource& machine = {});

class ModelsCommand final : public Command {
public:
    [[nodiscard]] std::string_view name() const noexcept override;
    [[nodiscard]] std::string_view summary() const noexcept override;
    void bind(CLI::App& root, const RootContext& context) override;
};

}  // namespace apogee::commands
