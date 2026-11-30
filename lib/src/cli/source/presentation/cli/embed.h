#pragma once

#include <nlohmann/json_fwd.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "cli/command.h"
#include "contracts/config.h"
#include "embedstore/chunk.h"
#include "embedstore/ingest.h"
#include "harness/harness.h"
#include "operations/collections.h"

/// `apogee embed` — ingest documents and search them.
///
/// **The whole surface works with no model, no API key, and no network.** That
/// is the point of building the lexical floor first: retrieval is available to
/// someone who has installed Apogee and nothing else, and it keeps working
/// when no embedding model can be had — the lexical path never needs one.
namespace apogee::commands {

/// One collection as `embed list` reports it (37c): the row function the
/// listing, its JSON document and the shell's Collections view all draw.
struct CollectionRow {
    std::string name;
    std::int64_t chunks = 0;
    std::size_t sources = 0;
    /// Why it could not be read, or empty.
    std::string error;
};

[[nodiscard]] std::vector<CollectionRow> collection_rows();

/// `embed list` as a person reads it.
[[nodiscard]] std::string render_collection_rows(const std::vector<CollectionRow>& rows);

/// `embed list --output-format json`: `{"object": "list", "data": [{"name",
/// "chunks", "sources", "error"?}]}`.
[[nodiscard]] nlohmann::json collection_list_document(const std::vector<CollectionRow>& rows);

/// `embed info <name>` as a person reads it, and as one document (37c):
/// `{"collection", "path", "schema", "chunks", "vectors": {"chunks",
/// "dimension", "model"?, "widths"} | null, "index", "sources": [...]}`.
/// Each throws std::runtime_error in the command's words for a name that is
/// not plain or names no collection.
[[nodiscard]] std::string collection_info_text(const std::string& name);
[[nodiscard]] nlohmann::json collection_info_document(const std::string& name);

/// `embed query`'s arguments.
struct CollectionQuery {
    std::string collection;
    std::string text;
    int limit = 5;
    std::string retriever;
    std::string rerank;
};

/// `embed query` as the command prints it (37c): the retriever decided by the
/// one resolver from the same facts, its notes, each hit's score beside the
/// retriever that scored it. Throws std::runtime_error in the command's words.
[[nodiscard]] std::string collection_query_text(const RootContext& context,
                                                const CollectionQuery& query);

/// The same, written to `out` as it goes -- what the command runs, so a
/// failure past the first notes leaves them said.
void print_collection_query(std::ostream& out, const RootContext& context,
                            const CollectionQuery& query);

/// `embed delete <name> --yes`: the whole collection and SQLite's siblings,
/// said as the command says it. Throws std::runtime_error in its words.
[[nodiscard]] std::string delete_collection(const std::string& name);

/// A run `embed ingest` refuses, in the command's words: the command says it
/// as its user error, a served refresh as an error result (58d).
class IngestRefusal : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// What one ingest run reads into `collection` (58d: the command and the
/// served refresh, one core): `target`, a file or a folder -- or, with none,
/// exactly the files the collection's store records (`refresh_sources`).
struct IngestRun {
    std::string collection{};
    /// `--retriever`: `lexical`, `vector`, or empty for auto.
    std::string retriever{};
    embedstore::ChunkOptions chunking{};
    bool quiet = false;
    bool verbose = false;
    std::optional<std::filesystem::path> target{};
};

/// What a run did: its report, and the model its vectors are from (empty
/// for a run stored as text alone).
struct IngestOutcome {
    embedstore::IngestReport report{};
    bool vectors = false;
    std::string model{};
};

/// The ingest's core after its plan: the retriever decided once by the
/// shared resolver under the spend rule, the walk (or the recorded files),
/// the store's binding, and the outcome lines `embed ingest` prints on its
/// stdout written to `out`, its notes through `say_note`. `config` may be
/// null (a config that will not load costs the defaults); `providers`, when
/// given, are the embedder's -- `mcp serve`'s own, built once -- else the
/// run builds its own. Throws `IngestRefusal`.
IngestOutcome run_ingest(const harness::Config* config, const std::filesystem::path& config_path,
                         const IngestRun& run, std::ostream& out,
                         const harness::Harness* providers = nullptr);

/// What a collection's served refresh would embed through (58d): its
/// embedder's backend, and that backend's word on whether each call is
/// billed -- or why it could not be asked, which counts as billed. A
/// collection pinned `lexical` embeds nothing, so it bills nothing.
struct CollectionEmbedderAnswer {
    std::string embedder{};
    bool metered = true;
    std::string unknown{};

