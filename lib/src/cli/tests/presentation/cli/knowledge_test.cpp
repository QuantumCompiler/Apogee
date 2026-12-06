#include "cli/knowledge.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "cli/app_view.h"
#include "cli/registry.h"
#include "cli/root.h"
#include "contracts/config.h"
#include "contracts/config_edit.h"
#include "contracts/types.h"
#include "embedstore/store.h"
#include "graph/build.h"
#include "graph/extract.h"
#include "httpserver/scope_file.h"
#include "knowledge/record.h"
#include "knowledge/store.h"
#include "logger/session.h"
#include "operations/knowledge_core.h"
#include "support/env_guard.h"

/// `apogee knowledge capture` and chat's `/capture`, in process, on the
/// scripted mock as the clerk: what is stored, what is archived, what is
/// registered, what a dry run leaves behind (nothing), and the refusals.
namespace {

using apogee::knowledge::Record;
using apogee::knowledge::Store;

constexpr std::string_view kRecord =
    R"({"intent": "We dropped the cancel button because testers kept mistaking it for back.", "decision": "Remove the cancel button.", "status": "shipped", "discipline": "ux", "downstream_link": "", "provenance": {"source": "meeting", "attribution": "Ada Lovelace"}})";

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

/// What a dry run must not change.
struct Footprint {
    bool collection = false;
    std::size_t raw_files = 0;
    std::string config;

    bool operator==(const Footprint&) const = default;
};

struct Fixture {
    apogee::testing::TempDir home{"knowledge-cli-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::path config_path = home.path() / "config" / "config.yaml";

    explicit Fixture(std::string_view extra_config = {}, bool embedder = false) {
        write(home.path() / "clerk.json", script_of({std::string{kRecord}}));
        write(home.path() / "prose.json", script_of({"I cannot produce JSON.", "still prose"}));
        write(home.path() / "chatty.json",
              script_of({"hi there", "A title", std::string{kRecord}}));
        std::string config = "models:\n  default: clerk\n";
        if (embedder) {
            config += "  default_embedding: embed\n";
        }
        config += "backends:\n";
        config +=
            "  clerk:\n    type: mock\n    model_path: " + (home.path() / "clerk.json").string() +
            "\n";
        config +=
            "  prose:\n    type: mock\n    model_path: " + (home.path() / "prose.json").string() +
            "\n";
        config +=
            "  chatty:\n    type: mock\n    model_path: " + (home.path() / "chatty.json").string() +
            "\n";
        config += "  vendor:\n    type: claude-cli\n";
        if (embedder) {
            config += "  embed:\n    type: mock\n    embedding_model: mock-space\n";
        }
        config += extra_config;
        write(config_path, config);
    }

    /// Runs the CLI with stdout, stderr and stdin redirected.
    int run(const std::vector<std::string>& args, std::string* out = nullptr,
            std::string* err = nullptr, std::string_view input = {}) const {
        std::ostringstream captured_out;
        std::ostringstream captured_err;
        std::istringstream fed{std::string{input}};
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
        std::cin.clear();
        // A `--scope-file` run's person and reach are that run's alone (63f).
        (void)apogee::commands::adopt_scope_file({});
        if (out != nullptr) {
            *out = captured_out.str();
        }
        if (err != nullptr) {
            *err = captured_err.str();
        }
        return code;
    }

    [[nodiscard]] std::filesystem::path collection(std::string_view db = "knowledge") const {
        return home.path() / "embeddings" / (std::string{db} + ".db");
    }

    [[nodiscard]] std::filesystem::path raw_dir() const {
        return home.path() / "knowledge" / "raw";
    }

    [[nodiscard]] Store store(std::string_view db = "knowledge") const {
        return Store{collection(db), raw_dir()};
    }

    [[nodiscard]] Footprint footprint() const {
        Footprint out;
        std::error_code code;
        out.collection = std::filesystem::exists(collection(), code);
        if (std::filesystem::is_directory(raw_dir(), code)) {
            for (const auto& entry : std::filesystem::directory_iterator(raw_dir(), code)) {
                (void)entry;
                ++out.raw_files;
            }
        }
        out.config = bytes(config_path);
        return out;
    }
};

}  // namespace

TEST_CASE(
    "capture stores one record: a chunk keyed by its id, the conversation archived, the "
    "collection registered, and the name nowhere the index can reach",
    "[commands][knowledge][capture]") {
    const Fixture fixture;
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"knowledge", "capture", "Ada: drop it? Bob: yes, testers were confused"},
                        &out, &err) == 0);
    INFO(err);
    CHECK(out.starts_with("Captured kr-"));
    CHECK(out.find("Stored in \"knowledge\" (retriever: lexical)") != std::string::npos);
    CHECK(out.find("registered 'knowledge' in") != std::string::npos);
    CHECK(out.find("Attribution: Ada Lovelace") != std::string::npos);

    const Store store = fixture.store();
    const std::vector<Record> records = store.list();
    REQUIRE(records.size() == 1);
    const Record& record = records.front();
    CHECK(record.id.starts_with("kr-"));
    CHECK_FALSE(record.timestamp.empty());
    CHECK(record.intent.starts_with("We dropped the cancel button"));
    CHECK(record.status == "shipped");
    CHECK(record.discipline == "ux");
    CHECK(record.provenance.source == "meeting");
    CHECK(record.provenance.attribution == "Ada Lovelace");
    CHECK(record.raw_ref == (fixture.raw_dir() / (record.id + ".md")).string());
    CHECK(bytes(record.raw_ref) == "Ada: drop it? Bob: yes, testers were confused");
    CHECK(store.chunks().chunk_count() == 1);
    CHECK(store.chunks().search("cancel button testers", 5).size() == 1);
    CHECK(store.chunks().search("Lovelace", 5).empty());
    CHECK_FALSE(store.has_vectors());

    const apogee::harness::Config config = apogee::harness::load_config(fixture.config_path);
    REQUIRE(config.find_embedding("knowledge") != nullptr);
    CHECK(config.find_embedding("knowledge")->description.find("apogee knowledge") !=
          std::string::npos);
    // The second capture finds the entry and says nothing about registering.
    REQUIRE(fixture.run({"knowledge", "capture", "--json", "more"}, &out, &err) == 0);
    CHECK(nlohmann::json::parse(out)["registered"] == false);
    CHECK(fixture.store().list().size() == 2);
}

