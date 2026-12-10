#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "models/acquire.h"
#include "modelstore/hf_ref.h"
#include "modelstore/snapshot.h"
#include "transport/http_client.h"

/// Downloading a model file directly from Hugging Face.
///
/// Apogee's open-model policy means a user can name any repository -- there is
/// no curated allowlist -- so this is written against the Hugging Face API.
///
/// ## The ref grammar
///
/// ```
/// owner/repo                 the repo's single .gguf, when it has exactly one
/// owner/repo:file.gguf       a named file in the repo
/// owner/repo@rev:file.gguf   a named file at a named revision
/// ```
///
/// A bare `owner/repo` is resolved by listing the repo and looking for one
/// `.gguf`. When a repo holds several — the usual case for a quantised upload,
/// where a dozen precisions sit side by side — this **refuses and lists them**
/// rather than guessing. Guessing a quantisation on the user's behalf spends
/// gigabytes of their bandwidth on a file they did not choose.
///
/// ## What it does not do
///
/// **No OAuth, no credential storage.** A gated repository needs a token, and
/// the only way to supply one is an optional config key or the conventional
/// `HF_TOKEN` environment variable, read at the point of use and never written
/// anywhere. That is the same line SPEC's *a vendor CLI is spawned, never
/// opened* draws for the vendor CLIs, applied to a plain HTTP source.
///
/// **No digest, usually.** Hugging Face publishes a size for most files and an
/// ETag that is sometimes a sha256 and sometimes not, so the verification
/// ladder here typically runs size and header checks and reports honestly that
/// no digest was published. That is the common case Apogee had to be built for.
namespace apogee::models {

/// The download URL for a fully-resolved ref.
[[nodiscard]] std::string hf_download_url(const HfRef& ref);

/// What listing a repository found.
struct HfListing {
    bool ok = false;
    std::string error;
    /// Every `.gguf` path in the repo, in the order the API returned them.
    std::vector<std::string> gguf_files;

    /// Whether the repo holds SafeTensors -- what `models pull --safetensors`
    /// takes whole. Knowing which kind of repository the user named is what
    /// turns "no .gguf" from a dead end into a next step.
    bool has_safetensors = false;
    /// Every `.safetensors` path in the repo, in the order the API returned.
    std::vector<std::string> safetensors_files;

    /// What the repository says it is for: its `library_name` and its tags,
    /// as its model card declares them (27b). `mlx-lm` writes `mlx` into
    /// both for every model it converts or uploads.
    std::string library_name;
    std::vector<std::string> tags;

    /// The repository declares itself an MLX model -- `library_name: mlx`,
    /// or the `mlx` tag -- and holds SafeTensors weights to pull whole. A
    /// fact the repository states, never a guess from its name.
    [[nodiscard]] bool mlx() const;

    /// `model_index.json` sits at the repository's root (49a): a diffusion
    /// pipeline, pulled whole into the store's `pipeline/` format. A file
    /// the repository holds, never a guess from its name or its tags.
    bool has_model_index = false;

    [[nodiscard]] bool pipeline() const noexcept {
        return has_model_index;
    }

    /// A voice model as Kokoro publishes one (50a): `config.json` and a
    /// checkpoint (`*.pth`) at the root, voice packs under `voices/`. Files
    /// the repository holds, never a guess from its name.
    bool has_root_config = false;
    bool has_root_checkpoint = false;
    bool has_voice_packs = false;

    [[nodiscard]] bool voice() const noexcept {
        return has_root_config && has_root_checkpoint && has_voice_packs;
    }

    /// The `.gguf` paths that are models: every one but a projector
    /// (`is_projector_name`, APG-35), in the API's order. What a bare
    /// `owner/repo` pull chooses among -- a repository's one model and its
    /// `mmproj-*.gguf` is a repository with one GGUF to pull.
    [[nodiscard]] std::vector<std::string> model_ggufs() const;

