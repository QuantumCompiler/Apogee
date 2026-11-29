#include "cli/embed.h"

#include <CLI/CLI.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <system_error>

#include "agentloop/embed_func.h"
#include "agentloop/graph_context.h"
#include "agentloop/rerank.h"
#include "agentloop/retriever.h"
#include "backends/factory.h"
#include "cli/graph.h"
#include "cli/helpers.h"
#include "cli/notes.h"
#include "contracts/collection_name.h"
#include "contracts/config.h"
#include "contracts/config_edit.h"
#include "contracts/layout.h"
#include "contracts/mcp_serve.h"
#include "contracts/paths.h"
#include "contracts/suggested_command.h"
#include "embedstore/ingest.h"
#include "embedstore/store.h"
#include "harness/harness.h"
#include "machine/json_reporter.h"
#include "operations/collections.h"
#include "platform/file_lock.h"
#include "views/status_line.h"

namespace apogee::commands {
namespace {

[[noreturn]] void fail(const std::string& message) {
    std::cerr << "apogee embed: " << message << "\n";
    throw CLI::RuntimeError(1);
}

/// Refuses a name that would escape the embeddings directory.
///
/// The same rule `models delete` follows: a collection is NAMED, not pathed. A
/// `..` or an absolute path here would turn "search my notes" into a way to
/// address any file on the machine. The rule is the one every reader asks
/// (`contracts/collection_name.h`, CLI-M45).
[[nodiscard]] std::string plain_name_error(std::string_view name) {
    return harness::collection_read_error(name);
}

void require_plain_name(std::string_view name) {
    if (const std::string error = plain_name_error(name); !error.empty()) {
        fail(error);
    }
}

/// The collection's file, refused as the commands refuse a name that is not
/// plain or names nothing.
[[nodiscard]] std::filesystem::path existing_collection(const std::string& name) {
    if (const std::string error = plain_name_error(name); !error.empty()) {
        throw std::runtime_error{error};
    }
    const std::filesystem::path path = collection_path(name);
    std::error_code code;
    if (!std::filesystem::exists(path, code)) {
        throw std::runtime_error{"no collection named '" + name + "'"};
    }
    return path;
}

/// `--mcp-serve`'s value (58d) as the names it lists: comma-separated, each
/// trimmed, `""` none.
[[nodiscard]] std::vector<std::string> served_call_names(std::string_view value) {
    std::vector<std::string> names;
    std::size_t start = 0;
    while (start <= value.size()) {
        const std::size_t comma = value.find(',', start);
        std::string_view word = value.substr(
            start, comma == std::string_view::npos ? std::string_view::npos : comma - start);
        while (!word.empty() && word.front() == ' ') {
            word.remove_prefix(1);
        }
        while (!word.empty() && word.back() == ' ') {
            word.remove_suffix(1);
        }
        if (!word.empty() && std::ranges::find(names, word) == names.end()) {
            names.emplace_back(word);
        }
        if (comma == std::string_view::npos) {
            break;
        }
        start = comma + 1;
    }
    return names;
}

[[nodiscard]] std::string served_call_text(const std::vector<std::string>& names) {
    std::string out;
    for (const std::string& name : names) {
        out += (out.empty() ? "" : ",") + name;
    }
    return out;
}

/// Runs a carved read for a command: its text on stdout, its refusal the
/// command's own failure.
template <typename Read>
void print_or_fail(Read read) {
    std::string text;
    try {
        text = read();
    } catch (const CLI::Error&) {
        throw;
    } catch (const std::exception& e) {
        fail(e.what());
    }
    std::cout << text;
}

[[nodiscard]] std::string two_places(double value) {
    std::ostringstream out;
    out << std::fixed << std::setprecision(3) << value;
    return out.str();
}

/// A one-line preview of a chunk, for a listing.
[[nodiscard]] std::string preview(std::string_view text, std::size_t width) {
    std::string out;
    out.reserve(width);
    for (const char c : text) {
        if (out.size() >= width) {
            out += "…";
            break;
        }
        out += (c == '\n' || c == '\r' || c == '\t') ? ' ' : c;
    }
    return out;
}

/// The facts the resolver reads from a store.
[[nodiscard]] agentloop::StoreFacts facts_for(const embedstore::Store& store) {
    agentloop::StoreFacts facts;
    facts.exists = true;
    const embedstore::Store::Stats stats = store.stats();
    facts.chunk_count = stats.chunk_count;
    facts.dimension = stats.dimension;
    facts.lexical_only = stats.lexical_only;
    facts.vector_dims = stats.vector_dims;
    const embedstore::Store::EmbeddingBinding binding = store.embedding_model();
    facts.recorded_model = binding.model;
    facts.mixed_models = binding.mixed;
    return facts;
}

[[nodiscard]] agentloop::EmbedderFacts facts_for(const std::optional<agentloop::Embedder>& e) {
    agentloop::EmbedderFacts facts;
    if (e.has_value()) {
        facts.available = true;
        facts.model = e->model;
        facts.metered = e->metered;
    }
    return facts;
}

/// The index line's word for `verify_index`'s answer: ok, FAILED with the
/// reason, or -- while an ingest writes the collection -- not checked (57s).
[[nodiscard]] std::string index_health(const std::string& trouble) {
    if (trouble.empty()) {
        return "ok";
    }
    if (trouble == embedstore::kIndexBeingWritten) {
        return trouble;
    }
    return "FAILED -- " + trouble;
}

/// What an ingest left out, replaced, refused and still holds (57s): each
/// part named, so nothing a person put in a collection leaves it, or stays
/// out of it, without a line saying so. Same-folder replacements are counted
/// on the first line and named under `verbose`; so are the leave-outs, which
/// for a repository would otherwise print its whole `.git`.
void print_ingest_details(std::ostream& out, const std::string& collection,
                          const embedstore::IngestReport& report, bool verbose) {
    if (!report.left_out.empty()) {
        out << "left out " << report.left_out.size() << " hidden, git-ignored or vendored path(s)"
            << (verbose ? ":" : " (--verbose names them)") << "\n";
        if (verbose) {
            for (const std::string& entry : report.left_out) {
                out << "  " << entry << "\n";
            }
        }
    }
    for (const embedstore::Replacement& replaced : report.replaced) {
        if (!replaced.moved_from.empty()) {
            out << "replaced " << replaced.source << " (moved from " << replaced.moved_from
                << ")\n";
        } else if (replaced.unrecorded) {
            out << "replaced " << replaced.source
                << " (stored before ingests recorded their folder)\n";
        } else if (verbose) {
            out << "replaced " << replaced.source << "\n";
        }
    }
    for (const embedstore::Collision& collision : report.collisions) {
        out << "refused " << collision.source << ": it is already in '" << collection << "' from "
            << collision.root << ", not " << report.root << " -- delete it with '"
            << harness::render({.verbs = {"embed", "delete"},
                                .parts = {harness::operand(collection),
                                          harness::option("--source", collision.source)}})
            << "' to replace it\n";
    }
    if (!report.still_held.empty()) {
        out << "\nstill in '" << collection << "' from an earlier ingest, though a walk now "
            << "leaves them out -- '"
            << harness::render({.verbs = {"embed", "delete"},
                                .parts = {harness::operand(collection),
                                          harness::option_placeholder("--source", "<name>")}})
            << "' removes one:\n";
        for (const std::string& source : report.still_held) {
            out << "  " << source << "\n";
        }
    }
}

/// Builds every configured provider so the embedding capability can be asked
/// of the real objects. Only done when a decision might need an embedder.
struct Providers {
    harness::Harness harness;