TEST_CASE("every flag overrides the clerk for its field, and --supersedes flips the earlier record",
          "[commands][knowledge][overrides]") {
    const Fixture fixture;
    std::string out;
    REQUIRE(fixture.run({"knowledge", "capture", "--json", "first"}, &out) == 0);
    const std::string first = nlohmann::json::parse(out)["record"]["id"].get<std::string>();

    REQUIRE(fixture.run(
                {"knowledge", "capture", "--json", "--status", "abandoned", "--discipline", "eng",
                 "--source", "review", "--link", "PROJ-42", "--supersedes", first, "second"},
                &out) == 0);
    const nlohmann::json second = nlohmann::json::parse(out);
    CHECK(second["draft"] == false);
    CHECK(second["record"]["status"] == "rejected");
    CHECK(second["record"]["discipline"] == "eng");
    CHECK(second["record"]["provenance"]["source"] == "review");
    CHECK(second["record"]["downstream_link"] == "PROJ-42");
    CHECK(second["record"]["supersedes"] == first);
    CHECK(second["record"]["provenance"]["attribution"] == "Ada Lovelace");
    CHECK_FALSE(second.contains("notes"));

    const Store store = fixture.store();
    const std::optional<Record> old = store.get(first);
    REQUIRE(old.has_value());
    CHECK(old->status == "superseded");

    // A missing target is a note, never a lost record.
    REQUIRE(fixture.run({"knowledge", "capture", "--json", "--supersedes", "kr-nope", "third"},
                        &out) == 0);
    CHECK(nlohmann::json::parse(out)["notes"][0].get<std::string>().find("no such record") !=
          std::string::npos);
    CHECK(store.list().size() == 3);
}

TEST_CASE("a dry run prints the record and the store decision and leaves zero footprint",
          "[commands][knowledge][dry-run]") {
    const Fixture fixture;
    const Footprint before = fixture.footprint();
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"knowledge", "capture", "--dry-run", "--status", "rejected", "raw"}, &out,
                        &err) == 0);
    CHECK(out.starts_with("Draft (not stored)\n"));
    CHECK(out.find("Status:      rejected") != std::string::npos);
    CHECK(out.find("Would store in \"knowledge\" (retriever: lexical)") != std::string::npos);
    CHECK(out.find("Re-run without --dry-run") != std::string::npos);
    CHECK(out.find("Captured") == std::string::npos);
    CHECK(fixture.footprint() == before);
    CHECK_FALSE(before.collection);
    CHECK(before.raw_files == 0);

    REQUIRE(fixture.run({"knowledge", "capture", "--dry-run", "--json", "raw"}, &out) == 0);
    const nlohmann::json json = nlohmann::json::parse(out);
    CHECK(json["draft"] == true);
    CHECK(json["db"] == "knowledge");
    CHECK(json["retriever"] == "lexical");
    CHECK(json["record"]["id"] == "");
    CHECK(json["record"]["timestamp"] == "");
    CHECK_FALSE(json["record"].contains("raw_ref"));
    CHECK(json["record"]["intent"].get<std::string>().starts_with("We dropped"));
    CHECK_FALSE(json.contains("registered"));
    CHECK(fixture.footprint() == before);

    // The decision a dry run prints is the one a real run makes.
    REQUIRE(fixture.run({"knowledge", "capture", "--json", "raw"}, &out) == 0);
    CHECK(nlohmann::json::parse(out)["retriever"] == "lexical");
    CHECK(nlohmann::json::parse(out)["db"] == "knowledge");
}

TEST_CASE(
    "no conversation, a bad status, a vendor CLI, and a clerk that never conforms are "
    "refused, and nothing is stored",
    "[commands][knowledge][refusals]") {
    const Fixture fixture;
    std::string err;
    CHECK(fixture.run({"knowledge", "capture"}, nullptr, &err) == 1);
    CHECK(err.find("no conversation provided") != std::string::npos);
    CHECK(fixture.run({"knowledge", "capture", "--status", "maybe", "x"}, nullptr, &err) != 0);
    CHECK(fixture.run({"knowledge", "capture", "--retriever", "sideways", "x"}, nullptr, &err) !=
          0);
    CHECK(fixture.run({"knowledge", "capture", "--db", "../x", "x"}, nullptr, &err) == 1);
    CHECK(fixture.run({"knowledge", "capture", "-m", "vendor", "x"}, nullptr, &err) == 1);
    CHECK(err.find("vendor-CLI backend") != std::string::npos);
    CHECK(err.find("claude-cli") != std::string::npos);
    CHECK(fixture.run({"knowledge", "capture", "-m", "nope", "x"}, nullptr, &err) == 1);
    CHECK(err.find("no backend named 'nope'") != std::string::npos);
    CHECK(fixture.run({"knowledge", "capture", "-m", "prose", "x"}, nullptr, &err) == 2);
    CHECK(err.find("did not return a record") != std::string::npos);
    CHECK(err.find("after 2 attempts") != std::string::npos);
    CHECK(fixture.run({"knowledge", "capture", "--input", "/nonexistent/file.md"}, nullptr, &err) ==
          1);
    CHECK(fixture.run({"knowledge", "capture", "--from-chat", "no-such-chat"}, nullptr, &err) == 1);
    const Footprint after = fixture.footprint();
    CHECK_FALSE(after.collection);
    CHECK(after.raw_files == 0);
    // The alias is the command.
    CHECK(fixture.run({"kn", "capture", "--dry-run", "x"}) == 0);
    CHECK(fixture.run({"kn", "capture", "--dry-run", "--input",
                       (fixture.home.path() / "clerk.json").string()}) == 0);
}

TEST_CASE("piped stdin is the conversation when nothing else names one",
          "[commands][knowledge][stdin]") {
    const Fixture fixture;
    std::string out;
    REQUIRE(fixture.run({"knowledge", "capture", "--json"}, &out, nullptr,
                        "piped: we chose it because\n") == 0);
    const Record record = fixture.store().list().front();
    CHECK(bytes(record.raw_ref) == "piped: we chose it because");
}

