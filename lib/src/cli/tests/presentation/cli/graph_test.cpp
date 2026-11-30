#include "cli/graph.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "agentloop/graph_context.h"
#include "cli/helpers.h"
#include "cli/registry.h"
#include "cli/root.h"
#include "contracts/config.h"
#include "embedstore/store.h"
#include "harness/harness.h"
#include "httpserver/admin_config.h"
#include "httpserver/admin_graph.h"
#include "httpserver/http_types.h"
#include "operations/graph_sources.h"
#include "platform/file_lock.h"
#include "support/env_guard.h"

/// `apogee graph` on the scripted mock as the extractor: a build over an
/// ingested collection, the cost policy (a metered default refused, a named
/// backend allowed, a vendor CLI refused), `--dry-run`, resume, the
/// auto-enable write, stats, show, delete.
namespace {

using apogee::embedstore::Store;

constexpr std::string_view kExtraction =
    R"({"entities": [{"name": "Atlas", "type": "system", "description": "collects readings"},
                     {"name": "Vault", "type": "system", "description": "the warehouse"}],
        "relations": [{"source": "Atlas", "target": "Vault", "relation": "stores readings in",
                       "description": ""}]})";

std::string script_of(const std::vector<std::string>& texts) {
    nlohmann::json turns = nlohmann::json::array();
    for (const std::string& text : texts) {
        turns.push_back({{"text", text}});
    }
    return nlohmann::json{{"turns", turns}}.dump();
}

void write(const std::filesystem::path& path, std::string_view content) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream{path, std::ios::binary} << content;
}

std::string bytes(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

struct Fixture {
    apogee::testing::TempDir home{"graph-cli-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::path config_path = home.path() / "config" / "config.yaml";

    /// `default_metered` makes the default backend a paid one (Anthropic
    /// with a key), which the cost policy refuses by fall-through.
    explicit Fixture(std::string_view extra_config = {}, bool default_metered = false) {
        write(home.path() / "extractor.json", script_of({std::string{kExtraction}}));
        write(home.path() / "prose.json", script_of({"I cannot produce JSON.", "still prose"}));
        // A mock that claims to be metered: the cost policy against a paid
        // backend, with no network.
        write(
            home.path() / "metered.json",
            nlohmann::json{{"turns", nlohmann::json::array({{{"text", std::string{kExtraction}}}})},
                           {"metered", true}}
                .dump());
        write(home.path() / "docs" / "a.md", "Atlas collects readings from the field probes.");
        write(home.path() / "docs" / "b.md", "The warehouse keeps every record for seven years.");
        std::string config =
            "models:\n  default: " + std::string{default_metered ? "paid" : "extractor"} + "\n";
        config += "backends:\n";
        config += "  extractor:\n    type: mock\n    model_path: " +
                  (home.path() / "extractor.json").string() + "\n";
        config +=
            "  prose:\n    type: mock\n    model_path: " + (home.path() / "prose.json").string() +
            "\n";
        config += "  paid:\n    type: anthropic\n    api_key: sk-ant-test\n";
        config += "  paidmock:\n    type: mock\n    model_path: " +
                  (home.path() / "metered.json").string() + "\n";
        config += "  vendor:\n    type: claude-cli\n";
        config += extra_config;
        write(config_path, config);
    }

    int run(const std::vector<std::string>& args, std::string* out = nullptr,
            std::string* err = nullptr) const {
        std::ostringstream captured_out;
        std::ostringstream captured_err;
        std::istringstream fed{std::string{}};
        std::streambuf* old_out = std::cout.rdbuf(captured_out.rdbuf());
        std::streambuf* old_err = std::cerr.rdbuf(captured_err.rdbuf());
        std::streambuf* old_in = std::cin.rdbuf(fed.rdbuf());
        int code = -1;
        try {
            apogee::commands::RootCommand root{apogee::commands::default_registry()};
            std::vector<std::string> full{"--config", config_path.string()};
            full.insert(full.end(), args.begin(), args.end());
            std::vector<const char*> argv{"apogee"};
            for (const std::string& arg : full) {
                argv.push_back(arg.c_str());
            }
            code = root.run(static_cast<int>(argv.size()), argv.data());
        } catch (...) {
            std::cout.rdbuf(old_out);
            std::cerr.rdbuf(old_err);
            std::cin.rdbuf(old_in);
            throw;
        }
        std::cout.rdbuf(old_out);
        std::cerr.rdbuf(old_err);
        std::cin.rdbuf(old_in);
        if (out != nullptr) {
            *out = captured_out.str();
        }
        if (err != nullptr) {
            *err = captured_err.str();
        }
        return code;
    }

    void ingest() const {
        std::string out;
        std::string err;
        INFO(err);
        REQUIRE(run({"embed", "ingest", "notes", (home.path() / "docs").string()}, &out, &err) ==
                0);
    }

    [[nodiscard]] Store store() const {
        return Store{home.path() / "embeddings" / "notes.db"};
    }
};

}  // namespace

TEST_CASE(
    "graph build extracts through the scripted mock, stamps the sources, and sets "
    "graph.enabled through the config editor",
    "[commands][graph][build]") {
    const Fixture fixture;
    fixture.ingest();
    const std::string before = bytes(fixture.config_path);
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"graph", "build", "notes"}, &out, &err) == 0);
    INFO(out);
    CHECK(out.find("Graph build complete for \"notes\":") != std::string::npos);
    CHECK(out.find("Files extracted:   2 of 2 planned") != std::string::npos);
    CHECK(out.find("Chunks extracted:  2") != std::string::npos);
    CHECK(out.find("Nodes upserted:    2") != std::string::npos);
    // No embedder: FTS-only, said once on stderr in the house voice (CLI-M58).
    CHECK(out.find("entity vectors skipped") == std::string::npos);
    CHECK(err.find("apogee graph: entity vectors skipped for \"notes\" -- ") != std::string::npos);
    CHECK(out.find("graph.enabled set on 'notes'") != std::string::npos);
    CHECK(err.find("[graph] extracting") != std::string::npos);
    const Store store = fixture.store();
    CHECK(store.graph_stats().nodes == 2);
    CHECK(store.graph_stats().edges == 1);
    CHECK(store.graph_stats().mentions == 4);
    CHECK(store.graph_stats().extract_model == "extractor");
    CHECK(store.source_states().size() == 2);
    // The one config write, byte-exact: the graph block appended to the
    // entry ingest registered.
    const std::string after = bytes(fixture.config_path);
    CHECK(after.starts_with(before));
    CHECK(after.find("  notes:\n") != std::string::npos);
    CHECK(after.ends_with("    graph:\n      enabled: true\n"));
    const apogee::harness::Config config = apogee::harness::load_config(fixture.config_path);
    CHECK(config.find_embedding("notes")->graph.enabled);

    // A second build is a no-op and does not touch the config.
    REQUIRE(fixture.run({"graph", "build", "notes"}, &out) == 0);
    CHECK(out.find("Nothing to extract") != std::string::npos);
    CHECK(bytes(fixture.config_path) == after);

    // stats, show, delete.
    REQUIRE(fixture.run({"graph", "stats", "notes"}, &out) == 0);
    CHECK(out.find("Knowledge graph for \"notes\":") != std::string::npos);
    CHECK(out.find("Nodes:     2 (system 2)") != std::string::npos);
    CHECK(out.find("Coverage:  100% of 2 chunks") != std::string::npos);
    CHECK(out.find("Extractor: extractor") != std::string::npos);
    REQUIRE(fixture.run({"graph", "show", "notes", "atlas"}, &out) == 0);
    CHECK(out.find("Atlas (system) -- 2 mention(s), no vector") != std::string::npos);
    CHECK(out.find("[stores readings in]") != std::string::npos);
    CHECK(out.find("-> Vault (system)") != std::string::npos);
    CHECK(out.find("Supporting chunks:") != std::string::npos);
    REQUIRE(fixture.run({"graph", "show", "notes", "warehouse", "--chunks", "0"}, &out) == 0);
    CHECK(out.find("closest: Vault") != std::string::npos);
    CHECK(fixture.run({"graph", "show", "notes", "nothing-like-this"}, &out, &err) == 1);
    REQUIRE(fixture.run({"graph", "delete", "notes"}, &out) == 0);
    CHECK(out.find("Deleted the graph for \"notes\": 2 node(s), 1 edge(s), 4 mention(s)") !=
          std::string::npos);
    CHECK(fixture.store().graph_stats().nodes == 0);
    CHECK(fixture.store().chunk_count() == 2);
    REQUIRE(fixture.run({"graph", "stats", "notes"}, &out) == 0);
    CHECK(out.find("No graph built for \"notes\"") != std::string::npos);
}