    /// The `.gguf` paths named as projectors, in the API's order.
    [[nodiscard]] std::vector<std::string> projector_ggufs() const;
};

/// Which of a repository's projectors goes with the model file it pulls
/// (APG-35), or why none does.
struct ProjectorPick {
    /// The repository path of the projector to fetch; empty when none is.
    std::string file{};
    /// Why it was taken, said beside its name: "named for this model, F16",
    /// "the repository's only projector". Empty with no `file`.
    std::string why{};
    /// The repository ships projectors, but several models' and none named
    /// for this one: these, so the pull can say what it did not guess.
    std::vector<std::string> unmatched{};
};

/// The projector `model_file` (a path in the repository) takes from
/// `listing`'s projectors (APG-35). The rule, in order:
///
///  1. **Which model's.** A projector whose name, its `mmproj` and precision
///     taken off, is the model file's name with its precision taken off
///     (letters and digits alone, case aside -- `mmproj-google_gemma-3-4b-it-f16`
///     for `google_gemma-3-4b-it-Q4_K_M`) is this model's, and only those are
///     taken when any is. Else a projector named for no model
///     (`mmproj-F16.gguf`) is the repository's, so this model's. Else, when
///     every projector names the one same other model, that is the repo's
///     one model under another spelling, and taken. Else -- several models'
///     projectors, none this one's -- nothing is taken, and `unmatched` says
///     what was there.
///  2. **Which precision**, among those: the weights' own (an F16 model's
///     F16, a BF16 model's BF16, a Q8_0 model's Q8_0), else F16, else BF16,
///     else the only one, else the first in the repository's order.
///
/// No projector at all is an empty pick, and nothing to say.
[[nodiscard]] ProjectorPick choose_projector(const HfListing& listing, std::string_view model_file);

/// Which kind of repository a ref names. Models and datasets live under
/// different API prefixes and download URLs on Hugging Face.
enum class HfRepoKind : std::uint8_t { Model, Dataset };

/// One file in a repository's tree, as the `/tree` endpoint reports it.
struct HfFile {
    std::string path;
    /// Declared size in bytes, or 0 when the API declared none.
    std::int64_t size = 0;
    /// The sha256 Hugging Face publishes for an LFS-stored file, hex; empty
    /// for a small file stored in git, whose oid is a git blob hash and not
    /// a digest of the bytes.
    std::string sha256{};
};

struct HfTree {
    bool ok = false;
    std::string error;
    std::vector<HfFile> files;
};

/// Lists every file in the repository at the ref's revision, recursively,
/// through `/api/{models|datasets}/<repo>/tree/<revision>?recursive=true`.
/// The one endpoint that publishes a per-file sha256 (for LFS files), which
/// is what makes a whole-snapshot download verifiable shard by shard.
[[nodiscard]] HfTree list_repo_tree(backends::HttpClient& client, const HfRef& ref, HfRepoKind kind,
                                    std::string_view token,
                                    const harness::CancellationToken& cancellation);

/// The download URL for `ref.file` in a repository of `kind`.
[[nodiscard]] std::string hf_download_url(const HfRef& ref, HfRepoKind kind);

/// Whether `path` belongs in a SafeTensors snapshot: the shards, the model
/// and tokenizer configuration, the tokenizer's own files, and any custom
/// code -- never a GGUF, a PyTorch checkpoint, an image or the repository's
/// housekeeping. Wan's original layout adds its root checkpoints
/// (`snapshot_files`, 53j).
[[nodiscard]] bool snapshot_wanted(std::string_view path) noexcept;

/// Whether `path` is a PyTorch checkpoint at the repository's root (`*.pth`,
/// no directory): a voice model's (50a), and Wan's original layout's text
/// encoder and VAE (53j).
[[nodiscard]] bool root_checkpoint(std::string_view path) noexcept;

/// Whether a repository is **Wan's original layout** (53j): a root
/// `config.json` naming a Wan transformer class -- read by the store's own
/// reader of one, `wan_transformer_class` -- beside root checkpoints. Known
/// by the config's class, never the repository's name.
struct HfWanLayout {
    bool ok = false;
    std::string error{};
    /// The Wan transformer class the config names; empty when it is not one.
    std::string class_name{};