TEST_CASE(
    "capture --from-chat renders the saved session and produces the record capture would, "
    "with the source chat",
    "[commands][knowledge][from-chat]") {
    const Fixture fixture;
    apogee::logger::Session session;
    session.chat_id = "20260913-120000-abcd";
    session.backend = "clerk";
    session.messages = {
        apogee::harness::ChatMessage::system("terse"),
        apogee::harness::ChatMessage::user("drop the cancel button?"),
        apogee::harness::ChatMessage::assistant("yes, testers mistook it for back")};
    session.turns = 1;
    apogee::logger::save(session);
    const std::string transcript = apogee::logger::transcript_text(session.messages);
    REQUIRE(transcript ==
            "User: drop the cancel button?\n\nAssistant: yes, testers mistook it for back");

    std::string out;
    std::string err;
    REQUIRE(fixture.run({"knowledge", "capture", "--json", "--from-chat", "20260913-120000-abcd"},
                        &out, &err) == 0);
    const nlohmann::json from_chat = nlohmann::json::parse(out)["record"];
    CHECK(from_chat["provenance"]["source"] == "chat");
    CHECK(bytes(from_chat["raw_ref"].get<std::string>()) == transcript);

    // The same transcript through the argument: the same record, modulo what
    // the store mints -- and the source the user did not override.
    REQUIRE(fixture.run({"knowledge", "capture", "--json", "--source", "chat", transcript}, &out) ==
            0);
    nlohmann::json direct = nlohmann::json::parse(out)["record"];
    for (const char* minted : {"id", "timestamp", "raw_ref"}) {
        direct.erase(minted);
    }
    nlohmann::json chatted = from_chat;
    for (const char* minted : {"id", "timestamp", "raw_ref"}) {
        chatted.erase(minted);
    }
    CHECK(direct == chatted);
    // An explicit --source still wins over the implied one.
    REQUIRE(fixture.run({"knowledge", "capture", "--json", "--source", "review", "--from-chat",
                         "20260913-120000-abcd"},
                        &out) == 0);
    CHECK(nlohmann::json::parse(out)["record"]["provenance"]["source"] == "review");
}

TEST_CASE(
    "capture --db names the collection, and an unmetered embedder vectorises the record under "
    "auto or --retriever vector but never under lexical",
    "[commands][knowledge][vector]") {
    const Fixture fixture{{}, /*embedder=*/true};
    std::string out;
    REQUIRE(fixture.run({"knowledge", "capture", "--json", "--db", "team", "one"}, &out) == 0);
    CHECK(nlohmann::json::parse(out)["db"] == "team");
    CHECK(nlohmann::json::parse(out)["retriever"] == "vector");
    {
        const Store team = fixture.store("team");
        CHECK(team.has_vectors());
        CHECK(team.chunks().embedding_model().model == "mock-space");
        CHECK(team.chunks().stats().dimension == 8);
        CHECK(team.chunks().chunk_vector(*team.chunk_id(team.list().front().id)).size() == 8);
    }
    CHECK_FALSE(std::filesystem::exists(fixture.collection("knowledge")));
    CHECK(apogee::harness::load_config(fixture.config_path).find_embedding("team") != nullptr);

    REQUIRE(fixture.run(
                {"knowledge", "capture", "--json", "--db", "team", "--retriever", "lexical", "two"},
                &out) == 0);
    CHECK(nlohmann::json::parse(out)["retriever"] == "lexical");
    const Store team = fixture.store("team");
    REQUIRE(team.list().size() == 2);
    CHECK(team.chunks().stats().lexical_only == 1);
    REQUIRE(fixture.run({"knowledge", "capture", "--json", "--db", "team", "--retriever", "vector",
                         "three"},
                        &out) == 0);
    CHECK(nlohmann::json::parse(out)["retriever"] == "vector");

    // The dry run says vector too, and writes no vector.
    const Footprint before = fixture.footprint();
    REQUIRE(fixture.run({"knowledge", "capture", "--dry-run", "--json", "--db", "team", "x"},
                        &out) == 0);
    CHECK(nlohmann::json::parse(out)["retriever"] == "vector");
    CHECK(fixture.footprint() == before);
    CHECK(fixture.store("team").list().size() == 3);
}

TEST_CASE("an explicit vector ask with no embedder is refused, and warned about by a dry run",
          "[commands][knowledge][vector][refusal]") {
    const Fixture fixture;
    std::string out;
    std::string err;
    CHECK(fixture.run({"knowledge", "capture", "--retriever", "vector", "x"}, &out, &err) == 1);
    CHECK(err.find("vector ingest cannot run") != std::string::npos);
    CHECK_FALSE(fixture.footprint().collection);
    REQUIRE(
        fixture.run({"knowledge", "capture", "--dry-run", "--json", "--retriever", "vector", "x"},
                    &out, &err) == 0);
    CHECK(nlohmann::json::parse(out)["warning"].get<std::string>().find(
              "vector ingest cannot run") != std::string::npos);
}

TEST_CASE(
    "chat's /capture distils the live conversation with the loaded model, and an argument "
    "is a status when it is one and a link otherwise",
    "[commands][knowledge][chat]") {
    const Fixture fixture;
    std::string err;
    REQUIRE(fixture.run({"chat", "-m", "chatty"}, nullptr, &err,
                        "should we drop the cancel button?\n/capture rejected\n/exit\n") == 0);
    INFO(err);
    CHECK(err.find("captured kr-") != std::string::npos);
    CHECK(err.find("[rejected]") != std::string::npos);
    {
        const Store store = fixture.store();
        const std::vector<Record> records = store.list();
        REQUIRE(records.size() == 1);
        CHECK(records.front().status == "rejected");
        CHECK(records.front().provenance.source == "chat");
        CHECK(records.front().provenance.attribution == "Ada Lovelace");
        CHECK(bytes(records.front().raw_ref) ==
              "User: should we drop the cancel button?\n\nAssistant: hi there");
    }
    REQUIRE(fixture.run({"chat", "-m", "chatty"}, nullptr, &err, "again?\n/capture PROJ-7\n") == 0);
    const std::vector<Record> records = fixture.store().list();
    REQUIRE(records.size() == 2);
    CHECK(records.front().downstream_link == "PROJ-7");
    CHECK(records.front().status == "shipped");

    // Nothing said yet: nothing to capture, and no model call.
    REQUIRE(fixture.run({"chat", "-m", "chatty"}, nullptr, &err, "/capture\n/exit\n") == 0);
    CHECK(err.find("nothing to capture yet") != std::string::npos);
    CHECK(fixture.store().list().size() == 2);
}

TEST_CASE("auto_capture distils the session on a clean exit, and only when switched on",
          "[commands][knowledge][chat][auto]") {
    const Fixture quiet;
    REQUIRE(quiet.run({"chat", "-m", "chatty"}, nullptr, nullptr, "hello\n") == 0);
    CHECK_FALSE(std::filesystem::exists(quiet.collection()));

    const Fixture eager{"knowledge:\n  auto_capture: true\n"};
    std::string err;
    REQUIRE(eager.run({"chat", "-m", "chatty"}, nullptr, &err, "hello\n") == 0);
    INFO(err);
    REQUIRE(eager.store().list().size() == 1);
    CHECK(eager.store().list().front().provenance.source == "chat");
    REQUIRE(eager.run({"chat", "-m", "chatty"}, nullptr, &err, "hello again\n/quit\n") == 0);
    CHECK(eager.store().list().size() == 2);
    // An empty session has nothing to distil, and says so rather than
    // calling the model.
    REQUIRE(eager.run({"chat", "-m", "chatty"}, nullptr, &err, "") == 0);
    CHECK(eager.store().list().size() == 2);
}

