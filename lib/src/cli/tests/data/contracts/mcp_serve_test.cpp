#include "contracts/mcp_serve.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <span>
#include <string>
#include <vector>

#include "contracts/config.h"
#include "contracts/config_edit.h"
#include "contracts/errors.h"

/// The calls `apogee mcp serve` may make (54b) as data: the table, the
/// loader's refusal, the editor's list in both formats, the rule's one
/// wording, and the bound.
namespace {

using Catch::Matchers::ContainsSubstring;

/// The message a config that should not load fails with.
std::string load_failure(const std::string& text) {
    try {
        (void)apogee::harness::parse_config(text, "<test>");
    } catch (const apogee::harness::ConfigError& e) {
        return e.what();
    }
    return "loaded";
}

}  // namespace

TEST_CASE("complete is the one call a backend can list for mcp serve", "[mcp-serve][contracts]") {
    CHECK(std::vector<std::string_view>(apogee::harness::mcp_serve_tool_names().begin(),
                                        apogee::harness::mcp_serve_tool_names().end()) ==
          std::vector<std::string_view>{"complete"});
    CHECK(apogee::harness::mcp_serve_refusal({}).empty());
    CHECK(apogee::harness::mcp_serve_refusal({"complete"}).empty());
    CHECK(apogee::harness::mcp_serve_refusal({"complete", "chat"}) ==
          "'chat' is not a call apogee mcp serve makes (known: complete)");
}

TEST_CASE("an entry's mcp_serve loads once per name, absent is empty, and an unknown name fails",
          "[mcp-serve][contracts][config]") {
    const apogee::harness::Config config = apogee::harness::parse_config(
        "backends:\n  local:\n    type: mock\n    mcp_serve: [complete, complete]\n", "<test>");
    CHECK(config.find_backend("local")->mcp_serve == std::vector<std::string>{"complete"});
    // Nothing served without the line: the default is consent withheld.
    CHECK(apogee::harness::parse_config("backends:\n  local:\n    type: mock\n", "<test>")
              .find_backend("local")
              ->mcp_serve.empty());
    CHECK_THAT(load_failure("backends:\n  local:\n    type: mock\n    mcp_serve: [chat]\n"),
               ContainsSubstring("backends.local.mcp_serve: 'chat' is not a call apogee mcp "
                                 "serve makes (known: complete)"));
    CHECK_THAT(load_failure("backends:\n  local:\n    type: mock\n    mcp_serve: complete\n"),
               ContainsSubstring("expected a list of strings"));
    // Never a type list at load: whether an entry may serve is its
    // provider's word, asked by the editor and the server.
    CHECK(apogee::harness::parse_config(
              "backends:\n  claude:\n    type: anthropic\n    mcp_serve: [complete]\n", "<test>")
              .find_backend("claude")
              ->mcp_serve == std::vector<std::string>{"complete"});

    const apogee::harness::Config jsonc = apogee::harness::parse_config(
        R"({"backends": {"local": {"type": "mock", "mcp_serve": ["complete"]}}})", "<test>");
    CHECK(jsonc.find_backend("local")->mcp_serve == std::vector<std::string>{"complete"});
}