TEST_CASE("graph build --dry-run prints every extraction and stores nothing",
          "[commands][graph][dry-run]") {
    const Fixture fixture;
    fixture.ingest();
    const std::string before = bytes(fixture.config_path);
    std::string out;
    REQUIRE(fixture.run({"graph", "build", "notes", "--dry-run", "--limit", "1"}, &out) == 0);
    CHECK(out.find("[chunk 0]") != std::string::npos);
    CHECK(out.find("  Atlas (system) -- collects readings") != std::string::npos);
    CHECK(out.find("  Atlas -[stores readings in]-> Vault") != std::string::npos);
    CHECK(out.find("Dry run over \"notes\": 1 chunk(s) extracted across 2 file(s), 0 failed -- "
                   "nothing was stored.") != std::string::npos);
    CHECK(fixture.store().graph_stats().nodes == 0);
    CHECK(bytes(fixture.config_path) == before);
}

TEST_CASE(
    "the cost policy: a metered default is refused by fall-through, a named one allowed, "
    "a vendor CLI refused by type, a missing collection refused",
    "[commands][graph][cost]") {
    const Fixture fixture{{}, /*default_metered=*/true};
    fixture.ingest();
    std::string out;
    std::string err;
    CHECK(fixture.run({"graph", "build", "notes"}, &out, &err) == 1);
    CHECK(err.find("never runs on a metered backend") != std::string::npos);
    CHECK(err.find("-m paid") != std::string::npos);
    CHECK(err.find("graph.extract_backend") != std::string::npos);
    CHECK(err.find("extraction role") != std::string::npos);
    CHECK(fixture.store().graph_stats().nodes == 0);
    // Named explicitly, a metered backend is allowed: the fall-through is
    // what the policy refuses, not the backend.
    REQUIRE(fixture.run({"graph", "build", "notes", "-m", "paidmock"}, &out, &err) == 0);
    CHECK(fixture.store().graph_stats().nodes == 2);
    // And as the metered default, refused again once it is the fall-through.
    const Fixture paid_default{{}, true};
    {
        std::string config = bytes(paid_default.config_path);
        write(paid_default.config_path,
              config.replace(config.find("default: paid"), 13, "default: paidmock"));
    }
    paid_default.ingest();
    CHECK(paid_default.run({"graph", "build", "notes"}, &out, &err) == 1);
    CHECK(err.find("never runs on a metered backend") != std::string::npos);
    // A vendor CLI is refused by type; an unconfigured name is refused too.
    CHECK(fixture.run({"graph", "build", "notes", "-m", "vendor"}, &out, &err) == 1);
    CHECK(err.find("vendor-CLI backend") != std::string::npos);
    CHECK(fixture.run({"graph", "build", "notes", "-m", "ghost"}, &out, &err) == 1);
    CHECK(err.find("not configured") != std::string::npos);
    // An unmetered backend named through the collection's own block.
    const Fixture pinned{"embeddings:\n  notes:\n    graph:\n      extract_backend: extractor\n",
                         true};
    pinned.ingest();
    REQUIRE(pinned.run({"graph", "build", "notes"}, &out, &err) == 0);
    CHECK(out.find("with extractor...") != std::string::npos);
    CHECK(pinned.store().graph_stats().nodes == 2);
    // The extraction role names it too: the metered default is never reached.
    const Fixture role{{}, true};
    {
        std::string config = bytes(role.config_path);
        const std::string models = "models:\n  default: paid\n";
        REQUIRE(config.starts_with(models));
        write(role.config_path,
              models + "  default_extraction: extractor\n" + config.substr(models.size()));
    }
    role.ingest();
    REQUIRE(role.run({"graph", "build", "notes"}, &out, &err) == 0);
    CHECK(role.store().graph_stats().nodes == 2);
    CHECK(role.run({"graph", "build", "nothing"}, &out, &err) == 1);
    CHECK(err.find("no graph or collection named 'nothing'") != std::string::npos);
    CHECK(fixture.run({"graph", "build", "../x"}, &out, &err) == 1);
}

TEST_CASE(
    "a clerk that never conforms counts failed chunks, leaves the file unstamped, and the "
    "next build retries it",
    "[commands][graph][failure]") {
    const Fixture fixture;
    fixture.ingest();
    std::string out;
    std::string err;
    // A dry run's failures are part of its prediction: on stdout, whole, as
    // before (CLI-M58 moves a real build's only).
    REQUIRE(fixture.run({"graph", "build", "notes", "-m", "prose", "--dry-run"}, &out, &err) == 0);
    CHECK(out.find("\na.md [chunk 0] FAILED: the extractor did not return") != std::string::npos);
    CHECK(err.find("FAILED") == std::string::npos);
    REQUIRE(fixture.run({"graph", "build", "notes", "-m", "prose"}, &out, &err) == 0);
    INFO(out << err);
    // Each failed chunk is a note on stderr (CLI-M58), never a stdout line
    // or the blank line before it; the summary still counts them.
    CHECK(out.find("FAILED") == std::string::npos);
    CHECK(out.find("\n\n") == std::string::npos);
    CHECK(err.find("apogee graph: a.md [chunk 0] FAILED: the extractor did not return") !=
          std::string::npos);
    CHECK(err.find("apogee graph: b.md [chunk 0] FAILED: the extractor did not return") !=
          std::string::npos);
    CHECK(out.find("Chunks extracted:  0 (2 failed after retry -- re-run to retry them)") !=
          std::string::npos);
    CHECK(fixture.store().source_states().empty());
    CHECK(fixture.store().graph_stats().failed_chunks == 2);
    REQUIRE(fixture.run({"graph", "stats", "notes"}, &out) == 0);
    CHECK(out.find("No graph built") != std::string::npos);
    REQUIRE(fixture.run({"graph", "build", "notes"}, &out) == 0);
    CHECK(out.find("Files extracted:   2 of 2 planned") != std::string::npos);
    CHECK(fixture.store().graph_stats().failed_chunks == 0);
}