TEST_CASE(
    "query defaults to shipped, filters before the cut, crosses every branch on request, "
    "and reports the retriever",
    "[commands][knowledge][query]") {
    const Fixture fixture;
    std::string out;
    std::string err;
    // No collection yet: a read never creates one.
    CHECK(fixture.run({"knowledge", "query", "cancel"}, &out, &err) == 1);
    CHECK(err.find("no knowledge collection named 'knowledge'") != std::string::npos);
    CHECK_FALSE(fixture.footprint().collection);

    // Six rejected records that match hardest, one shipped that matches weakly.
    {
        Store store = fixture.store();
        for (int i = 0; i < 6; ++i) {
            Record record;
            record.id = "kr-20260913T12000" + std::to_string(i) + "Z-00000" + std::to_string(i);
            record.intent = "cancel button cancel button cancel button rejected idea";
            record.status = "rejected";
            record.discipline = "ux";
            record.timestamp = "2026-09-13T12:00:0" + std::to_string(i) + ".000000Z";
            store.put(record, {}, "raw");
        }
        Record shipped;
        shipped.id = "kr-20260913T120010Z-00000a";
        shipped.intent = "the cancel control was removed after testing";
        shipped.decision = "remove it";
        shipped.status = "shipped";
        shipped.discipline = "eng";
        shipped.timestamp = "2026-09-13T12:00:10.000000Z";
        store.put(shipped, {}, "raw");
    }
    REQUIRE(fixture.run({"knowledge", "query", "-n", "1", "cancel button"}, &out, &err) == 0);
    CHECK(out.find("Top 1 result(s) for \"cancel button\" in \"knowledge\" [lexical]:") !=
          std::string::npos);
    CHECK(out.find("kr-20260913T120010Z-00000a  [shipped · eng]") != std::string::npos);
    CHECK(out.find("[score 0.") != std::string::npos);
    CHECK(out.find("rejected idea") == std::string::npos);

    REQUIRE(fixture.run({"knowledge", "query", "-n", "1", "--status", "", "cancel button"}, &out) ==
            0);
    CHECK(out.find("[rejected · ux]") != std::string::npos);
    REQUIRE(fixture.run({"knowledge", "query", "--status", "rejected", "--json", "cancel button"},
                        &out) == 0);
    nlohmann::json json = nlohmann::json::parse(out);
    CHECK(json["records"].size() == 5);
    CHECK(json["retriever"] == "lexical");
    CHECK(json["reranked"] == false);
    CHECK(json["records"][0]["record"]["status"] == "rejected");
    CHECK(json["records"][0]["score"].is_number());
    REQUIRE(fixture.run({"knowledge", "query", "--status", "", "-n", "10", "--json", "cancel"},
                        &out) == 0);
    CHECK(nlohmann::json::parse(out)["records"].size() == 7);
    REQUIRE(fixture.run(
                {"knowledge", "query", "--discipline", "ux", "--status", "", "--json", "cancel"},
                &out) == 0);
    CHECK(nlohmann::json::parse(out)["records"].size() == 5);

    // Nothing on the default branch says which branch it looked at.
    REQUIRE(fixture.run({"knowledge", "query", "sqlite"}, &out) == 0);
    CHECK(out.find("No matching records in \"knowledge\" [lexical].") != std::string::npos);
    CHECK(out.find("pass --status \"\"") != std::string::npos);
    // An explicit vector ask with nothing to run it is refused naming lexical.
    CHECK(fixture.run({"knowledge", "query", "--retriever", "vector", "cancel"}, &out, &err) == 1);
    CHECK(err.find("lexical") != std::string::npos);
    CHECK(fixture.run({"knowledge", "query", "--status", "maybe", "cancel"}, &out, &err) != 0);
    CHECK(fixture.run({"knowledge", "query", "--rerank", "nope", "cancel"}, &out, &err) == 1);

    // --graph with no graph covering the collection: a note that says how to
    // build one, distinct from "nothing related".
    REQUIRE(fixture.run({"knowledge", "query", "--graph", "cancel button"}, &out) == 0);
    CHECK(out.find("no knowledge graph covers collection \"knowledge\"") != std::string::npos);
    CHECK(out.find("apogee graph build knowledge") != std::string::npos);
    REQUIRE(fixture.run({"knowledge", "query", "--graph", "--json", "cancel button"}, &out) == 0);
    CHECK(nlohmann::json::parse(out)["graph"]["entities"] == 0);
    CHECK(nlohmann::json::parse(out)["graph"]["note"].get<std::string>().find(
              "no knowledge graph") != std::string::npos);
    CHECK_FALSE(
        nlohmann::json::parse(
            fixture.run({"knowledge", "query", "--json", "cancel button"}, &out) == 0 ? out : "{}")
            .contains("graph"));

    // A built graph: the walk from the matched record reaches the entity its
    // reasoning concerns and the other decision about the same thing.
    {
        Store store = fixture.store();
        const apogee::graph::ExtractFn extract = [](std::string_view text,
                                                    const apogee::harness::CancellationToken&) {
            apogee::graph::ExtractOutcome outcome;
            apogee::graph::ExtractResult result;
            if (text.find("cancel") != std::string_view::npos) {
                result.entities.push_back(apogee::graph::Entity{
                    .name = "cancel button", .type = "component", .description = "the control"});
            }
            outcome.result = std::move(result);
            return outcome;
        };
        apogee::graph::BuildOptions options;
        options.model = "fake";
        REQUIRE(apogee::graph::build(store.chunks(), extract, nullptr, options).record_nodes == 7);
        // The records went in through the store, so nothing registered the
        // collection: the entry first, then the enable write the build makes.
        apogee::harness::edit_config_file(fixture.config_path, [](std::string_view content) {
            return apogee::harness::set_embedding_graph_enabled(
                apogee::harness::append_embedding(content, "knowledge",
                                                  apogee::harness::EmbeddingConfig{}, false),
                "knowledge", true);
        });
    }
    REQUIRE(fixture.run({"knowledge", "query", "-n", "1", "--graph", "cancel button"}, &out) == 0);
    INFO(out);
    CHECK(out.find("Related (knowledge graph, ") != std::string::npos);
    CHECK(out.find("  [Knowledge graph: knowledge]") != std::string::npos);
    CHECK(out.find("cancel button (component): the control") != std::string::npos);
    CHECK(out.find("(decision, rejected): ") != std::string::npos);  // a sibling decision, marked
    REQUIRE(fixture.run({"knowledge", "query", "-n", "1", "--graph", "--json", "cancel button"},
                        &out) == 0);
    json = nlohmann::json::parse(out);
    CHECK(json["graph"]["entities"].get<int>() > 0);
    CHECK(json["graph"]["context"].get<std::string>().find("[Knowledge graph: knowledge]") == 0);
    CHECK_FALSE(json["graph"].contains("note"));
}