    Providers(const harness::Config& config, const std::filesystem::path& config_path)
        : harness{config} {
        backends::BuildOptions options;
        options.config_path = config_path;
        (void)backends::build_providers(harness, options);
    }
};

}  // namespace

IngestOutcome run_ingest(const harness::Config* config, const std::filesystem::path& config_path,
                         const IngestRun& run, std::ostream& out,
                         const harness::Harness* providers_given) {
    const harness::EmbeddingConfig* registered =
        config != nullptr ? config->find_embedding(run.collection) : nullptr;
    // Lexical or vector, decided ONCE by the shared resolver -- and under
    // the user's spend rule: a whole collection is never pushed through a
    // paid embedder unless asked. The pin is the collection's own.
    std::optional<Providers> providers;
    std::optional<agentloop::Embedder> embedder;
    std::string embedder_reason;
    const std::string pin = registered != nullptr ? registered->retriever : std::string{};
    const std::string collection_backend =
        registered != nullptr ? registered->backend : std::string{};
    if (config != nullptr && run.retriever != "lexical" && pin != "lexical") {
        const harness::Harness* harness = providers_given;
        if (harness == nullptr) {
            providers.emplace(*config, config_path);
            harness = &providers->harness;
        }
        embedder =
            agentloop::resolve_embedder(*harness, *config, collection_backend, embedder_reason);
    }
    const agentloop::IngestRetrieval decision =
        agentloop::resolve_ingest_retriever(run.retriever, pin, facts_for(embedder));
    if (!decision.error.empty()) {
        throw IngestRefusal(decision.error +
                            (embedder_reason.empty() ? "" : " (" + embedder_reason + ")"));
    }

    embedstore::EmbedChunks embed;
    if (decision.retriever == agentloop::Retriever::Vector) {
        embed = [&embedder](const std::vector<std::string>& texts) {
            return embedder->embed(texts, {});
        };
    }

    IngestOutcome outcome;
    embedstore::IngestReport& report = outcome.report;
    agentloop::IngestBinding binding;
    try {
        // The binding before this run writes: what an untouched source
        // with no model of its own recorded has its vectors from (57s).
        std::string bound_before;
        {
            const embedstore::Store store{collection_path(run.collection)};
            const embedstore::Store::EmbeddingBinding recorded = store.embedding_model();
            bound_before = recorded.mixed.empty() ? recorded.model : std::string{};
        }
        // Each file is read, chunked and -- with an embedder -- embedded
        // in turn: said on one line, numbered against the walk (M1).
        BusyLine busy{std::cerr,
                      decision.retriever == agentloop::Retriever::Vector ? "embedding" : "reading",
                      busy_options(run.quiet)};
        const std::string verb =
            decision.retriever == agentloop::Retriever::Vector ? "embedding " : "reading ";
        const std::string run_model =
            decision.retriever == agentloop::Retriever::Vector ? embedder->model : "";
        const embedstore::IngestProgress progress =
            [&busy, &verb](std::size_t done, std::size_t total, const std::filesystem::path& file) {
                busy.report(verb + file.filename().string(), done, total);
            };
        report = run.target.has_value()
                     ? embedstore::ingest_path(collection_path(run.collection), *run.target,
                                               run.chunking, embed, progress, run_model)
                     : embedstore::refresh_sources(collection_path(run.collection), run.chunking,
                                                   embed, progress, run_model);
        embedstore::Store store{collection_path(run.collection)};
        const embedstore::Store::Stats stats = store.stats();

        // Record the space the vectors live in -- one model's, or that
        // there is more than one -- so a later query under another model
        // falls to lexical instead of scoring across spaces. Decided from
        // every vectored source's model, never from this run's alone
        // (57s): a partial re-ingest under B leaves A's vectors in A's
        // space.
        agentloop::IngestBindingFacts facts;
        facts.run_model = run_model;
        facts.vectors_written = report.vectors_written;
        const std::map<std::string, embedstore::Store::SourceIngest> ingests =
            store.source_ingests();
        for (const std::string& source : store.vectored_sources()) {
            const auto found = ingests.find(source);
            facts.source_models.push_back(found != ingests.end() && !found->second.model.empty()
                                              ? found->second.model
                                              : bound_before);
        }
        binding = agentloop::resolve_ingest_binding(facts);
        switch (binding.action) {
            case agentloop::BindingAction::Bind:
                store.set_embedding_model(binding.model, stats.dimension);
                break;
            case agentloop::BindingAction::Mixed:
                store.mark_embedding_mixed(binding.models, stats.dimension);
                break;
            case agentloop::BindingAction::Clear:
                store.clear_embedding_model();
                break;
            case agentloop::BindingAction::Keep:
                break;
        }
    } catch (const std::exception& e) {
        throw IngestRefusal(e.what());
    }
    outcome.vectors = decision.retriever == agentloop::Retriever::Vector;
    outcome.model = outcome.vectors ? embedder->model : std::string{};

    // The first line is the whole story in brief -- the app shows it as
    // the ingest's outcome -- and every line after it names its part.
    out << report.files_read << " file(s), " << report.chunks_written << " chunk(s)";
    if (outcome.vectors) {
        out << ", " << report.vectors_written << " vector(s) [" << outcome.model << "]";
    }
    std::vector<std::string> brief;
    if (!report.replaced.empty()) {
        brief.push_back(std::to_string(report.replaced.size()) + " replaced");
    }
    if (!report.collisions.empty()) {
        brief.push_back(std::to_string(report.collisions.size()) + " refused");
    }
    if (!report.left_out.empty()) {
        brief.push_back(std::to_string(report.left_out.size()) + " left out");
    }
    for (std::size_t index = 0; index < brief.size(); ++index) {
        out << (index == 0 ? " (" : ", ") << brief[index];
    }
    out << (brief.empty() ? "" : ")") << "\n";
    // What the outcome alone does not show -- a whole collection kept off
    // a paid embedder, sources left in another model's space -- is a note
    // (CLI-M58): after the outcome, one stderr line each.
    if (!decision.note.empty()) {
        say_note("embed", decision.note);
    }
    if (!binding.warning.empty()) {
        say_note("embed", binding.warning);
    }
    print_ingest_details(out, run.collection, report, run.verbose);
    if (!report.unvectorised.empty()) {
        // Named, like every skip: these chunks are searchable by text but
        // invisible to vector search, and the resolver will say so until
        // they are re-ingested.
        out << "\nstored without vectors " << report.unvectorised.size() << ":\n";
        for (const std::string& entry : report.unvectorised) {
            out << "  " << entry << "\n";
        }
    }
    if (report.files_skipped > 0) {
        // Every skip is NAMED. A corpus that quietly omitted half a
        // directory answers wrongly and gives no clue why.
        out << "\nskipped " << report.files_skipped << ":\n";
        for (const std::string& skip : report.skips) {
            out << "  " << skip << "\n";
        }
        if (!embedstore::pdftotext_available()) {
            out << "\n(install poppler for PDF support -- it provides pdftotext)\n";
        }
    }
    return outcome;
}

CollectionEmbedderAnswer collection_embedder_answer(const harness::Harness& harness,
                                                    const harness::Config& config,
                                                    std::string_view name) {
    const harness::EmbeddingConfig* entry = config.find_embedding(name);
    CollectionEmbedderAnswer answer;
    if (entry != nullptr && entry->retriever == "lexical") {
        // Pinned lexical, its ingest embeds nothing: nothing to bill (58d).
        answer.metered = false;
        return answer;
    }
    std::string reason;
    const std::optional<agentloop::Embedder> embedder = agentloop::resolve_embedder(
        harness, config, entry != nullptr ? entry->backend : std::string{}, reason);
    if (!embedder.has_value()) {
        answer.unknown = reason.empty() ? "no embedder resolves" : reason;
        return answer;
    }
    answer.embedder = embedder->backend;
    answer.metered = embedder->metered;
    return answer;
}

CollectionEmbedderProbe collection_embedder_probe(std::filesystem::path config_path) {
    return [config_path = std::move(config_path)](const harness::Config& config,
                                                  std::string_view name) {
        // Only the provider the collection embeds through is built (CLI-M64):
        // the answer is that provider's alone, and Tab asks it within a
        // keystroke's budget -- built, never run, so no weights are read and
        // nothing is sent.
        harness::Harness harness{config};
        const harness::EmbeddingConfig* entry = config.find_embedding(name);
        const std::string key =
            agentloop::embedder_backend_key(config, entry != nullptr ? entry->backend : "");
        if (const auto backend = config.backends.find(key); backend != config.backends.end()) {
            backends::BuildOptions options;
            options.config_path = config_path;
            std::string reason;
            std::shared_ptr<harness::LLMProvider> provider = backends::make_provider(
                backend->first, harness::backend_as_run(config, backend->first), reason, options);
            if (provider != nullptr) {
                harness.register_provider(backend->first, std::move(provider));
            } else {
                harness.note_skipped(backend->first,
                                     reason.empty() ? "could not be constructed" : reason);
            }
        }
        harness.use_default_router();
        return collection_embedder_answer(harness, config, name);
    };
}

embedstore::ChunkOptions ingest_chunking(const harness::EmbeddingConfig* registered,
                                         std::optional<std::size_t> size,
                                         std::optional<std::size_t> overlap) {
    embedstore::ChunkOptions chunking;
    if (size.has_value()) {
        chunking.size = *size;
    } else if (registered != nullptr && registered->chunk_size.value_or(0) > 0) {
        chunking.size = static_cast<std::size_t>(*registered->chunk_size);
    }
    if (overlap.has_value()) {
        chunking.overlap = *overlap;
    } else if (registered != nullptr && registered->chunk_overlap.value_or(-1) >= 0) {
        chunking.overlap = static_cast<std::size_t>(*registered->chunk_overlap);
    }
    return chunking;
}

CollectionWrite ingest_write(const std::string& name, const harness::Config* config,
                             const std::filesystem::path& config_path,
                             const embedstore::ChunkOptions& chunking) {
    CollectionWrite write;
    write.name = name;
    write.config = config;
    write.config_path = config != nullptr ? config_path : std::filesystem::path{};
    write.entry =
        harness::EmbeddingConfig{.chunk_size = static_cast<std::int64_t>(chunking.size),
                                 .chunk_overlap = static_cast<std::int64_t>(chunking.overlap),
                                 .description = {}};
    return write;
}

CollectionEmbedderAnswer ingest_embedder_answer(const harness::Config& config,
                                                const CollectionWrite& write,
                                                const CollectionEmbedderProbe& probe) {
    harness::Config planned = config;
    if (planned.find_embedding(write.name) == nullptr) {
        planned.embeddings.emplace(write.name, write.entry);
    }
    return probe(planned, write.name);
}

CollectionRefreshOutcome refresh_collection(const RootContext& context, const std::string& name,
                                            const harness::Harness* providers, std::ostream& out) {
    std::filesystem::path config_path;
    harness::Config config;
    try {
        config_path = harness::resolve_config_path(context.config_path);
        config = harness::load_config(config_path);
    } catch (const std::exception& e) {
        throw IngestRefusal(e.what());
    }
    try {
        (void)existing_collection(name);
    } catch (const std::exception& e) {
        throw IngestRefusal(e.what());
    }
    // The chunking an ingest with no flags takes: the entry's, else 512/64.
    embedstore::ChunkOptions chunking{.size = 512, .overlap = 64};
    if (const harness::EmbeddingConfig* entry = config.find_embedding(name); entry != nullptr) {
        if (entry->chunk_size.value_or(0) > 0) {
            chunking.size = static_cast<std::size_t>(*entry->chunk_size);
        }
        if (entry->chunk_overlap.value_or(-1) >= 0) {
            chunking.overlap = static_cast<std::size_t>(*entry->chunk_overlap);
        }
    }
    // One refresh of a collection at a time: a second is refused, never
    // queued behind the first.
    platform::FileLock::Refusal why;
    const std::optional<platform::FileLock> lock = platform::FileLock::acquire(
        std::filesystem::path{collection_path(name).string() + ".refresh.lock"},
        std::chrono::milliseconds{0}, why);
    if (!lock.has_value()) {
        throw IngestRefusal(why.timed_out
                                ? "a refresh of '" + name +
                                      "' is already running -- wait for it to finish, "
                                      "then refresh again"
                                : "'" + name + "' cannot take its refresh lock: " + why.error);
    }
    const IngestOutcome outcome = run_ingest(&config, config_path,
                                             IngestRun{.collection = name,
                                                       .retriever = {},
                                                       .chunking = chunking,
                                                       .quiet = true,
                                                       .verbose = false,
                                                       .target = std::nullopt},
                                             out, providers);
    return CollectionRefreshOutcome{.files = outcome.report.files_read,
                                    .skipped = outcome.report.files_skipped,
                                    .model = outcome.model};
}

std::string_view EmbedCommand::name() const noexcept {
    return "embed";
}

std::string_view EmbedCommand::summary() const noexcept {
    return "Ingest documents into a searchable collection, and query it";
}

void EmbedCommand::bind(CLI::App& root, const RootContext& context) {
    CLI::App* cmd = root.add_subcommand(std::string{name()}, std::string{summary()});
    cmd->require_subcommand(1);

    // ---- ingest -------------------------------------------------------------
    auto in_collection = std::make_shared<std::string>();
    auto in_path = std::make_shared<std::string>();
    auto in_size = std::make_shared<std::size_t>(512);
    auto in_overlap = std::make_shared<std::size_t>(64);

    CLI::App* ingest = cmd->add_subcommand(
        "ingest",
        "Add a file or directory to a collection -- a directory without its hidden entries, "
        "vendored folders (node_modules, vendor, ...) or what git ignores");
    ingest->add_option("collection", *in_collection, "Collection name")
        ->type_name(kCollectionValue)
        ->required();
    ingest
        ->add_option("path", *in_path,
                     "File or directory to read (a file named here is taken whatever its name)")
        ->type_name(kPathValue)
        ->required();
    CLI::Option* size_option = ingest->add_option(
        "--chunk-size", *in_size, "Codepoints per chunk (default: the collection's, else 512)");
    CLI::Option* overlap_option =
        ingest->add_option("--chunk-overlap", *in_overlap,
                           "Codepoints of overlap (default: the collection's, else 64)");
    auto in_retriever = std::make_shared<std::string>();
    ingest
        ->add_option("--retriever", *in_retriever,
                     "lexical (text index only), vector (also embed every chunk), or auto")
        ->type_name(words_value(agentloop::ingest_retriever_names()))
        ->check([](const std::string& value) {
            return agentloop::valid_retriever(value)
                       ? std::string{}
                       : agentloop::retriever_values_message("", value);
        });

    auto in_graph = std::make_shared<bool>(false);
    auto in_quiet = std::make_shared<bool>(false);
    ingest->add_flag("--graph", *in_graph,
                     "After a successful ingest, build the knowledge graph covering this "
                     "collection (a named graph listing it, else its own)");

    ingest->add_flag("-q,--quiet", *in_quiet,
                     "No progress line while it reads and embeds (nor in --graph's build)");
    auto in_verbose = std::make_shared<bool>(false);
    ingest->add_flag("-v,--verbose", *in_verbose,
                     "Name every path the walk left out and every source replaced");
    auto in_mcp_serve = std::make_shared<std::string>();
    CLI::Option* mcp_serve_option =
        ingest
            ->add_option("--mcp-serve", *in_mcp_serve,
                         "The refresh 'apogee mcp serve' may run on this collection for another "
                         "MCP host: ingest -- consent for a host to re-ingest the files it "
                         "records, given only where its embedder is local and unmetered "
                         "(recorded on the collection's entry; \"\" takes it back)")
            ->type_name(kServedCollectionCallValue);
    ingest->callback([&context, in_collection, in_path, in_size, in_overlap, in_retriever, in_graph,
                      in_quiet, in_verbose, size_option, overlap_option, in_mcp_serve,
                      mcp_serve_option]() {
        require_plain_name(*in_collection);

        const std::filesystem::path target{*in_path};
        std::error_code code;
        if (!std::filesystem::exists(target, code)) {
            fail("no such file or directory: " + target.string());
        }

        // The config is consulted, never required. A collection works the
        // moment its file exists; the entry under `embeddings:` is where its
        // settings live, and it is written the first time a name is seen. A
        // config that will not load costs the user its defaults and its
        // registration -- both said out loud below -- and never the ingest.
        std::filesystem::path config_path;
        std::optional<harness::Config> config;
        std::string config_trouble;
        try {
            config_path = harness::resolve_config_path(context.config_path);
            config = harness::load_config(config_path);
        } catch (const std::exception& e) {
            config_trouble = e.what();
        }
        const harness::EmbeddingConfig* registered =
            config.has_value() ? config->find_embedding(*in_collection) : nullptr;

        // Chunking: the flag, else the collection's own entry, else the
        // default. A corpus of ADRs wants 768 where prose wants 512, and
        // re-typing that on every ingest is how corpora end up chunked
        // inconsistently -- so the entry remembers, and the flag overrides for
        // one run without rewriting what the user put in the file.
        const embedstore::ChunkOptions chunking = ingest_chunking(
            registered,
            size_option->count() > 0 ? std::optional<std::size_t>{*in_size} : std::nullopt,
            overlap_option->count() > 0 ? std::optional<std::size_t>{*in_overlap} : std::nullopt);

        // The plan before the first byte, model call or embedding (CLI-M46):
        // a new name the config cannot hold is refused here, by the create
        // rule and a dry run of the registration below -- never written and
        // then half-registered. A store already on disk, or a name the config
        // refers to, goes ahead and says once what it cannot keep.
        const CollectionWrite write = ingest_write(
            *in_collection, config.has_value() ? &*config : nullptr, config_path, chunking);
        const CollectionWritePlan plan = plan_collection_write(write);
        if (plan.refused()) {
            fail(plan.words);
        }

        // `--mcp-serve` (58d): the consent asked before the first byte, of
        // the collection as this run leaves it -- its entry, or the one the
        // registration writes -- so a billed embedder ingests nothing.
        std::optional<std::vector<std::string>> listing;
        if (mcp_serve_option->count() > 0) {
            if (!config.has_value()) {
                fail("--mcp-serve: the config cannot be read, so nothing can be listed -- " +
                     config_trouble + " (nothing was ingested or edited)");
            }
            listing = served_call_names(*in_mcp_serve);
            if (const std::string refusal = harness::mcp_serve_collection_refusal(*listing);
                !refusal.empty()) {
                fail("--mcp-serve: " + refusal + " (nothing was ingested or edited)");
            }
            if (!listing->empty()) {
                // The one question Tab asks of the line too (CLI-M64).
                const CollectionEmbedderAnswer answer =
                    ingest_embedder_answer(*config, write, collection_embedder_probe(config_path));
                if (!answer.eligible()) {
                    fail(harness::mcp_serve_collection_ineligible(*in_collection, answer.embedder,
                                                                  answer.metered, answer.unknown) +
                         " (nothing was ingested or edited)");
                }
            }
        }

        // The run itself (58d: one core the served refresh shares): the
        // retriever decided once, the walk, the binding, the outcome lines.
        IngestOutcome outcome;
        try {
            outcome = run_ingest(config.has_value() ? &*config : nullptr, config_path,
                                 IngestRun{.collection = *in_collection,
                                           .retriever = *in_retriever,
                                           .chunking = chunking,
                                           .quiet = *in_quiet,
                                           .verbose = *in_verbose,
                                           .target = target},
                                 std::cout);
        } catch (const IngestRefusal& e) {
            fail(e.what());
        }
        (void)outcome;

        // Register a collection the config has not met, through the one path
        // that writes a config file -- so this edit is byte-for-byte the edit
        // `apogee config` would have made, and every comment survives it. The
        // plan dry-ran it before the write, so what fails here is trouble
        // after it -- a lock held past the wait, an edit raced in.
        //
        // Reported and never fatal: the corpus is already on disk, and telling
        // the user their ingest failed because their config could not be
        // edited would be a lie about what happened. --graph does not follow
        // a registration that failed.
        bool registration_failed = false;
        if (!config_trouble.empty()) {
            say_note("embed", "not registered in config -- " + config_trouble);
        } else if (!plan.words.empty()) {
            say_note("embed", plan.words);
        } else if (plan.register_entry) {
            const CollectionRegistration done = register_collection(write, plan);
            if (done.registered) {
                std::cout << "registered '" << *in_collection << "' in " << config_path.string()
                          << "\n";
            }
            if (!done.ok()) {
                registration_failed = true;
                say_note("embed", done.error + (*in_graph ? "; --graph was not run" : ""));
            }
        }

        // The listing (58d), through the one editor, once the entry is
        // there: the write asks the text it writes, under the lock.
        if (listing.has_value()) {
            if (registration_failed || !plan.words.empty()) {
                say_note("embed", "--mcp-serve was not recorded: '" + *in_collection +
                                      "' has no entry in the config to hold it");
            } else {
                const CollectionEmbedderProbe probe = collection_embedder_probe(config_path);
                try {
                    harness::edit_config_file(config_path, [&](std::string_view content) {
                        std::string edited = harness::set_embedding_mcp_serve(
                            content, *in_collection, served_call_text(*listing));
                        if (!listing->empty()) {
                            const harness::Config written =
                                harness::parse_config(edited, config_path.string());
                            const CollectionEmbedderAnswer answer = probe(written, *in_collection);
                            if (!answer.eligible()) {
                                throw std::runtime_error(harness::mcp_serve_collection_ineligible(
                                    *in_collection, answer.embedder, answer.metered,
                                    answer.unknown));
                            }
                        }
                        return edited;
                    });
                } catch (const std::exception& e) {
                    fail(std::string{"--mcp-serve: "} + e.what() +
                         " -- the ingest landed, the listing did not");
                }
                std::cout << "collection '" << *in_collection << "' "
                          << (listing->empty()
                                  ? "lists nothing under mcp_serve -- mcp serve offers no "
                                    "collection_refresh on it"
                                  : "lists ingest under mcp_serve -- mcp serve offers "
                                    "collection_refresh on it, re-ingesting the files it records "
                                    "through its embedder")
                          << "\n";
            }
        }

        // --graph: one command from documents to a queryable graph. The
        // chain runs only after a successful ingest (a failure above threw),
        // targets whichever graph covers the collection -- the first graphs:
        // entry listing it by config membership alone, since the first
        // chained build is what creates that graph's database -- else the
        // collection's own, and loads a fresh config so it sees the entry
        // the registration just wrote. The extractor resolves as `graph build`
        // resolves it -- ingest takes no -m -- and the build's notes are said
        // by the build, as `graph`.
        if (*in_graph && !registration_failed) {
            GraphBuildRequest request;
            request.name = *in_collection;
            request.quiet = *in_quiet;
            request.registration_said = !plan.words.empty();
            try {
                const harness::Config fresh = harness::load_config(config_path);
                if (const std::optional<agentloop::CoveringGraph> covering =
                        agentloop::named_graph_covering(fresh, *in_collection,
                                                        /*built_only=*/false);
                    covering.has_value()) {
                    request.name = covering->name;
                }
            } catch (const std::exception& e) {
                fail(std::string{"--graph: the config cannot be read: "} + e.what());
            }
            std::cout << "\n";
            run_graph_build(context, request);
        }
    });

    // ---- query --------------------------------------------------------------
    auto q_collection = std::make_shared<std::string>();
    auto q_text = std::make_shared<std::string>();
    auto q_limit = std::make_shared<int>(5);

    auto q_retriever = std::make_shared<std::string>();
    auto q_rerank = std::make_shared<std::string>();
    CLI::App* query = cmd->add_subcommand("query", "Search a collection");
    query->add_option("collection", *q_collection, "Collection name")
        ->type_name(kCollectionValue)
        ->required();
    query->add_option("text", *q_text, "What to search for")->required();
    query->add_option("-n,--limit", *q_limit, "How many results (default 5)");
    query->add_option("--retriever", *q_retriever, "lexical, vector, hybrid, or auto")
        ->type_name(words_value(agentloop::retriever_names()))
        ->check([](const std::string& value) {
            return agentloop::valid_retriever(value)
                       ? std::string{}
                       : agentloop::retriever_values_message("", value);
        });
    query
        ->add_option("--rerank", *q_rerank,
                     "Backend that reorders the hits with one generation call, on (the utility "
                     "model), or off")
        ->type_name(kBackendValue);

    query->callback([&context, q_collection, q_text, q_limit, q_retriever, q_rerank]() {
        try {
            print_collection_query(std::cout, context,
                                   CollectionQuery{.collection = *q_collection,
                                                   .text = *q_text,
                                                   .limit = *q_limit,
                                                   .retriever = *q_retriever,
                                                   .rerank = *q_rerank});
        } catch (const CLI::Error&) {
            throw;
        } catch (const std::exception& e) {
            fail(e.what());
        }
    });

    // ---- list ---------------------------------------------------------------
    CLI::App* list = cmd->add_subcommand("list", "List collections");
    auto list_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    add_read_format(list, list_format);
    list->callback([list_format]() {
        const std::vector<CollectionRow> rows = collection_rows();
        if (*list_format == ReadFormat::Json) {
            write_document(std::cout, collection_list_document(rows));
            return;
        }
        std::cout << render_collection_rows(rows);
    });

    // ---- info ---------------------------------------------------------------
    auto info_collection = std::make_shared<std::string>();
    CLI::App* info = cmd->add_subcommand("info", "Show a collection's sources and health");
    info->add_option("collection", *info_collection, "Collection name")
        ->type_name(kCollectionValue)
        ->required();
    auto info_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    add_read_format(info, info_format);
    info->callback([info_collection, info_format]() {
        if (*info_format == ReadFormat::Json) {
            nlohmann::json document;
            try {
                document = collection_info_document(*info_collection);
            } catch (const std::exception& e) {
                fail(e.what());
            }
            write_document(std::cout, document);
            return;
        }
        print_or_fail([&]() { return collection_info_text(*info_collection); });
    });

    // ---- delete -------------------------------------------------------------
    auto del_collection = std::make_shared<std::string>();
    auto del_source = std::make_shared<std::string>();
    auto del_yes = std::make_shared<bool>(false);

    CLI::App* remove = cmd->add_subcommand("delete", "Delete a collection, or one source in it");
    remove->add_option("collection", *del_collection, "Collection name")
        ->type_name(kCollectionValue)
        ->required();
    remove->add_option("--source", *del_source, "Delete only this source, keeping the rest");
    remove->add_flag("-y,--yes", *del_yes, "Do not ask for confirmation");

    remove->callback([del_collection, del_source, del_yes]() {
        require_plain_name(*del_collection);
        const std::filesystem::path path = collection_path(*del_collection);
        std::error_code code;
        if (!std::filesystem::exists(path, code)) {
            fail("no collection named '" + *del_collection + "'");
        }

        if (!del_source->empty()) {
            try {
                embedstore::Store store{path};
                const std::int64_t gone = store.delete_source(*del_source);
                std::cout << "removed " << gone << " chunk(s) from '" << *del_source << "'\n";
            } catch (const std::exception& e) {
                fail(e.what());
            }
            return;
        }

        if (!*del_yes) {
            std::cout << "will delete the whole collection:\n  " << path.string() << "\n";
            std::cout << "\nre-run with --yes to delete.\n";
            return;
        }
        print_or_fail([&]() { return delete_collection(*del_collection); });
    });
}

std::vector<CollectionRow> collection_rows() {
    std::vector<CollectionRow> rows;
    for (const std::string& name : collection_names()) {
        CollectionRow row;
        row.name = name;
        try {
            const embedstore::Store store{collection_path(name)};
            row.chunks = store.chunk_count();
            row.sources = store.sources().size();
        } catch (const std::exception& e) {
            row.error = e.what();
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

std::string render_collection_rows(const std::vector<CollectionRow>& rows) {
    if (rows.empty()) {
        return "no collections yet -- create one with '" + harness::printed_program() +
               " embed ingest <name> <path>'\n";
    }
    std::string out;
    for (const CollectionRow& row : rows) {
        out += row.error.empty() ? row.name + "  " + std::to_string(row.chunks) + " chunk(s), " +
                                       std::to_string(row.sources) + " source(s)\n"
                                 : row.name + "  (unreadable: " + row.error + ")\n";
    }
    return out;
}

nlohmann::json collection_list_document(const std::vector<CollectionRow>& rows) {
    nlohmann::json data = nlohmann::json::array();
    for (const CollectionRow& row : rows) {
        nlohmann::json object{{"name", row.name}, {"chunks", row.chunks}, {"sources", row.sources}};
        if (!row.error.empty()) {
            object["error"] = row.error;
        }
        data.push_back(std::move(object));
    }
    return nlohmann::json{{"object", "list"}, {"data", std::move(data)}};
}

std::string collection_info_text(const std::string& name) {
    const std::filesystem::path path = existing_collection(name);
    const embedstore::Store store{path};
    std::ostringstream out;
    out << "collection:  " << name << "\n";
    out << "path:        " << path.string() << "\n";
    out << "schema:      v" << store.schema_version() << "\n";
    const embedstore::Store::Stats stats = store.stats();
    const embedstore::Store::EmbeddingBinding binding = store.embedding_model();
    out << "chunks:      " << stats.chunk_count << "\n";
    out << "lexical:     BM25 over every chunk -- works with no model and no network\n";
    if (stats.dimension == 0) {
        out << "vectors:     none (ingest with --retriever vector to build them)\n";
    } else {
        out << "vectors:     " << (stats.chunk_count - stats.lexical_only) << " of "
            << stats.chunk_count << " chunk(s), " << stats.dimension << "-d";
        if (!binding.mixed.empty()) {
            // Never one model over vectors from several (57s).
            out << " [mixed: " << agentloop::spoken_models(binding.mixed)
                << " -- re-ingest every source with one model]";
        } else if (binding.recorded()) {
            out << " [" << binding.model << "]";
        } else {
            out << " [model not recorded -- re-ingest to bind]";
        }
        if (stats.vector_dims > 1) {
            out << " -- MIXED: " << stats.vector_dims << " widths";
        }
        out << "\n";
    }
    out << "index:       " << index_health(store.verify_index()) << "\n";
    out << "\nsources:\n";
    for (const std::string& source : store.sources()) {
        out << "  " << source << "\n";
    }
    return out.str();
}

nlohmann::json collection_info_document(const std::string& name) {
    const std::filesystem::path path = existing_collection(name);
    const embedstore::Store store{path};
    const embedstore::Store::Stats stats = store.stats();
    const embedstore::Store::EmbeddingBinding binding = store.embedding_model();
    nlohmann::json vectors = nullptr;
    if (stats.dimension != 0) {
        vectors = nlohmann::json{{"chunks", stats.chunk_count - stats.lexical_only},
                                 {"dimension", stats.dimension},
                                 {"widths", stats.vector_dims}};
        if (binding.recorded()) {
            vectors["model"] = binding.model;
        }
        if (!binding.mixed.empty()) {
            // Each model the vectors came from, null for an unrecorded one;
            // `model` is absent then, never one name over several spaces.
            nlohmann::json mixed = nlohmann::json::array();
            for (const std::string& model : binding.mixed) {
                mixed.push_back(model.empty() ? nlohmann::json(nullptr) : nlohmann::json(model));
            }
            vectors["mixed"] = std::move(mixed);
        }
    }
    const std::string index = index_health(store.verify_index());
    return nlohmann::json{{"collection", name},
                          {"path", path.string()},
                          {"schema", store.schema_version()},
                          {"chunks", stats.chunk_count},
                          {"vectors", std::move(vectors)},
                          {"index", index},
                          {"sources", store.sources()}};
}

std::string delete_collection(const std::string& name) {
    const std::filesystem::path path = existing_collection(name);
    std::error_code code;
    std::filesystem::remove(path, code);
    if (code) {
        throw std::runtime_error{"could not delete: " + code.message()};
    }
    // WAL and shared-memory siblings, which SQLite leaves beside the file.
    for (const char* suffix : {"-wal", "-shm"}) {
        std::filesystem::path sibling = path;
        sibling += suffix;
        std::filesystem::remove(sibling, code);
    }
    return "will delete the whole collection:\n  " + path.string() + "\n\ndeleted.\n";
}

void print_collection_query(std::ostream& out, const RootContext& context,
                            const CollectionQuery& query) {
    if (const std::string error = plain_name_error(query.collection); !error.empty()) {
        throw std::runtime_error{error};
    }
    const std::filesystem::path path = collection_path(query.collection);
    std::error_code code;
    if (!std::filesystem::exists(path, code)) {
        throw std::runtime_error{
            "no collection named '" + query.collection + "'. Create one with '" +
            harness::render(
                {.verbs = {"embed", "ingest"},
                 .parts = {harness::operand(query.collection), harness::placeholder("<path>")}}) +
            "'"};
    }

    // The same decision `complete` and `chat` make, from the same facts.
    std::optional<harness::Config> config;
    std::filesystem::path config_path;
    try {
        config_path = harness::resolve_config_path(context.config_path);
        config = harness::load_config(config_path);
    } catch (const std::exception&) {
        // No config is the lexical floor's home ground; the resolver sees
        // no embedder and no pins.
    }
    std::string pin;
    std::string rerank_pin;
    std::string collection_backend;
    if (config.has_value()) {
        if (const harness::EmbeddingConfig* entry = config->find_embedding(query.collection);
            entry != nullptr) {
            pin = entry->retriever;
            rerank_pin = entry->rerank;
            collection_backend = entry->backend;
        }
    }
    std::optional<Providers> providers;
    std::optional<agentloop::Embedder> embedder;
    std::string embedder_reason;
    if (config.has_value() && query.retriever != "lexical" && pin != "lexical") {
        providers.emplace(*config, config_path);
        embedder = agentloop::resolve_embedder(providers->harness, *config, collection_backend,
                                               embedder_reason);
    }

    {
        const embedstore::Store store{path};
        const agentloop::TurnRetrieval decision = agentloop::resolve_turn_retriever(
            query.retriever, pin, facts_for(embedder), facts_for(store));
        if (!decision.error.empty()) {
            throw std::runtime_error{decision.error};
        }
        if (decision.excluded) {
            out << decision.note << "\n";
            return;
        }
        if (!decision.note.empty()) {
            out << decision.note << "\n";
        }

        agentloop::RerankChoice judge;
        if (config.has_value()) {
            judge = agentloop::resolve_turn_rerank(query.rerank, rerank_pin, *config);
            if (!judge.note.empty()) {
                out << judge.note << "\n";
            }
            if (!judge.backend.empty() && !providers.has_value()) {
                providers.emplace(*config, config_path);
            }
        }
        const int fetch = agentloop::rerank_fetch_limit(query.limit, !judge.backend.empty());

        std::vector<embedstore::SearchHit> hits;
        if (decision.retriever == agentloop::Retriever::Lexical) {
            hits = store.search(query.text, fetch);
        } else {
            const std::vector<std::vector<float>> vectors = embedder->embed({query.text}, {});
            hits = decision.retriever == agentloop::Retriever::Vector
                       ? store.search_vector(vectors.front(), fetch)
                       : store.search_hybrid(vectors.front(), query.text, fetch);
        }
        bool reranked = false;
        if (!judge.backend.empty()) {
            const agentloop::RerankOutcome judged = agentloop::rerank(
                providers->harness, judge.backend, query.text, hits, query.limit, {});
            hits = judged.hits;
            reranked = judged.applied;
            if (!judged.note.empty()) {
                out << judged.note << "\n";
            }
        } else if (query.limit > 0 && static_cast<std::size_t>(query.limit) < hits.size()) {
            hits.resize(static_cast<std::size_t>(query.limit));
        }

        if (hits.empty()) {
            out << "no matches [" << agentloop::to_string(decision.retriever) << "]\n";
            return;
        }
        for (const embedstore::SearchHit& hit : hits) {
            // The retriever is printed with every score. Lexical, vector
            // and RRF scales are incomparable, and a bare number invites
            // exactly the comparison that cannot be made.
            out << two_places(hit.score) << "  [" << hit.retriever << (reranked ? ", reranked" : "")
                << "]  " << hit.chunk.source << "#" << hit.chunk.ordinal << "\n";
            out << "    " << preview(hit.chunk.text, 100) << "\n";
        }
    }
}

std::string collection_query_text(const RootContext& context, const CollectionQuery& query) {
    std::ostringstream out;
    print_collection_query(out, context, query);
    return out.str();
}

}  // namespace apogee::commands