TEST_CASE(
    "config add-graph writes the entry under the CLI's rules, and delete-graph removes "
    "only the entry",
    "[commands][graph][config]") {
    const Fixture fixture;
    fixture.ingest();
    std::string out;
    std::string err;
    const std::string before = bytes(fixture.config_path);
    // Refusals, each naming the rule.
    CHECK(fixture.run({"config", "add-graph", "notes", "--collections", "notes"}, &out, &err) == 1);
    CHECK(err.find("already a collection name") != std::string::npos);
    CHECK(fixture.run({"config", "add-graph", "work", "--collections", " , "}, &out, &err) == 1);
    CHECK(err.find("at least one member") != std::string::npos);
    CHECK(fixture.run({"config", "add-graph", "work", "--collections", "notes", "--extract-backend",
                       "ghost"},
                      &out, &err) == 1);
    CHECK(err.find("'ghost' is not configured") != std::string::npos);
    CHECK(fixture.run({"config", "add-graph", "work", "--collections", "notes", "--hops", "3"},
                      &out, &err) == 1);
    CHECK(err.find("hops must be 1 or 2") != std::string::npos);
    CHECK(fixture.run({"config", "add-graph", "../w", "--collections", "notes"}, &out, &err) == 1);
    CHECK(bytes(fixture.config_path) == before);
    // An unknown member is a warning: ingest registers it on first use.
    REQUIRE(fixture.run({"config", "add-graph", "work", "--collections", "notes, later",
                         "--extract-backend", "extractor", "--hops", "2"},
                        &out, &err) == 0);
    CHECK(err.find("member collection 'later' is not configured yet") != std::string::npos);
    CHECK(out.find("added graph 'work'") != std::string::npos);
    const std::string added = bytes(fixture.config_path);
    CHECK(added.starts_with(before));
    CHECK(
        added.ends_with("graphs:\n  work:\n    collections: [notes, later]\n"
                        "    extract_backend: extractor\n    hops: 2\n"));
    const apogee::harness::Config config = apogee::harness::load_config(fixture.config_path);
    REQUIRE(config.find_graph("work") != nullptr);
    CHECK(config.find_graph("work")->collections == std::vector<std::string>{"notes", "later"});
    // Duplicate needs --force; force replaces in place.
    CHECK(fixture.run({"config", "add-graph", "work", "--collections", "notes"}, &out, &err) == 1);
    REQUIRE(fixture.run({"config", "add-graph", "work", "--collections", "notes", "--force"}, &out,
                        &err) == 0);
    CHECK(apogee::harness::load_config(fixture.config_path).find_graph("work")->collections ==
          std::vector<std::string>{"notes"});
    // Delete leaves the database alone and is the inverse of the add.
    {
        Store built{apogee::agentloop::graph_db_path("work")};
    }
    REQUIRE(fixture.run({"config", "delete-graph", "work"}, &out, &err) == 0);
    CHECK(out.find("removed graph 'work'") != std::string::npos);
    CHECK(bytes(fixture.config_path) == before + "\ngraphs:\n");  // the header stays
    CHECK(std::filesystem::exists(apogee::agentloop::graph_db_path("work")));
    CHECK(fixture.run({"config", "delete-graph", "work"}, &out, &err) == 1);
}

TEST_CASE(
    "a named graph builds into its own database over its members, takes retrieval "
    "precedence, reports per member, shows chunks by collection, and deletes its file",
    "[commands][graph][named]") {
    const Fixture fixture;
    fixture.ingest();
    write(fixture.home.path() / "docs2" / "c.md", "Atlas was discussed at the Monday meeting.");
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"embed", "ingest", "meetings", (fixture.home.path() / "docs2").string()},
                        &out, &err) == 0);
    REQUIRE(fixture.run({"config", "add-graph", "work", "--collections", "notes,meetings,absent"},
                        &out, &err) == 0);
    // Unbuilt: stats and show say so; nothing to delete.
    REQUIRE(fixture.run({"graph", "stats", "work"}, &out, &err) == 0);
    CHECK(out.find("No graph built for \"work\"") != std::string::npos);
    CHECK(fixture.run({"graph", "show", "work", "atlas"}, &out, &err) == 1);
    CHECK(err.find("has not been built yet") != std::string::npos);
    REQUIRE(fixture.run({"graph", "delete", "work"}, &out, &err) == 0);
    CHECK(out.find("No graph to delete") != std::string::npos);
    // A dry run creates nothing -- not even the file.
    REQUIRE(fixture.run({"graph", "build", "work", "--dry-run"}, &out, &err) == 0);
    CHECK(out.find("Dry run over \"work\": 3 chunk(s)") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(apogee::agentloop::graph_db_path("work")));

    const std::string config_before = bytes(fixture.config_path);
    REQUIRE(fixture.run({"graph", "build", "work"}, &out, &err) == 0);
    INFO(out);
    CHECK(out.find("Building knowledge graph \"work\" over [notes, meetings, absent] with "
                   "extractor...") != std::string::npos);
    // The member and the entity-vector skip, each one stderr line, in that
    // order (CLI-M58).
    CHECK(out.find("has no database") == std::string::npos);
    CHECK(out.find("entity vectors skipped") == std::string::npos);
    const std::size_t member_note = err.find(
        "apogee graph: member collection \"absent\" has no database -- it contributes nothing "
        "this build.\n");
    const std::size_t skip_note = err.find("apogee graph: entity vectors skipped for \"work\" -- ");
    CHECK(member_note != std::string::npos);
    CHECK(skip_note != std::string::npos);
    CHECK(member_note < skip_note);
    CHECK(out.find("Graph build complete for \"work\":") != std::string::npos);
    CHECK(out.find("Files extracted:   3 of 3 planned") != std::string::npos);
    CHECK(out.find("Nodes upserted:    2") != std::string::npos);
    CHECK(err.find("[graph] extracting notes: ") != std::string::npos);
    CHECK(err.find("[graph] extracting meetings: ") != std::string::npos);
    // Nothing to enable: the entry is the enablement, the config untouched.
    CHECK(bytes(fixture.config_path) == config_before);
    CHECK(std::filesystem::exists(apogee::agentloop::graph_db_path("work")));
    CHECK(fixture.store().graph_stats().nodes == 0);  // the member was never written
    {
        const Store work{apogee::agentloop::graph_db_path("work")};
        CHECK(work.graph_stats().nodes == 2);
        CHECK(work.graph_stats().mentions == 6);
        CHECK(work.find_nodes("Atlas").front().mention_count == 3);
        CHECK(work.graph_meta(apogee::embedstore::kGraphMetaGraphName) == "work");
        CHECK(work.graph_members() == std::vector<std::string>{"absent", "meetings", "notes"});
    }
    REQUIRE(fixture.run({"graph", "build", "work"}, &out, &err) == 0);
    CHECK(out.find("Nothing to extract") != std::string::npos);

    REQUIRE(fixture.run({"graph", "stats", "work"}, &out, &err) == 0);
    INFO(out);
    CHECK(out.find("Knowledge graph \"work\" over [notes, meetings, absent]:") !=
          std::string::npos);
    CHECK(out.find("Nodes:     2 (system 2)") != std::string::npos);
    CHECK(out.find("Coverage:  100% of 3 chunks") != std::string::npos);
    CHECK(out.find("  Members:") != std::string::npos);
    CHECK(out.find("    notes: 4 mention(s), 2/2 chunk(s) covered") != std::string::npos);
    CHECK(out.find("    meetings: 2 mention(s), 1/1 chunk(s) covered") != std::string::npos);
    CHECK(out.find("    absent: 0 mention(s), 0/0 chunk(s) covered -- database missing") !=
          std::string::npos);
    CHECK(out.find("membership changed") == std::string::npos);

    REQUIRE(fixture.run({"graph", "show", "work", "atlas", "--chunks", "0"}, &out, &err) == 0);
    INFO(out);
    CHECK(out.find("Atlas (system) -- 3 mention(s), no vector") != std::string::npos);
    CHECK(out.find("  notes: a.md [chunk 0]") != std::string::npos);
    CHECK(out.find("  meetings: c.md [chunk 0]") != std::string::npos);

    // Retrieval precedence: a turn over notes expands through work, with
    // the named graph's section header -- one turn, one graph.
    const apogee::harness::Config config = apogee::harness::load_config(fixture.config_path);
    const apogee::harness::Harness harness{config};
    const apogee::agentloop::RagResult turn = apogee::commands::retrieve_for_collection(
        harness, config, "notes", "field probes readings", 4, "", "", {});
    CHECK(turn.chunks == 1);
    CHECK(turn.graph_entities == 1);  // Atlas, named by "readings" at hop 0
    CHECK(turn.prefix.front().content.plain_text().find("[Knowledge graph: work]") !=
          std::string::npos);

    // Membership drift is noted; a rebuild converges.
    REQUIRE(fixture.run({"config", "add-graph", "work", "--collections", "notes", "--force"}, &out,
                        &err) == 0);
    REQUIRE(fixture.run({"graph", "stats", "work"}, &out, &err) == 0);
    CHECK(out.find("membership changed since the last build (was [absent, meetings, notes])") !=
          std::string::npos);
    REQUIRE(fixture.run({"graph", "build", "work"}, &out, &err) == 0);
    CHECK(out.find("Reconciled stale rows: 2 mention(s)") != std::string::npos);
    {
        const Store work{apogee::agentloop::graph_db_path("work")};
        CHECK(work.find_nodes("Atlas").front().mention_count == 2);
    }

    REQUIRE(fixture.run({"graph", "delete", "work"}, &out, &err) == 0);
    CHECK(out.find("Deleted graph \"work\": 2 node(s)") != std::string::npos);
    CHECK(out.find("config entry is untouched") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(apogee::agentloop::graph_db_path("work")));
    CHECK(apogee::harness::load_config(fixture.config_path).find_graph("work") != nullptr);
    // A graph name without a database and not a collection: refused by name.
    REQUIRE(fixture.run({"config", "delete-graph", "work"}, &out, &err) == 0);
    CHECK(fixture.run({"graph", "stats", "work"}, &out, &err) == 1);
    CHECK(err.find("no graph or collection named 'work'") != std::string::npos);
}