TEST_CASE(
    "list, info --raw, link, status, delete: the lifecycle on the command line, and a "
    "metadata edit that leaves the vector alone",
    "[commands][knowledge][lifecycle]") {
    const Fixture fixture{{}, /*embedder=*/true};
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"knowledge", "capture", "--json", "--retriever", "vector",
                         "Ada: drop it? Bob: yes"},
                        &out) == 0);
    const std::string id = nlohmann::json::parse(out)["record"]["id"].get<std::string>();
    REQUIRE(fixture.run({"knowledge", "capture", "--json", "--status", "rejected", "second"},
                        &out) == 0);
    const std::string second = nlohmann::json::parse(out)["record"]["id"].get<std::string>();

    // list: newest first, filterable, JSON.
    REQUIRE(fixture.run({"knowledge", "list"}, &out) == 0);
    CHECK(out.find("2 record(s) in \"knowledge\":") != std::string::npos);
    CHECK(out.find(second) < out.find(id));
    CHECK(out.find("[rejected · ux]") != std::string::npos);
    CHECK(out.find("-> -") != std::string::npos);
    REQUIRE(fixture.run({"knowledge", "list", "--status", "shipped", "--json"}, &out) == 0);
    nlohmann::json listed = nlohmann::json::parse(out);
    REQUIRE(listed.size() == 1);
    CHECK(listed[0]["id"] == id);
    REQUIRE(fixture.run({"knowledge", "list", "--discipline", "eng"}, &out) == 0);
    CHECK(out.find("No records in \"knowledge\".") != std::string::npos);

    // info, with and without the archive.
    REQUIRE(fixture.run({"knowledge", "info", id}, &out) == 0);
    CHECK(out.find("ID:          " + id) != std::string::npos);
    CHECK(out.find("Attribution: Ada Lovelace") != std::string::npos);
    CHECK(out.find("Captured:    2") != std::string::npos);
    CHECK(out.find("Raw conversation") == std::string::npos);
    REQUIRE(fixture.run({"knowledge", "info", "--raw", id}, &out) == 0);
    CHECK(out.find("-- Raw conversation --\nAda: drop it? Bob: yes") != std::string::npos);
    REQUIRE(fixture.run({"knowledge", "info", "--json", id}, &out) == 0);
    CHECK(nlohmann::json::parse(out)["id"] == id);
    CHECK(fixture.run({"knowledge", "info", "kr-nope"}, &out, &err) == 1);
    CHECK(err.find("no record 'kr-nope'") != std::string::npos);

    // link and status edit the metadata and leave the vector's bytes alone.
    const Store store = fixture.store();
    const std::int64_t chunk = *store.chunk_id(id);
    const std::vector<float> vector = store.chunks().chunk_vector(chunk);
    REQUIRE(vector.size() == 8);
    REQUIRE(fixture.run({"knowledge", "link", id, "PROJ-9"}, &out) == 0);
    CHECK(out == "Linked " + id + " -> PROJ-9\n");
    REQUIRE(fixture.run({"knowledge", "status", id, "Abandoned"}, &out) == 0);
    CHECK(out == id + " is now rejected\n");
    CHECK(store.get(id)->downstream_link == "PROJ-9");
    CHECK(store.get(id)->status == "rejected");
    CHECK(store.chunks().chunk_vector(chunk) == vector);
    CHECK(*store.chunk_id(id) == chunk);
    CHECK(fixture.run({"knowledge", "status", id, "maybe"}, &out, &err) != 0);
    CHECK(fixture.run({"knowledge", "link", "kr-nope", "x"}, &out, &err) == 1);

    // delete takes the archive with it.
    const std::string raw = store.get(second)->raw_ref;
    REQUIRE(std::filesystem::exists(raw));
    REQUIRE(fixture.run({"knowledge", "delete", second}, &out) == 0);
    CHECK(out == "Deleted " + second + "\n");
    CHECK_FALSE(std::filesystem::exists(raw));
    CHECK_FALSE(store.get(second).has_value());
    CHECK(fixture.run({"knowledge", "delete", second}, &out, &err) == 1);
}

TEST_CASE("knowledge info --raw in JSON carries the raw conversation, and the text is unchanged",
          "[commands][knowledge][raw][reads][json]") {
    // M31: with --output-format json (or --json) the record came back alone,
    // exit 0, --raw silently dropped -- the conversation reached only the
    // text, after its `-- Raw conversation --` marker.
    const Fixture fixture;
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"knowledge", "capture", "--json", "Ada: drop it? Bob: yes"}, &out) == 0);
    const std::string id = nlohmann::json::parse(out)["record"]["id"].get<std::string>();
    REQUIRE(fixture.run({"knowledge", "info", id, "--json"}, &out) == 0);
    const nlohmann::json record = nlohmann::json::parse(out);
    CHECK_FALSE(record.contains("raw"));

    // Both JSON faces: the record as before, and `raw` beside it.
    REQUIRE(fixture.run({"knowledge", "info", "--raw", id, "--output-format", "json"}, &out,
                        &err) == 0);
    CHECK(err.empty());
    CHECK(std::ranges::count(out, '\n') == 1);
    nlohmann::json document = nlohmann::json::parse(out);
    CHECK(document.at("raw") == "Ada: drop it? Bob: yes");
    document.erase("raw");
    CHECK(document == record);
    REQUIRE(fixture.run({"knowledge", "info", "--raw", id, "--json"}, &out) == 0);
    nlohmann::json pretty = nlohmann::json::parse(out);
    CHECK(pretty.at("raw") == "Ada: drop it? Bob: yes");
    pretty.erase("raw");
    CHECK(pretty == record);
    // Without --raw, neither carries it.
    REQUIRE(fixture.run({"knowledge", "info", id, "--output-format", "json"}, &out) == 0);
    CHECK_FALSE(nlohmann::json::parse(out).contains("raw"));

    // The text, word for word, its marker where the app cuts.
    REQUIRE(fixture.run({"knowledge", "info", id}, &out) == 0);
    const std::string plain = out;
    REQUIRE(fixture.run({"knowledge", "info", "--raw", id}, &out) == 0);
    CHECK(out == plain + "\n-- Raw conversation --\nAda: drop it? Bob: yes\n");

    // An archive gone is null in JSON, as the text says it is unavailable.
    std::filesystem::remove(record.at("raw_ref").get<std::string>());
    REQUIRE(fixture.run({"knowledge", "info", "--raw", id, "--output-format", "json"}, &out) == 0);
    CHECK(nlohmann::json::parse(out).at("raw").is_null());
    REQUIRE(fixture.run({"knowledge", "info", "--raw", id, "--json"}, &out) == 0);
    CHECK(nlohmann::json::parse(out).at("raw").is_null());
    REQUIRE(fixture.run({"knowledge", "info", "--raw", id}, &out) == 0);
    CHECK(out == plain + "\nRaw conversation: (unavailable)\n");
}