TEST_CASE("the editor writes mcp_serve as a list, in place, in both formats",
          "[mcp-serve][contracts][config_edit]") {
    constexpr std::string_view kYaml =
        "backends:\n  local:\n    type: llamacpp   # on this machine\n    model_path: /m.gguf\n";
    const std::string set =
        apogee::harness::set_backend_field(kYaml, "local", "mcp_serve", "complete");
    CHECK(set ==
          "backends:\n  local:\n    type: llamacpp   # on this machine\n"
          "    mcp_serve: [complete]\n    model_path: /m.gguf\n");
    CHECK(apogee::harness::parse_config(set, "<test>").find_backend("local")->mcp_serve ==
          std::vector<std::string>{"complete"});
    // Cleared, the line goes and the file is as it was.
    CHECK(apogee::harness::set_backend_field(set, "local", "mcp_serve", "") == kYaml);
    // A value that is no list of names is refused, naming the field.
    CHECK_THROWS_WITH(
        apogee::harness::set_backend_field(kYaml, "local", "mcp_serve", "com plete"),
        "mcp_serve: 'com plete' is not a comma-separated list of tool names (e.g. complete)");
    // A name it cannot run is refused by the edit's own re-parse.
    CHECK_THAT(
        load_failure(apogee::harness::set_backend_field(kYaml, "local", "mcp_serve", "chat")),
        ContainsSubstring("'chat' is not a call apogee mcp serve makes"));

    const std::string jsonc =
        "{\n  // mine\n  \"backends\": {\n    \"local\": {\n      \"type\": \"mock\"\n    "
        "}\n  }\n}\n";
    const std::string edited =
        apogee::harness::set_backend_field(jsonc, "local", "mcp_serve", "complete");
    CHECK_THAT(edited, ContainsSubstring("// mine"));
    CHECK_THAT(edited, ContainsSubstring(R"("mcp_serve": ["complete"])"));
    CHECK(apogee::harness::parse_config(edited, "<test>").find_backend("local")->mcp_serve ==
          std::vector<std::string>{"complete"});
}

TEST_CASE("the eligibility rule is said in one wording, naming why", "[mcp-serve][contracts]") {
    CHECK(apogee::harness::mcp_serve_ineligible("cloud", {"complete"}, true, "") ==
          "'cloud' cannot serve complete: its provider bills each call -- a served call runs on "
          "another host's initiative, so only a backend local and unmetered by its own "
          "provider's word may serve one");
    CHECK(apogee::harness::mcp_serve_ineligible("odd", {"complete"}, true, "no key is set") ==
          "'odd' cannot serve complete: whether its provider bills each call could not be asked "
          "(no key is set), and unknown counts as billed -- a served call runs on another "
          "host's initiative, so only a backend local and unmetered by its own provider's word "
          "may serve one");
}

TEST_CASE("a served call's bound is 1024 tokens, or the entry's own when lower",
          "[mcp-serve][contracts]") {
    CHECK(apogee::harness::kServedMaxTokens == 1024);
    CHECK(apogee::harness::served_max_tokens(std::nullopt) == 1024);
    CHECK(apogee::harness::served_max_tokens(256) == 256);
    // Never raised by the entry: the bound is the served one.
    CHECK(apogee::harness::served_max_tokens(8192) == 1024);
    CHECK(apogee::harness::served_max_tokens(0) == 1024);
}

// ---- 58d: the refreshes a graph or a collection may list --------------------

TEST_CASE("a graph lists update and a collection ingest, each table its own",
          "[mcp-serve][contracts][58d]") {
    const auto words = [](std::span<const std::string_view> names) {
        return std::vector<std::string_view>(names.begin(), names.end());
    };
    CHECK(words(apogee::harness::mcp_serve_graph_names()) ==
          std::vector<std::string_view>{"update"});
    CHECK(words(apogee::harness::mcp_serve_collection_names()) ==
          std::vector<std::string_view>{"ingest"});
    // The backend's table is as it was: a refresh is never a backend's call.
    CHECK(words(apogee::harness::mcp_serve_tool_names()) ==
          std::vector<std::string_view>{"complete"});
    CHECK(apogee::harness::mcp_serve_refusal({"update"}) ==
          "'update' is not a call apogee mcp serve makes (known: complete)");
    CHECK(apogee::harness::mcp_serve_graph_refusal({}).empty());
    CHECK(apogee::harness::mcp_serve_graph_refusal({"update"}).empty());
    CHECK(apogee::harness::mcp_serve_graph_refusal({"update", "ingest"}) ==
          "'ingest' is not a call apogee mcp serve makes on a graph (known: update)");
    CHECK(apogee::harness::mcp_serve_collection_refusal({"ingest"}).empty());
    CHECK(apogee::harness::mcp_serve_collection_refusal({"complete"}) ==
          "'complete' is not a call apogee mcp serve makes on a collection (known: ingest)");
}

