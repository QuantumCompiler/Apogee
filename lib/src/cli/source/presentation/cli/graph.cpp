#include "cli/graph.h"

#include <CLI/CLI.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "agentloop/graph_context.h"
#include "backends/factory.h"
#include "cli/embed.h"
#include "cli/graph_artifacts.h"
#include "cli/graph_navigate.h"
#include "cli/helpers.h"
#include "cli/notes.h"
#include "contracts/collection_name.h"
#include "contracts/config.h"
#include "contracts/config_edit.h"
#include "contracts/errors.h"
#include "contracts/mcp_serve.h"
#include "contracts/paths.h"
#include "contracts/suggested_command.h"
#include "embedstore/store.h"
#include "graph/build.h"
#include "graph/code_build.h"
#include "graph/code_languages.h"
#include "graph/communities.h"
#include "graph/extract.h"
#include "harness/harness.h"
#include "harness/roles.h"
#include "machine/json_reporter.h"
#include "operations/collections.h"
#include "operations/graph_dedupe_pass.h"
#include "operations/graph_notes.h"
#include "operations/graph_sources.h"
#include "operations/knowledge_core.h"
#include "platform/file_lock.h"
#include "views/status_line.h"

namespace apogee::commands {
namespace {

[[noreturn]] void fail_user(const std::string& message) {
    std::cerr << "apogee graph: " << message << "\n";
    throw CLI::RuntimeError(kUserError);
}

[[noreturn]] void fail_backend(const std::string& message) {
    std::cerr << "apogee graph: " << message << "\n";
    throw CLI::RuntimeError(kBackendError);
}

/// `--mcp-serve`'s value (58d) as the names it lists: comma-separated, each
/// trimmed, `""` none -- the table's question is asked of them after.
[[nodiscard]] std::vector<std::string> served_call_list(std::string_view value) {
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

/// The names, as `--mcp-serve` takes them back.
[[nodiscard]] std::string joined_calls(const std::vector<std::string>& names) {
    std::string out;
    for (const std::string& name : names) {
        out += (out.empty() ? "" : ",") + name;
    }
    return out;
}

/// Why `name` cannot name a graph or collection, in the command's words;
/// empty when it can. The rule is the collections' read rule
/// (`contracts/collection_name.h`, CLI-M45).
[[nodiscard]] std::string name_problem(std::string_view name) {
    if (harness::name_leaves_folder(name)) {
        return "'" + std::string{name} + "' is not a plain graph or collection name";
    }
    return {};
}

void require_plain_name(std::string_view name) {
    if (const std::string problem = name_problem(name); !problem.empty()) {
        fail_user(problem);
    }
}

[[nodiscard]] harness::Config load_config_strict(const RootContext& context,
                                                 std::filesystem::path& config_path) {
    try {
        config_path = harness::resolve_config_path(context.config_path);
        return harness::load_config(config_path);
    } catch (const harness::ConfigError& e) {
        fail_user(e.what());
    }
}

[[nodiscard]] bool file_exists(const std::filesystem::path& path) {
    std::error_code code;
    return std::filesystem::exists(path, code);
}

/// `apogee graph <verb> <name>`, then `options`, by the one renderer
/// (CLI-M48): a collection the CLI made -- `-x`, `a;b`, `my notes` --
/// reaches the verb as printed.
[[nodiscard]] std::string graph_command(std::string_view verb, const std::string& name,
                                        const std::vector<harness::CommandPart>& options = {}) {
    harness::SuggestedCommand command{.verbs = {"graph", std::string{verb}},
                                      .parts = {harness::operand(name)}};
    command.parts.insert(command.parts.end(), options.begin(), options.end());
    return harness::render(command);
}

/// `apogee graph build --source <dir> --graph <name>`: the source tree a
/// named graph is given, `--source` taking every word after it.
[[nodiscard]] std::string source_build_command(const std::string& name) {
    return harness::render({.verbs = {"graph", "build"},
                            .parts = {harness::option_placeholder("--source", "<dir>", true),
                                      harness::option("--graph", name)}});
}

[[nodiscard]] std::string missing_problem(const std::string& name) {
    return "no graph or collection named '" + name + "' -- ingest documents first with '" +
           harness::printed_program() + " embed ingest', or add a graph with '" +
           harness::printed_program() + " config add-graph'";
}

/// A collection that must already exist: a read never creates an empty
/// database out of a typo.
[[nodiscard]] embedstore::Store open_existing(const std::string& name) {
    require_plain_name(name);
    const std::filesystem::path path = collection_path(name);
    if (!file_exists(path)) {
        fail_user(missing_problem(name));
    }
    return embedstore::Store{path};
}

/// Every configured provider, built so metered-ness and the embedder can be
/// asked of the real objects.
struct Providers {
    harness::Harness harness;

    Providers(const harness::Config& config, const std::filesystem::path& config_path)
        : harness{config} {
        backends::BuildOptions options;
        options.config_path = config_path;
        (void)backends::build_providers(harness, options);
    }
};

/// What a `graph` subcommand's `<name>` resolved to, graphs-first: a
/// `graphs:` entry (its own database under `graphs/`, which the first build
/// creates) or a collection (the graph inside its database).
struct Target {
    std::string name;
    /// Set exactly when the name resolved to a named graph.
    const harness::NamedGraphConfig* named = nullptr;
    /// The collection's entry, for a collection target; may be null.
    const harness::EmbeddingConfig* entry = nullptr;
    std::filesystem::path db_path;

    [[nodiscard]] std::string entry_backend() const {
        if (named != nullptr) {
            return named->extract_backend;
        }
        return entry != nullptr ? entry->graph.extract_backend : std::string{};
    }

    /// Where the user sets a standing extractor for this target.
    [[nodiscard]] std::string extractor_hint() const {
        return named != nullptr ? "set extract_backend on graph '" + name + "'"
                                : "set graph.extract_backend on '" + name + "'";
    }
};

[[nodiscard]] Target resolve_target(const harness::Config& config, const std::string& name) {
    require_plain_name(name);
    Target target;
    target.name = name;
    if (const harness::NamedGraphConfig* named = config.find_graph(name); named != nullptr) {
        target.named = named;
        target.db_path = agentloop::graph_db_path(name);
        return target;
    }
    target.entry = config.find_embedding(name);
    target.db_path = collection_path(name);
    return target;
}

/// Opens the graph store for a read-side command: a named graph must have
/// been built, a collection must exist.
[[nodiscard]] embedstore::Store open_target(const Target& target) {
    if (target.named != nullptr) {
        if (!file_exists(target.db_path)) {
            fail_user("graph '" + target.name +
                      "' has not been built yet -- run: " + graph_command("build", target.name));
        }
        return embedstore::Store{target.db_path};
    }
    return open_existing(target.name);
}

/// The generation backend a build or a communities run uses: `-m` > the
/// entry's `extract_backend` > the extraction role > the default, through
/// the ONE role resolver -- a vendor CLI refused by type, and a metered
/// default refused naming the three ways to say so. `what` names the run in
/// the refusal ("graph build", "community summaries").
struct Generation {
    std::string key;
    /// The model name recorded as the staleness key: the entry's model when
    /// it names one, else the key.
    std::string kg_model;
};

[[nodiscard]] Generation resolve_generation(const harness::Config& config,
                                            const harness::Harness& harness,
                                            std::string_view override, const Target& target,
                                            const std::string& what,
                                            std::string_view alternative = {}) {
    const harness::Resolution resolved = harness::resolve_backend(
        config, harness::RoleRequest{.role = harness::ModelRole::Extraction,
                                     .override = override,
                                     .entry_backend = target.entry_backend()});
    if (resolved.key.empty()) {
        fail_user("no extraction backend: pass -m <backend>, " + target.extractor_hint() +
                  ", or set the extraction role");
    }
    const harness::BackendConfig* backend = config.find_backend(resolved.key);
    if (backend == nullptr) {
        fail_user("backend '" + resolved.key + "' is not configured");
    }
    if (harness::is_vendor_cli(backend->type)) {
        fail_user("'" + resolved.key +
                  "' is a vendor-CLI backend -- the clerk runs inside Apogee's own loop; pick an "
                  "API or local backend");
    }
    if (resolved.from == harness::ResolvedFrom::Default &&
        harness.generation_is_metered(resolved.key)) {
        fail_user("a full " + what +
                  " never runs on a metered backend on Apogee's initiative -- '" + resolved.key +
                  "' is the default backend and is billed per call. Name it explicitly with -m " +
                  resolved.key + ", " + target.extractor_hint() + ", or set the extraction role" +
                  (alternative.empty() ? std::string{} : " -- or " + std::string{alternative}));
    }
    return Generation{.key = resolved.key,
                      .kg_model = backend->model.empty() ? resolved.key : backend->model};
}

/// Entity vectors under the embedding spend rule: a collection through its
/// own chain and pin; a named graph through the default chain (it has no
/// per-collection override -- its vectors are its own).
[[nodiscard]] graph::EntityEmbedder resolve_embedder(const harness::Harness& harness,
                                                     const harness::Config& config,
                                                     const Target& target) {
    if (target.named != nullptr || target.entry == nullptr) {
        return graph::resolve_entity_embedder(harness, config, "", "");
    }
    return graph::resolve_entity_embedder(harness, config, target.entry->backend,
                                          target.entry->retriever);
}

[[nodiscard]] std::string indent_lines(const std::string& text, const std::string& prefix) {
    std::string out;
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t newline = text.find('\n', start);
        const std::string line =
            text.substr(start, newline == std::string::npos ? std::string::npos : newline - start);
        out += prefix + line;
        if (newline == std::string::npos) {
            break;
        }
        out += '\n';
        start = newline + 1;
    }
    return out;
}

/// `sentence` with its first letter capitalised: a shared note's words said
/// as a line of their own.
[[nodiscard]] std::string sentence_case(std::string sentence) {
    if (!sentence.empty() && sentence.front() >= 'a' && sentence.front() <= 'z') {
        sentence.front() = static_cast<char>(sentence.front() - 'a' + 'A');
    }
    return sentence;
}

[[nodiscard]] std::string join(const std::vector<std::string>& items) {
    std::string out;
    for (const std::string& item : items) {
        out += (out.empty() ? "" : ", ") + item;
    }
    return out;
}

void print_dry_run_extraction(const embedstore::Chunk& chunk, const graph::ExtractResult& result) {
    std::cout << "\n" << chunk.source << " [chunk " << chunk.ordinal << "]\n";
    if (result.entities.empty()) {
        std::cout << "  (no entities)\n";
        return;
    }
    for (const graph::Entity& entity : result.entities) {
        std::cout << "  " << entity.name << " (" << entity.type << ")";
        if (!entity.description.empty()) {
            std::cout << " -- " << preview_text(entity.description, 120);
        }
        std::cout << "\n";
    }
    for (const graph::Relation& relation : result.relations) {
        std::cout << "  " << relation.source << " -[" << relation.relation << "]-> "
                  << relation.target << "\n";
    }
}

void print_record_summary(const graph::BuildResult& result) {
    if (result.record_nodes == 0) {
        return;
    }
    std::cout << "  Records as nodes:  " << result.record_nodes << " decision node(s)";
    if (result.supersedes_edges > 0 || result.supersedes_skipped > 0) {
        std::cout << ", " << result.supersedes_edges << " supersedes edge(s)";
        if (result.supersedes_skipped > 0) {
            std::cout << " (" << result.supersedes_skipped
                      << " skipped -- target record not in the graph)";
        }
    }
    std::cout << "\n";
}

void print_reconcile(const embedstore::ReconcileResult& reconcile) {
    if (reconcile.total() == 0) {
        return;
    }
    std::cout << "Reconciled stale rows: " << reconcile.mentions_pruned << " mention(s), "
              << reconcile.nodes_pruned << " node(s), " << reconcile.edges_pruned << " edge(s), "
              << reconcile.states_pruned << " source state(s).\n";
}

/// The embed phase's line, and its warning said as a note (CLI-M58). True
/// since 57t: the next build with an embedder embeds every entity still
/// without a vector, whatever left it so.
void print_embed_summary(const graph::BuildResult& result) {
    if (result.nodes_embedded > 0) {
        std::cout << "  Entities embedded: " << result.nodes_embedded << "\n";
    }
    if (!result.embed_error.empty()) {
        say_note("graph", "warning: entity embedding stopped early (" + result.embed_error +
                              ") -- affected entities stay full-text searchable; re-run to "
                              "embed them.");
    }
}

void print_build_summary(const std::string& name, const graph::BuildResult& result) {
    if (result.dry_run) {
        std::cout << "\nDry run over \"" << name << "\": " << result.chunks_done
                  << " chunk(s) extracted across " << result.files_planned << " file(s), "
                  << result.chunks_failed << " failed -- nothing was stored.\n";
        if (result.record_nodes > 0) {
            std::cout << result.record_nodes
                      << " knowledge record(s) would be materialised as decision nodes.\n";
        }
        return;
    }
    if (result.cancelled) {
        std::cout << "Graph build for \"" << name << "\" interrupted after " << result.chunks_done
                  << " chunk(s); what finished is stored and the next build resumes.\n";
        return;
    }
    if (result.files_planned == 0) {
        std::cout << "Nothing to extract -- every source in \"" << name
                  << "\" is up to date. (--force re-extracts everything.)\n";
        // The record pass still ran, a reconcile can still have done real
        // work with nothing planned, and the embed phase still heals every
        // entity an earlier build left without a vector (57t).
        print_record_summary(result);
        print_embed_summary(result);
        print_reconcile(result.reconcile);
        return;
    }
    std::cout << "Graph build complete for \"" << name << "\":\n";
    std::cout << "  Files extracted:   " << result.files_extracted << " of " << result.files_planned
              << " planned\n";
    std::cout << "  Chunks extracted:  " << (result.chunks_done - result.chunks_failed);
    if (result.chunks_failed > 0) {
        std::cout << " (" << result.chunks_failed << " failed after retry -- re-run to retry them)";
    }
    std::cout << "\n";
    std::cout << "  Nodes upserted:    " << result.nodes_upserted << "\n";
    std::cout << "  Edges upserted:    " << result.edges_upserted << "\n";
    std::cout << "  Mentions linked:   " << result.mentions_added << "\n";
    print_record_summary(result);
    print_embed_summary(result);
    print_reconcile(result.reconcile);
    if (result.limit_hit) {
        std::cout << "Chunk limit reached -- the interrupted file will re-extract on the next "
                     "build.\n";
    }
    std::cout << "Run `" << graph_command("stats", name) << "` for the graph's shape.\n";
}

[[nodiscard]] std::string type_summary(const embedstore::GraphStats& stats) {
    std::vector<std::pair<std::string, std::int64_t>> types(stats.nodes_by_type.begin(),
                                                            stats.nodes_by_type.end());
    std::ranges::sort(types, [](const auto& a, const auto& b) {
        return a.second != b.second ? a.second > b.second : a.first < b.first;
    });
    std::string out;
    for (const auto& [type, count] : types) {
        out += (out.empty() ? "" : ", ") + type + " " + std::to_string(count);
    }
    return out;
}

/// How many of a graph's nodes are the code layer's (27k).
[[nodiscard]] std::int64_t code_node_count(const embedstore::GraphStats& st) {
    std::int64_t out = 0;
    for (const auto& [type, count] : st.nodes_by_type) {
        if (embedstore::is_code_node_type(type)) {
            out += count;
        }
    }
    return out;
}

/// The counts every graph form shares.
void print_stats_body(std::ostream& out, const std::string& name,
                      const embedstore::GraphStats& st) {
    const std::int64_t code_nodes = code_node_count(st);
    const bool code_only = code_nodes == st.nodes && st.total_chunks == 0;
    out << "  Nodes:     " << st.nodes << " (" << type_summary(st) << ")\n";
    out << "  Edges:     " << st.edges << "\n";
    // Origin is schema (27k): what a parse stated, and what a model asserted.
    out << "  Origin:    " << st.edges_extracted << " extracted (parsed from source), "
        << st.edges_inferred << " inferred (asserted by a model)\n";
    out << "  Mentions:  " << st.mentions;
    if (st.code_mentions > 0) {
        out << " in chunks, " << st.code_mentions << " at a file:line";
    }
    out << "\n";
    if (!code_only) {
        const std::int64_t coverage =
            st.total_chunks > 0 ? 100 * st.chunks_with_mentions / st.total_chunks : 0;
        out << "  Coverage:  " << coverage << "% of " << st.total_chunks
            << " chunks carry at least one entity\n";
    }
    if (code_nodes > 0) {
        out << "  Vectors:   " << st.nodes_with_vectors << "/" << st.nodes - code_nodes
            << " prose entities embedded (code entities never are)\n";
    } else {
        out << "  Vectors:   " << st.nodes_with_vectors << "/" << st.nodes
            << " entities embedded\n";
    }
    if (st.code_files > 0) {
        std::string languages;
        for (const auto& [language, count] : st.code_files_by_language) {
            languages += (languages.empty() ? "" : ", ") + language + " " + std::to_string(count);
        }
        out << "  Code:      " << st.code_files << " file(s) parsed (" << languages << "), "
            << st.unresolved_names << " unresolved name(s) -- `" << graph_command("update", name)
            << "` re-parses what changed\n";
    }
    if (!code_only || !st.extract_model.empty()) {
        out << "  Extractor: " << (st.extract_model.empty() ? "(unrecorded)" : st.extract_model)
            << "\n";
    }
    if (st.stale_files > 0) {
        out << "  Stale:     " << st.stale_files << " source file(s) need re-extraction -- run `"
            << graph_command("build", name) << "`\n";
    }
    if (st.failed_chunks > 0) {
        out << "  Failed:    " << st.failed_chunks
            << " chunk(s) failed extraction in the last build\n";
    }
    if (st.communities > 0) {
        out << "  Communities: " << st.communities - st.communities_unsummarised << " summarised";
        if (st.communities_unsummarised > 0) {
            out << ", " << st.communities_unsummarised << " clustered without a summary";
        }
        out << " (`" << graph_command("communities", name, {harness::option("--list")}) << "`)\n";
    }
}

/// The lines every `show` form shares: the node, its markers, its relations.
void print_node_core(const embedstore::Store& store, const embedstore::GraphNode& node) {
    std::string label = node.type;
    if (node.type == embedstore::kNodeTypeDecision) {
        const embedstore::DecisionNodeMetadata meta =
            embedstore::parse_decision_node_metadata(node.metadata);
        if (!meta.status.empty()) {
            label += ", " + meta.status;
            if (!meta.discipline.empty()) {
                label += ", " + meta.discipline;
            }
        }
    }
    std::cout << "\n"
              << node.name << " (" << label << ") -- " << node.mention_count << " mention(s), "
              << (node.dim > 0 ? std::to_string(node.dim) + "d vector" : std::string{"no vector"})
              << "\n";
    if (!node.description.empty()) {
        std::cout << indent_lines(preview_text(node.description, 300), "  ") << "\n";
    }
    if (node.type == embedstore::kNodeTypeDecision) {
        std::cout << "  (knowledge record -- `"
                  << harness::render(
                         {.verbs = {"knowledge", "info"}, .parts = {harness::operand(node.name)}})
                  << "` for the full record)\n";
    }
    // A code node's provenance (27k): where it is defined and declared --
    // or, for an unresolved name, referenced -- each a file:line.
    if (embedstore::is_code_node_type(node.type)) {
        const std::vector<embedstore::CodeMention> mentions = store.node_code_mentions(node.id, 0);
        if (!mentions.empty()) {
            std::cout << "\n"
                      << (node.type == embedstore::kCodeKindName ? "Referenced at:" : "Stated at:")
                      << "\n";
            constexpr std::size_t kShown = 12;
            for (std::size_t i = 0; i < mentions.size() && i < kShown; ++i) {
                const embedstore::CodeMention& at = mentions[i];
                std::cout << "  " << at.role << "  " << at.collection << ": " << at.file << ":"
                          << at.line;
                if (at.end_line > at.line) {
                    std::cout << "-" << at.end_line;
                }
                std::cout << "\n";
            }
            if (mentions.size() > kShown) {
                std::cout << "  ... and " << mentions.size() - kShown << " more\n";
            }
        }
    }
    const std::vector<embedstore::Neighbor> neighbors = store.node_neighbors(node.id);
    if (!neighbors.empty()) {
        std::cout << "\nRelations:\n";
        std::string last;
        for (const embedstore::Neighbor& neighbor : neighbors) {
            if (neighbor.relation != last) {
                std::cout << "  [" << neighbor.relation << "]\n";
                last = neighbor.relation;
            }
            std::cout << "    " << (neighbor.outgoing ? "->" : "<-") << " " << neighbor.peer_name
                      << " (" << neighbor.peer_type << ")";
            if (neighbor.weight > 1) {
                std::cout << " x" << neighbor.weight;
            }
            if (neighbor.origin == embedstore::kOriginExtracted) {
                std::cout << " -- extracted";
            }
            if (!neighbor.description.empty()) {
                std::cout << " -- " << preview_text(neighbor.description, 100);
            }
            std::cout << "\n";
            // Where a parsed edge is stated: the call site, the import, the
            // declaration -- a few, then a count.
            if (neighbor.origin == embedstore::kOriginExtracted) {
                constexpr int kSites = 3;
                const std::vector<embedstore::EdgeSite> sites =
                    store.edge_sites(neighbor.edge_id, kSites + 1);
                for (std::size_t i = 0; i < sites.size() && i < static_cast<std::size_t>(kSites);
                     ++i) {
                    std::cout << "         at " << sites[i].file << ":" << sites[i].line << "\n";
                }
                if (neighbor.weight > kSites) {
                    std::cout << "         (+" << neighbor.weight - kSites << " more)\n";
                }
            }
        }
    }
}

void print_node(const embedstore::Store& store, const embedstore::GraphNode& node, int chunks) {
    print_node_core(store, node);
    const std::vector<embedstore::Chunk> supporting = store.node_chunks(node.id, chunks);
    if (!supporting.empty()) {
        std::cout << "\nSupporting chunks:\n";
        for (const embedstore::Chunk& chunk : supporting) {
            std::cout << "  " << chunk.source << " [chunk " << chunk.ordinal << "]\n";
            std::cout << indent_lines(preview_text(chunk.text, 240), "    ") << "\n";
        }
    }
}

/// A named graph's supporting chunks are (collection, chunk) refs resolved
/// through the member stores, each line naming the member the evidence
/// lives in -- the cross-collection identity made visible.
void print_named_node(const embedstore::Store& store, const embedstore::GraphNode& node,
                      const GraphMembers& members, int chunks) {
    print_node_core(store, node);
    const std::vector<embedstore::ChunkRef> refs = store.node_mention_refs(node.id, chunks);
    if (refs.empty()) {
        return;
    }
    std::cout << "\nSupporting chunks:\n";
    for (const embedstore::ChunkRef& ref : refs) {
        const auto it = members.stores.find(ref.collection);
        if (it == members.stores.end() || it->second == nullptr) {
            std::cout << "  " << ref.collection << ": chunk id " << ref.chunk_id
                      << " (collection database missing)\n";
            continue;
        }
        const std::optional<embedstore::Chunk> chunk = it->second->chunk_by_id(ref.chunk_id);
        if (!chunk.has_value()) {
            std::cout << "  " << ref.collection << ": chunk id " << ref.chunk_id
                      << " (no longer present -- run `" + harness::printed_program() +
                             " graph build` to reconcile)\n";
            continue;
        }
        std::cout << "  " << ref.collection << ": " << chunk->source << " [chunk " << chunk->ordinal
                  << "]\n";
        std::cout << indent_lines(preview_text(chunk->text, 240), "    ") << "\n";
    }
}

/// How many communities a run lists after it; `--list` shows every one.
constexpr std::size_t kCommunitiesAfterRun = 20;

/// The stored communities, largest first; `limit` 0 shows every one. One
/// clustered with no model reads `(no summary)`, the way to write them said
/// once at the end -- a code graph clusters into hundreds.
void print_communities(const embedstore::Store& store, const std::string& name,
                       std::size_t limit = 0) {
    const std::vector<embedstore::GraphCommunity> communities = store.graph_communities();
    if (communities.empty()) {
        std::cout << "No communities stored for \"" << name
                  << "\". Run: " << graph_command("communities", name) << "\n";
        return;
    }
    std::size_t shown = 0;
    std::size_t unsummarised = 0;
    for (const embedstore::GraphCommunity& community : communities) {
        if (community.summary.empty()) {
            ++unsummarised;
        }
        if (limit > 0 && shown == limit) {
            continue;
        }
        ++shown;
        std::vector<std::string> top;
        for (const embedstore::GraphNode& member : store.community_members(community.id)) {
            if (top.size() == 3) {
                break;
            }
            top.push_back(member.name);
        }
        std::cout << "Community #" << community.id << " -- " << community.size
                  << " entities (top: " << join(top) << ")\n";
        if (!community.summary.empty()) {
            std::cout << indent_lines(preview_text(community.summary, 400), "  ") << "\n";
        } else {
            std::cout << "  (no summary)\n";
        }
        std::cout << "\n";
    }
    if (shown < communities.size()) {
        std::cout << "... and " << communities.size() - shown << " more -- `"
                  << graph_command("communities", name, {harness::option("--list")})
                  << "` lists every one.\n";
    }
    if (unsummarised > 0) {
        std::cout << unsummarised << " communit" << (unsummarised == 1 ? "y" : "ies")
                  << " clustered with no model have no summary -- `"
                  << graph_command("communities", name,
                                   {harness::option_placeholder("-m", "<backend>")})
                  << "` writes them.\n";
    }
}

struct BuildFlags {
    std::string name;
    std::string graph;
    std::string model;
    std::vector<std::string> sources;
    std::vector<std::string> languages;
    bool dry_run = false;
    bool force = false;
    int limit = 0;
    bool quiet = false;
    bool show_skipped = false;
    std::string mcp_serve;
};

struct UpdateFlags {
    std::string name;
    bool force = false;
    bool quiet = false;
    bool show_skipped = false;
};

struct CommunitiesFlags {
    std::string name;
    std::string model;
    bool force = false;
    int min_size = 0;
    bool list = false;
    bool quiet = false;
    bool no_summaries = false;
};

struct DedupeFlags {
    std::string name;
    double threshold = embedstore::kDefaultDedupeThreshold;
    bool dry_run = false;
};

/// The build options every build form shares: the progress, the dry-run
/// printer, failures as they happen. `busy` must outlive the build.
///
/// On a terminal the progress is the busy line, one line repainted per chunk
/// (M1); on a pipe it stays a line per chunk a log can read, as before; with
/// `--quiet`, neither. What stays -- a failed chunk, a dry run's extraction --
/// is printed above the busy line, never through it.
[[nodiscard]] graph::BuildOptions build_options(const Generation& generation,
                                                const std::string& embed_model,
                                                const GraphBuildRequest& request, BusyLine& busy) {
    graph::BuildOptions options;
    options.model = generation.kg_model;
    options.embed_model = embed_model;
    options.force = request.force;
    options.limit = request.limit;
    options.dry_run = request.dry_run;
    options.on_progress = [&busy, quiet = request.quiet](const graph::Progress& progress) {
        if (progress.stage == graph::Progress::Stage::Extract) {
            const std::string failed =
                progress.failed > 0 ? ", " + std::to_string(progress.failed) + " failed" : "";
            const std::string where =
                (progress.collection.empty() ? "" : progress.collection + ": ") + progress.file;
            if (busy.active()) {
                busy.report("extracting " + where + ", file " +
                                std::to_string(progress.file_index) + " of " +
                                std::to_string(progress.file_count) + failed,
                            static_cast<std::size_t>(progress.chunks_done) + 1,
                            static_cast<std::size_t>(progress.chunks_total));
            } else if (!quiet) {
                std::cerr << "[graph] extracting " << where << " (file " << progress.file_index
                          << "/" << progress.file_count << ", chunk " << progress.chunks_done + 1
                          << "/" << progress.chunks_total << failed << ")\n";
            }
        } else if (busy.active()) {
            busy.set("embedding " + std::to_string(progress.entities) + " entities");
        } else if (!quiet) {
            std::cerr << "[graph] embedding " << progress.entities << " entities\n";
        }
    };
    if (request.dry_run) {
        options.on_extract = [&busy](const embedstore::Chunk& chunk,
                                     const graph::ExtractResult& result) {
            busy.above([&] { print_dry_run_extraction(chunk, result); });
        };
    }
    // Failed chunks are said as they happen -- a count alone cannot tell a
    // flaky backend from a model that cannot produce the JSON. A dry run
    // prints the whole error on stdout, part of its extraction preview; a
    // real build says it as a note, cut to one line (CLI-M58).
    options.on_chunk_failed = [&busy, dry_run = request.dry_run](const embedstore::Chunk& chunk,
                                                                 std::string_view error) {
        busy.above([&] {
            const std::string failed =
                chunk.source + " [chunk " + std::to_string(chunk.ordinal) + "] FAILED: ";
            if (dry_run) {
                std::cout << "\n" << failed << error << "\n";
            } else {
                say_note("graph", failed + preview_text(error, 200));
            }
        });
    };
    return options;
}

// ---- The code layer (27k) ----------------------------------------------------

/// The skipped files, grouped by why, each named -- up to ten per reason
/// unless `all`, the rest counted with the flag that names them.
void print_skipped(std::ostream& out, const graph::SourceBuildResult& result, bool all) {
    if (result.skipped.empty()) {
        return;
    }
    std::map<std::string, std::vector<std::string>> by_reason;
    for (const graph::SkippedFile& file : result.skipped) {
        by_reason[file.reason].push_back(file.member + "/" + file.file);
    }
    out << "  Skipped:          " << result.skipped.size() << " file(s) -- named, never parsed:\n";
    constexpr std::size_t kNamed = 10;
    for (const auto& [reason, files] : by_reason) {
        out << "    " << reason << ": " << files.size() << "\n";
        for (std::size_t i = 0; i < files.size(); ++i) {
            if (!all && i == kNamed) {
                out << "      ... and " << files.size() - kNamed
                    << " more (--show-skipped names every one)\n";
                break;
            }
            out << "      " << files[i] << "\n";
        }
    }
}

void print_code_summary(std::ostream& out, const std::string& name, const GraphSourceBuild& build,
                        bool show_skipped) {
    const graph::SourceBuildResult& result = build.result;
    // Notes, not the summary (CLI-M58): one stderr line each.
    for (const std::string& missing : build.missing) {
        say_note("graph", "source tree " + missing +
                              " is not a directory -- it contributes nothing, and what it "
                              "contributed is forgotten.");
    }
    for (const std::string& empty : build.empty) {
        say_note("graph", "source tree " + empty +
                              " offers no file to read -- inside a git repository, only what git "
                              "tracks or does not ignore is read.");
    }
    if (result.cancelled) {
        out << "Code graph for \"" << name << "\" interrupted after " << result.files_parsed
            << " parsed file(s); they are cached, and the next build or update links "
               "them.\n";
        return;
    }
    std::string languages;
    for (const auto& [language, count] : result.files_by_language) {
        languages += (languages.empty() ? "" : ", ") + language + " " + std::to_string(count);
    }
    out << (result.dry_run ? "Dry run -- code graph for \"" : "Code graph for \"") << name
        << "\" (no model):\n";
    out << "  Files used:       " << result.files_used;
    if (!languages.empty()) {
        out << " (" << languages << ")";
    }
    out << " -- " << result.files_parsed << " parsed, " << result.files_unchanged
        << " unchanged since the last build\n";
    if (result.files_removed > 0) {
        out << "  Files forgotten:  " << result.files_removed << "\n";
    }
    for (const auto& [directory, count] : result.excluded) {
        out << "  Excluded:         " << directory << " (" << count
            << " file(s); vendored or build output)\n";
    }
    if (!result.partial.empty()) {
        out << "  Partial:          " << result.partial.size()
            << " file(s) parsed around a syntax error -- what parsed is kept:\n";
        for (const std::string& file : result.partial) {
            out << "      " << file << "\n";
        }
    }
    if (!result.mended.empty()) {
        out << "  Mended:           " << result.mended.size()
            << " file(s) used with bytes that are not UTF-8:\n";
        for (const graph::MendedFile& file : result.mended) {
            out << "      " << file.member << "/" << file.file << ": " << graph::mended_reason(file)
                << "\n";
        }
    }
    const graph::ResolveCounts& counts = result.counts;
    out << "  References:       " << counts.resolved() << " resolved, " << counts.unresolved()
        << " unresolved (calls " << counts.calls_resolved << "/" << counts.calls << ", types "
        << counts.types_resolved << "/" << counts.types << ", imports " << counts.imports_resolved
        << "/" << counts.imports << ", bases " << counts.inherits_resolved << "/" << counts.inherits
        << ") -- an unresolved one is a name node, never a guess\n";
    if (result.dry_run) {
        out << "  Would store:      " << result.nodes << " code node(s), " << result.edges
            << " edge(s) -- nothing was stored.\n";
    } else {
        out << "  Code graph:       " << result.nodes << " node(s), " << result.edges
            << " edge(s) (nodes +" << result.sync.nodes_added << " ~" << result.sync.nodes_changed
            << " -" << result.sync.nodes_removed << "; edges +" << result.sync.edges_added << " -"
            << result.sync.edges_removed << ")\n";
    }
    print_skipped(out, result, show_skipped);
}

/// Parses a named graph's source trees into `store` -- the model-free half
/// of a build, and all of an update -- its summary on `out`. Nothing here
/// builds a provider. A build that fails throws `GraphFailure`.
graph::SourceBuildResult build_code(std::ostream& out, embedstore::Store& store,
                                    const Target& target, const harness::NamedGraphConfig& named,
                                    bool force, bool dry_run, bool quiet, bool show_skipped,
                                    bool update) {
    std::string labels;
    for (const std::string& source : named.sources) {
        labels += (labels.empty() ? "" : ", ") + source_member_label(source);
    }
    out << (update ? "Updating" : "Parsing") << " the code of \"" << target.name << "\" from ["
        << labels << "] -- tree-sitter, no model...\n";
    GraphSourceBuild build;
    {
        BusyLine busy{std::cerr, "parsing", busy_options(quiet)};
        graph::SourceBuildOptions options;
        options.force = force;
        options.dry_run = dry_run;
        options.on_progress = [&busy, quiet](const graph::SourceProgress& progress) {
            if (!progress.parsing) {
                return;  // a file read from the cache is not news
            }
            if (busy.active()) {
                busy.report("parsing " + progress.member + "/" + progress.file,
                            static_cast<std::size_t>(progress.index),
                            static_cast<std::size_t>(progress.count));
            } else if (!quiet) {
                std::cerr << "[graph] parsing " << progress.member << "/" << progress.file << " ("
                          << progress.index << "/" << progress.count << ")\n";
            }
        };
        try {
            build = build_graph_sources(store, named, options);
        } catch (const std::exception& e) {
            busy.finish();
            throw GraphFailure(std::string{"code graph build failed: "} + e.what());
        }
    }
    if (!dry_run && !build.result.cancelled) {
        store.set_graph_meta(embedstore::kGraphMetaGraphName, target.name);
    }
    print_code_summary(out, target.name, build, show_skipped);
    return build.result;
}

/// `--source` / `--lang`: the named graph `request.name`, with the trees and
/// the grammars added -- made when it is new, written through the one config
/// editor (a dry run writes nothing and builds what would be written).
[[nodiscard]] harness::NamedGraphConfig register_sources(const harness::Config& config,
                                                         const std::filesystem::path& config_path,
                                                         const GraphBuildRequest& request) {
    const std::string& name = request.name;
    // `--mcp-serve` (58d): the refresh a host may run, the graph's own word.
    std::optional<std::vector<std::string>> listing;
    if (request.mcp_serve.has_value()) {
        listing = served_call_list(*request.mcp_serve);
    }
    // The name, the collection and the source-tree rules, before a byte --
    // the one function Tab's `--mcp-serve` offer asks too (CLI-M64).
    if (const std::string refusal =
            graph_build_refusal(config, name, !request.sources.empty(), listing);
        !refusal.empty()) {
        fail_user(refusal);
    }
    const harness::NamedGraphConfig* existing = config.find_graph(name);
    harness::NamedGraphConfig entry = existing != nullptr ? *existing : harness::NamedGraphConfig{};
    bool changed = existing == nullptr;
    std::vector<std::string> added;
    for (const std::string& source : request.sources) {
        std::error_code code;
        if (!std::filesystem::is_directory(source, code)) {
            fail_user("--source " + source + ": not a directory");
        }
        const std::string absolute = absolute_source_path(source);
        // Found as listed, however the config spells it (CLI-M66): nothing
        // added, and the person's spelling kept.
        if (!listed_source_tree(entry.sources, absolute).has_value()) {
            entry.sources.push_back(absolute);
            added.push_back(absolute);
            changed = true;
        }
    }
    if (!request.languages.empty()) {
        std::vector<std::string> names;
        for (const std::string& language : request.languages) {
            const graph::CodeLanguage* known = graph::code_language_by_name(language);
            if (known == nullptr) {
                fail_user("--lang " + language +
                          ": no vendored grammar -- one of: " + graph::code_language_names());
            }
            if (std::ranges::find(names, std::string{known->name}) == names.end()) {
                names.emplace_back(known->name);
            }
        }
        if (names != entry.languages) {
            entry.languages = std::move(names);
            changed = true;
        }
    }
    bool listing_changed = false;
    if (listing.has_value()) {
        listing_changed = *listing != entry.mcp_serve;
        entry.mcp_serve = *listing;
    }
    if (entry.sources.empty() && (existing == nullptr || !request.languages.empty())) {
        fail_user("graph '" + name +
                  "' has no source trees -- --lang applies to them; add one "
                  "with --source <dir>");
    }
    // The warnings are not said here (CLI-M58): the build that always follows
    // says each fact once -- a tree that is not a directory in the code
    // summary, a member with no database in the member loop.
    const NamedGraphValidation validation = validate_named_graph(config, name, entry);
    if (!validation.error.empty()) {
        fail_user(validation.error);
    }
    if ((changed || listing_changed) && !request.dry_run) {
        try {
            // A new tree or grammar writes the entry whole, carrying the
            // listing; a listing alone is its one line (58d).
            harness::edit_config_file(config_path, [&](std::string_view content) {
                return changed ? harness::append_graph(content, name, entry, existing != nullptr)
                               : harness::set_graph_mcp_serve(content, name,
                                                              joined_calls(entry.mcp_serve));
            });
        } catch (const std::exception& e) {
            fail_backend("could not record graph '" + name + "' in " + config_path.string() + ": " +
                         e.what());
        }
        if (existing == nullptr) {
            std::cout << "added graph '" << name << "' to " << config_path.string() << "\n";
        }
        for (const std::string& source : added) {
            std::cout << "graph '" << name << "' parses source tree '"
                      << source_member_label(source) << "' (" << source << ")\n";
        }
        if (listing_changed) {
            std::cout << "graph '" << name << "' "
                      << (entry.mcp_serve.empty()
                              ? "lists nothing under mcp_serve -- mcp serve offers no "
                                "graph_update on it"
                              : "lists " + joined_calls(entry.mcp_serve) +
                                    " under mcp_serve -- mcp serve offers graph_update on "
                                    "it, re-parsing these trees with no model")
                      << "\n";
        }
    }
    return entry;
}

/// A collection's own graph: extract into its database, then record that
/// the graph exists through the one config editor.
void build_collection(const harness::Config& config, const std::filesystem::path& config_path,
                      const Target& target, const GraphBuildRequest& request) {
    embedstore::Store store = open_existing(target.name);
    if (store.chunk_count() == 0) {
        fail_user("collection '" + target.name +
                  "' has no chunks to extract from -- ingest documents first with '" +
                  harness::printed_program() + " embed ingest'");
    }
    // The edits the first build makes -- the entry when there is none,
    // graph.enabled when it is not already true -- dry-run before extraction
    // (CLI-M46): one the config would refuse is said now, on stderr, and never
    // attempted after the build. The store is on disk, so the build goes on.
    CollectionWrite write;
    write.name = target.name;
    write.config = &config;
    write.config_path = config_path;
    write.enable_graph = true;
    const CollectionWritePlan plan = plan_collection_write(write);
    if (plan.refused()) {
        fail_user(plan.words);
    }
    if (!plan.words.empty() && !request.registration_said) {
        say_note("graph", plan.words);
    }
    const Providers providers{config, config_path};
    const Generation generation =
        resolve_generation(config, providers.harness, request.model, target, "graph build");
    const graph::EntityEmbedder entity_embedder =
        resolve_embedder(providers.harness, config, target);
    if (!entity_embedder.embed && !request.dry_run) {
        say_note("graph", entity_vectors_skipped(target.name, entity_embedder.note));
    }
    std::cout << "Building the knowledge graph for \"" << target.name << "\" with "
              << generation.key << "...\n";
    graph::BuildResult result;
    {
        BusyLine busy{std::cerr, "extracting", busy_options(request.quiet)};
        try {
            result = graph::build(
                store, graph::make_structured_extractor(providers.harness, generation.key),
                entity_embedder.embed,
                build_options(generation, entity_embedder.model, request, busy));
        } catch (const std::exception& e) {
            busy.finish();
            fail_backend(std::string{"graph build failed: "} + e.what());
        }
    }
    print_build_summary(target.name, result);
    if (request.dry_run || result.cancelled) {
        return;
    }
    // The first successful build records that the graph exists, through the
    // one path that writes a config file -- the same edit the admin twin
    // makes, only those the plan's dry run took. Reported and never fatal:
    // the graph is already built.
    const CollectionRegistration done = register_collection(write, plan);
    if (done.registered) {
        std::cout << "registered '" << target.name << "' in " << config_path.string() << "\n";
    }
    if (done.enabled) {
        std::cout << "graph.enabled set on '" << target.name
                  << "' -- retrieval expands through it from now on\n";
    }
    if (!done.ok()) {
        say_note("graph", done.error);
    }
}

/// A named graph: its source trees parsed (no model), then every member's
/// chunks extracted, into the graph's own database, created by this build;
/// nothing to enable -- the entry is the enablement.
void build_named(const harness::Config& config, const std::filesystem::path& config_path,
                 const Target& target, const GraphBuildRequest& request) {
    const harness::NamedGraphConfig& named = *target.named;
    if (named.collections.empty() && named.sources.empty()) {
        fail_user("graph '" + target.name +
                  "' has no member collections or source trees -- add some with '" +
                  harness::render({.verbs = {"config", "add-graph"},
                                   .parts = {harness::operand(target.name),
                                             harness::option_placeholder("--collections", "<a,b>"),
                                             harness::option("--force")}}) +
                  "', or '" + source_build_command(target.name) + "'");
    }
    // The graph database is created by the first real build. A dry run over
    // a graph that does not exist yet plans against an in-memory store, so
    // its footprint is zero -- not even the file. A real build holds the
    // graph's build lock for its whole run (57t), so a delete is refused
    // while it runs and it never builds into a file a delete removed.
    std::optional<platform::FileLock> lock;
    if (!request.dry_run) {
        std::string refusal;
        lock = lock_graph_build(target.db_path, target.name, refusal);
        if (!lock.has_value()) {
            fail_user(refusal);
        }
    }
    const bool built = file_exists(target.db_path);
    embedstore::Store store{request.dry_run && !built ? std::filesystem::path{":memory:"}
                                                      : target.db_path};

    // The code first: free, local, and the half that needs no backend.
    if (!named.sources.empty()) {
        try {
            (void)build_code(std::cout, store, target, named, request.force, request.dry_run,
                             request.quiet, request.show_skipped, false);
        } catch (const GraphFailure& e) {
            fail_backend(e.what());
        }
        if (named.collections.empty()) {
            return;
        }
        std::cout << "\n";
    }

    const GraphMembers members = open_graph_members(named);
    for (const std::string& note : members_without_database(members)) {
        say_note("graph", note);
    }
    if (!members.any_data()) {
        if (!named.sources.empty()) {
            // The outcome, so on stdout: the sentence the admin job carries,
            // its first word capitalised as a line of its own.
            std::cout << sentence_case(only_code_built(target.name)) << "\n";
            return;
        }
        fail_user("no member collection of graph '" + target.name +
                  "' has any data -- ingest documents first with '" + harness::printed_program() +
                  " embed ingest'");
    }
    const Providers providers{config, config_path};
    const Generation generation =
        resolve_generation(config, providers.harness, request.model, target, "graph build");
    const graph::EntityEmbedder entity_embedder =
        resolve_embedder(providers.harness, config, target);
    if (!entity_embedder.embed && !request.dry_run) {
        say_note("graph", entity_vectors_skipped(target.name, entity_embedder.note));
    }
    std::cout << "Building knowledge graph \"" << target.name << "\" over ["
              << join(named.collections) << "] with " << generation.key << "...\n";
    graph::BuildResult result;
    {
        BusyLine busy{std::cerr, "extracting", busy_options(request.quiet)};
        graph::BuildOptions options =
            build_options(generation, entity_embedder.model, request, busy);
        options.graph_name = target.name;
        try {
            result = graph::build_multi(
                store, members.members(named),
                graph::make_structured_extractor(providers.harness, generation.key),
                entity_embedder.embed, options);
        } catch (const std::exception& e) {
            busy.finish();
            fail_backend(std::string{"graph build failed: "} + e.what());
        }
    }
    print_build_summary(target.name, result);
}

/// `graph update`: a named graph's source trees, re-parsed where their
/// content changed and re-linked whole -- never a model call, never a
/// provider built. The command, over `update_graph`.
void run_graph_update(const RootContext& context, const UpdateFlags& flags) {
    try {
        (void)update_graph(context,
                           GraphUpdateRequest{.name = flags.name,
                                              .force = flags.force,
                                              .quiet = flags.quiet,
                                              .show_skipped = flags.show_skipped},
                           std::cout);
    } catch (const GraphFailure& e) {
        fail_backend(e.what());
    } catch (const GraphRefusal& e) {
        fail_user(e.what());
    }
}

/// What `graph stats NAME` reads (37c): its text and its document are drawn
/// from the one read.
struct StatsRead {
    std::string name;
    /// The `graphs:` entry, for a named graph.
    std::optional<harness::NamedGraphConfig> named;
    bool built = false;
    embedstore::GraphStats totals;
    std::vector<embedstore::MemberStats> members;
    std::string embed_model;
    /// The membership the last build recorded, when the entry's has moved.
    std::vector<std::string> as_built;
    /// When a build last extracted or parsed a source (58b's `graph list`);
    /// empty when none recorded one.
    std::string last_build;
};

/// The config every graph read loads, a refusal in its own words.
[[nodiscard]] harness::Config config_for_read(const RootContext& context) {
    try {
        return harness::load_config(harness::resolve_config_path(context.config_path));
    } catch (const harness::ConfigError& e) {
        throw GraphRefusal{e.what()};
    }
}

/// The read over `config`, graphs-first; a refusal throws `GraphRefusal` in
/// the command's words.
[[nodiscard]] StatsRead read_stats_in(const harness::Config& config, const std::string& name) {
    if (const std::string problem = name_problem(name); !problem.empty()) {
        throw GraphRefusal{problem};
    }
    StatsRead read;
    read.name = name;
    if (const harness::NamedGraphConfig* named = config.find_graph(name); named != nullptr) {
        read.named = *named;
        const std::filesystem::path db = agentloop::graph_db_path(name);
        if (!file_exists(db)) {
            return read;
        }
        const embedstore::Store store{db};
        const GraphMembers members = open_graph_members(*named);
        embedstore::GraphStatsMulti stats = store.graph_stats_multi(members.views());
        if (!stats.totals.built()) {
            return read;
        }
        read.built = true;
        read.totals = std::move(stats.totals);
        read.members = std::move(stats.members);
        read.embed_model = store.graph_meta(embedstore::kGraphMetaEmbedModel);
        read.last_build = store.last_extracted_at();
        std::vector<std::string> current = named->collections;
        std::ranges::sort(current);
        if (std::vector<std::string> as_built = store.graph_members();
            !as_built.empty() && !current.empty() && as_built != current) {
            read.as_built = std::move(as_built);
        }
        return read;
    }
    const std::filesystem::path path = collection_path(name);
    if (!file_exists(path)) {
        throw GraphRefusal{missing_problem(name)};
    }
    const embedstore::Store store{path};
    read.totals = store.graph_stats();
    read.built = read.totals.built();
    if (read.built) {
        read.last_build = store.last_extracted_at();
    }
    return read;
}

/// The read, its config loaded as the command loads it.
[[nodiscard]] StatsRead read_stats(const RootContext& context, const std::string& name) {
    return read_stats_in(config_for_read(context), name);
}

void print_stats(std::ostream& out, const StatsRead& read) {
    if (!read.built) {
        out << "No graph built for \"" << read.name
            << "\". Run: " << graph_command("build", read.name) << "\n";
        return;
    }
    if (!read.named.has_value()) {
        out << "Knowledge graph for \"" << read.name << "\":\n";
        print_stats_body(out, read.name, read.totals);
        return;
    }
    const harness::NamedGraphConfig& named = *read.named;
    out << "Knowledge graph \"" << read.name << "\"";
    if (!named.collections.empty()) {
        out << " over [" << join(named.collections) << "]";
    }
    if (!named.sources.empty()) {
        std::vector<std::string> labels;
        for (const std::string& source : named.sources) {
            labels.push_back(source_member_label(source));
        }
        out << (named.collections.empty() ? " from" : " and") << " source tree(s) [" << join(labels)
            << "]";
    }
    out << ":\n";
    print_stats_body(out, read.name, read.totals);
    if (!read.embed_model.empty()) {
        out << "  Embedder:  " << read.embed_model << " (the graph's own entity-vector model)\n";
    }
    if (!read.members.empty()) {
        out << "  Members:\n";
    }
    for (const embedstore::MemberStats& member : read.members) {
        out << "    " << member.collection << ": " << member.mentions << " mention(s), "
            << member.chunks_with_mentions << "/" << member.total_chunks << " chunk(s) covered";
        if (member.stale_files > 0) {
            out << ", " << member.stale_files << " stale file(s)";
        }
        if (member.missing) {
            out << " -- database missing";
        }
        out << "\n";
    }
    if (!read.as_built.empty()) {
        out << "  Note: membership changed since the last build (was [" << join(read.as_built)
            << "]) -- run `" << graph_command("build", read.name) << "` to converge.\n";
    }
}

/// `graph stats --output-format json`: the counts the text prints, whole.
[[nodiscard]] nlohmann::json stats_document(const StatsRead& read) {
    nlohmann::json out{{"object", "graph.stats"},
                       {"graph", read.name},
                       {"kind", read.named.has_value() ? "named" : "collection"},
                       {"built", read.built}};
    if (read.named.has_value()) {
        out["collections"] = read.named->collections;
        out["sources"] = read.named->sources;
    }
    if (!read.built) {
        return out;
    }
    const embedstore::GraphStats& st = read.totals;
    out["nodes"] = st.nodes;
    out["nodes_by_type"] = st.nodes_by_type;
    out["edges"] = st.edges;
    out["edges_extracted"] = st.edges_extracted;
    out["edges_inferred"] = st.edges_inferred;
    out["mentions"] = st.mentions;
    out["code_mentions"] = st.code_mentions;
    out["total_chunks"] = st.total_chunks;
    out["chunks_with_mentions"] = st.chunks_with_mentions;
    out["nodes_with_vectors"] = st.nodes_with_vectors;
    out["code_files"] = st.code_files;
    out["code_files_by_language"] = st.code_files_by_language;
    out["unresolved_names"] = st.unresolved_names;
    out["extract_model"] = st.extract_model;
    out["stale_files"] = st.stale_files;
    out["failed_chunks"] = st.failed_chunks;
    out["communities"] = st.communities;
    out["communities_unsummarised"] = st.communities_unsummarised;
    if (read.named.has_value()) {
        out["embed_model"] = read.embed_model;
        nlohmann::json members = nlohmann::json::array();
        for (const embedstore::MemberStats& member : read.members) {
            members.push_back({{"collection", member.collection},
                               {"mentions", member.mentions},
                               {"total_chunks", member.total_chunks},
                               {"chunks_with_mentions", member.chunks_with_mentions},
                               {"stale_files", member.stale_files},
                               {"missing", member.missing}});
        }
        out["members"] = std::move(members);
        out["membership_changed_from"] = read.as_built;
    }
    return out;
}

/// One `graph list` row (58b): the graph's name and kind, a named graph's
/// entry, and what its stats read -- built, the counts, the last build -- or
/// why its store could not be read.
[[nodiscard]] nlohmann::json list_row(const harness::Config& config, const std::string& name,
                                      const harness::NamedGraphConfig* named) {
    nlohmann::json row{{"name", name}, {"kind", named != nullptr ? "named" : "collection"}};
    if (named != nullptr) {
        row["collections"] = named->collections;
        row["sources"] = named->sources;
    }
    row["built"] = false;
    row["nodes"] = 0;
    row["edges"] = 0;
    row["last_build"] = nullptr;
    try {
        const StatsRead read = read_stats_in(config, name);
        row["built"] = read.built;
        if (read.built) {
            row["nodes"] = read.totals.nodes;
            row["edges"] = read.totals.edges;
            if (!read.last_build.empty()) {
                row["last_build"] = read.last_build;
            }
        }
    } catch (const std::exception& e) {
        row["error"] = e.what();
    }
    return row;
}

/// What a named graph's row says it is over: `over [a, b]`, its source
/// trees by their member labels, both joined.
[[nodiscard]] std::string over_text(const nlohmann::json& row) {
    std::vector<std::string> parts;
    if (const auto collections = row.value("collections", std::vector<std::string>{});
        !collections.empty()) {
        parts.push_back("over [" + join(collections) + "]");
    }
    if (const auto sources = row.value("sources", std::vector<std::string>{}); !sources.empty()) {
        std::vector<std::string> labels;
        labels.reserve(sources.size());
        for (const std::string& source : sources) {
            labels.push_back(source_member_label(source));
        }
        parts.push_back("source tree(s) [" + join(labels) + "]");
    }
    if (parts.empty()) {
        return {};
    }
    std::string out = " (" + parts.front();
    for (std::size_t i = 1; i < parts.size(); ++i) {
        out += " and " + parts[i];
    }
    return out + ")";
}

/// One entity as `graph show --output-format json` states it: what the text
/// prints, its description and chunk text whole rather than previewed.
[[nodiscard]] nlohmann::json node_document(const embedstore::Store& store,
                                           const embedstore::GraphNode& node,
                                           const GraphMembers* members, int chunks) {
    nlohmann::json out{{"name", node.name},
                       {"type", node.type},
                       {"description", node.description},
                       {"mentions", node.mention_count},
                       {"vector_dim", node.dim}};
    if (node.type == embedstore::kNodeTypeDecision) {
        const embedstore::DecisionNodeMetadata meta =
            embedstore::parse_decision_node_metadata(node.metadata);
        out["status"] = meta.status;
        out["discipline"] = meta.discipline;
    }
    if (embedstore::is_code_node_type(node.type)) {
        nlohmann::json stated = nlohmann::json::array();
        for (const embedstore::CodeMention& at : store.node_code_mentions(node.id, 0)) {
            stated.push_back({{"role", at.role},
                              {"collection", at.collection},
                              {"file", at.file},
                              {"line", at.line},
                              {"end_line", at.end_line}});
        }
        out["stated_at"] = std::move(stated);
    }
    nlohmann::json relations = nlohmann::json::array();
    for (const embedstore::Neighbor& neighbor : store.node_neighbors(node.id)) {
        nlohmann::json relation{
            {"relation", neighbor.relation},      {"direction", neighbor.outgoing ? "out" : "in"},
            {"peer", neighbor.peer_name},         {"peer_type", neighbor.peer_type},
            {"weight", neighbor.weight},          {"origin", neighbor.origin},
            {"description", neighbor.description}};
        if (neighbor.origin == embedstore::kOriginExtracted) {
            constexpr int kSites = 3;
            nlohmann::json sites = nlohmann::json::array();
            for (const embedstore::EdgeSite& site : store.edge_sites(neighbor.edge_id, kSites)) {
                sites.push_back({{"file", site.file}, {"line", site.line}});
            }
            relation["sites"] = std::move(sites);
        }
        relations.push_back(std::move(relation));
    }
    out["relations"] = std::move(relations);
    nlohmann::json supporting = nlohmann::json::array();
    if (members == nullptr) {
        for (const embedstore::Chunk& chunk : store.node_chunks(node.id, chunks)) {
            supporting.push_back(
                {{"source", chunk.source}, {"chunk", chunk.ordinal}, {"text", chunk.text}});
        }
    } else {
        for (const embedstore::ChunkRef& ref : store.node_mention_refs(node.id, chunks)) {
            nlohmann::json row{{"collection", ref.collection}, {"chunk_id", ref.chunk_id}};
            const auto it = members->stores.find(ref.collection);
            if (it == members->stores.end() || it->second == nullptr) {
                row["missing"] = "collection database missing";
            } else if (const std::optional<embedstore::Chunk> chunk =
                           it->second->chunk_by_id(ref.chunk_id);
                       !chunk.has_value()) {
                row["missing"] = "no longer present";
            } else {
                row["source"] = chunk->source;
                row["chunk"] = chunk->ordinal;
                row["text"] = chunk->text;
            }
            supporting.push_back(std::move(row));
        }
    }
    out["chunks"] = std::move(supporting);
    return out;
}

}  // namespace

std::string graph_build_refusal(const harness::Config& config, const std::string& name,
                                bool sources,
                                const std::optional<std::vector<std::string>>& listing) {
    if (std::string problem = name_problem(name); !problem.empty()) {
        return problem;  // never joined to the collections folder (CLI-M45)
    }
    const harness::NamedGraphConfig* existing = config.find_graph(name);
    const bool collection = existing == nullptr && (config.find_embedding(name) != nullptr ||
                                                    file_exists(collection_path(name)));
    if (listing.has_value()) {
        if (collection && !sources) {
            return "'" + name +
                   "' is a collection -- a named graph lists update; a collection lists "
                   "ingest, written by '" +
                   harness::render(
                       {.verbs = {"embed", "ingest"},
                        .parts = {harness::operand(name), harness::placeholder("<path>"),
                                  harness::option("--mcp-serve", "ingest")}}) +
                   "'";
        }
        if (const std::string refusal = harness::mcp_serve_graph_refusal(*listing);
            !refusal.empty()) {
            return "--mcp-serve: " + refusal;
        }
    }
    if (collection) {
        return "'" + name +
               "' is a collection -- a source tree builds into a named graph. Name one with "
               "--graph <name>; it may list '" +
               name + "' as a member: " +
               harness::render(
                   {.verbs = {"config", "add-graph"},
                    .parts = {harness::placeholder("<name>"),
                              harness::option("--collections", name),
                              harness::option_placeholder("--sources", "<dir>", true)}});
    }
    // A listing on a graph left with no tree: a `--source` that is no
    // directory is refused for that reason, later, by the verb.
    if (listing.has_value() && !listing->empty() && !sources &&
        (existing == nullptr || existing->sources.empty())) {
        return "graph '" + name +
               "' has no source trees -- update re-parses them; add one with --source <dir>";
    }
    return {};
}

GraphUpdateOutcome update_graph(const RootContext& context, const GraphUpdateRequest& request,
                                std::ostream& out) {
    std::filesystem::path config_path;
    harness::Config config;
    try {
        config_path = harness::resolve_config_path(context.config_path);
        config = harness::load_config(config_path);
    } catch (const harness::ConfigError& e) {
        throw GraphRefusal(e.what());
    }
    if (const std::string problem = name_problem(request.name); !problem.empty()) {
        throw GraphRefusal(problem);
    }
    const Target target = resolve_target(config, request.name);
    if (target.named == nullptr) {
        throw GraphRefusal("'" + target.name +
                           "' is not a named graph -- `graph update` refreshes a named graph's "
                           "source trees; a collection's graph is rebuilt with `" +
                           graph_command("build", target.name) + "`");
    }
    const harness::NamedGraphConfig& named = *target.named;
    if (!graph_updatable(named)) {
        throw GraphRefusal("graph '" + target.name + "' has no source trees -- add one with `" +
                           source_build_command(target.name) +
                           "`; its collections are extracted by `" +
                           graph_command("build", target.name) + "`");
    }
    // The build lock, as every build of a named graph holds it (57t).
    std::string refusal;
    const std::optional<platform::FileLock> lock =
        lock_graph_build(target.db_path, target.name, refusal, request.lock_wait);
    if (!lock.has_value()) {
        throw GraphRefusal(refusal);
    }
    embedstore::Store store{target.db_path};
    const graph::SourceBuildResult result = build_code(
        out, store, target, named, request.force, false, request.quiet, request.show_skipped, true);
    if (!named.collections.empty()) {
        out << "Its collections [" << join(named.collections) << "] are left as they are: `"
            << graph_command("build", target.name)
            << "` extracts them, a model call per stale chunk -- `update` never makes one.\n";
    }
    return GraphUpdateOutcome{.parsed = result.files_parsed,
                              .unchanged = result.files_unchanged,
                              .removed = result.files_removed,
                              .cancelled = result.cancelled};
}

bool graph_updatable(const harness::NamedGraphConfig& graph) noexcept {
    return !graph.sources.empty();
}

std::string graph_stats_text(const RootContext& context, const std::string& name) {
    std::ostringstream out;
    print_stats(out, read_stats(context, name));
    return out.str();
}

nlohmann::json graph_stats_document(const RootContext& context, const std::string& name) {
    return stats_document(read_stats(context, name));
}

nlohmann::json graph_list_document(const RootContext& context) {
    const harness::Config config = config_for_read(context);
    nlohmann::json data = nlohmann::json::array();
    // The named graphs in the config's order, then each collection holding
    // a graph of its own that no named graph shadows -- graphs-first, as
    // every graph read resolves a name.
    for (const auto& [name, graph] : config.graphs) {
        data.push_back(list_row(config, name, &graph));
    }
    for (const CollectionRow& collection : collection_rows()) {
        if (!collection.error.empty() || config.find_graph(collection.name) != nullptr) {
            continue;  // unreadable (`embed list` says so), or a named graph's name
        }
        nlohmann::json row = list_row(config, collection.name, nullptr);
        if (row.contains("error") || row["built"].get<bool>()) {
            data.push_back(std::move(row));  // a collection with no graph is not a graph
        }
    }
    return nlohmann::json{{"object", "list"}, {"data", std::move(data)}};
}

std::string graph_list_text(const nlohmann::json& document) {
    const nlohmann::json& data = document.at("data");
    if (data.empty()) {
        return "no graph yet -- '" +
               harness::render(
                   {.verbs = {"graph", "build"}, .parts = {harness::placeholder("<collection>")}}) +
               "' builds one over a collection\n";
    }
    std::string out;
    for (const nlohmann::json& row : data) {
        const std::string name = row.at("name").get<std::string>();
        out += name + "  " + row.at("kind").get<std::string>() + "  ";
        if (row.contains("error")) {
            out += "(unreadable: " + row.at("error").get<std::string>() + ")\n";
            continue;
        }
        if (!row.at("built").get<bool>()) {
            out += "not built" + over_text(row) + " -- run: " + graph_command("build", name) + "\n";
            continue;
        }
        out += row.at("nodes").dump() + " node(s), " + row.at("edges").dump() + " edge(s)";
        if (row.at("last_build").is_string()) {
            out += ", last built " + row.at("last_build").get<std::string>();
        }
        out += over_text(row) + "\n";
    }
    return out;
}

void run_graph_build(const RootContext& context, const GraphBuildRequest& request) {
    std::filesystem::path config_path;
    harness::Config config = load_config_strict(context, config_path);
    // `--source`/`--lang` (27k) shape the named graph before it builds: the
    // entry written (and re-read), or -- in a dry run -- held in memory.
    std::optional<harness::NamedGraphConfig> pending;
    if (!request.sources.empty() || !request.languages.empty() || request.mcp_serve.has_value()) {
        pending = register_sources(config, config_path, request);
        if (!request.dry_run) {
            config = load_config_strict(context, config_path);
            pending.reset();
        }
    }
    Target target = resolve_target(config, request.name);
    if (pending.has_value()) {
        target.named = &*pending;
        target.entry = nullptr;
        target.db_path = agentloop::graph_db_path(request.name);
    }
    if (target.named != nullptr) {
        build_named(config, config_path, target, request);
    } else {
        build_collection(config, config_path, target, request);
    }
}

std::string_view GraphCommand::name() const noexcept {
    return "graph";
}

std::string_view GraphCommand::summary() const noexcept {
    return "Build and inspect the knowledge graph over a collection or a named graph";
}

void GraphCommand::bind(CLI::App& root, const RootContext& context) {
    CLI::App* cmd = root.add_subcommand(std::string{name()}, std::string{summary()});
    cmd->require_subcommand(1);

    // ---- build ---------------------------------------------------------------
    auto b = std::make_shared<BuildFlags>();
    CLI::App* build = cmd->add_subcommand(
        "build",
        "Extract entities and relations from a collection's or a named graph's stale chunks, "
        "and parse its source trees (no model)");
    build->add_option("NAME", b->name, "A named graph (a graphs: entry) or a collection")
        ->type_name(kGraphValue);
    build
        ->add_option("--graph", b->graph,
                     "The named graph to build -- the same as NAME; with --source, made when new")
        ->type_name(kNamedGraphValue);
    build
        ->add_option("--source", b->sources,
                     "A source tree to parse into the named graph with tree-sitter -- no model, no "
                     "key, no network (repeatable; recorded on the graph's entry)")
        ->type_name(kPathValue);
    {
        std::vector<std::string> names;
        for (const graph::CodeLanguage& language : graph::code_languages()) {
            names.emplace_back(language.name);
        }
        build
            ->add_option("--lang", b->languages,
                         "Parse only these languages (repeatable; recorded on the graph's entry)")
            ->check(CLI::IsMember(names));
    }
    build->add_flag("--show-skipped", b->show_skipped,
                    "Name every file the code build skipped, however many");
    build
        ->add_option("-m,--model", b->model,
                     "The extraction backend (default: the entry's extract_backend, then the "
                     "extraction role, then the default -- a metered default is refused)")
        ->type_name(kBackendValue);
    build->add_flag("--dry-run", b->dry_run,
                    "Print every chunk's extraction and a summary; store nothing");
    build->add_flag("--force", b->force, "Re-extract every source, stale or not");
    build->add_option("--limit", b->limit, "Stop after N chunks (0 = no limit)");
    build->add_flag("-q,--quiet", b->quiet, "No progress: no busy line, no per-chunk lines");
    CLI::Option* mcp_serve =
        build
            ->add_option("--mcp-serve", b->mcp_serve,
                         "The refresh 'apogee mcp serve' may run on this named graph for another "
                         "MCP host: update -- consent for a host to re-parse its recorded source "
                         "trees, with no model (recorded on the graph's entry; \"\" takes it "
                         "back)")
            ->type_name(kServedGraphCallValue);
    build->callback([&context, b, mcp_serve]() {
        if (!b->name.empty() && !b->graph.empty() && b->name != b->graph) {
            fail_user("NAME '" + b->name + "' and --graph '" + b->graph +
                      "' name two graphs -- give one");
        }
        const std::string name = b->graph.empty() ? b->name : b->graph;
        if (name.empty()) {
            fail_user("which graph? -- give NAME, or --graph <name> with --source <dir>");
        }
        run_graph_build(
            context, GraphBuildRequest{.name = name,
                                       .model = b->model,
                                       .dry_run = b->dry_run,
                                       .force = b->force,
                                       .limit = b->limit,
                                       .quiet = b->quiet,
                                       .sources = b->sources,
                                       .languages = b->languages,
                                       .show_skipped = b->show_skipped,
                                       .registration_said = false,
                                       .mcp_serve = mcp_serve->count() > 0
                                                        ? std::optional<std::string>{b->mcp_serve}
                                                        : std::nullopt});
    });

    // ---- update --------------------------------------------------------------
    auto u = std::make_shared<UpdateFlags>();
    CLI::App* update = cmd->add_subcommand(
        "update",
        "Re-parse a named graph's source trees where files changed -- never a model call");
    update->add_option("NAME", u->name, "A named graph with source trees")
        ->type_name(kSourcedGraphValue)
        ->required();
    update->add_flag("--force", u->force, "Re-parse every file, changed or not");
    update->add_flag("-q,--quiet", u->quiet, "No progress: no busy line, no per-file lines");
    update->add_flag("--show-skipped", u->show_skipped,
                     "Name every file the build skipped, however many");
    update->callback([&context, u]() { run_graph_update(context, *u); });

    // ---- list (58b) ----------------------------------------------------------
    auto l_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* list = cmd->add_subcommand(
        "list", "List every named graph and each collection holding a graph, with its size");
    add_read_format(list, l_format);
    list->callback([&context, l_format]() {
        nlohmann::json document;
        try {
            document = graph_list_document(context);
        } catch (const GraphRefusal& e) {
            fail_user(e.what());
        }
        if (*l_format == ReadFormat::Json) {
            write_document(std::cout, document);
            return;
        }
        std::cout << graph_list_text(document);
    });

    // ---- stats ---------------------------------------------------------------
    auto s_name = std::make_shared<std::string>();
    auto s_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* stats =
        cmd->add_subcommand("stats", "Show a graph's counts, coverage, and build state");
    stats->add_option("NAME", *s_name, "A named graph or a collection")
        ->type_name(kGraphValue)
        ->required();
    add_read_format(stats, s_format);
    stats->callback([&context, s_name, s_format]() {
        StatsRead read;
        try {
            read = read_stats(context, *s_name);
        } catch (const GraphRefusal& e) {
            fail_user(e.what());
        }
        if (*s_format == ReadFormat::Json) {
            write_document(std::cout, stats_document(read));
            return;
        }
        print_stats(std::cout, read);
    });

    // ---- show ----------------------------------------------------------------
    auto sh_name = std::make_shared<std::string>();
    auto sh_entity = std::make_shared<std::string>();
    auto sh_chunks = std::make_shared<int>(3);
    auto sh_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* show =
        cmd->add_subcommand("show", "One entity: its relations and the chunks that support it");
    show->add_option("NAME", *sh_name, "A named graph or a collection")
        ->type_name(kGraphValue)
        ->required();
    show->add_option("ENTITY", *sh_entity, "The entity's name (case-insensitive), or a record id")
        ->required();
    show->add_option("--chunks", *sh_chunks, "Supporting chunks to print (default 3; 0 = all)");
    add_read_format(show, sh_format);
    show->callback([&context, sh_name, sh_entity, sh_chunks, sh_format]() {
        std::filesystem::path config_path;
        const harness::Config config = load_config_strict(context, config_path);
        const Target target = resolve_target(config, *sh_name);
        const embedstore::Store store = open_target(target);
        if (!store.graph_stats().built()) {
            fail_user("no graph built for '" + target.name +
                      "' -- run: " + graph_command("build", target.name));
        }
        // The document says the match the text says in its lines (37c).
        const bool json = *sh_format == ReadFormat::Json;
        nlohmann::json document{{"object", "graph.show"},
                                {"graph", target.name},
                                {"entity", *sh_entity},
                                {"match", "exact"}};
        std::vector<embedstore::GraphNode> nodes = store.find_nodes(*sh_entity);
        if (nodes.empty()) {
            // Exact by normalised name, then the entity index for a partial.
            const std::vector<embedstore::NodeResult> hits = store.search_nodes(*sh_entity, 5);
            if (hits.empty()) {
                fail_user("no entity matching '" + *sh_entity + "' in '" + target.name + "'");
            }
            if (json) {
                document["match"] = "closest";
                nlohmann::json also = nlohmann::json::array();
                for (std::size_t i = 1; i < hits.size(); ++i) {
                    also.push_back(hits[i].node.name);
                }
                document["also_matched"] = std::move(also);
            } else {
                std::cout << "No exact match for \"" << *sh_entity
                          << "\"; closest: " << hits.front().node.name << "\n";
                if (hits.size() > 1) {
                    std::cout << "Also matched:";
                    for (std::size_t i = 1; i < hits.size(); ++i) {
                        std::cout << (i == 1 ? " " : ", ") << hits[i].node.name;
                    }
                    std::cout << "\n";
                }
            }
            nodes.push_back(hits.front().node);
        }
        if (target.named != nullptr) {
            const GraphMembers members = open_graph_members(*target.named);
            if (json) {
                document["data"] = nlohmann::json::array();
                for (const embedstore::GraphNode& node : nodes) {
                    document["data"].push_back(node_document(store, node, &members, *sh_chunks));
                }
                write_document(std::cout, document);
                return;
            }
            for (const embedstore::GraphNode& node : nodes) {
                print_named_node(store, node, members, *sh_chunks);
            }
            return;
        }
        if (json) {
            document["data"] = nlohmann::json::array();
            for (const embedstore::GraphNode& node : nodes) {
                document["data"].push_back(node_document(store, node, nullptr, *sh_chunks));
            }
            write_document(std::cout, document);
            return;
        }
        for (const embedstore::GraphNode& node : nodes) {
            print_node(store, node, *sh_chunks);
        }
    });

    // ---- path, explain, neighbors, query (27l) ---------------------------------
    bind_graph_navigation(*cmd, context);

    // ---- report, export html|graphml|mermaid (27m) ------------------------------
    bind_graph_artifacts(*cmd, context);

    // ---- communities -----------------------------------------------------------
    auto c = std::make_shared<CommunitiesFlags>();
    CLI::App* communities =
        cmd->add_subcommand("communities",
                            "Detect and summarise thematic communities; each summary becomes a "
                            "retrievable chunk");
    communities->add_option("NAME", c->name, "A named graph or a collection")
        ->type_name(kGraphValue)
        ->required();
    communities
        ->add_option("-m,--model", c->model,
                     "The summariser backend (default: as graph build resolves it)")
        ->type_name(kBackendValue);
    communities->add_flag("--force", c->force,
                          "Re-summarise every community, membership unchanged or not");
    communities->add_option("--min-size", c->min_size,
                            "The smallest community to summarise (default 3)");
    communities->add_flag("--list", c->list, "List the stored communities; summarise nothing");
    communities->add_flag("-q,--quiet", c->quiet,
                          "No progress: no busy line, no per-community lines");
    communities->add_flag("--no-summaries", c->no_summaries,
                          "Cluster only -- no model call; the summaries are reported absent");
    communities->callback([&context, c]() {
        std::filesystem::path config_path;
        const harness::Config config = load_config_strict(context, config_path);
        const Target target = resolve_target(config, c->name);
        embedstore::Store store = open_target(target);
        if (c->list) {
            print_communities(store, target.name);
            return;
        }
        if (store.graph_stats().edges == 0) {
            fail_user("graph '" + target.name +
                      "' has no relations to cluster -- build it first: " +
                      graph_command("build", target.name));
        }
        // Clustering is deterministic and needs no model; a summary is one
        // generation call (27k). With nothing to summarise with -- or told
        // not to -- the clusters are stored and the summaries said absent.
        std::optional<Providers> providers;
        std::optional<Generation> generation;
        graph::EntityEmbedder embedder;
        std::string absent;
        if (c->no_summaries) {
            absent = "--no-summaries";
        } else if (c->model.empty() &&
                   harness::resolve_backend(
                       config, harness::RoleRequest{.role = harness::ModelRole::Extraction,
                                                    .override = "",
                                                    .entry_backend = target.entry_backend()})
                       .key.empty()) {
            absent = "no generation backend is configured";
        } else {
            providers.emplace(config, config_path);
            generation = resolve_generation(
                config, providers->harness, c->model, target, "community summary run",
                "--no-summaries to cluster with no model, the summaries reported absent");
            embedder = resolve_embedder(providers->harness, config, target);
            if (!embedder.embed) {
                say_note("graph", summary_vectors_skipped(target.name, embedder.note));
            }
        }
        graph::CommunitiesOptions options;
        options.model = generation.has_value() ? generation->kg_model : std::string{};
        options.force = c->force;
        options.min_size = c->min_size;
        if (generation.has_value()) {
            std::cout << "Detecting and summarising communities for \"" << target.name << "\" with "
                      << generation->key << "...\n";
        } else {
            std::cout << "Detecting communities for \"" << target.name
                      << "\" -- no model; summaries absent (" << absent << ")...\n";
        }
        graph::CommunitiesResult result;
        {
            BusyLine busy{std::cerr, "detecting communities", busy_options(c->quiet)};
            options.on_progress = [&busy, quiet = c->quiet](int done, int total) {
                if (busy.active()) {
                    busy.report("summarising communities", static_cast<std::size_t>(done) + 1,
                                static_cast<std::size_t>(total));
                } else if (!quiet) {
                    std::cerr << "[graph] summarising community " << done + 1 << "/" << total
                              << "\n";
                }
            };
            try {
                result = graph::build_communities(
                    store,
                    generation.has_value()
                        ? graph::make_summarizer(providers->harness, generation->key)
                        : graph::SummarizeFn{},
                    embedder.embed, options);
            } catch (const std::exception& e) {
                busy.finish();
                fail_backend(std::string{"community build failed: "} + e.what());
            }
        }
        if (result.cancelled) {
            std::cout << "Community build for \"" << target.name
                      << "\" interrupted; what finished is stored.\n";
            return;
        }
        std::cout << "Communities for \"" << target.name << "\": " << result.detected
                  << " detected -- " << result.summarized << " summarised, " << result.unchanged
                  << " unchanged, " << result.pruned << " pruned";
        if (result.clustered > 0) {
            std::cout << ", " << result.clustered << " clustered without a summary";
        }
        if (result.failed > 0) {
            std::cout << ", " << result.failed << " failed (re-run to retry)";
        }
        if (result.embedded > 0) {
            std::cout << ", " << result.embedded << " embedded";
        }
        std::cout << ".\n";
        if (result.summaries_absent > 0) {
            std::cout << "Summaries absent: " << result.summaries_absent << " communit"
                      << (result.summaries_absent == 1 ? "y" : "ies") << " stored without one"
                      << (absent.empty() ? std::string{} : " (" + absent + ")")
                      << " -- clustering needs no model; `"
                      << graph_command("communities", target.name,
                                       {harness::option_placeholder("-m", "<backend>")})
                      << "` summarises them.\n";
        }
        if (!result.embed_error.empty()) {
            say_note("graph", "warning: summary embedding stopped early (" + result.embed_error +
                                  ") -- summaries stay full-text searchable; re-run to embed "
                                  "them.");
        }
        std::cout << "\n";
        print_communities(store, target.name, kCommunitiesAfterRun);
    });

    // ---- dedupe --------------------------------------------------------------
    auto d = std::make_shared<DedupeFlags>();
    CLI::App* dedupe = cmd->add_subcommand(
        "dedupe", "Merge same-type entities whose vectors say they are the same thing");
    dedupe->add_option("NAME", d->name, "A named graph or a collection")
        ->type_name(kGraphValue)
        ->required();
    dedupe->add_option("--threshold", d->threshold,
                       "Cosine similarity at or above which two entities merge (default 0.92)");
    dedupe->add_flag("--dry-run", d->dry_run, "Print the merge groups; change nothing");
    // M31: the admin twin's body, from the one pass both run.
    auto d_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    add_read_format(dedupe, d_format);
    dedupe->callback([&context, d, d_format]() {
        // A NaN compares false both ways, so the range alone let `nan` in
        // (57t): a threshold is a finite number in (0, 1].
        if (!std::isfinite(d->threshold) || d->threshold <= 0.0 || d->threshold > 1.0) {
            fail_user("--threshold must be in (0, 1]");
        }
        std::filesystem::path config_path;
        const harness::Config config = load_config_strict(context, config_path);
        const Target target = resolve_target(config, d->name);
        embedstore::Store store = open_target(target);
        // What each layer's dedupe is (27k), read once by the pass the admin
        // twin runs: a code entity's identity is its exact qualified name, so
        // its merges are the ones the build made; a prose entity merges by
        // vector agreement, and with no vector to compare the pass is skipped
        // -- said, never silently.
        operations::GraphDedupePass pass =
            operations::plan_graph_dedupe(store, d->threshold, d->dry_run);
        if (*d_format == ReadFormat::Json) {
            try {
                operations::run_graph_dedupe(store, pass);
            } catch (const std::exception& e) {
                fail_backend(std::string{"dedupe failed: "} + e.what());
            }
            write_document(std::cout, operations::graph_dedupe_document(pass));
            return;
        }
        const embedstore::DedupeScope& scope = pass.scope;
        if (scope.code_entities > 0) {
            std::cout << "Code entities: " << scope.code_entities
                      << " -- merged by exact qualified name as they were built ("
                      << scope.code_identity_merges
                      << " stated at more than one place, one node each); never by "
                         "resemblance.\n";
        }
        if (!pass.prose_skipped.empty()) {
            std::cout << "Prose entities: vector dedupe skipped -- " << pass.prose_skipped
                      << "; nothing to merge.\n";
            return;
        }
        try {
            operations::run_graph_dedupe(store, pass);
        } catch (const std::exception& e) {
            fail_backend(std::string{"dedupe failed: "} + e.what());
        }
        const std::vector<embedstore::MergeGroup>& groups = pass.groups;
        if (groups.empty()) {
            std::cout << "No entities in \"" << target.name << "\" exceed similarity "
                      << d->threshold << " -- nothing to merge.\n";
            return;
        }
        const std::string verb = d->dry_run ? "Would merge" : "Merged";
        std::size_t merged = 0;
        for (const embedstore::MergeGroup& group : groups) {
            std::vector<std::string> names;
            for (const embedstore::GraphNode& node : group.merged) {
                names.push_back(node.name);
            }
            merged += names.size();
            std::cout << verb << " into " << group.kept.name << " (" << group.kept.type
                      << "): " << join(names) << "\n";
        }
        std::cout << groups.size() << " group(s), " << merged << " entity(ies) "
                  << (d->dry_run ? "would merge" : "merged") << " at threshold " << d->threshold
                  << ".\n";
        if (d->dry_run) {
            std::cout << "Dry run -- nothing was changed.\n";
        } else {
            if (const std::size_t cleared = pass.vectors_cleared(); cleared > 0) {
                std::cout << cleared
                          << " survivor(s) took a merged description and lost their vector -- "
                             "full-text searchable until `"
                          << graph_command("build", target.name) << "` embeds them again.\n";
            }
            std::cout << "Note: community memberships changed -- re-run `"
                      << graph_command("communities", target.name)
                      << "` to refresh the summaries.\n";
        }
    });

    // ---- delete --------------------------------------------------------------
    auto d_name = std::make_shared<std::string>();
    CLI::App* del = cmd->add_subcommand(
        "delete",
        "Clear a collection's graph, or remove a named graph's database (config "
        "entries and chunks stay)");
    del->add_option("NAME", *d_name, "A named graph or a collection")
        ->type_name(kGraphValue)
        ->required();
    del->callback([&context, d_name]() {
        std::filesystem::path config_path;
        const harness::Config config = load_config_strict(context, config_path);
        const Target target = resolve_target(config, *d_name);
        if (target.named != nullptr) {
            // Under the graph build lock, the HTTP twin's one delete (57t):
            // refused while a build of the graph runs, so no build goes on
            // writing to a file this removed and then says it built it.
            const NamedGraphDeletion deletion = delete_named_graph(target.db_path, target.name);
            switch (deletion.outcome) {
                case NamedGraphDeletion::Outcome::Absent:
                    std::cout << "No graph to delete for \"" << target.name << "\".\n";
                    return;
                case NamedGraphDeletion::Outcome::Building:
                    fail_user(deletion.message);
                case NamedGraphDeletion::Outcome::Failed:
                    fail_backend(deletion.message);
                case NamedGraphDeletion::Outcome::Deleted:
                    break;
            }
            const embedstore::GraphStats& st = deletion.stats;
            std::cout << "Deleted graph \"" << target.name << "\": " << st.nodes << " node(s), "
                      << st.edges << " edge(s), " << st.mentions
                      << " mention(s). The graphs: config entry is untouched (`"
                      << harness::render({.verbs = {"config", "delete-graph"},
                                          .parts = {harness::operand(target.name)}})
                      << "` removes it).\n";
            return;
        }
        embedstore::Store store = open_existing(target.name);
        const embedstore::GraphStats st = store.graph_stats();
        if (!st.built()) {
            std::cout << "No graph to delete for \"" << target.name << "\".\n";
            return;
        }
        store.delete_graph();
        std::cout << "Deleted the graph for \"" << target.name << "\": " << st.nodes << " node(s), "
                  << st.edges << " edge(s), " << st.mentions
                  << " mention(s). The chunks are untouched; the next build starts from scratch.\n";
    });
}

}  // namespace apogee::commands