TEST_CASE(
    "export shares a JSON array or a Markdown report, anonymized on request, to stdout "
    "or a file",
    "[commands][knowledge][export]") {
    const Fixture fixture;
    std::string out;
    REQUIRE(fixture.run({"knowledge", "capture", "--link", "PROJ-1", "one"}, &out) == 0);
    REQUIRE(fixture.run({"knowledge", "capture", "--status", "rejected", "two"}, &out) == 0);

    REQUIRE(fixture.run({"knowledge", "export"}, &out) == 0);
    nlohmann::json faithful = nlohmann::json::parse(out);
    REQUIRE(faithful.is_array());
    REQUIRE(faithful.size() == 2);
    CHECK(faithful[0]["provenance"]["attribution"] == "Ada Lovelace");
    CHECK(faithful[0].contains("raw_ref"));

    REQUIRE(fixture.run({"knowledge", "export", "--anonymize"}, &out) == 0);
    CHECK(out.find("Lovelace") == std::string::npos);
    CHECK(out.find("raw_ref") == std::string::npos);
    nlohmann::json shared = nlohmann::json::parse(out);
    CHECK(shared[0]["provenance"]["source"] == "meeting");
    CHECK(shared.size() == 2);
    // The raw conversation is never in an export, anonymized or not: the
    // record holds the archive's PATH at most, and the anonymized one not
    // even that.
    CHECK(out.find("\"raw\"") == std::string::npos);
    const std::filesystem::path report = fixture.home.path() / "report.md";
    REQUIRE(fixture.run({"knowledge", "export", "--format", "markdown", "--status", "shipped",
                         "--out", report.string()},
                        &out) == 0);
    CHECK(out == "Exported 1 record(s) to " + report.string() + "\n");
    const std::string markdown = bytes(report);
    CHECK(markdown.starts_with("# Knowledge records\n\n1 record(s).\n"));
    CHECK(markdown.find("## shipped (1)") != std::string::npos);
    CHECK(markdown.find("- **Link:** PROJ-1") != std::string::npos);
    CHECK(markdown.find("rejected") == std::string::npos);
    CHECK(fixture.run({"knowledge", "export", "--format", "xml"}, &out) != 0);
}

TEST_CASE(
    "reindex is vector-only: honest about a lexical collection, warns on a mixed one, "
    "and rewrites the vectors under the embedder it resolves",
    "[commands][knowledge][reindex]") {
    std::string out;
    std::string err;
    {
        const Fixture lexical;
        CHECK(lexical.run({"knowledge", "reindex"}, &out, &err) == 1);
        REQUIRE(lexical.run({"knowledge", "capture", "one"}, &out) == 0);
        REQUIRE(lexical.run({"knowledge", "reindex"}, &out) == 0);
        CHECK(out.find("holds 1 record(s), none embedded -- nothing to reindex") !=
              std::string::npos);
        CHECK_FALSE(lexical.store().has_vectors());
    }
    const Fixture fixture{{}, /*embedder=*/true};
    REQUIRE(fixture.run({"knowledge", "capture", "--json", "--retriever", "lexical", "one"},
                        &out) == 0);
    const std::string first = nlohmann::json::parse(out)["record"]["id"].get<std::string>();
    REQUIRE(fixture.run({"knowledge", "capture", "--json", "--retriever", "vector", "two"}, &out) ==
            0);
    REQUIRE(fixture.run({"knowledge", "capture", "--json", "--retriever", "lexical", "three"},
                        &out) == 0);
    CHECK(fixture.store().vectorless_count() == 2);
    const std::string archive = bytes(fixture.store().get(first)->raw_ref);
    // The binding is recorded by the reindex itself, not inherited from the
    // capture that embedded 'two': a store that lost it gets it back.
    fixture.store().chunks().clear_embedding_model();
    REQUIRE_FALSE(fixture.store().chunks().embedding_model().recorded());

    REQUIRE(fixture.run({"knowledge", "reindex"}, &out, &err) == 0);
    INFO(err);
    // The mixed collection's note is one stderr line, the two joined, and
    // stdout is the outcome alone (CLI-M58).
    CHECK(out == "Reindexed 3 record(s) in \"knowledge\" [mock-space]\n");
    CHECK(err ==
          "apogee knowledge: note: 2 of 3 record(s) in \"knowledge\" have no vectors (captured "
          "lexically) -- reindexing embeds every record, including those; pass an id to reindex "
          "just one.\n");
    const Store store = fixture.store();
    CHECK(store.vectorless_count() == 0);
    CHECK(store.chunks().embedding_model().model == "mock-space");
    CHECK(store.chunks().stats().lexical_only == 0);
    CHECK(bytes(store.get(first)->raw_ref) == archive);
    // One record, no note; an unknown one refused; a bad -m refused.
    REQUIRE(fixture.run({"knowledge", "reindex", first}, &out, &err) == 0);
    CHECK(out.find("Reindexed 1 record(s)") != std::string::npos);
    CHECK(out.find("Note:") == std::string::npos);
    CHECK(err.find("note:") == std::string::npos);
    CHECK(fixture.run({"knowledge", "reindex", "kr-nope"}, &out, &err) == 1);
    CHECK(err.find("no record 'kr-nope'") != std::string::npos);
    CHECK(fixture.run({"knowledge", "reindex", "-m", "nope"}, &out, &err) == 1);
}

