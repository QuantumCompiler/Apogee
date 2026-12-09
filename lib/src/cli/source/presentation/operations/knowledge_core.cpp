#include "operations/knowledge_core.h"

#include <chrono>
#include <exception>
#include <filesystem>
#include <optional>
#include <system_error>
#include <utility>

#include "agentloop/embed_func.h"
#include "contracts/collection_name.h"
#include "contracts/config_edit.h"
#include "contracts/errors.h"
#include "contracts/layout.h"
#include "knowledge/store.h"
#include "operations/collections.h"

namespace apogee::commands {
namespace {

[[nodiscard]] agentloop::EmbedderFacts facts_for(const std::optional<agentloop::Embedder>& e) {
    agentloop::EmbedderFacts facts;
    if (e.has_value()) {
        facts.available = true;
        facts.model = e->model;
        facts.metered = e->metered;
    }
    return facts;
}

/// The embedder a capture into `db` would use, when the decision could need
/// one: through the capability probe on the collection's pin, never a type.
[[nodiscard]] std::optional<agentloop::Embedder> embedder_for(const harness::Harness& harness,
                                                              const harness::Config& config,
                                                              std::string_view db,
                                                              std::string_view retriever_flag,
                                                              std::string& reason) {
    const harness::EmbeddingConfig* registered = config.find_embedding(db);
    const std::string pin = registered != nullptr ? registered->retriever : std::string{};
    if (retriever_flag == "lexical" || pin == "lexical") {
        return std::nullopt;
    }
    const std::string collection_backend =
        registered != nullptr ? registered->backend : std::string{};
    return agentloop::resolve_embedder(harness, config, collection_backend, reason);
}

/// The write a capture into `db` makes, as its plan reads it: the entry the
/// registration adds.
[[nodiscard]] CollectionWrite knowledge_write(const harness::Config& config,
                                              const std::filesystem::path& config_path,
                                              const std::string& db) {
    CollectionWrite write;
    write.name = db;
    write.config = &config;
    write.config_path = config_path;
    write.entry.description = "captured decision records (apogee knowledge)";
    write.records = true;
    return write;
}

}  // namespace

std::string knowledge_collection(const harness::Config& config, std::string_view db) {
    return db.empty() ? config.knowledge.collection() : std::string{db};
}

StoreDecision decide_store(const harness::Harness& harness, const harness::Config& config,
                           const std::filesystem::path& config_path, std::string_view db,
                           std::string_view retriever_flag) {
    StoreDecision decision;
    decision.db = knowledge_collection(config, db);
    // A capture is its person's own (63f).
    decision.store = harness::own_collection_path(decision.db);
    // The collection's plan first (CLI-M46): a new name the config cannot
    // hold is refused before the clerk, the embedding or the first byte.
    decision.plan = plan_collection_write(knowledge_write(config, config_path, decision.db));
    if (decision.plan.refused()) {
        decision.warning = decision.plan.words;
        return decision;
    }
    const harness::EmbeddingConfig* registered = config.find_embedding(decision.db);
    const std::string pin = registered != nullptr ? registered->retriever : std::string{};
    std::string reason;
    const std::optional<agentloop::Embedder> embedder =
        embedder_for(harness, config, decision.db, retriever_flag, reason);
    const agentloop::IngestRetrieval resolved =
        agentloop::resolve_ingest_retriever(retriever_flag, pin, facts_for(embedder));
    decision.retriever = resolved.retriever;
    decision.note = resolved.note;
    if (!resolved.error.empty()) {
        decision.warning = resolved.error + (reason.empty() ? "" : " (" + reason + ")");
    } else if (resolved.retriever == agentloop::Retriever::Vector && embedder.has_value()) {
        decision.embed_model = embedder->model;
    }
    return decision;
}

CaptureResult draft_capture(const harness::Harness& harness, const harness::Config& config,
                            const std::filesystem::path& config_path, const CaptureInputs& inputs,
                            const knowledge::ClerkFn& clerk) {
    CaptureResult result;
    // Decided BEFORE the clerk runs, so the dry run reports exactly the
    // decision a real run makes, from the same config.
    result.decision = decide_store(harness, config, config_path, inputs.db, inputs.retriever_flag);
    // The extraction seam (27g): the active suite's verifier, asked within a
    // turn of the capture's own -- the suite's per-turn cap bounding it.
    std::optional<agentloop::MemberCalls> calls;
    std::optional<agentloop::MemberCalls::Turn> turn;
    std::optional<agentloop::Verifier> verifier;
    if (agentloop::seam_on(harness.config(), agentloop::Seam::Extraction)) {
        if (const agentloop::VerifierRole role = agentloop::verifier_role(harness.config());
            role.missing.empty()) {
            calls.emplace(harness);
            turn.emplace(calls->begin_turn(inputs.narrate, {}));
            verifier = agentloop::bind_verifier(harness, *calls, role.role);
        } else {
            result.notes.push_back("not validated -- " + role.missing);
        }
    }
    knowledge::Draft draft;
    try {
        draft = knowledge::run_capture(clerk, inputs.raw, inputs.overrides,
                                       verifier.has_value() ? &*verifier : nullptr);
    } catch (const harness::HarnessError& e) {
        result.error = std::string{"the clerk could not run: "} + e.what();
        result.backend_error = true;
        return result;
    }
    if (!draft.ok()) {
        result.error = draft.error;
        // A validator's refusal after two model turns is the model's failure;
        // an override that does not validate is the user's. The clerk's
        // message starts with its own words either way.
        result.backend_error = draft.error.starts_with("the clerk");
        return result;
    }
    result.record = std::move(draft.record);
    result.validation = std::move(draft.validation);
    return result;
}

CaptureResult store_record(const harness::Harness& harness, const harness::Config& config,
                           const std::filesystem::path& config_path, knowledge::Record record,
                           std::string_view raw, const StoreDecision& decision) {
    CaptureResult result;
    result.decision = decision;
    if (std::string refused = nothing_kept_refusal(); !refused.empty()) {
        result.error = std::move(refused);
        result.record = std::move(record);
        return result;
    }
    if (!decision.warning.empty()) {
        // What the dry run only warned about, a real run refuses on.
        result.error = decision.warning;
        result.record = std::move(record);
        return result;
    }
    // What only persistence mints, minted here when the caller did not: a
    // review UI's finished draft has neither; a re-stored export has both.
    const auto now = std::chrono::system_clock::now();
    if (record.id.empty()) {
        record.id = knowledge::new_id(now);
    }
    if (record.timestamp.empty()) {
        record.timestamp = knowledge::timestamp_for(now);
    }

    std::vector<float> vector;
    if (decision.retriever == agentloop::Retriever::Vector) {
        std::string reason;
        const std::optional<agentloop::Embedder> embedder =
            embedder_for(harness, config, decision.db, "vector", reason);
        if (!embedder.has_value()) {
            result.error = "vector indexing was decided but no embedding backend resolves" +
                           (reason.empty() ? std::string{} : " (" + reason + ")");
            result.record = std::move(record);
            return result;
        }
        try {
            const std::vector<std::vector<float>> vectors =
                embedder->embed({knowledge::index_text(record)}, {});
            if (vectors.empty() || vectors.front().empty()) {
                result.error = "the embedder returned no vector";
                result.backend_error = true;
                result.record = std::move(record);
                return result;
            }
            vector = vectors.front();
        } catch (const harness::HarnessError& e) {
            result.error = std::string{"embedding failed: "} + e.what();
            result.backend_error = true;
            result.record = std::move(record);
            return result;
        }
    }

    try {
        knowledge::Store store{
            decision.store.empty() ? collection_path(decision.db) : decision.store,
            harness::knowledge_raw_dir()};
        store.put(record, vector, raw);
        const embedstore::Store::Stats stats = store.chunks().stats();
        if (decision.retriever == agentloop::Retriever::Vector && stats.dimension > 0) {
            // Record the space the vectors live in, exactly as `embed ingest`
            // does, so a later query under another model falls to lexical.
            store.chunks().set_embedding_model(decision.embed_model, stats.dimension);
        } else if (stats.dimension == 0) {
            store.chunks().clear_embedding_model();
        }
        if (!record.supersedes.empty()) {
            if (!store.supersede(record.supersedes).has_value()) {
                result.notes.push_back("could not mark '" + record.supersedes +
                                       "' superseded: no such record in '" + decision.db + "'");
            }
        }
    } catch (const std::exception& e) {
        result.error = std::string{"could not store the record: "} + e.what();
        result.record = std::move(record);
        return result;
    }
    result.record = std::move(record);
    result.stored = true;

    // Register a collection the config has not met, through the one path that
    // writes a config file -- the same edit `embed ingest` makes, dry-run by
    // the plan before the clerk. Reported and never fatal: the record is
    // already on disk. A store the config cannot register says so once.
    if (!decision.plan.words.empty()) {
        result.notes.push_back(decision.plan.words);
    } else if (decision.plan.register_entry) {
        const CollectionRegistration done =
            register_collection(knowledge_write(config, config_path, decision.db), decision.plan);
        result.registered = done.registered;
        if (!done.ok()) {
            result.notes.push_back(done.error);
        }
    }
    return result;
}

CaptureResult capture_and_store(const harness::Harness& harness, const harness::Config& config,
                                const std::filesystem::path& config_path,
                                const CaptureInputs& inputs, const knowledge::ClerkFn& clerk) {
    // A guest keeps nothing (63f): refused before the clerk runs.
    if (std::string refused = nothing_kept_refusal(); !refused.empty()) {
        CaptureResult out;
        out.error = std::move(refused);
        return out;
    }
    // The store decision BEFORE the clerk: a refusal the resolver can make
    // up front -- an explicit vector ask with no embedder -- must not cost a
    // model call first. A dry run reports the same refusal as a warning.
    const StoreDecision decision =
        decide_store(harness, config, config_path, inputs.db, inputs.retriever_flag);
    if (!decision.warning.empty()) {
        CaptureResult refused;
        refused.decision = decision;
        refused.error = decision.warning;
        return refused;
    }
    CaptureResult drafted = draft_capture(harness, config, config_path, inputs, clerk);
    if (!drafted.ok()) {
        return drafted;
    }
    CaptureResult stored = store_record(harness, config, config_path, std::move(drafted.record),
                                        inputs.raw, drafted.decision);
    stored.validation = std::move(drafted.validation);
    stored.notes.insert(stored.notes.begin(), drafted.notes.begin(), drafted.notes.end());
    return stored;
}

std::string nothing_kept_refusal() {
    const std::optional<harness::CollectionReach> reach = harness::collection_reach();
    if (reach.has_value() && !reach->person.empty() && !reach->keeps) {
        return "nothing is kept for this person on this server (the Limited preset), so no "
               "record is captured or stored for them";
    }
    return {};
}

CaptureResult share_record(const harness::Harness& harness, const harness::Config& config,
                           const std::filesystem::path& config_path, std::string_view db,
                           std::string_view id, std::string_view into) {
    CaptureResult result;
    if (std::string refused = nothing_kept_refusal(); !refused.empty()) {
        result.error = std::move(refused);
        return result;
    }
    const std::string from = knowledge_collection(config, db);
    for (const std::string_view name : {std::string_view{from}, into}) {
        if (std::string refused = harness::collection_read_error(name); !refused.empty()) {
            result.error = std::move(refused);
            return result;
        }
    }
    const std::optional<harness::CollectionReach> reach = harness::collection_reach();
    const std::string person = reach.has_value() ? reach->person : std::string{};
    const std::filesystem::path source = harness::own_collection_path(from);
    const std::filesystem::path target = harness::shared_collection_path(into);
    if (source == target) {
        result.error = "'" + std::string{id} + "' is already in '" + std::string{into} +
                       "' -- share it into another shared collection";
        return result;
    }
    if (!person.empty() && !harness::shared_reached(into)) {
        result.error = "'" + std::string{into} +
                       "' is not a shared collection handed out to you -- the owner hands one "
                       "out with people access";
        return result;
    }
    std::error_code code;
    if (!std::filesystem::exists(source, code)) {
        result.error = "no record '" + std::string{id} + "' of yours in '" + from + "'";
        return result;
    }
    std::optional<knowledge::Record> record;
    try {
        const knowledge::Store own{source, {}};
        record = own.get(id);
    } catch (const std::exception& e) {
        result.error = std::string{"could not read the record: "} + e.what();
        return result;
    }
    if (!record.has_value()) {
        result.error = "no record '" + std::string{id} + "' of yours in '" + from + "'";
        return result;
    }
    // Whose it was, said by the copy; the raw conversation stays its person's.
    record->person = person;
    record->raw_ref.clear();
    StoreDecision decision = decide_store(harness, config, config_path, into, {});
    decision.store = target;
    return store_record(harness, config, config_path, std::move(*record), {}, decision);
}

std::string preview_text(std::string_view text, std::size_t width) {
    std::string out;
    std::size_t codepoints = 0;
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        std::size_t length = 1;
        if ((lead & 0xE0U) == 0xC0U) {
            length = 2;
        } else if ((lead & 0xF0U) == 0xE0U) {
            length = 3;
        } else if ((lead & 0xF8U) == 0xF0U) {
            length = 4;
        }
        if (codepoints >= width) {
            out += "…";
            return out;
        }
        for (std::size_t k = 0; k < length && i + k < text.size(); ++k) {
            const char c = text[i + k];
            out += (c == '\n' || c == '\r' || c == '\t') ? ' ' : c;
        }
        i += length;
        ++codepoints;
    }
    return out;
}

nlohmann::json knowledge_list_document(std::string_view db,
                                       const std::vector<knowledge::Record>& records) {
    return nlohmann::json{{"object", "list"}, {"db", std::string{db}}, {"data", records}};
}

}  // namespace apogee::commands