TEST_CASE(
    "under a hand-made collision every subcommand resolves the graphs: entry first, and "
    "the doctor fails it",
    "[commands][graph][named][collision]") {
    const Fixture fixture{"graphs:\n  notes:\n    collections: [meetings]\n"};
    fixture.ingest();
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"graph", "stats", "notes"}, &out, &err) == 0);
    CHECK(out.find("No graph built for \"notes\"") != std::string::npos);  // the graph
    CHECK(fixture.run({"graph", "show", "notes", "atlas"}, &out, &err) == 1);
    CHECK(err.find("has not been built yet") != std::string::npos);
    REQUIRE(fixture.run({"graph", "delete", "notes"}, &out, &err) == 0);
    CHECK(out.find("No graph to delete") != std::string::npos);
    CHECK(fixture.store().chunk_count() == 2);
    CHECK(fixture.run({"check"}, &out, &err) != 0);
    CHECK(out.find("named graph: notes") != std::string::npos);
    CHECK(out.find("collides with a collection name") != std::string::npos);
}

TEST_CASE(
    "graph communities detects, summarises once, lists, skips unchanged, and the summary "
    "is a retrievable chunk",
    "[commands][graph][communities]") {
    const Fixture fixture;
    fixture.ingest();
    write(fixture.home.path() / "summarizer.json",
          script_of({"The main themes here are Atlas and the warehouse it writes to."}));
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"config", "add-backend", "summarizer", "--type", "mock", "--model-path",
                         (fixture.home.path() / "summarizer.json").string()},
                        &out, &err) == 0);
    CHECK(fixture.run({"graph", "communities", "notes"}, &out, &err) == 1);
    CHECK(err.find("no relations to cluster") != std::string::npos);
    REQUIRE(fixture.run({"graph", "build", "notes"}, &out, &err) == 0);
    REQUIRE(fixture.run({"graph", "communities", "notes", "--list"}, &out, &err) == 0);
    CHECK(out.find("No communities stored for \"notes\"") != std::string::npos);
    // Two entities: below the default size, nothing summarised, no call.
    REQUIRE(fixture.run({"graph", "communities", "notes"}, &out, &err) == 0);
    CHECK(out.find("Communities for \"notes\": 0 detected -- 0 summarised, 0 unchanged, 0 "
                   "pruned.") != std::string::npos);
    REQUIRE(fixture.run({"graph", "communities", "notes", "--min-size", "2", "-m", "summarizer"},
                        &out, &err) == 0);
    INFO(out);
    CHECK(out.find("Detecting and summarising communities for \"notes\" with summarizer...") !=
          std::string::npos);
    CHECK(out.find("1 detected -- 1 summarised, 0 unchanged, 0 pruned.") != std::string::npos);
    // No embedder: said once on stderr in the house voice (CLI-M58).
    CHECK(out.find("summary vectors skipped") == std::string::npos);
    CHECK(err.find("apogee graph: summary vectors skipped for \"notes\" -- ") != std::string::npos);
    CHECK(err.find("; summaries will be full-text searchable only.\n") != std::string::npos);
    CHECK(out.find("Community #1 -- 2 entities (top: Atlas, Vault)") != std::string::npos);
    CHECK(out.find("  The main themes here are Atlas") != std::string::npos);
    CHECK(err.find("[graph] summarising community 1/1") != std::string::npos);
    // Unchanged membership: no summariser call, the same row.
    REQUIRE(fixture.run({"graph", "communities", "notes", "--min-size", "2", "-m", "summarizer"},
                        &out, &err) == 0);
    CHECK(out.find("1 detected -- 0 summarised, 1 unchanged, 0 pruned.") != std::string::npos);
    CHECK(out.find("Community #1 -- 2 entities") != std::string::npos);  // the same row
    // The summary is an ordinary chunk: the top lexical hit for the question.
    REQUIRE(fixture.run({"embed", "query", "notes", "main themes"}, &out, &err) == 0);
    CHECK(out.find("graph://community/1") != std::string::npos);
    CHECK(fixture.store().graph_stats().communities == 1);
    REQUIRE(fixture.run({"graph", "stats", "notes"}, &out, &err) == 0);
    CHECK(out.find("Communities: 1 summarised") != std::string::npos);
    // A metered default is refused for the summariser too.
    const Fixture paid{{}, true};
    paid.ingest();
    REQUIRE(paid.run({"graph", "build", "notes", "-m", "extractor"}, &out, &err) == 0);
    CHECK(paid.run({"graph", "communities", "notes", "--min-size", "2"}, &out, &err) == 1);
    CHECK(err.find("community summary run never runs on a metered backend") != std::string::npos);
}

TEST_CASE("graph dedupe previews with --dry-run, merges on request, and is idempotent",
          "[commands][graph][dedupe]") {
    const Fixture fixture;
    fixture.ingest();
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"graph", "build", "notes"}, &out, &err) == 0);
    // No vectors: nothing is considered.
    REQUIRE(fixture.run({"graph", "dedupe", "notes", "--dry-run"}, &out, &err) == 0);
    CHECK(out.find("nothing to merge") != std::string::npos);
    CHECK(fixture.run({"graph", "dedupe", "notes", "--threshold", "0"}, &out, &err) == 1);
    {
        Store store = fixture.store();
        const std::int64_t atlas = store.find_nodes("Atlas").front().id;
        const std::int64_t vault = store.find_nodes("Vault").front().id;
        store.update_node_embedding(atlas, {1.0F, 0.0F, 0.0F});
        store.update_node_embedding(vault, {0.0F, 1.0F, 0.0F});
        const std::int64_t twin = store.upsert_node("Atlas Prime", "system", "").id;
        store.update_node_embedding(twin, {0.99F, 0.1F, 0.0F});
        (void)store.add_mention(twin, 777);  // a mention only the twin has
    }
    REQUIRE(fixture.run({"graph", "dedupe", "notes", "--dry-run"}, &out, &err) == 0);
    CHECK(out.find("Would merge into Atlas (system): Atlas Prime") != std::string::npos);
    CHECK(out.find("Dry run -- nothing was changed.") != std::string::npos);
    CHECK(fixture.store().find_nodes("Atlas Prime").size() == 1);
    REQUIRE(fixture.run({"graph", "dedupe", "notes"}, &out, &err) == 0);
    CHECK(out.find("Merged into Atlas (system): Atlas Prime") != std::string::npos);
    CHECK(out.find("1 group(s), 1 entity(ies) merged at threshold 0.92.") != std::string::npos);
    CHECK(fixture.store().find_nodes("Atlas Prime").empty());
    CHECK(fixture.store().find_nodes("Atlas").front().mention_count == 3);
    REQUIRE(fixture.run({"graph", "dedupe", "notes"}, &out, &err) == 0);
    CHECK(out.find("nothing to merge") != std::string::npos);
}