TEST_CASE(
    "under a paid embedder an auto capture says it indexed for text search only on stderr, while "
    "--json carries the note and --dry-run predicts it",
    "[commands][knowledge][notes][M58]") {
    // CLI-M58: the real capture wrote the paid-embedder note on stdout,
    // beside its notes on stderr. A mock embedder is metered when its script
    // says so -- the seam the factory honours for a generator mock.
    const Fixture fixture;
    write(fixture.home.path() / "paid-embed.json", R"({"metered": true})");
    {
        std::string config = bytes(fixture.config_path);
        const std::string models = "models:\n  default: clerk\n";
        REQUIRE(config.starts_with(models));
        config = models + "  default_embedding: paidembed\n" + config.substr(models.size()) +
                 "  paidembed:\n    type: mock\n    embedding_model: mock-paid\n    model_path: " +
                 (fixture.home.path() / "paid-embed.json").string() + "\n";
        write(fixture.config_path, config);
    }
    const std::string note =
        "indexed for text search only: 'mock-paid' is a paid embedder, and vectorising a whole "
        "collection through it takes --retriever vector (or a retriever: vector pin)";
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"knowledge", "capture", "one"}, &out, &err) == 0);
    INFO(out << err);
    CHECK(out.find("indexed for text search only") == std::string::npos);
    CHECK(out.find("(retriever: lexical) -- searchable by text; no vector written") !=
          std::string::npos);
    CHECK(err.find("apogee knowledge: " + note + "\n") != std::string::npos);

    // The JSON face carries it as a field, one document as before.
    REQUIRE(fixture.run({"knowledge", "capture", "--json", "two"}, &out, &err) == 0);
    const nlohmann::json json = nlohmann::json::parse(out);
    CHECK(json.at("note") == note);
    CHECK(err.find("indexed for text search only") == std::string::npos);

    // A dry run's prediction keeps it on stdout.
    REQUIRE(fixture.run({"knowledge", "capture", "--dry-run", "three"}, &out, &err) == 0);
    CHECK(out.find("(retriever: lexical)\n" + note + "\n") != std::string::npos);
    CHECK(err.find("indexed for text search only") == std::string::npos);
}

TEST_CASE("a capture into a new collection the config cannot hold is refused before the clerk",
          "[commands][knowledge][M46]") {
    // CLI-M46: the record, the raw archive and the store were written, then
    // the config refused the name and the capture exited 0.
    const Fixture fixture;
    const Footprint before = fixture.footprint();
    std::string out;
    std::string err;
    CHECK(fixture.run({"knowledge", "capture", "--db", "kn x", "Ada: drop it? Bob: yes"}, &out,
                      &err) == 1);
    const std::string last = err.substr(err.rfind('\n', err.size() - 2) + 1);
    CHECK(last.starts_with("apogee knowledge: "));
    CHECK(last.find("a name is letters, digits") != std::string::npos);
    CHECK(last.find("nothing was written") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.collection("kn x")));
    CHECK(fixture.footprint() == before);
}

TEST_CASE("a capture into a knowledge.db the config cannot register is written, and said once",
          "[commands][knowledge][M46]") {
    // A hand-set `knowledge.db: team notes` is a name the config refers to:
    // not new, so the record is stored and one note says what it lacks.
    const Fixture fixture{"knowledge:\n  db: team notes\n"};
    const std::string config_before = bytes(fixture.config_path);
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"knowledge", "capture", "Ada: drop it? Bob: yes"}, &out, &err) == 0);
    CHECK(std::filesystem::exists(fixture.collection("team notes")));
    CHECK(err.find("apogee knowledge: 'team notes' cannot be registered in the config") !=
          std::string::npos);
    CHECK(std::count(err.begin(), err.end(), '\n') == 1);
    CHECK(out.find("cannot be registered") == std::string::npos);
    CHECK(out.find("registered '") == std::string::npos);
    CHECK(bytes(fixture.config_path) == config_before);
}

TEST_CASE(
    "knowledge query --output-format json is --json's answer as one document, its collection named",
    "[commands][knowledge][query][58b]") {
    // 58b: `mcp serve`'s knowledge_query serves this document, so the read
    // has its twin on the command line first, as list and info do (37c).
    const Fixture fixture;
    {
        Store store = fixture.store();
        Record shipped;
        shipped.id = "kr-20260913T120010Z-00000a";
        shipped.intent = "the cancel control was removed after testing";
        shipped.decision = "remove it";
        shipped.status = "shipped";
        shipped.discipline = "eng";
        shipped.timestamp = "2026-09-13T12:00:10.000000Z";
        store.put(shipped, {}, "raw");
    }
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"knowledge", "query", "cancel", "--output-format", "json"}, &out, &err) ==
            0);
    INFO(out << err);
    // One line, the one encoder every read writes through.
    CHECK(out.find('\n') == out.size() - 1);
    nlohmann::json document = nlohmann::json::parse(out);
    CHECK(document["object"] == "knowledge.query");
    CHECK(document["db"] == "knowledge");
    CHECK(document["retriever"] == "lexical");
    REQUIRE(document["records"].size() == 1);
    CHECK(document["records"][0]["record"]["id"] == "kr-20260913T120010Z-00000a");

    // The facts --json prints, whole: the document is that object, named.
    std::string pretty;
    REQUIRE(fixture.run({"knowledge", "query", "cancel", "--json"}, &pretty, &err) == 0);
    document.erase("object");
    document.erase("db");
    CHECK(document == nlohmann::json::parse(pretty));

    // The text is unchanged, and a refusal is the command's own.
    REQUIRE(fixture.run({"knowledge", "query", "cancel"}, &out, &err) == 0);
    CHECK(out.starts_with("Top 1 result(s) for \"cancel\" in \"knowledge\" [lexical]:"));
    CHECK(fixture.run({"knowledge", "query", "cancel", "--db", "nope", "--output-format", "json"},
                      &out, &err) == 1);
    CHECK(out.empty());
    CHECK(err.find("no knowledge collection named 'nope'") != std::string::npos);
    REQUIRE(fixture.run({"__complete", "knowledge", "query", "--output-format", ""}, &out, &err) ==
            0);
    CHECK(out == "text\njson\n");
}