    [[nodiscard]] bool layout() const noexcept {
        return !class_name.empty();
    }
};

/// Reads `config.json` of the repository whose `tree` it is -- only when the
/// tree holds it and a root checkpoint, so every other repository's pull
/// asks Hugging Face nothing more.
[[nodiscard]] HfWanLayout read_wan_layout(backends::HttpClient& client, const HfRef& ref,
                                          const std::vector<HfFile>& tree, std::string_view token,
                                          const harness::CancellationToken& cancellation);

/// What a SafeTensors pull takes of a repository's `tree`, in its order:
/// what `snapshot_wanted` takes and, for Wan's original layout
/// (`wan_layout`, 53j), every root checkpoint too -- its text encoder and VAE,
/// recorded and verified like any file, never loaded by Apogee. Every other
/// repository's list is `snapshot_wanted`'s alone.
[[nodiscard]] std::vector<HfFile> snapshot_files(const std::vector<HfFile>& tree, bool wan_layout);

/// The files of `wanted` a stored set's `record` does not list, by path, in
/// `wanted`'s order (53j): what pulling a Wan original-layout set again
/// fetches into it. No other set is completed.
[[nodiscard]] std::vector<HfFile> snapshot_gaps(const Snapshot& record,
                                                const std::vector<HfFile>& wanted);

/// What a pipeline pull takes of a repository's `tree` (49a): the root's
/// `model_index.json`, and under each of `components` (the index's names)
/// the files `snapshot_wanted` takes -- a weights variant
/// (`diffusion_pytorch_model.fp16.safetensors` and its index) left out
/// wherever the plain weights sit beside it, since a load reads one or the
/// other. Nothing else at the root, and no directory the index does not
/// name: a repository that also carries a single-file checkpoint or sample
/// media does not spend them.
[[nodiscard]] std::vector<HfFile> pipeline_wanted(const std::vector<HfFile>& tree,
                                                  const std::vector<std::string>& components);

/// What a voice model pull takes of a repository's `tree` (50a): the root's
/// `config.json` and checkpoint (`*.pth`), and every voice pack under
/// `voices/` -- never the samples, the model card or anything else.
[[nodiscard]] std::vector<HfFile> voice_wanted(const std::vector<HfFile>& tree);

/// A small text file of the repository -- `model_index.json` -- read whole
/// into memory and written nowhere: what a pipeline pull reads to know its
/// components before a byte of weights moves (49a). Larger than `limit`, or
/// not there, is an error.
struct HfText {
    bool ok = false;
    std::string error;
    std::string text;
};

[[nodiscard]] HfText fetch_repo_text(backends::HttpClient& client, const HfRef& ref,
                                     HfRepoKind kind, std::string_view path, std::string_view token,
                                     const harness::CancellationToken& cancellation,
                                     std::size_t limit = 1024 * 1024);

/// The instruction-tuned release of the base model `ref` names, where the
/// hub has one (APG-28): the first of its name's candidates
/// (`harness::instruct_release_candidates` -- `<repo>-it`, then
/// `<repo>-Instruct`, in the same owner's space) whose `config.json` it
/// serves, as `owner/repo`; empty when it serves neither or cannot be
/// reached. One small read per candidate, said nowhere: the caller names
/// what it finds in a base model's words.
[[nodiscard]] std::string find_instruct_release(backends::HttpClient& client, const HfRef& ref,
                                                std::string_view token,
                                                const harness::CancellationToken& cancellation);

/// Whether `path` is a dataset data file worth downloading.
[[nodiscard]] bool dataset_file_wanted(std::string_view path) noexcept;

/// Lists a repository's GGUF files.
[[nodiscard]] HfListing list_gguf_files(backends::HttpClient& client, const HfRef& ref,
                                        std::string_view token,
                                        const harness::CancellationToken& cancellation);

/// Fills in `ref.file` when the ref named none.
///
/// Succeeds only when the repository holds exactly one GGUF. With several it
/// fails with a message naming them all, so the user picks; with none it says
/// so. Never guesses.
[[nodiscard]] bool resolve_file(backends::HttpClient& client, HfRef& ref, std::string_view token,
                                const harness::CancellationToken& cancellation, std::string& error);

/// `resolve_file`'s decision over a listing already in hand -- what `models
/// pull` asks after looking whether the repository is an MLX one (27b).
[[nodiscard]] bool choose_file(const HfListing& listing, HfRef& ref, std::string& error);

/// A `ByteSource` that streams the file over `client`.
///
/// **No size is promised.** Hugging Face sends a Content-Length, but the
/// transport surfaces only status and body -- not response headers -- so there
/// is nothing to read it from without widening that seam, which is a change to
/// the HTTP client rather than to this item. The ladder therefore runs the
/// header check and reports "no digest published" honestly; a live 460 MB pull
/// confirms that reads as intended. Populating `promise.size` becomes possible
/// the day the transport exposes headers.
[[nodiscard]] ByteSource http_source(backends::HttpClient& client, const HfRef& ref,
                                     std::string_view token,
                                     const harness::CancellationToken& cancellation,
                                     SourcePromise& promise);

/// The same source for a file of `kind`, promising what the tree listing
/// said about it -- its size, and its sha256 when it is an LFS file -- so
/// the ladder can check both.
[[nodiscard]] ByteSource http_source(backends::HttpClient& client, const HfRef& ref,
                                     HfRepoKind kind, const HfFile& file, std::string_view token,
                                     const harness::CancellationToken& cancellation,
                                     SourcePromise& promise);

/// The token to use: the explicit value when non-empty, else `HF_TOKEN`, else
/// `HUGGING_FACE_HUB_TOKEN`, else empty. Read at the point of use and never
/// stored.
[[nodiscard]] std::string hf_token(std::string_view configured);

}  // namespace apogee::models