TEST_CASE("graph dedupe --output-format json prints the admin route's body, byte for byte",
          "[commands][graph][dedupe][reads][json][parity]") {
    // M31: the verb answered in prose alone, and with --output-format json
    // exited 109, while its admin twin built the very facts as JSON.
    const Fixture fixture;
    fixture.ingest();
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"graph", "build", "notes"}, &out, &err) == 0);
    const apogee::httpserver::AdminConfigContext context{.config_path = fixture.config_path};
    const auto admin = [&context](const nlohmann::json& body) {
        apogee::httpserver::HttpRequest request;
        request.method = "POST";
        request.body = body.dump();
        request.remote_address = "127.0.0.1";
        const apogee::httpserver::HttpResponse response =
            apogee::httpserver::admin_dedupe_graph(context, "notes", request);
        REQUIRE(response.status == 200);
        return response.body + "\n";
    };
    const auto cli = [&fixture](std::vector<std::string> args) {
        std::string printed;
        std::string said;
        args.insert(args.begin(), {"graph", "dedupe", "notes"});
        args.insert(args.end(), {"--output-format", "json"});
        const int code = fixture.run(args, &printed, &said);
        INFO(said);
        REQUIRE(code == 0);
        CHECK(said.empty());
        return printed;
    };

    // No vectors: the vector pass skipped, and said, on both.
    const std::string skipped = cli({"--dry-run"});
    CHECK(skipped == admin({{"dry_run", true}}));
    CHECK(nlohmann::json::parse(skipped).contains("prose_skipped"));

    {
        Store store = fixture.store();
        const std::int64_t atlas = store.find_nodes("Atlas").front().id;
        const std::int64_t vault = store.find_nodes("Vault").front().id;
        store.update_node_embedding(atlas, {1.0F, 0.0F, 0.0F});
        store.update_node_embedding(vault, {0.0F, 1.0F, 0.0F});
        const std::int64_t twin = store.upsert_node("Atlas Prime", "system", "").id;
        store.update_node_embedding(twin, {0.99F, 0.1F, 0.0F});
    }
    // The dry run, at the default threshold and at one given.
    const std::string preview = cli({"--dry-run"});
    CHECK(preview == admin({{"dry_run", true}}));
    CHECK(cli({"--dry-run", "--threshold", "0.9"}) ==
          admin({{"dry_run", true}, {"threshold", 0.9}}));
    CHECK(nlohmann::json::parse(preview) == nlohmann::json::parse(R"({
        "groups": [{"kept": "Atlas", "kept_type": "system", "merged": ["Atlas Prime"]}],
        "merged_nodes": 1, "threshold": 0.92, "dry_run": true,
        "code_entities": 0, "code_identity_merges": 0, "vectors_cleared": 0})"));
    CHECK(fixture.store().find_nodes("Atlas Prime").size() == 1);

    // The merge: what the preview said, done -- and then nothing left, on both.
    nlohmann::json merged = nlohmann::json::parse(cli({}));
    CHECK(merged.at("dry_run") == false);
    merged["dry_run"] = true;
    CHECK(merged == nlohmann::json::parse(preview));
    CHECK(fixture.store().find_nodes("Atlas Prime").empty());
    const std::string again = cli({});
    CHECK(again == admin(nlohmann::json::object()));
    CHECK(nlohmann::json::parse(again).at("merged_nodes") == 0);

    // A refusal prints no document: the threshold, and an unbuilt graph.
    CHECK(fixture.run({"graph", "dedupe", "notes", "--threshold", "0", "--output-format", "json"},
                      &out, &err) == 1);
    CHECK(out.empty());
    CHECK(fixture.run({"graph", "dedupe", "nowhere", "--output-format", "json"}, &out, &err) != 0);
    CHECK(out.empty());
}

TEST_CASE(
    "embed ingest --graph builds the covering graph after a successful ingest, and never "
    "after a failed one",
    "[commands][graph][ingest]") {
    const Fixture fixture;
    std::string out;
    std::string err;
    // A failed ingest never chains: nothing to build from.
    CHECK(fixture.run(
              {"embed", "ingest", "notes", (fixture.home.path() / "nowhere").string(), "--graph"},
              &out, &err) == 1);
    CHECK(out.find("Graph build") == std::string::npos);
    CHECK(err.find("apogee graph") == std::string::npos);  // no build was even attempted
    // The collection's own graph, in one command.
    REQUIRE(fixture.run(
                {"embed", "ingest", "notes", (fixture.home.path() / "docs").string(), "--graph"},
                &out, &err) == 0);
    INFO(out);
    CHECK(out.find("2 file(s), 2 chunk(s)") != std::string::npos);
    CHECK(out.find("registered 'notes'") != std::string::npos);
    CHECK(out.find("Graph build complete for \"notes\":") != std::string::npos);
    CHECK(out.find("graph.enabled set on 'notes'") != std::string::npos);
    CHECK(fixture.store().graph_stats().nodes == 2);
    // A named graph listing the collection is the chain's target, built
    // or not -- the first chained build is what creates it.
    REQUIRE(fixture.run({"config", "add-graph", "work", "--collections", "notes"}, &out, &err) ==
            0);
    REQUIRE(fixture.run(
                {"embed", "ingest", "notes", (fixture.home.path() / "docs").string(), "--graph"},
                &out, &err) == 0);
    INFO(out);
    CHECK(out.find("Building knowledge graph \"work\" over [notes]") != std::string::npos);
    CHECK(out.find("Graph build complete for \"work\":") != std::string::npos);
    CHECK(std::filesystem::exists(apogee::agentloop::graph_db_path("work")));
}

TEST_CASE("embed ingest --graph --quiet carries the silence into the build it chains",
          "[commands][graph][ingest][busy]") {
    // M1: --quiet means no progress at all -- the ingest's own line, the
    // chained build's line on a terminal, and its per-chunk lines on a pipe.
    // What happened is still said.
    const Fixture fixture;
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"embed", "ingest", "notes", (fixture.home.path() / "docs").string(),
                         "--graph", "--quiet"},
                        &out, &err) == 0);
    INFO(out);
    INFO(err);
    CHECK(out.find("Graph build complete for \"notes\":") != std::string::npos);
    CHECK(err.find("[graph] extracting") == std::string::npos);
    CHECK(err.find("\033[2K") == std::string::npos);
}

TEST_CASE("graph dedupe refuses a threshold that is not a finite number above 0 and at most 1",
          "[commands][graph][dedupe][57t]") {
    const Fixture fixture;
    fixture.ingest();
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"graph", "build", "notes"}, &out, &err) == 0);
    for (const std::string threshold : {"nan", "NaN", "inf", "-nan", "-inf"}) {
        for (const bool json : {false, true}) {
            INFO(threshold << (json ? " json" : " text"));
            std::vector<std::string> args{"graph",       "dedupe",  "notes",
                                          "--threshold", threshold, "--dry-run"};
            if (json) {
                args.insert(args.end(), {"--output-format", "json"});
            }
            CHECK(fixture.run(args, &out, &err) == 1);
            CHECK(out.empty());
            CHECK(err.find("--threshold must be in (0, 1]") != std::string::npos);
        }
    }
    // And without --dry-run: refused, never a merge pass.
    CHECK(fixture.run({"graph", "dedupe", "notes", "--threshold", "nan"}, &out, &err) == 1);
    CHECK(out.empty());
}

