#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "secrets/devices.h"
#include "support/cli_home.h"
#include "tls/identity.h"

/// `complete --json-schema` (59h): one request held to a schema through the
/// one machinery (`agentloop::run_structured`), on the real command tree in
/// process -- the text form's stdout the conforming JSON alone, the one
/// document of `--output-format json`, the stream's verdict, and a schema
/// refused before anything is asked. No server, registry or TLS identity.
namespace {

using apogee::testing::CliHome;

/// A person's name and an age: what the scripted answers are held to.
constexpr std::string_view kSchema =
    R"({"type": "object", "properties": {"name": {"type": "string"}, "age": {"type": "integer"}}, "required": ["name"]})";

struct Home {
    CliHome home{std::string{}};
    std::filesystem::path schema = home.home() / "person.json";

    explicit Home(std::string_view script) {
        const std::filesystem::path path = home.home() / "turns.json";
        std::ofstream{path} << script;
        std::ofstream{schema} << kSchema;
        std::ofstream{home.config_path(), std::ios::binary | std::ios::trunc}
            << "backends:\n  mock:\n    type: mock\n    model_path: " << path.generic_string()
            << "\nmodels:\n  default: mock\nmemory:\n  recall: false\n";
    }

    int run(const std::vector<std::string>& args, std::string* out, std::string* err) const {
        return home.run(args, out, err);
    }
};

constexpr std::string_view kConforming =
    R"({"turns": [{"text": "{\"name\": \"Ada\", \"age\": 36}"}]})";
constexpr std::string_view kProseFirst = R"({"turns": [
  {"text": "Sure! Here is the person you asked about."},
  {"text": "{\"name\": \"Ada\"}"}]})";
constexpr std::string_view kProseTwice = R"({"turns": [
  {"text": "Sure! Here is the person you asked about."},
  {"text": "I really cannot say."}]})";

}  // namespace

TEST_CASE("complete --json-schema prints the conforming JSON alone on stdout",
          "[cli][complete][structured][59h]") {
    const Home home{kConforming};
    std::string out;
    std::string err;
    REQUIRE(
        home.run({"complete", "-q", "-m", "mock", "--json-schema", R"({"type":"object"})", "hi"},
                 &out, &err) == 0);
    INFO(err);
    // Compact, and nothing else: `| jq .` reads it.
    CHECK(out == "{\"age\":36,\"name\":\"Ada\"}\n");

    // A path to a .json file is the other form.
    out.clear();
    REQUIRE(home.run({"complete", "-q", "-m", "mock", "--json-schema", home.schema.string(), "hi"},
                     &out, &err) == 0);
    CHECK(nlohmann::json::parse(out) == nlohmann::json{{"name", "Ada"}, {"age", 36}});
}

TEST_CASE("complete --output-format json is one document with the verdict",
          "[cli][complete][structured][59h]") {
    SECTION("prose first, then JSON: two attempts, conforming") {
        const Home home{kProseFirst};
        std::string out;
        std::string err;
        REQUIRE(home.run({"complete", "-m", "mock", "--json-schema", home.schema.string(),
                          "--output-format", "json", "hi"},
                         &out, &err) == 0);
        INFO(err);
        const nlohmann::json doc = nlohmann::json::parse(out, nullptr, false);
        REQUIRE(doc.is_object());
        CHECK_FALSE(doc.contains("type"));
        CHECK(doc.at("conforms") == true);
        CHECK(doc.at("attempts") == 2);
        CHECK(doc.at("json") == nlohmann::json{{"name", "Ada"}});
        CHECK(doc.at("errors") == nlohmann::json::array());
        CHECK(doc.at("model") == "mock");
        // One document: one line.
        CHECK(out.find('\n') == out.size() - 1);
    }
    SECTION("prose twice: the document says so, its text raw, and the exit is 2") {
        const Home home{kProseTwice};
        std::string out;
        std::string err;
        CHECK(home.run({"complete", "-m", "mock", "--json-schema", home.schema.string(),
                        "--output-format", "json", "hi"},
                       &out, &err) == 2);
        const nlohmann::json doc = nlohmann::json::parse(out, nullptr, false);
        REQUIRE(doc.is_object());
        CHECK(doc.at("conforms") == false);
        CHECK(doc.at("attempts") == 2);
        CHECK(doc.at("text") == "I really cannot say.");
        CHECK_FALSE(doc.contains("json"));
        CHECK_FALSE(doc.at("errors").empty());
    }
    SECTION("no schema: the plain answer's document") {
        const Home home{kConforming};
        std::string out;
        std::string err;
        REQUIRE(home.run({"complete", "-m", "mock", "--output-format", "json", "hi"}, &out, &err) ==
                0);
        const nlohmann::json doc = nlohmann::json::parse(out, nullptr, false);
        REQUIRE(doc.is_object());
        CHECK(doc.at("text") == "{\"name\": \"Ada\", \"age\": 36}");
        CHECK(doc.at("finish_reason") == "stop");
        CHECK_FALSE(doc.contains("conforms"));
    }
}