    [[nodiscard]] bool eligible() const noexcept {
        return !metered && unknown.empty();
    }
};

/// The answer for collection `name` under `config`, asked of `harness`'s
/// providers as its ingest would ask them: its `backend:`, else the
/// embedding role.
[[nodiscard]] CollectionEmbedderAnswer collection_embedder_answer(const harness::Harness& harness,
                                                                  const harness::Config& config,
                                                                  std::string_view name);

/// The same, building for each question only the provider the collection
/// embeds through (`agentloop::embedder_backend_key`, CLI-M64): what the
/// writer asks at write, the server at its start, and Tab of the line.
using CollectionEmbedderProbe =
    std::function<CollectionEmbedderAnswer(const harness::Config& config, std::string_view name)>;
[[nodiscard]] CollectionEmbedderProbe collection_embedder_probe(std::filesystem::path config_path);

/// The chunking `embed ingest` runs with, and its registration records:
/// `size` and `overlap` as the line gives them, else the collection's own
/// entry's (`registered`), else `ChunkOptions`' defaults -- so a corpus keeps
/// the chunking its entry remembers.
[[nodiscard]] embedstore::ChunkOptions ingest_chunking(const harness::EmbeddingConfig* registered,
                                                       std::optional<std::size_t> size,
                                                       std::optional<std::size_t> overlap);

/// The write `embed ingest` plans before its first byte (CLI-M46) for
/// collection `name`: the entry its registration would add carries
/// `chunking`, and a null `config` (one that would not load) edits nothing.
/// The verb plans it through `plan_collection_write`, and so does Tab's
/// `--mcp-serve` offer (CLI-M64).
[[nodiscard]] CollectionWrite ingest_write(const std::string& name, const harness::Config* config,
                                           const std::filesystem::path& config_path,
                                           const embedstore::ChunkOptions& chunking);

/// What `embed ingest --mcp-serve ingest` asks before its first byte (58d),
/// and Tab asks of the line (CLI-M64, `SERVED_COLLECTION_CALL`): the answer
/// for `write.name` as the run leaves it -- its entry in `config`, or
/// `write.entry` where the config has none -- through `probe`.
[[nodiscard]] CollectionEmbedderAnswer ingest_embedder_answer(const harness::Config& config,
                                                              const CollectionWrite& write,
                                                              const CollectionEmbedderProbe& probe);

/// What a collection's refresh did, for a caller that narrates it.
struct CollectionRefreshOutcome {
    std::int64_t files = 0;
    std::int64_t skipped = 0;
    std::string model{};
};

/// `mcp serve`'s `collection_refresh` (58d): the files collection `name`'s
/// store records re-ingested through the ingest's own core (`run_ingest`),
/// with its entry's chunking, quiet -- the outcome lines on `out`. A refresh
/// of it already running is refused at once, not queued. Throws
/// `IngestRefusal` in the command's words.
CollectionRefreshOutcome refresh_collection(const RootContext& context, const std::string& name,
                                            const harness::Harness* providers, std::ostream& out);

class EmbedCommand final : public Command {
public:
    [[nodiscard]] std::string_view name() const noexcept override;
    [[nodiscard]] std::string_view summary() const noexcept override;
    void bind(CLI::App& root, const RootContext& context) override;
};

}  // namespace apogee::commands
