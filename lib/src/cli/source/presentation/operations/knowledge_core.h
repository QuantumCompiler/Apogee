#pragma once

#include <nlohmann/json.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "agentloop/retriever.h"
#include "agentloop/side_call.h"
#include "agentloop/validate.h"
#include "contracts/config.h"
#include "harness/harness.h"
#include "knowledge/clerk.h"
#include "knowledge/record.h"
#include "operations/collections.h"

/// The capture core every surface calls.
///
/// `apogee knowledge capture`, chat's `/capture`, the exit-time auto-capture
/// and `POST /v1/admin/knowledge/capture` all produce a record through the
/// functions here, in the same order: the clerk, the overrides, the retriever
/// decision, the embedding, the archive, the store, the supersede, and the
/// collection's registration. That is what makes the record a surface
/// produces identical to every other surface's -- "one source of truth per
/// concern", for the one concern that has four entry points.
///
/// The clerk arrives as a `knowledge::ClerkFn` already bound to a harness and
/// a model: the CLI binds the resolved chat backend, chat binds its loaded
/// model, the HTTP twin binds the served backend. Nothing here decides which
/// model runs.
namespace apogee::commands {

/// What a capture starts from.
struct CaptureInputs {
    /// The raw conversation.
    std::string raw;
    knowledge::Overrides overrides;
    /// The collection; empty means the config's `knowledge.db`, then the
    /// default.
    std::string db;
    /// `--retriever`; empty means auto. Resolved against the collection's
    /// own pin, never a chat session's document retriever.
    std::string retriever_flag;
    /// Where the verifier's call is said, when the active suite validates
    /// extraction (27g) -- chat's thinking block; null says nothing.
    agentloop::SideCallSink narrate;
};

/// How the record would be, or was, indexed.
struct StoreDecision {
    std::string db;
    /// Where the record is written (63f): the caller's own store of `db` --
    /// a member's under their root, the install's for the owner -- or, for
    /// `knowledge share`, the install's shared one.
    std::filesystem::path store{};
    agentloop::Retriever retriever = agentloop::Retriever::Lexical;
    /// The resolver's note, when it fell back and said why.
    std::string note;
    /// What a real capture would fail on (`--dry-run` only); a real run
    /// reports it as `error`.
    std::string warning;
    /// The embedder's model, when vectors were (or would be) written.
    std::string embed_model;
    /// The collection's plan (CLI-M46): a new name the config cannot hold
    /// refused before the clerk runs (its words are `warning`), the
    /// registration it will make, or the note a store it cannot register
    /// carries.
    CollectionWritePlan plan{};
};

/// The outcome of a capture or a store.
struct CaptureResult {
    knowledge::Record record;
    StoreDecision decision;
    /// The record was stored (false for a dry run, or on `error`).
    bool stored = false;
    /// The collection was registered under `embeddings:` by this call.
    bool registered = false;
    /// Non-fatal things worth saying: a supersedes target not found, a
    /// registration that could not be written.
    std::vector<std::string> notes;
    /// Why nothing was stored: the clerk failed, the resolver refused, the
    /// store threw.
    std::string error;
    /// The failure is the model's (a backend error) rather than the user's.
    bool backend_error = false;
    /// What the suite's verifier made of the record (27g), when the active
    /// suite validates extraction.
    std::optional<agentloop::Validated> validation;

    [[nodiscard]] bool ok() const noexcept {
        return error.empty();
    }
};

/// The effective collection for `db`: the flag, else `knowledge.db`, else
/// the default.
[[nodiscard]] std::string knowledge_collection(const harness::Config& config, std::string_view db);

/// Decides how a record captured into `db` would be indexed: the flag, the
/// collection's pin, the embedder the harness resolves -- through the ONE
/// ingest resolver `embed ingest` uses, under the same spend rule -- and the
/// collection's plan against the config at `config_path` (CLI-M46): a new
/// name the config cannot hold is the decision's `warning`, so a capture
/// refuses it before the clerk and a store before the first byte.
[[nodiscard]] StoreDecision decide_store(const harness::Harness& harness,
                                         const harness::Config& config,
                                         const std::filesystem::path& config_path,
                                         std::string_view db, std::string_view retriever_flag);

/// Runs the clerk over `inputs.raw` and drafts the record -- what a dry run
/// prints: id-less, timestamp-less, nothing written. `decision` is filled
/// either way, so the dry run can say what a real one would do. When the
/// harness's active suite validates extraction (27g), the capture is a turn
/// of its own: its verifier checks the record through a member-call budget
/// opened here, and `validation` says what came of it.
[[nodiscard]] CaptureResult draft_capture(const harness::Harness& harness,
                                          const harness::Config& config,
                                          const std::filesystem::path& config_path,
                                          const CaptureInputs& inputs,
                                          const knowledge::ClerkFn& clerk);

/// Stores a finished record: assigns the id and timestamp when missing,
/// embeds the index text per `decision`, archives `raw`, writes the chunk,
/// flips a superseded record, and registers the collection on first use
/// through the one config editor. `record` is updated in place with what
/// was assigned.
[[nodiscard]] CaptureResult store_record(const harness::Harness& harness,
                                         const harness::Config& config,
                                         const std::filesystem::path& config_path,
                                         knowledge::Record record, std::string_view raw,
                                         const StoreDecision& decision);

/// The whole thing: `draft_capture`, then `store_record`.
[[nodiscard]] CaptureResult capture_and_store(const harness::Harness& harness,
                                              const harness::Config& config,
                                              const std::filesystem::path& config_path,
                                              const CaptureInputs& inputs,
                                              const knowledge::ClerkFn& clerk);

/// `knowledge share ID --into COLLECTION` (63f): one of the caller's own
/// records, read from their `db` (empty: the default), copied into the
/// install's shared collection `into` -- a member's only where their access
/// hands it out, with their `person` set; the owner's with none, so it reads
/// as the owner's. The copy carries no raw conversation. Refused, nothing
/// written: an unknown record, `into` the collection it is read from, a
/// shared collection not handed out, a guest.
[[nodiscard]] CaptureResult share_record(const harness::Harness& harness,
                                         const harness::Config& config,
                                         const std::filesystem::path& config_path,
                                         std::string_view db, std::string_view id,
                                         std::string_view into);

/// Why nothing may be kept for the run's person, or empty (63f): a guest's
/// run (a member on Limited, nothing kept).
[[nodiscard]] std::string nothing_kept_refusal();

/// The first `width` codepoints of `text` on one line, with an ellipsis
/// when cut -- for the one-line "Captured ..." confirmation.
[[nodiscard]] std::string preview_text(std::string_view text, std::size_t width);

/// `knowledge list --output-format json`'s document (65a): `{"object":
/// "list", "db", "data": [records]}`, each record as `--json` prints it --
/// one builder for the command, `mcp serve`'s `knowledge_list`, the shell's
/// Knowledge view and `GET /v1/admin/knowledge`'s listing, so the doors
/// cannot differ by a byte.
[[nodiscard]] nlohmann::json knowledge_list_document(std::string_view db,
                                                     const std::vector<knowledge::Record>& records);

}  // namespace apogee::commands