TEST_CASE("a graph's and a collection's mcp_serve load once per name, in YAML and JSONC",
          "[mcp-serve][contracts][config][58d]") {
    const apogee::harness::Config config = apogee::harness::parse_config(
        "embeddings:\n  notes:\n    chunk_size: 512\n    mcp_serve: [ingest, ingest]\n"
        "graphs:\n  shop:\n    sources: [/src/shop]\n    mcp_serve: [update, update]\n",
        "<test>");
    CHECK(config.find_graph("shop")->mcp_serve == std::vector<std::string>{"update"});
    CHECK(config.find_embedding("notes")->mcp_serve == std::vector<std::string>{"ingest"});
    // Consent withheld by default: no line, no refresh.
    const apogee::harness::Config bare = apogee::harness::parse_config(
        "embeddings:\n  notes:\n    chunk_size: 512\ngraphs:\n  shop:\n    sources: [/s]\n",
        "<test>");
    CHECK(bare.find_graph("shop")->mcp_serve.empty());
    CHECK(bare.find_embedding("notes")->mcp_serve.empty());
    CHECK_THAT(load_failure("graphs:\n  shop:\n    sources: [/s]\n    mcp_serve: [complete]\n"),
               ContainsSubstring("graphs.shop.mcp_serve: 'complete' is not a call apogee mcp "
                                 "serve makes on a graph (known: update)"));
    CHECK_THAT(load_failure("embeddings:\n  notes:\n    mcp_serve: [update]\n"),
               ContainsSubstring("embeddings.notes.mcp_serve: 'update' is not a call apogee mcp "
                                 "serve makes on a collection (known: ingest)"));
    CHECK_THAT(load_failure("graphs:\n  shop:\n    sources: [/s]\n    mcp_serve: update\n"),
               ContainsSubstring("expected a list of strings"));

    const apogee::harness::Config jsonc = apogee::harness::parse_config(
        R"({"embeddings": {"notes": {"mcp_serve": ["ingest"]}},
            "graphs": {"shop": {"sources": ["/s"], "mcp_serve": ["update"]}}})",
        "<test>");
    CHECK(jsonc.find_graph("shop")->mcp_serve == std::vector<std::string>{"update"});
    CHECK(jsonc.find_embedding("notes")->mcp_serve == std::vector<std::string>{"ingest"});
}

TEST_CASE("the editor writes a graph's and a collection's mcp_serve in place, in both formats",
          "[mcp-serve][contracts][config_edit][58d]") {
    constexpr std::string_view kYaml =
        "embeddings:\n  notes:   # my notes\n    chunk_size: 512\n    chunk_overlap: 64\n"
        "graphs:\n  shop:\n    sources: [/src/shop]   # the tree\n";
    const std::string graph = apogee::harness::set_graph_mcp_serve(kYaml, "shop", "update");
    CHECK(graph ==
          "embeddings:\n  notes:   # my notes\n    chunk_size: 512\n    chunk_overlap: 64\n"
          "graphs:\n  shop:\n    sources: [/src/shop]   # the tree\n    mcp_serve: [update]\n");
    CHECK(apogee::harness::parse_config(graph, "<test>").find_graph("shop")->mcp_serve ==
          std::vector<std::string>{"update"});
    // Cleared, the line goes and the file is as it was.
    CHECK(apogee::harness::set_graph_mcp_serve(graph, "shop", "") == kYaml);

    const std::string collection =
        apogee::harness::set_embedding_mcp_serve(kYaml, "notes", "ingest");
    CHECK(collection ==
          "embeddings:\n  notes:   # my notes\n    chunk_size: 512\n    chunk_overlap: 64\n"
          "    mcp_serve: [ingest]\ngraphs:\n  shop:\n    sources: [/src/shop]   # the tree\n");
    CHECK(apogee::harness::parse_config(collection, "<test>").find_embedding("notes")->mcp_serve ==
          std::vector<std::string>{"ingest"});
    CHECK(apogee::harness::set_embedding_mcp_serve(collection, "notes", "") == kYaml);
    // Set again, the value is replaced where it stands.
    CHECK(apogee::harness::set_embedding_mcp_serve(collection, "notes", "ingest") == collection);

    // A value that is no list of names, and an entry not in the config.
    CHECK_THROWS_WITH(apogee::harness::set_graph_mcp_serve(kYaml, "shop", "up date"),
                      "mcp_serve: 'up date' is not a comma-separated list of tool names (e.g. "
                      "update)");
    CHECK_THROWS_WITH(apogee::harness::set_embedding_mcp_serve(kYaml, "notes", "in-gest"),
                      "mcp_serve: 'in-gest' is not a comma-separated list of tool names (e.g. "
                      "ingest)");
    CHECK_THROWS(apogee::harness::set_graph_mcp_serve(kYaml, "nope", "update"));
    CHECK_THROWS(apogee::harness::set_embedding_mcp_serve(kYaml, "nope", "ingest"));
    // A name the entry cannot run is refused by the edit's own re-parse.
    CHECK_THAT(load_failure(apogee::harness::set_graph_mcp_serve(kYaml, "shop", "ingest")),
               ContainsSubstring("'ingest' is not a call apogee mcp serve makes on a graph"));

    const std::string jsonc =
        "{\n  // mine\n  \"embeddings\": {\n    \"notes\": {\n      \"chunk_size\": 512\n    }\n  "
        "},\n  \"graphs\": {\n    \"shop\": {\n      \"sources\": [\"/s\"]\n    }\n  }\n}\n";
    const std::string both = apogee::harness::set_embedding_mcp_serve(
        apogee::harness::set_graph_mcp_serve(jsonc, "shop", "update"), "notes", "ingest");
    CHECK_THAT(both, ContainsSubstring("// mine"));
    CHECK_THAT(both, ContainsSubstring(R"("mcp_serve": ["update"])"));
    CHECK_THAT(both, ContainsSubstring(R"("mcp_serve": ["ingest"])"));
    const apogee::harness::Config read = apogee::harness::parse_config(both, "<test>");
    CHECK(read.find_graph("shop")->mcp_serve == std::vector<std::string>{"update"});
    CHECK(read.find_embedding("notes")->mcp_serve == std::vector<std::string>{"ingest"});
}