TEST_CASE(
    "knowledge list on a collection that does not exist is the empty list in every face, and "
    "creates nothing",
    "[commands][knowledge][list][65a]") {
    const Fixture fixture;
    const auto listing = [&fixture]() {
        std::vector<std::string> paths;
        std::error_code code;
        for (const auto& entry :
             std::filesystem::recursive_directory_iterator(fixture.home.path(), code)) {
            paths.push_back(entry.path().string());
        }
        std::ranges::sort(paths);
        return paths;
    };
    const std::vector<std::string> before = listing();
    std::string out;
    std::string err;

    REQUIRE(fixture.run({"knowledge", "list", "--output-format", "json"}, &out, &err) == 0);
    CHECK(err.empty());
    CHECK(out == "{\"data\":[],\"db\":\"knowledge\",\"object\":\"list\"}\n");
    REQUIRE(fixture.run({"knowledge", "list", "--json"}, &out, &err) == 0);
    CHECK(err.empty());
    CHECK(out == "[]\n");
    REQUIRE(fixture.run({"knowledge", "list"}, &out, &err) == 0);
    CHECK(err.empty());
    CHECK(out == "No records in \"knowledge\".\n");
    // An explicit --db that names nothing yet reads empty too, and names it.
    REQUIRE(fixture.run({"knowledge", "list", "--db", "typo", "--output-format", "json"}, &out,
                        &err) == 0);
    CHECK(out == "{\"data\":[],\"db\":\"typo\",\"object\":\"list\"}\n");
    // The document is the shared builder's, byte for byte.
    CHECK(out == apogee::commands::knowledge_list_document("typo", {}).dump() + "\n");
    CHECK(listing() == before);

    // A path is still refused before anything is opened.
    CHECK(fixture.run({"knowledge", "list", "--db", "../x", "--output-format", "json"}, &out,
                      &err) == 1);
    CHECK(out.empty());
    CHECK(err.find("'../x' is not a plain collection name") != std::string::npos);
    // Every other verb still refuses a collection that is not there.
    CHECK(fixture.run({"knowledge", "info", "kr-20260913T120000Z-000000"}, &out, &err) == 1);
    CHECK(err.find("no knowledge collection named 'knowledge'") != std::string::npos);
    CHECK(listing() == before);

    // Once a record exists, the same read answers it.
    REQUIRE(fixture.run({"knowledge", "capture", "Ada: drop it? Bob: yes"}, &out, &err) == 0);
    REQUIRE(fixture.run({"knowledge", "list", "--output-format", "json"}, &out, &err) == 0);
    const nlohmann::json document = nlohmann::json::parse(out);
    CHECK(document.at("db") == "knowledge");
    CHECK(document.at("data").size() == 1);
}

// --- 63f: a member's records are theirs, and sharing is their act ------------

namespace {

/// A scope file for `person`, as `serve` hands a member's device's child.
std::unique_ptr<apogee::httpserver::ScopeFile> member_grant(const Fixture& fixture,
                                                            const std::string& person,
                                                            bool keeps = true) {
    std::string error;
    std::unique_ptr<apogee::httpserver::ScopeFile> file = apogee::httpserver::ScopeFile::write(
        apogee::httpserver::ScopeGrant{
            .device = "phone",
            .scope = {.backends = {"clerk"}, .collections = {"team"}, .commands = {"knowledge"}},
            .kind = "device",
            .person = person,
            .held = true,
            .keeps = keeps},
        fixture.home.path(), error);
    REQUIRE(file != nullptr);
    return file;
}

}  // namespace

TEST_CASE(
    "a member's capture lands in their own knowledge collection, unregistered, and sharing "
    "copies it into a shared collection handed out to them with their person",
    "[commands][knowledge][people][63f]") {
    const Fixture fixture{"embeddings:\n  team: {}\n  payroll: {}\n"};
    const std::string alice = "p_a11ce00000000001";
    std::string out;
    std::string err;
    // The owner's own record, in the install's collection, as before.
    REQUIRE(fixture.run({"knowledge", "capture", "the owner's call"}, &out, &err) == 0);
    REQUIRE(fixture.store().list().size() == 1);
    const std::string owners_config = bytes(fixture.config_path);

    const auto grant = member_grant(fixture, alice);
    const std::string scope_file = grant->path().string();
    REQUIRE(fixture.run({"--scope-file", scope_file, "knowledge", "capture", "--json",
                         "Alice: my own decision"},
                        &out, &err) == 0);
    INFO(err);
    const std::string id = nlohmann::json::parse(out)["record"]["id"].get<std::string>();
    const std::filesystem::path mine =
        fixture.home.path() / "people" / alice / "embeddings" / "knowledge.db";
    REQUIRE(std::filesystem::exists(mine));
    const Store own{mine, fixture.home.path() / "people" / alice / "knowledge" / "raw"};
    REQUIRE(own.list().size() == 1);
    CHECK(own.list().front().raw_ref.find((std::filesystem::path{"people"} / alice).string()) !=
          std::string::npos);
    // Never the install's, and never a config entry.
    CHECK(fixture.store().list().size() == 1);
    CHECK(bytes(fixture.config_path) == owners_config);
    // Her listing reads her own.
    REQUIRE(fixture.run({"--scope-file", scope_file, "knowledge", "list"}, &out, &err) == 0);
    CHECK(out.find(id) != std::string::npos);

    // Shared into a collection handed out to her: copied, with her person, no raw.
    REQUIRE(fixture.run({"--scope-file", scope_file, "knowledge", "share", id, "--into", "team"},
                        &out, &err) == 0);
    INFO(err);
    CHECK(out.find("Shared " + id + " into \"team\"") != std::string::npos);
    const std::vector<Record> shared = fixture.store("team").list();
    REQUIRE(shared.size() == 1);
    CHECK(shared.front().id == id);
    CHECK(shared.front().person == alice);
    CHECK(shared.front().raw_ref.empty());
    CHECK(own.list().size() == 1);  // a copy: hers stays hers

    // One not handed out to her is refused, and nothing is written.
    CHECK(fixture.run({"--scope-file", scope_file, "knowledge", "share", id, "--into", "payroll"},
                      &out, &err) != 0);
    CHECK(err.find("payroll") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.collection("payroll")));
    // A record that is not hers is not found.
    CHECK(fixture.run({"--scope-file", scope_file, "knowledge", "share",
                       fixture.store().list().front().id, "--into", "team"},
                      &out, &err) != 0);
}

TEST_CASE("the owner shares their own record the same way, and it reads as the owner's",
          "[commands][knowledge][people][63f]") {
    const Fixture fixture{"embeddings:\n  team: {}\n"};
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"knowledge", "capture", "--json", "the owner's call"}, &out, &err) == 0);
    const std::string id = nlohmann::json::parse(out)["record"]["id"].get<std::string>();
    REQUIRE(fixture.run({"knowledge", "share", id, "--into", "team"}, &out, &err) == 0);
    INFO(err);
    const std::vector<Record> shared = fixture.store("team").list();
    REQUIRE(shared.size() == 1);
    CHECK(shared.front().person.empty());
    // Sharing into the collection it is already in is refused, naming it.
    CHECK(fixture.run({"knowledge", "share", id, "--into", "knowledge"}, &out, &err) != 0);
}

TEST_CASE("a guest's capture is refused, naming the preset, and nothing of theirs is made",
          "[commands][knowledge][people][63f]") {
    const Fixture fixture;
    const std::string guest = "p_9e57000000000001";
    const auto grant = member_grant(fixture, guest, false);
    std::string out;
    std::string err;
    CHECK(fixture.run({"--scope-file", grant->path().string(), "knowledge", "capture", "hello"},
                      &out, &err) != 0);
    CHECK(err.find("Limited") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.home.path() / "people" / guest));
    CHECK_FALSE(std::filesystem::exists(fixture.collection()));
}