TEST_CASE("complete --json-schema that never conforms fails out loud with exit 2",
          "[cli][complete][structured][59h]") {
    const Home home{kProseTwice};
    std::string out;
    std::string err;
    CHECK(home.run({"complete", "-q", "-m", "mock", "--json-schema", home.schema.string(), "hi"},
                   &out, &err) == 2);
    // Nothing on stdout a decoder could mistake for an answer.
    CHECK(out.empty());
    CHECK(err.find("does not conform") != std::string::npos);
    CHECK(err.find("/: the answer is not a JSON object") != std::string::npos);
    CHECK(err.find("I really cannot say.") != std::string::npos);
}

TEST_CASE("complete --json-schema's stream ends in a result carrying the verdict",
          "[cli][complete][structured][59h]") {
    const Home home{kProseFirst};
    std::string out;
    std::string err;
    REQUIRE(home.run({"complete", "-m", "mock", "--json-schema", home.schema.string(),
                      "--output-format", "stream-json", "hi"},
                     &out, &err) == 0);
    std::vector<nlohmann::json> lines;
    std::istringstream stream{out};
    int answers = 0;
    for (std::string line; std::getline(stream, line);) {
        lines.push_back(nlohmann::json::parse(line));
        answers += lines.back().at("type") == "answer_start" ? 1 : 0;
    }
    REQUIRE_FALSE(lines.empty());
    // Both attempts stream, each in its own answer_start/answer_end.
    CHECK(answers == 2);
    const nlohmann::json& result = lines.back();
    CHECK(result.at("type") == "result");
    CHECK(result.at("conforms") == true);
    CHECK(result.at("attempts") == 2);
    CHECK(result.at("json") == nlohmann::json{{"name", "Ada"}});
    // The session says no user line here takes one: complete reads none.
    CHECK(lines.front().at("capabilities").at("structured_output") == false);
}

TEST_CASE("the schema reaches the backend twice over: natively and in the system prompt",
          "[cli][complete][structured][59h]") {
    // The mock echoes what the request carried, as a conforming object.
    const Home home{
        R"({"turns": [{"text": "{\"schema\": {{response_schema:json}}, \"system\": {{system:json}}}"}]})"};
    std::string out;
    std::string err;
    REQUIRE(
        home.run(
            {"complete", "-m", "mock", "--json-schema",
             R"({"type":"object","properties":{"schema":{"type":"string"},"system":{"type":"string"}}})",
             "--output-format", "json", "-s", "Be brief.", "hi"},
            &out, &err) == 0);
    INFO(out << err);
    const nlohmann::json doc = nlohmann::json::parse(out);
    REQUIRE(doc.at("conforms") == true);
    const std::string schema = doc.at("json").at("schema");
    const std::string system = doc.at("json").at("system");
    // As written, its order kept (26f): the native mode's copy.
    CHECK(
        schema ==
        R"({"type":"object","properties":{"schema":{"type":"string"},"system":{"type":"string"}}})");
    // The person's system prompt, then the OUTPUT FORMAT block: every backend
    // reads that one, a vendor CLI included.
    CHECK(system.starts_with("Be brief."));
    CHECK(system.find("OUTPUT FORMAT") != std::string::npos);
    CHECK(system.find(R"("system":{"type":"string"})") != std::string::npos);
}

TEST_CASE("a schema that cannot be honored is refused with exit 1 before anything is built",
          "[cli][complete][structured][59h]") {
    // A script that does not exist: a backend built, let alone called, would
    // have said so instead.
    CliHome home{std::string{}};
    std::ofstream{home.config_path(), std::ios::binary | std::ios::trunc}
        << "backends:\n  mock:\n    type: mock\n    model_path: "
        << (home.home() / "missing.json").generic_string() << "\nmodels:\n  default: mock\n";
    std::string out;
    std::string err;
    CHECK(home.run({"complete", "-m", "mock", "--json-schema", R"({"type": 7})", "hi"}, &out,
                   &err) == 1);
    CHECK(out.empty());
    CHECK(err.find("--json-schema") != std::string::npos);
    CHECK(err.find("not a valid JSON Schema") != std::string::npos);
    CHECK(err.find("missing.json") == std::string::npos);

    CHECK(home.run({"complete", "-m", "mock", "--json-schema", "[1]", "hi"}, &out, &err) == 1);
    CHECK(home.run({"complete", "-m", "mock", "--json-schema",
                    (home.home() / "nowhere.json").string(), "hi"},
                   &out, &err) == 1);
    CHECK(err.find("nowhere.json") != std::string::npos);
    // One document cannot hold several backends' answers.
    err.clear();
    CHECK(home.run({"complete", "--all-backends", "--output-format", "json", "hi"}, &out, &err) ==
          1);
    CHECK(err.find("--all-backends") != std::string::npos);
}

TEST_CASE("complete --json-schema needs no server, pairing or TLS identity",
          "[cli][complete][structured][59h]") {
    const Home home{kConforming};
    std::string out;
    std::string err;
    REQUIRE(
        home.run({"complete", "-q", "-m", "mock", "--json-schema", R"({"type":"object"})", "hi"},
                 &out, &err) == 0);
    CHECK_FALSE(out.empty());
    // Nothing of the harness server was asked for, or made.
    const std::filesystem::path config = home.home.config_path();
    CHECK_FALSE(std::filesystem::exists(apogee::secrets::devices_path(config)));
    CHECK_FALSE(std::filesystem::exists(apogee::tls::identity_key_path(config)));
    CHECK_FALSE(std::filesystem::exists(apogee::tls::identity_cert_path(config)));
}