TEST_CASE("an entry written whole keeps its mcp_serve",
          "[mcp-serve][contracts][config_edit][58d]") {
    // `graph build --source` rewrites a graph's entry whole, and a collection's
    // registration writes its entry: neither may drop a listing it carries.
    apogee::harness::NamedGraphConfig graph;
    graph.sources = {"/src/shop"};
    graph.mcp_serve = {"update"};
    const std::string written = apogee::harness::append_graph("", "shop", graph, false);
    CHECK_THAT(written, ContainsSubstring("    mcp_serve: [update]\n"));
    CHECK(apogee::harness::parse_config(written, "<test>").find_graph("shop")->mcp_serve ==
          std::vector<std::string>{"update"});

    apogee::harness::EmbeddingConfig collection;
    collection.chunk_size = 512;
    collection.mcp_serve = {"ingest"};
    const std::string registered =
        apogee::harness::append_embedding("", "notes", collection, false);
    CHECK_THAT(registered, ContainsSubstring("    mcp_serve: [ingest]\n"));
    CHECK(apogee::harness::parse_config(registered, "<test>").find_embedding("notes")->mcp_serve ==
          std::vector<std::string>{"ingest"});
    // Unlisted, no line: an entry written today is the one written before.
    apogee::harness::NamedGraphConfig unlisted;
    unlisted.sources = {"/s"};
    CHECK(apogee::harness::append_graph("", "shop", unlisted, false).find("mcp_serve") ==
          std::string::npos);
}

TEST_CASE("a collection whose embedder bills is refused in the rule's one wording",
          "[mcp-serve][contracts][58d]") {
    CHECK(apogee::harness::mcp_serve_collection_ineligible("notes", "paid", true, "") ==
          "'notes' cannot serve ingest: its embedder 'paid' bills each call -- a served refresh "
          "runs on another host's initiative, so only a collection whose embedder is local and "
          "unmetered by its own provider's word may serve one");
    CHECK(apogee::harness::mcp_serve_collection_ineligible("notes", "", true,
                                                           "no embedding backend is configured") ==
          "'notes' cannot serve ingest: whether its embedder bills each call could not be asked "
          "(no embedding backend is configured), and unknown counts as billed -- a served "
          "refresh runs on another host's initiative, so only a collection whose embedder is "
          "local and unmetered by its own provider's word may serve one");
}