TEST_CASE("graph dedupe says how many survivors lost their vector to a merged description",
          "[commands][graph][dedupe][57t]") {
    const Fixture fixture;
    fixture.ingest();
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"graph", "build", "notes"}, &out, &err) == 0);
    {
        Store store = fixture.store();
        const std::int64_t ledger = store.upsert_node("Ledger", "system", "").id;
        const std::int64_t twin = store.upsert_node("Ledger Book", "system", "the record").id;
        (void)store.add_mention(ledger, 777);
        (void)store.add_mention(twin, 778);
        store.update_node_embedding(ledger, {0.0F, 0.0F, 1.0F});
        store.update_node_embedding(twin, {0.0F, 0.05F, 1.0F});
    }
    REQUIRE(fixture.run({"graph", "dedupe", "notes"}, &out, &err) == 0);
    INFO(out);
    CHECK(out.find("1 survivor(s) took a merged description and lost their vector") !=
          std::string::npos);
    CHECK(out.find("`apogee graph build notes` embeds them again") != std::string::npos);
    CHECK(fixture.store().nodes_without_vectors().size() >= 1);
}

TEST_CASE("graph delete of a named graph is refused while a build holds its lock",
          "[commands][graph][delete][lock][57t]") {
    const Fixture fixture;
    fixture.ingest();
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"config", "add-graph", "work", "--collections", "notes"}, &out, &err) ==
            0);
    REQUIRE(fixture.run({"graph", "build", "work"}, &out, &err) == 0);
    const std::filesystem::path db = apogee::agentloop::graph_db_path("work");
    REQUIRE(std::filesystem::exists(db));
    {
        // A build in another process holds the lock: the delete is refused,
        // at once, and the graph is intact.
        apogee::platform::FileLock::Refusal refusal;
        const std::optional<apogee::platform::FileLock> building =
            apogee::platform::FileLock::acquire(apogee::commands::graph_build_lock_path(db),
                                                std::chrono::milliseconds{0}, refusal);
        REQUIRE(building.has_value());
        const auto started = std::chrono::steady_clock::now();
        CHECK(fixture.run({"graph", "delete", "work"}, &out, &err) == 1);
        CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds{1});
        CHECK(out.empty());
        CHECK(err.find("a build of \"work\" is running -- stop it, or wait for it, then delete") !=
              std::string::npos);
        CHECK(std::filesystem::exists(db));
        REQUIRE(fixture.run({"graph", "stats", "work"}, &out, &err) == 0);
        CHECK(out.find("No graph built") == std::string::npos);

        // And a build that finds the lock taken -- a delete holding it --
        // waits briefly, then refuses rather than building into the file.
        CHECK(fixture.run({"graph", "build", "work"}, &out, &err) == 1);
        CHECK(err.find("another build or a delete of \"work\" is running") != std::string::npos);
        CHECK(out.find("Graph build complete") == std::string::npos);
    }
    // Let go: the delete goes through, and the lock file left beside it is
    // nothing a read takes for a graph.
    REQUIRE(fixture.run({"graph", "delete", "work"}, &out, &err) == 0);
    CHECK(out.find("Deleted graph \"work\"") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(db));
    REQUIRE(fixture.run({"graph", "stats", "work"}, &out, &err) == 0);
    CHECK(out.find("No graph built for \"work\"") != std::string::npos);
}

namespace {

/// How many times `needle` appears in `text`.
[[nodiscard]] std::size_t count_of(const std::string& text, std::string_view needle) {
    std::size_t count = 0;
    for (std::size_t at = text.find(needle); at != std::string::npos;
         at = text.find(needle, at + needle.size())) {
        ++count;
    }
    return count;
}

/// The last line of `text` that is not empty.
[[nodiscard]] std::string last_line(const std::string& text) {
    std::string last;
    std::istringstream in{text};
    for (std::string line; std::getline(in, line);) {
        if (!line.empty()) {
            last = line;
        }
    }
    return last;
}

}  // namespace

TEST_CASE(
    "the entity-vector skip is one stderr line in the house voice for a collection, a named "
    "graph and an ingest's --graph, under -q too",
    "[commands][graph][notes][M58]") {
    // CLI-M58: the skip was stdout's first line (c-g5, c-f1), after the
    // member line (g6) and after the ingest's lines (e3), with stderr empty.
    const Fixture fixture;
    fixture.ingest();
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"graph", "build", "notes", "-q"}, &out, &err) == 0);
    INFO(out << err);
    // -q silences progress, never a note: the one stderr line is the note.
    CHECK(err ==
          "apogee graph: entity vectors skipped for \"notes\" -- backend 'extractor' cannot "
          "embed; entity search will be full-text only.\n");
    CHECK(out.find("entity vectors skipped") == std::string::npos);
    CHECK(out.starts_with("Building the knowledge graph for \"notes\" with extractor...\n"));

    // A named graph: the member without a database, then the skip.
    REQUIRE(fixture.run({"config", "add-graph", "mix", "--collections", "notes,ghost"}, &out,
                        &err) == 0);
    REQUIRE(fixture.run({"graph", "build", "mix", "-q"}, &out, &err) == 0);
    CHECK(err ==
          "apogee graph: member collection \"ghost\" has no database -- it contributes nothing "
          "this build.\n"
          "apogee graph: entity vectors skipped for \"mix\" -- backend 'extractor' cannot embed; "
          "entity search will be full-text only.\n");
    CHECK(out.find("has no database") == std::string::npos);
    CHECK(out.find("entity vectors skipped") == std::string::npos);

    // An ingest's --graph says it as the producer, `graph`, after its own
    // lines.
    REQUIRE(fixture.run({"embed", "ingest", "fresh", (fixture.home.path() / "docs").string(),
                         "--graph", "-q"},
                        &out, &err) == 0);
    CHECK(count_of(err, "apogee graph: entity vectors skipped for \"fresh\" -- ") == 1);
    CHECK(out.find("entity vectors skipped") == std::string::npos);
    CHECK(out.find("Graph build complete for \"fresh\":") != std::string::npos);
}

