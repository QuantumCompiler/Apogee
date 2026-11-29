#pragma once

#include <nlohmann/json_fwd.hpp>

#include <chrono>
#include <cstdint>
#include <iosfwd>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "cli/command.h"
#include "contracts/config.h"
#include "embedstore/graph.h"
#include "embedstore/store.h"
#include "graph/build.h"
#include "operations/graph_members.h"
#include "operations/graph_sources.h"

/// `apogee graph` -- build and inspect the knowledge graph over a collection
/// or a named multi-collection graph.
///
/// `build` runs the extraction clerk once per stale chunk -- one structured
/// call each, validated in host code -- into `kg_*` tables inside the
/// collection's own database, incrementally and resumably; `stats`, `show`
/// and `delete` inspect and clear it. Retrieval-time expansion consumes what
/// build produces, on every RAG surface, once the collection's `graph.enabled`
/// is set -- which the first successful build does through the one config
/// editor.
///
/// **Every subcommand resolves its `<name>` graphs-first**: a `graphs:` entry
/// names a named graph over several collections -- built into its own
/// database under `embeddings/graphs/`, one node per entity across every
/// member, taking retrieval precedence for them, with nothing to enable --
/// and anything else is a collection. `apogee check` keeps the two name
/// spaces apart.
///
/// **Code, with no model at all** (27k): a named graph's `sources:` are
/// source trees parsed with tree-sitter into the same tables -- files,
/// modules, classes, functions; calls, imports, bases, type references and
/// containment, each stated at a `file:line` and stored `extracted` -- built
/// by `build` beside its collections and refreshed by `update`, which
/// re-parses only the files whose content changed and never makes a model
/// call. `build --source <dir> --graph <name>` adds a tree (and the entry,
/// when it is new).
///
/// `communities` is the global layer: deterministic label-propagation
/// clusters, each summarised by one generation call and stored as a
/// retrievable pseudo-chunk, so "what are the main themes?" is answerable by
/// plain retrieval. `dedupe` merges same-type entities whose vectors say
/// they are the same thing -- never on its own, and never a decision node.
///
/// **Local extractor by default.** A full build, and a summariser run, never
/// runs on a metered backend on Apogee's initiative: it does so only when
/// that backend was named explicitly (`-m`, the entry's `extract_backend`,
/// or the extraction role). Whether a backend is metered is a fact the
/// provider states, discovered through the Harness.
namespace apogee::commands {

class GraphCommand final : public Command {
public:
    [[nodiscard]] std::string_view name() const noexcept override;
    [[nodiscard]] std::string_view summary() const noexcept override;
    void bind(CLI::App& root, const RootContext& context) override;
};

/// What `graph build <name>` runs -- shared with `embed ingest --graph`, so
/// the chained build is the same build. Refusals throw the CLI's user error.
struct GraphBuildRequest {
    std::string name;
    std::string model;
    bool dry_run = false;
    bool force = false;
    int limit = 0;
    /// No progress at all: no busy line on a terminal, no per-chunk line on
    /// a pipe (M1). The results and every failure still print.
    bool quiet = false;
    /// `--source` (27k): source trees to add to the named graph `name` --
    /// the entry made when it is new -- before it builds. A collection's
    /// name is refused: a tree builds into a named graph.
    std::vector<std::string> sources;
    /// `--lang`: the grammars the graph's trees are parsed with, recorded on
    /// the entry (empty: leave the entry's as it is).
    std::vector<std::string> languages;
    /// Name every skipped file, however many.
    bool show_skipped = false;
    /// The run already said why the collection cannot be registered -- an
    /// ingest's `--graph` -- so the build does not say it again (CLI-M46).
    bool registration_said = false;
    /// `--mcp-serve` (58d): the refresh `apogee mcp serve` may run on the
    /// named graph, as typed (`update`, or `""` to take it back), recorded on
    /// its entry before it builds; nullopt leaves the entry's as it is.
    std::optional<std::string> mcp_serve{};
};

void run_graph_build(const RootContext& context, const GraphBuildRequest& request);

/// Why `graph build <name>` refuses before it shapes the named graph's
/// entry, or empty when it goes on: the rules `register_sources` applies
/// before a tree is read (58d), carved out so Tab's `--mcp-serve` offer asks
/// the same (CLI-M64, `SERVED_GRAPH_CALL`). In the verb's order: a name the
/// read rule refuses; a collection's name with a listing and no `--source`,
/// pointing at `embed ingest ... --mcp-serve ingest`; a word a graph's table
/// does not hold; a collection's name with `--source` (a source tree builds
/// into a named graph); and a listing on a graph that would have no source
/// tree (`update` re-parses them). `sources` is whether `--source` is given
/// -- whether each names a directory is the verb's own later check -- and
/// `listing` the names `--mcp-serve` gives, nullopt without one.
[[nodiscard]] std::string graph_build_refusal(
    const harness::Config& config, const std::string& name, bool sources,
    const std::optional<std::vector<std::string>>& listing);

/// A refusal a carved graph read throws, in the command's words: the command
/// prints it as its user error, a view shows it.
class GraphRefusal : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// `graph stats NAME` as a person reads it, and as one document (37c) --
/// `{"object": "graph.stats", "graph", "kind": "named"|"collection",
/// "built", "nodes", "edges", ...}`, the counts the text prints, plus a named
/// graph's `collections`, `sources`, `members` and `embed_model`. A graph not
/// built yet is a read (`"built": false`), not a refusal; each throws
/// `GraphRefusal` for a name that is not plain or names nothing.
[[nodiscard]] std::string graph_stats_text(const RootContext& context, const std::string& name);
[[nodiscard]] nlohmann::json graph_stats_document(const RootContext& context,
                                                  const std::string& name);

/// `graph list` (58b): every named graph the config names, in its order,
/// then each collection holding a graph of its own that no named graph
/// shadows -- the names `graph stats` reads, graphs-first -- as one document,
/// `{"object": "list", "data": [{"name", "kind": "named"|"collection",
/// "collections", "sources" (a named graph's entry), "built", "nodes",
/// "edges", "last_build"}, ...]}`, `last_build` the newest extraction a build
/// recorded (null when none), and a row whose store cannot be read carrying
/// its `error`; and as a person reads it, a line a graph. What `mcp serve`'s
/// `list_graphs` serves and the shell's Graph view draws. Throws
/// `GraphRefusal` for a config that will not load.
[[nodiscard]] nlohmann::json graph_list_document(const RootContext& context);
[[nodiscard]] std::string graph_list_text(const nlohmann::json& document);

/// A graph build that failed past a refusal (a tree that could not be
/// parsed): the command says it as a backend error, exit 2.
class GraphFailure : public GraphRefusal {
public:
    using GraphRefusal::GraphRefusal;
};

/// What `graph update NAME` runs (27k), and since 58d `mcp serve`'s
/// `graph_update` too: one core, its stdout on the stream it is handed.
struct GraphUpdateRequest {
    std::string name{};
    bool force = false;
    /// No progress at all: no busy line, no per-file line.
    bool quiet = false;
    bool show_skipped = false;
    /// How long a build of the graph already running is waited for before
    /// the update refuses: the command's 2 s, a served call's none (58d).
    std::chrono::milliseconds lock_wait = kGraphBuildLockWait;
};

/// What an update did, for a caller that narrates it (58d).
struct GraphUpdateOutcome {
    std::int64_t parsed = 0;
    std::int64_t unchanged = 0;
    std::int64_t removed = 0;
    bool cancelled = false;
};

/// The named graph `request.name`'s source trees -- the config's `sources`,
/// read at the call -- re-parsed where they changed, with no model: the
/// command's stdout on `out`, its notes through `say_note`. Throws
/// `GraphRefusal` in the command's words (a config that will not load, a
/// name that is no named graph or has no trees, a build already running)
/// and `GraphFailure` for a parse that failed.
GraphUpdateOutcome update_graph(const RootContext& context, const GraphUpdateRequest& request,
                                std::ostream& out);

/// Whether `graph update` refreshes `graph`: it has source trees to re-parse
/// (27k). The verb's refusal and its completion both ask this.
[[nodiscard]] bool graph_updatable(const harness::NamedGraphConfig& graph) noexcept;

}  // namespace apogee::commands