TEST_CASE(
    "a gone or empty source tree and a member without a database are said once on stderr, and "
    "the code-only outcome stays on stdout",
    "[commands][graph][code][notes][M58]") {
    // CLI-M58: a gone tree was a stdout `[graph]` line (c-g1, c-g2), said
    // twice in two voices under --source (c-g3); a member without a database
    // was a stderr warning and a stdout line (c-n1); an empty tree a stdout
    // line (g4).
    const Fixture fixture;
    const std::filesystem::path src = fixture.home.path() / "src";
    const std::filesystem::path src2 = fixture.home.path() / "src2";
    const std::filesystem::path src3 = fixture.home.path() / "src3";
    write(src / "app.py", "def run():\n    return 1\n");
    write(src2 / "lib.py", "def helper():\n    return 2\n");
    write(src3 / "tool.py", "def tool():\n    return 3\n");
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"graph", "build", "--source", src.string(), "--source", src2.string(),
                         "--graph", "code", "-q"},
                        &out, &err) == 0);
    std::string gone;
    {
        const apogee::harness::Config config = apogee::harness::load_config(fixture.config_path);
        REQUIRE(config.find_graph("code") != nullptr);
        REQUIRE(config.find_graph("code")->sources.size() == 2);
        gone = config.find_graph("code")->sources.at(1);
    }
    std::filesystem::rename(src2, fixture.home.path() / "src2-gone");
    const std::string gone_note = "apogee graph: source tree " + gone +
                                  " is not a directory -- it contributes nothing, and what it "
                                  "contributed is forgotten.\n";

    // `graph update` and a plain build: one stderr line, stdout without it.
    REQUIRE(fixture.run({"graph", "update", "code", "-q"}, &out, &err) == 0);
    INFO(out << err);
    CHECK(err == gone_note);
    CHECK(out.find("source tree") == std::string::npos);
    REQUIRE(fixture.run({"graph", "build", "code", "-q"}, &out, &err) == 0);
    CHECK(err == gone_note);
    CHECK(out.find("source tree") == std::string::npos);

    // --source with the tree still gone: said once, never again as the
    // validation's `warning: source tree '...' is not a directory`.
    REQUIRE(fixture.run({"graph", "build", "--source", src3.string(), "--graph", "code", "-q"},
                        &out, &err) == 0);
    CHECK(err == gone_note);
    CHECK(out.find("is not a directory") == std::string::npos);

    // A member with no database and no entry, built with --source: one line
    // about it, and stdout's last line the outcome with its tag dropped.
    REQUIRE(fixture.run({"config", "add-graph", "ghosty", "--collections", "ghost"}, &out, &err) ==
            0);
    // config add-graph keeps its warning: nothing after it says the fact.
    CHECK(err.find("apogee config: warning: member collection 'ghost' is not configured yet") !=
          std::string::npos);
    REQUIRE(fixture.run({"graph", "build", "ghosty", "--source", src3.string(), "-q"}, &out,
                        &err) == 0);
    CHECK(err ==
          "apogee graph: member collection \"ghost\" has no database -- it contributes nothing "
          "this build.\n");
    CHECK(last_line(out) ==
          "No member collection of \"ghosty\" has any data yet -- only its code was built.");
    CHECK(out.find("[graph]") == std::string::npos);

    // An empty tree: on stderr, not stdout.
    std::filesystem::create_directories(fixture.home.path() / "empty");
    REQUIRE(fixture.run({"graph", "build", "--source", (fixture.home.path() / "empty").string(),
                         "--graph", "eg"},
                        &out, &err) == 0);
    std::string empty;
    {
        const apogee::harness::Config config = apogee::harness::load_config(fixture.config_path);
        REQUIRE(config.find_graph("eg") != nullptr);
        empty = config.find_graph("eg")->sources.at(0);
    }
    CHECK(out.find("offers no file to read") == std::string::npos);
    CHECK(count_of(err, "apogee graph: source tree ") == 1);
    CHECK(err.find("apogee graph: source tree " + empty +
                   " offers no file to read -- inside a git repository, only what git tracks or "
                   "does not ignore is read.\n") != std::string::npos);
}

namespace {

/// `graph stats <name> --output-format json`'s document, for a row of `graph
/// list` to be held to.
[[nodiscard]] nlohmann::json stats_of(const Fixture& fixture, const std::string& name) {
    std::string out;
    std::string err;
    INFO(err);
    REQUIRE(fixture.run({"graph", "stats", name, "--output-format", "json"}, &out, &err) == 0);
    return nlohmann::json::parse(out);
}

}  // namespace

TEST_CASE(
    "graph list names every named graph as configured, then each collection holding a graph, "
    "in text and in JSON",
    "[commands][graph][list][58b]") {
    // 58b: Claude could not find a named graph -- `graph list` answered `A
    // subcommand is required`. One document, each graph with its kind, so
    // graph_query's graph and collection arguments can be filled from it.
    const Fixture fixture{"graphs:\n  idle:\n    collections: [notes]\n"};
    std::string out;
    std::string err;
    // Nothing built yet: the configured graph is listed, not built.
    REQUIRE(fixture.run({"graph", "list", "--output-format", "json"}, &out, &err) == 0);
    INFO(out << err);
    {
        const nlohmann::json empty = nlohmann::json::parse(out);
        CHECK(empty["object"] == "list");
        REQUIRE(empty["data"].size() == 1);
        CHECK(empty["data"][0]["name"] == "idle");
        CHECK(empty["data"][0]["built"] == false);
    }

    fixture.ingest();
    REQUIRE(fixture.run({"graph", "build", "notes", "-q"}, &out, &err) == 0);
    // A collection with no graph of its own is not a graph.
    REQUIRE(fixture.run({"embed", "ingest", "plain", (fixture.home.path() / "docs").string()}, &out,
                        &err) == 0);
    // A code graph, model-free: the spike's `shop`.
    write(fixture.home.path() / "shop" / "store.py",
          "class Store:\n    def charge(self, amount):\n        return amount\n");
    write(fixture.home.path() / "shop" / "app.py",
          "from store import Store\n\n\ndef checkout():\n    return Store().charge(5)\n");
    REQUIRE(fixture.run({"graph", "build", "--source", (fixture.home.path() / "shop").string(),
                         "--graph", "shop", "-q"},
                        &out, &err) == 0);

    REQUIRE(fixture.run({"graph", "list", "--output-format", "json"}, &out, &err) == 0);
    CHECK(err.empty());
    // One line, the one encoder every read writes through.
    CHECK(out.find('\n') == out.size() - 1);
    const nlohmann::json document = nlohmann::json::parse(out);
    CHECK(document["object"] == "list");
    const nlohmann::json& data = document["data"];
    std::vector<std::string> names;
    for (const nlohmann::json& row : data) {
        names.push_back(row["name"].get<std::string>());
    }
    // The named graphs in the config's order, then the collections.
    CHECK(names == std::vector<std::string>{"idle", "shop", "notes"});

    const apogee::harness::Config config = apogee::harness::load_config(fixture.config_path);
    const nlohmann::json& idle = data[0];
    CHECK(idle["kind"] == "named");
    CHECK(idle["built"] == false);
    CHECK(idle["collections"] == nlohmann::json::array({"notes"}));
    CHECK(idle["sources"] == nlohmann::json::array());
    CHECK(idle["nodes"] == 0);
    CHECK(idle["edges"] == 0);
    CHECK(idle["last_build"].is_null());

    const nlohmann::json& shop = data[1];
    CHECK(shop["kind"] == "named");
    CHECK(shop["built"] == true);
    CHECK(shop["collections"] == nlohmann::json::array());
    CHECK(shop["sources"] == nlohmann::json(config.find_graph("shop")->sources));
    const nlohmann::json& notes = data[2];
    CHECK(notes["kind"] == "collection");
    CHECK(notes["built"] == true);
    CHECK_FALSE(notes.contains("collections"));
    CHECK_FALSE(notes.contains("sources"));
    // Each row's counts are its stats' own, and its last build the newest
    // extraction its store recorded.
    for (const nlohmann::json* row : {&shop, &notes}) {
        const nlohmann::json stats = stats_of(fixture, (*row)["name"].get<std::string>());
        CHECK((*row)["nodes"] == stats["nodes"]);
        CHECK((*row)["edges"] == stats["edges"]);
        CHECK((*row)["nodes"].get<std::int64_t>() > 0);
    }
    CHECK(notes["last_build"] == fixture.store().last_extracted_at());
    CHECK(shop["last_build"] ==
          Store{apogee::agentloop::graph_db_path("shop")}.last_extracted_at());
    CHECK_FALSE(shop["last_build"].get<std::string>().empty());

    // The text: a line a graph, the same three in the same order.
    REQUIRE(fixture.run({"graph", "list"}, &out, &err) == 0);
    CHECK(err.empty());
    const std::string shop_line = "shop  named  " + shop["nodes"].dump() + " node(s), " +
                                  shop["edges"].dump() + " edge(s), last built " +
                                  shop["last_build"].get<std::string>() +
                                  " (source tree(s) [shop])\n";
    const std::string notes_line = "notes  collection  " + notes["nodes"].dump() + " node(s), " +
                                   notes["edges"].dump() + " edge(s), last built " +
                                   notes["last_build"].get<std::string>() + "\n";
    CHECK(out == "idle  named  not built (over [notes]) -- run: apogee graph build idle\n" +
                     shop_line + notes_line);
}

TEST_CASE("graph list with no graph says how to build one, and a store it cannot read says why",
          "[commands][graph][list][58b]") {
    const Fixture fixture;
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"graph", "list"}, &out, &err) == 0);
    CHECK(out ==
          "no graph yet -- 'apogee graph build <collection>' builds one over a collection\n");
    REQUIRE(fixture.run({"graph", "list", "--output-format", "json"}, &out, &err) == 0);
    CHECK(out == "{\"data\":[],\"object\":\"list\"}\n");

    // A named graph whose database is not one: its row says why, and the
    // rest of the list is still read.
    REQUIRE(fixture.run({"config", "add-graph", "broken", "--collections", "notes"}, &out, &err) ==
            0);
    write(apogee::agentloop::graph_db_path("broken"), "this is not a database");
    fixture.ingest();
    REQUIRE(fixture.run({"graph", "build", "notes", "-q"}, &out, &err) == 0);
    REQUIRE(fixture.run({"graph", "list", "--output-format", "json"}, &out, &err) == 0);
    const nlohmann::json data = nlohmann::json::parse(out)["data"];
    REQUIRE(data.size() == 2);
    CHECK(data[0]["name"] == "broken");
    CHECK(data[0]["built"] == false);
    CHECK_FALSE(data[0]["error"].get<std::string>().empty());
    CHECK(data[1]["name"] == "notes");
    CHECK_FALSE(data[1].contains("error"));
    REQUIRE(fixture.run({"graph", "list"}, &out, &err) == 0);
    CHECK(out.starts_with("broken  named  (unreadable: " + data[0]["error"].get<std::string>() +
                          ")\n"));

    // A config that will not load is refused in its own words, as stats is.
    write(fixture.config_path, "backends: [this is not\n");
    CHECK(fixture.run({"graph", "list"}, &out, &err) == 1);
    CHECK(out.empty());
    CHECK(err.starts_with("apogee graph: "));
}

TEST_CASE("graph list completes as a verb of graph, its format as every read's",
          "[commands][graph][list][completion][58b]") {
    const Fixture fixture;
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"__complete", "graph", ""}, &out, &err) == 0);
    CHECK(out.find("list\n") != std::string::npos);
    REQUIRE(fixture.run({"__complete", "graph", "li"}, &out, &err) == 0);
    CHECK(out == "list\n");
    REQUIRE(fixture.run({"__complete", "graph", "list", "--output-format", ""}, &out, &err) == 0);
    CHECK(out == "text\njson\n");
    REQUIRE(fixture.run({"graph", "--help"}, &out, &err) == 0);
    CHECK(out.find("list") != std::string::npos);
}

namespace {

/// The lines of `text` that `before` does not have, in order.
[[nodiscard]] std::vector<std::string> lines_added(const std::string& before,
                                                   const std::string& after) {
    std::vector<std::string> had;
    std::istringstream in_before{before};
    for (std::string line; std::getline(in_before, line);) {
        had.push_back(line);
    }
    std::vector<std::string> added;
    std::istringstream in_after{after};
    for (std::string line; std::getline(in_after, line);) {
        if (const auto at = std::ranges::find(had, line); at != had.end()) {
            had.erase(at);
        } else {
            added.push_back(line);
        }
    }
    return added;
}

}  // namespace

TEST_CASE(
    "graph build --source finds a tree the config spells by hand, keeps its spelling, and still "
    "refuses another folder of the same name",
    "[commands][graph][sources][M66]") {
    // CLI-M66, the probe's reproduction: an entry spelling its tree with a
    // trailing `/`, a `.` or a `..` made `graph build shop --source <dir>`
    // add the folder again and refuse two trees named `project`, exit 1.
    const Fixture fixture;
    const std::filesystem::path home = fixture.home.path();
    const std::filesystem::path project = home / "project";
    write(project / "store.py",
          "class Store:\n    def charge(self, amount):\n        return amount\n");
    write(project / "app.py",
          "from store import Store\n\n\ndef checkout():\n    return Store().charge(5)\n");
    std::filesystem::create_directories(home / "x");
    const std::string base = bytes(fixture.config_path);
    const std::string sep{std::filesystem::path::preferred_separator};
    const auto with_tree = [&](const std::string& spelled) {
        const std::string config =
            base + "graphs:\n  shop:\n    sources:\n      - " + spelled + "\n";
        write(fixture.config_path, config);
        return config;
    };

    for (const std::string& spelled :
         {project.string() + sep, home.string() + sep + "." + sep + "project",
          home.string() + sep + "x" + sep + ".." + sep + "project"}) {
        INFO(spelled);
        std::string out;
        std::string err;
        const std::string config = with_tree(spelled);
        CHECK(fixture.run({"graph", "build", "shop", "--source", project.string(), "-q"}, &out,
                          &err) == 0);
        INFO(out << err);
        CHECK(err.find("two source trees") == std::string::npos);
        // Found as listed: nothing added, and nothing else asked -- the
        // config's bytes are unchanged.
        CHECK(bytes(fixture.config_path) == config);
        CHECK(out.find("parses source tree") == std::string::npos);
    }

    SECTION("--mcp-serve update writes its one line and keeps the tree's spelling") {
        const std::string spelled = project.string() + sep;
        const std::string config = with_tree(spelled);
        std::string out;
        std::string err;
        REQUIRE(fixture.run({"graph", "build", "shop", "--source", project.string(), "--mcp-serve",
                             "update", "-q"},
                            &out, &err) == 0);
        INFO(out << err);
        const std::string after = bytes(fixture.config_path);
        CHECK(lines_added(config, after) == std::vector<std::string>{"    mcp_serve: [update]"});
        const apogee::harness::Config loaded = apogee::harness::load_config(fixture.config_path);
        CHECK(loaded.find_graph("shop")->sources == std::vector<std::string>{spelled});
        CHECK(loaded.find_graph("shop")->mcp_serve == std::vector<std::string>{"update"});
    }

    SECTION("--lang python writes the grammar and keeps the tree's spelling") {
        const std::string spelled = home.string() + sep + "." + sep + "project";
        (void)with_tree(spelled);
        std::string out;
        std::string err;
        REQUIRE(fixture.run({"graph", "build", "shop", "--source", project.string(), "--lang",
                             "python", "-q"},
                            &out, &err) == 0);
        INFO(out << err);
        const apogee::harness::Config loaded = apogee::harness::load_config(fixture.config_path);
        CHECK(loaded.find_graph("shop")->sources == std::vector<std::string>{spelled});
        CHECK(loaded.find_graph("shop")->languages == std::vector<std::string>{"python"});
    }

    SECTION("another folder named project is still another tree, refused in today's words") {
        const std::filesystem::path other = home / "else" / "project";
        write(other / "main.py", "def main():\n    return 0\n");
        const std::string config = with_tree(project.string());
        std::string out;
        std::string err;
        CHECK(fixture.run({"graph", "build", "shop", "--source", other.string(), "-q"}, &out,
                          &err) == 1);
        CHECK(err.find("apogee graph: two source trees are both named 'project' -- a graph's "
                       "trees need distinct directory names") != std::string::npos);
        CHECK(bytes(fixture.config_path) == config);
    }
}
