#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "cli/symphonies_cmd.h"
#include "contracts/config.h"
#include "contracts/config_edit.h"
#include "support/cli_home.h"
#include "symphony/definition.h"
#include "symphony/view.h"

/// `apogee symphonies` in process (27q): list shows the shipped and the
/// user's distinctly, show prints a definition's stages and contracts,
/// create goes through the scaffold and refuses a backend at parse, delete
/// is the inverse, and play runs the stages over scripted members -- each
/// one said, the output printed, one JSON document with --output-format.
namespace {

using apogee::testing::CliHome;

/// Two mock members, each echoing the brief it was sent, under suite `duo`.
std::string config_with(const std::filesystem::path& scripts, const std::string& extra = {}) {
    std::filesystem::create_directories(scripts);
    std::ofstream{scripts / "root.json"} << R"({"turns": [{"text": "ROOT<{{last_user}}>"}]})";
    std::ofstream{scripts / "helper.json"} << R"({"turns": [{"text": "HELPER<{{last_user}}>"}]})";
    std::ofstream{scripts / "mute.json"} << R"({"turns": [{"text": ""}]})";
    return "# PRESERVE-ME\nbackends:\n"
           "  root:\n    type: mock\n    model_path: " +
           (scripts / "root.json").generic_string() +
           "\n  helper:\n    type: mock\n    model_path: " +
           (scripts / "helper.json").generic_string() +
           "\n  mute:\n    type: mock\n    model_path: " +
           (scripts / "mute.json").generic_string() +
           "\nmodels:\n  default: root\n  default_suite: duo\nmemory:\n  recall: false\n"
           "suites:\n  duo:\n    members:\n      chat: root\n      utility: helper\n"
           "  muted:\n    members:\n      chat: mute\n      utility: helper\n" +
           extra;
}

struct Home {
    CliHome home{std::string{}};

    explicit Home(const std::string& extra = {}) {
        std::ofstream{home.config_path(), std::ios::binary | std::ios::trunc}
            << config_with(home.home() / "scripts", extra);
    }

    [[nodiscard]] int run(const std::vector<std::string>& args, std::string* out, std::string* err,
                          const std::string& stdin_text = {}) const {
        const std::istringstream fed{stdin_text};
        std::streambuf* old_in = std::cin.rdbuf(fed.rdbuf());
        const int code = home.run(args, out, err);
        std::cin.rdbuf(old_in);
        return code;
    }

    [[nodiscard]] int run(const std::vector<std::string>& args) const {
        std::string out;
        std::string err;
        return run(args, &out, &err);
    }
};

}  // namespace

TEST_CASE("list shows the shipped starters and the user's definitions distinctly",
          "[commands][symphonies]") {
    const Home home{
        "symphonies:\n  mine:\n    description: Mine.\n    stages:\n      - {name: a, role: "
        "utility, prompt: '{{input}}'}\n  extract-facts:\n    stages:\n      - {name: a, role: "
        "extraction, prompt: '{{input}}'}\n"};
    std::filesystem::create_directories(home.home.home() / "symphonies");
    std::ofstream{home.home.home() / "symphonies" / "dropped.yaml"}
        << "stages:\n  - {name: a, role: chat, prompt: '{{input}}'}\n";
    std::string out;
    std::string err;
    REQUIRE(home.run({"symphonies", "list"}, &out, &err) == 0);
    CHECK_THAT(out, Catch::Matchers::StartsWith("NAME"));
    CHECK_THAT(out,
               Catch::Matchers::Matches(
                   "(?:.|\n)*describe-answer +vision → chat +shipped +Describe an image(?:.|\n)*"));
    CHECK_THAT(out,
               Catch::Matchers::Matches(
                   "(?:.|\n)*extract-facts +extraction +config \\(overrides shipped\\)(?:.|\n)*"));
    CHECK_THAT(out, Catch::Matchers::Matches("(?:.|\n)*mine +utility +config +Mine\\.(?:.|\n)*"));
    CHECK_THAT(out, Catch::Matchers::Matches("(?:.|\n)*dropped +chat +file(?:.|\n)*"));

    // The JSON read is the one view, byte for byte.
    REQUIRE(home.run({"symphonies", "list", "--output-format", "json"}, &out, &err) == 0);
    const apogee::harness::Config config = apogee::harness::load_config(home.home.config_path());
    CHECK(out == apogee::symphony::list_document(
                     apogee::symphony::catalog(config, home.home.home() / "symphonies"))
                         .dump() +
                     "\n");
    CHECK(home.run({"symphonies", "list", "--output-format", "stream-json"}) != 0);
}

TEST_CASE("show prints a definition's input, stages and contracts", "[commands][symphonies]") {
    const Home home;
    std::string out;
    std::string err;
    REQUIRE(home.run({"symphonies", "show", "extract-facts"}, &out, &err) == 0);
    CHECK_THAT(out, Catch::Matchers::StartsWith("extract-facts  ·  shipped\n"));
    CHECK_THAT(out, Catch::Matchers::ContainsSubstring("input: The text to read.\n"));
    CHECK_THAT(out, Catch::Matchers::ContainsSubstring(
                        "stage 1/1  extract  ·  role extraction  ·  brief up to 4096 tokens, "
                        "answer up to 800 tokens\n"));
    CHECK_THAT(out, Catch::Matchers::ContainsSubstring("  answer held to its schema:\n    {\n"));
    REQUIRE(home.run({"symphonies", "show", "summarize-verify", "--output-format", "json"}, &out,
                     &err) == 0);
    const nlohmann::json document = nlohmann::json::parse(out);
    CHECK(document["object"] == "symphony");
    CHECK(document["stages"].size() == 2);
    CHECK(home.run({"symphonies", "show", "nope"}, &out, &err) == 1);
    CHECK_THAT(err, Catch::Matchers::ContainsSubstring("no symphony named 'nope'"));
}

TEST_CASE("create writes the entry through the scaffold; a backend is refused at parse",
          "[commands][symphonies]") {
    const Home home;
    const std::string before = home.home.config_text();
    std::string out;
    std::string err;
    CHECK(home.run({"symphonies", "create", "bad", "--stage", "one:helper:Do {{input}}"}, &out,
                   &err) == 1);
    CHECK_THAT(err, Catch::Matchers::ContainsSubstring(
                        "'helper' is a backend -- a stage names the role it plays"));
    CHECK(home.run({"symphonies", "create", "bad", "--stage", "one:wizard:Do {{input}}"}, &out,
                   &err) == 1);
    CHECK_THAT(err, Catch::Matchers::ContainsSubstring("'wizard' is not a role"));
    CHECK(home.run({"symphonies", "create", "bad", "--stage", "no-colons"}, &out, &err) == 1);
    CHECK(home.home.config_text() == before);

    REQUIRE(home.run({"symphonies", "create", "pair", "--description", "Two steps.", "--stage",
                      "first:utility:Do: {{input}}", "--stage",
                      "second:chat:Check {{first}} against {{input}}"},
                     &out, &err) == 0);
    CHECK_THAT(out, Catch::Matchers::StartsWith("created symphony 'pair' (utility → chat)\n"));
    CHECK(home.home.config_text() == before + R"YAML(
symphonies:
  pair:
    description: Two steps.
    stages:
      - name: first
        role: utility
        prompt: "Do: {{input}}"
      - name: second
        role: chat
        prompt: "Check {{first}} against {{input}}"
)YAML");
    CHECK(home.run({"symphonies", "create", "pair", "--stage", "a:chat:{{input}}"}, &out, &err) ==
          1);
    CHECK_THAT(err, Catch::Matchers::ContainsSubstring("already exists"));
    REQUIRE(home.run({"symphonies", "create", "copy", "--from", "summarize-verify"}, &out, &err) ==
            0);
    const apogee::harness::Config config = apogee::harness::load_config(home.home.config_path());
    REQUIRE(config.find_symphony("copy") != nullptr);
    CHECK(config.find_symphony("copy")->stages.size() == 2);
    CHECK(home.run({"symphonies", "create", "x", "--from", "copy", "--stage", "a:chat:{{input}}"},
                   &out, &err) == 1);

    // Delete is the exact inverse; a starter has no entry to delete.
    REQUIRE(home.run({"symphonies", "delete", "copy"}) == 0);
    REQUIRE(home.run({"symphonies", "delete", "pair"}, &out, &err) == 0);
    CHECK(home.home.config_text() == before + "\nsymphonies:\n");
    CHECK(home.run({"symphonies", "delete", "summarize-verify"}, &out, &err) == 1);
    CHECK_THAT(err, Catch::Matchers::ContainsSubstring("is a shipped starter"));
}

TEST_CASE("play runs the stages under the active suite, says each, and prints the output",
          "[commands][symphonies]") {
    const Home home;
    std::string out;
    std::string err;
    REQUIRE(home.run({"symphonies", "play", "summarize-verify", "--input", "The cat sat."}, &out,
                     &err) == 0);
    // The chat member's echo of its brief holds the utility member's echo of
    // its own: stage one's answer reached stage two.
    CHECK_THAT(out, Catch::Matchers::StartsWith("ROOT<Here is a passage and a summary of it."));
    CHECK_THAT(out, Catch::Matchers::ContainsSubstring(
                        "Summary:\nHELPER<Summarize the passage below in at most three "
                        "sentences."));
    CHECK_THAT(out, Catch::Matchers::EndsWith(">\n"));
    // Each stage said, on stderr, as 26n's side calls are.
    CHECK_THAT(err, Catch::Matchers::StartsWith(
                        "stage 1/2 summarize — asking utility (helper): Summarize the passage "
                        "below in at most three sentences. Keep…"));
    CHECK_THAT(err, Catch::Matchers::ContainsSubstring(
                        "\nstage 2/2 verify — asking chat (root): Here is a passage and a "
                        "summary of it."));

    SECTION("the input from stdin") {
        REQUIRE(home.run({"symphonies", "play", "summarize-verify", "-q"}, &out, &err,
                         "Piped passage.\n") == 0);
        CHECK_THAT(out, Catch::Matchers::ContainsSubstring("Passage:\nPiped passage.\n\n"));
        CHECK(err.empty());
    }
    SECTION("one JSON document, and nothing else on stdout") {
        REQUIRE(home.run({"symphonies", "play", "summarize-verify", "--input", "x",
                          "--output-format", "json"},
                         &out, &err) == 0);
        const nlohmann::json document = nlohmann::json::parse(out);
        CHECK(document["object"] == "symphony.play");
        CHECK(document["suite"] == "duo");
        CHECK(document["stages"].size() == 2);
        CHECK(document["stages"][0]["backend"] == "helper");
        CHECK(document["output"] == document["stages"][1]["answer"]);
        CHECK(err.empty());
    }
    SECTION("--suite picks the members for this run") {
        CHECK(
            home.run({"symphonies", "play", "summarize-verify", "--input", "x", "--suite", "muted"},
                     &out, &err) == 2);
        CHECK(out.empty());
        CHECK_THAT(err, Catch::Matchers::ContainsSubstring(
                            "apogee symphonies: stage 2/2 verify (chat): 'mute' gave no answer"));
        CHECK(
            home.run({"symphonies", "play", "summarize-verify", "--input", "x", "--suite", "nope"},
                     &out, &err) == 1);
        CHECK_THAT(err, Catch::Matchers::ContainsSubstring("no suite named 'nope'"));
    }
    SECTION("an input the definition cannot take is refused before anything runs") {
        CHECK(home.run({"symphonies", "play", "summarize-verify"}, &out, &err) == 1);
        CHECK_THAT(err, Catch::Matchers::ContainsSubstring(
                            "reads its input (The passage to summarize.), and none was given -- "
                            "pass --input"));
        CHECK(home.run({"symphonies", "play", "describe-answer", "--input", "how many?"}, &out,
                       &err) == 1);
        CHECK_THAT(err, Catch::Matchers::ContainsSubstring("takes an image with its input"));
        CHECK(out.empty());
    }
    SECTION("a spec file by its path") {
        const std::filesystem::path spec = home.home.home() / "one.yaml";
        std::ofstream{spec} << "stages:\n  - {name: echo, role: chat, prompt: 'Say {{input}}'}\n";
        REQUIRE(home.run({"symphonies", "play", spec.string(), "--input", "hi", "-q"}, &out,
                         &err) == 0);
        CHECK(out == "ROOT<Say hi>\n");
    }
}

TEST_CASE("a chain is created, listed, shown and played as any symphony (27r)",
          "[commands][symphonies]") {
    const Home home;
    const std::string before = home.home.config_text();
    std::string out;
    std::string err;
    // --stage and --play interleave in the order they are written.
    REQUIRE(home.run({"symphonies", "create", "digest", "--play", "summary:summarize-verify",
                      "--stage", "note:chat:Note {{summary}}", "--play",
                      "again:summarize-verify:{{note}} / {{input}}"},
                     &out, &err) == 0);
    CHECK_THAT(out, Catch::Matchers::StartsWith(
                        "created symphony 'digest' (play:summarize-verify → chat → "
                        "play:summarize-verify)\n"));
    CHECK(home.home.config_text() == before + R"YAML(
symphonies:
  digest:
    stages:
      - name: summary
        play: summarize-verify
      - name: note
        role: chat
        prompt: "Note {{summary}}"
      - name: again
        play: summarize-verify
        input: "{{note}} / {{input}}"
)YAML");

    REQUIRE(home.run({"symphonies", "list"}, &out, &err) == 0);
    CHECK_THAT(out, Catch::Matchers::Matches(
                        "(?:.|\n)*digest +play:summarize-verify → chat → play:summarize-verify +"
                        "config(?:.|\n)*"));
    REQUIRE(home.run({"symphonies", "show", "digest"}, &out, &err) == 0);
    CHECK_THAT(out, Catch::Matchers::ContainsSubstring(
                        "stage 1/3  summary  ·  plays summarize-verify  ·  given the symphony's "
                        "input\n"));
    CHECK_THAT(out, Catch::Matchers::ContainsSubstring(
                        "stage 3/3  again  ·  plays summarize-verify  ·  given:\n    {{note}} / "
                        "{{input}}\n"));
    CHECK_THAT(out, Catch::Matchers::ContainsSubstring(
                        "one play: 5 member calls, one after another, 2 symphonies deep (the cap "
                        "is 4)\n"));

    // Played: every stage a member call, each line its position.
    REQUIRE(home.run({"symphonies", "play", "digest", "--input", "P"}, &out, &err) == 0);
    CHECK_THAT(err, Catch::Matchers::StartsWith(
                        "digest → summarize-verify, stage 1/2 summarize — asking utility "
                        "(helper): "));
    CHECK_THAT(err, Catch::Matchers::ContainsSubstring(
                        "\ndigest → summarize-verify, stage 2/2 verify — asking chat (root): "));
    CHECK_THAT(err, Catch::Matchers::ContainsSubstring(
                        "\ndigest, stage 2/3 note — asking chat (root): Note ROOT<"));
    // The last play's input is the note's answer and the chain's input.
    CHECK_THAT(out, Catch::Matchers::ContainsSubstring("Passage:\nROOT<Note ROOT<"));
    CHECK_THAT(out, Catch::Matchers::ContainsSubstring("> / P\n"));
    REQUIRE(home.run({"symphonies", "play", "digest", "--input", "P", "--output-format", "json"},
                     &out, &err) == 0);
    const nlohmann::json document = nlohmann::json::parse(out);
    REQUIRE(document["stages"].size() == 3);
    CHECK(document["stages"][0]["play"] == "summarize-verify");
    CHECK(document["stages"][0]["stages"].size() == 2);
    CHECK(document["stages"][1]["role"] == "chat");
    CHECK(document["output"] == document["stages"][2]["answer"]);

    // A loop through another entry is refused at create, the file untouched.
    const std::string with_digest = home.home.config_text();
    CHECK(home.run({"symphonies", "create", "summarize-verify", "--play", "x:digest"}, &out,
                   &err) == 1);
    CHECK_THAT(err, Catch::Matchers::ContainsSubstring(
                        "a loop, summarize-verify → digest → summarize-verify"));
    CHECK(home.home.config_text() == with_digest);
    CHECK(home.run({"symphonies", "create", "bad", "--play", "nocolon"}, &out, &err) == 1);
    CHECK_THAT(err, Catch::Matchers::ContainsSubstring("expected NAME:SYMPHONY[:INPUT]"));
}

TEST_CASE(
    "create sets each stage's image, caps and schema by its name, and the image plays "
    "(APG-32)",
    "[commands][symphonies]") {
    // Suite `eyes`: a vision member, and a chat member whose answer is the
    // answer cap its request carried.
    const Home home{
        "  eyes:\n    members:\n      vision: helper\n      chat: capped\n"
        "      utility: helper\n"};
    const std::filesystem::path scripts = home.home.home() / "scripts";
    std::ofstream{scripts / "capped.json"} << R"({"turns": [{"text": "CAPPED<{{max_tokens}}>"}]})";
    std::string text = home.home.config_text();
    text.replace(text.find("\nmodels:\n"), 1,
                 "\n  capped:\n    type: mock\n    model_path: " +
                     (scripts / "capped.json").generic_string() + "\n");
    std::ofstream{home.home.config_path(), std::ios::binary | std::ios::trunc} << text;
    const std::string before = home.home.config_text();
    const std::vector<std::string> screen{
        "symphonies",        "create",
        "screen-to-swiftui", "--input-image",
        "--stage",           "audit:vision:Audit this screen: {{input}}",
        "--stage",           "fix:chat:Fix it: {{audit}}"};
    std::string out;
    std::string err;

    // The ticket's report: an image input, and no way to give a stage it.
    CHECK(home.run(screen, &out, &err) == 1);
    CHECK_THAT(err, Catch::Matchers::ContainsSubstring(
                        "the input takes an image and no stage is given it"));
    CHECK(home.home.config_text() == before);

    // Each setting by its stage's name: the entry a spec file would hold.
    std::vector<std::string> marked = screen;
    marked.insert(marked.end(), {"--stage-image", "audit", "--stage-answer-tokens", "fix=4000",
                                 "--stage-brief-tokens", "audit=2000"});
    REQUIRE(home.run(marked, &out, &err) == 0);
    CHECK_THAT(
        out, Catch::Matchers::StartsWith("created symphony 'screen-to-swiftui' (vision → chat)\n"));
    // The play line names the image an image symphony takes.
    CHECK_THAT(out, Catch::Matchers::ContainsSubstring(
                        "Play it:  apogee symphonies play screen-to-swiftui --input \"…\" "
                        "--image screen.png\n"));
    CHECK(home.home.config_text() == before + R"YAML(
symphonies:
  screen-to-swiftui:
    input:
      image: true
    stages:
      - name: audit
        role: vision
        image: true
        brief_tokens: 2000
        prompt: "Audit this screen: {{input}}"
      - name: fix
        role: chat
        answer_tokens: 4000
        prompt: "Fix it: {{audit}}"
)YAML");
    REQUIRE(home.run({"symphonies", "show", "screen-to-swiftui"}, &out, &err) == 0);
    CHECK_THAT(out, Catch::Matchers::ContainsSubstring(
                        "stage 1/2  audit  ·  role vision  ·  given the image  ·  brief up to "
                        "2000 tokens"));
    CHECK_THAT(out, Catch::Matchers::ContainsSubstring("answer up to 4000 tokens"));

    // Played with --image on scripted members: the cap reaches the request.
    const std::filesystem::path picture = home.home.home() / "screen.png";
    std::ofstream{picture, std::ios::binary} << "PNGBYTES";
    CHECK(home.run({"symphonies", "play", "screen-to-swiftui", "--input", "Login", "--suite",
                    "eyes", "-q"},
                   &out, &err) == 1);
    CHECK_THAT(err, Catch::Matchers::ContainsSubstring("takes an image with its input"));
    REQUIRE(home.run({"symphonies", "play", "screen-to-swiftui", "--input", "Login", "--image",
                      picture.string(), "--suite", "eyes", "--output-format", "json"},
                     &out, &err) == 0);
    const nlohmann::json played = nlohmann::json::parse(out);
    REQUIRE(played["stages"].size() == 2);
    CHECK(played["stages"][0]["backend"] == "helper");
    CHECK(played["stages"][0]["answer"] == "HELPER<Audit this screen: Login>");
    CHECK(played["output"] == "CAPPED<4000>");
    const std::string created = home.home.config_text();

    SECTION("a schema, and settings on a copied symphony's stages") {
        REQUIRE(home.run(
                    {"symphonies", "create", "held", "--from", "summarize-verify", "--stage-schema",
                     R"(verify={"type": "object"})", "--stage-answer-tokens", "summarize=600"},
                    &out, &err) == 0);
        const apogee::harness::Config config =
            apogee::harness::load_config(home.home.config_path());
        const apogee::harness::SymphonySpec* held = config.find_symphony("held");
        REQUIRE(held != nullptr);
        CHECK(held->stages[0].answer_tokens == 600);
        CHECK(held->stages[1].schema == R"({"type": "object"})");
    }
    SECTION("a setting naming no stage, or written wrong, is refused by the flag") {
        std::vector<std::string> wrong = screen;
        wrong.insert(wrong.end(), {"--stage-image", "nope"});
        CHECK(home.run(wrong, &out, &err) == 1);
        CHECK_THAT(err, Catch::Matchers::ContainsSubstring(
                            "--stage-image 'nope': the symphony has no stage of that name (its "
                            "stages: audit, fix)"));
        wrong = screen;
        wrong.insert(wrong.end(), {"--stage-image", "audit", "--stage-answer-tokens", "fix"});
        CHECK(home.run(wrong, &out, &err) == 1);
        CHECK_THAT(err, Catch::Matchers::ContainsSubstring(
                            "--stage-answer-tokens 'fix': expected NAME=N"));
        wrong = screen;
        wrong.insert(wrong.end(), {"--stage-image", "audit", "--stage-answer-tokens", "fix=lots"});
        CHECK(home.run(wrong, &out, &err) == 1);
        CHECK_THAT(err, Catch::Matchers::ContainsSubstring("'lots' is not a whole number"));
        wrong = screen;
        wrong.insert(wrong.end(), {"--stage-image", "audit", "--stage-brief-tokens", "audit=1",
                                   "--stage-brief-tokens", "audit=2"});
        CHECK(home.run(wrong, &out, &err) == 1);
        CHECK_THAT(err, Catch::Matchers::ContainsSubstring(
                            "--stage-brief-tokens names stage 'audit' twice"));
        CHECK(home.home.config_text() == created);
    }
    SECTION("what a value may be is the spec loader's rule, in its words") {
        std::vector<std::string> wrong = screen;
        wrong.insert(wrong.end(), {"--stage-image", "audit", "--stage-answer-tokens", "fix=0"});
        CHECK(home.run(wrong, &out, &err) == 1);
        CHECK_THAT(err, Catch::Matchers::ContainsSubstring("answer_tokens: must be at least 1"));
        CHECK(home.run({"symphonies", "create", "x", "--stage", "a:chat:{{input}}", "--stage-image",
                        "a"},
                       &out, &err) == 1);
        CHECK_THAT(err, Catch::Matchers::ContainsSubstring(
                            "the stage takes the input's image, and the input takes none"));
        CHECK(home.run({"symphonies", "create", "x", "--play", "a:summarize-verify",
                        "--stage-answer-tokens", "a=100"},
                       &out, &err) == 1);
        CHECK_THAT(err,
                   Catch::Matchers::ContainsSubstring("a play stage makes no call of its own"));
        CHECK(home.run({"symphonies", "create", "x", "--stage", "a:chat:{{input}}",
                        "--stage-schema", "a=[1]"},
                       &out, &err) == 1);
        CHECK_THAT(err, Catch::Matchers::ContainsSubstring("schema: not a JSON object"));
        CHECK(home.home.config_text() == created);
    }
}

TEST_CASE("a chain's budget is the config's symphony_caps, stopping it named (27r)",
          "[commands][symphonies]") {
    const Home home{
        "symphony_caps:\n  stage_calls: 3\nsymphonies:\n  twice:\n    stages:\n"
        "      - {name: a, play: summarize-verify}\n"
        "      - {name: b, play: summarize-verify}\n"};
    std::string out;
    std::string err;
    // Each play of the starter is two calls; the chain's fourth is past the cap.
    CHECK(home.run({"symphonies", "play", "twice", "--input", "P"}, &out, &err) == 1);
    CHECK(out.empty());
    CHECK_THAT(err, Catch::Matchers::ContainsSubstring(
                        "apogee symphonies: twice → summarize-verify, stage 2/2 verify (chat): "
                        "the play's budget is spent -- 3 of 3 member calls made"));
    // The starter alone is inside the same cap.
    REQUIRE(home.run({"symphonies", "play", "summarize-verify", "--input", "P", "-q"}, &out,
                     &err) == 0);
}

namespace {

/// CLI-M53's fixture: a JSONC home as `config init` and `config add-backend
/// echo --type mock` leave it -- the shipped template, one mock backend.
struct JsoncHome {
    CliHome home{std::string{apogee::harness::config_template()}, "config.json"};

    JsoncHome() {
        std::string out;
        std::string err;
        const int code = home.run({"config", "add-backend", "echo", "--type", "mock"}, &out, &err);
        INFO(err);
        REQUIRE(code == 0);
    }

    [[nodiscard]] int run(const std::vector<std::string>& args, std::string* out,
                          std::string* err) const {
        return home.run(args, out, err);
    }
};

/// The last line `text` holds, its newline dropped.
std::string last_line(std::string text) {
    while (!text.empty() && text.back() == '\n') {
        text.pop_back();
    }
    const std::size_t at = text.rfind('\n');
    return at == std::string::npos ? text : text.substr(at + 1);
}

constexpr std::string_view kNameRule =
    "is not one both config formats can edit -- a name is letters, digits, '_', '-', '.' and "
    "'/', first neither '-' nor '.', and not null";

}  // namespace

TEST_CASE("a symphony the CLI writes into a JSONC config is one it can delete",
          "[commands][symphonies][jsonc][M53]") {
    const JsoncHome home;
    std::string out;
    std::string err;
    REQUIRE(home.run({"symphonies", "create", "--stage", "s:chat:Echo: {{input}}", "first"}, &out,
                     &err) == 0);

    // A new dash name is refused before a byte is written, as every other
    // section refuses it (55f) -- the section there or not.
    const std::string before = home.home.config_text();
    CHECK(home.run({"symphonies", "create", "--stage", "s:chat:Echo: {{input}}", "--", "-y"}, &out,
                   &err) == 1);
    CHECK(last_line(err) == "apogee symphonies: symphony name '-y' " + std::string{kNameRule});
    CHECK(out.empty());
    CHECK(home.home.config_text() == before);

    // One already there -- hand-written, or by an older binary -- still
    // shows and plays, and its delete and replace are refused by name.
    std::string text = before;
    const std::size_t first = text.find("\"first\": {");
    REQUIRE(first != std::string::npos);
    text.insert(first,
                "\"-x\": {\"stages\": [{\"name\": \"s\", \"role\": \"chat\", \"prompt\": "
                "\"Hand: {{input}}\"}]},\n    ");
    std::ofstream{home.home.config_path(), std::ios::binary | std::ios::trunc} << text;
    CHECK(home.run({"symphonies", "delete", "--", "-x"}, &out, &err) == 1);
    CHECK(last_line(err) == "apogee symphonies: symphony '-x' " + std::string{kNameRule});
    CHECK(home.home.config_text() == text);
    CHECK(home.run({"symphonies", "create", "--force", "--stage", "s:chat:Changed: {{input}}", "--",
                    "-x"},
                   &out, &err) == 1);
    CHECK(last_line(err) == "apogee symphonies: symphony name '-x' " + std::string{kNameRule});
    CHECK(home.home.config_text() == text);
    const int shown = home.run({"symphonies", "show", "--", "-x"}, &out, &err);
    CHECK(shown == 0);
    const int played = home.run({"symphonies", "play", "--input", "hi", "--", "-x"}, &out, &err);
    INFO(err);
    CHECK(played == 0);
    // Completion keeps offering it: the loader reads it, the verb says why not.
    REQUIRE(home.run({"__complete", "symphonies", "delete", ""}, &out, &err) == 0);
    CHECK(("\n" + out).find("\n-x\n") != std::string::npos);
    CHECK(home.home.config_text() == text);
}

TEST_CASE("symphonies delete finds an entry as show does and names it by its own key",
          "[commands][symphonies][M53]") {
    const JsoncHome home;
    std::string out;
    std::string err;
    REQUIRE(home.run({"symphonies", "create", "--stage", "s:chat:Echo: {{input}}", "first"}, &out,
                     &err) == 0);
    REQUIRE(home.run({"symphonies", "show", "--", " first"}, &out, &err) == 0);
    const int trimmed = home.run({"symphonies", "delete", "--", " first"}, &out, &err);
    INFO(err);
    REQUIRE(trimmed == 0);
    CHECK(out.starts_with("removed symphony 'first' from "));
    CHECK(apogee::harness::load_config(home.home.config_path()).find_symphony("first") == nullptr);
    REQUIRE(home.run({"symphonies", "create", "--stage", "s:chat:Echo: {{input}}", "first"}, &out,
                     &err) == 0);
    REQUIRE(home.run({"symphonies", "delete", "FIRST"}, &out, &err) == 0);
    CHECK(out.starts_with("removed symphony 'first' from "));
    CHECK(apogee::harness::load_config(home.home.config_path()).find_symphony("first") == nullptr);

    // An entry standing in for a starter, named in another case: its key is
    // the one removed and said, and the starter plays again.
    REQUIRE(home.run({"symphonies", "create", "--from", "summarize-verify", "summarize-verify"},
                     &out, &err) == 0);
    REQUIRE(home.run({"symphonies", "delete", "SUMMARIZE-VERIFY"}, &out, &err) == 0);
    CHECK(out.starts_with("removed symphony 'summarize-verify' from "));
    CHECK(out.ends_with("\nthe shipped symphony of that name plays again\n"));

    // Guards: a starter with no entry and a spec file keep today's words.
    const std::string before = home.home.config_text();
    CHECK(home.run({"symphonies", "delete", "summarize-verify"}, &out, &err) == 1);
    CHECK(last_line(err) ==
          "apogee symphonies: 'summarize-verify' is a shipped starter, with no "
          "config entry to delete -- it stays");
    const std::filesystem::path dir = home.home.home() / "symphonies";
    std::filesystem::create_directories(dir);
    std::ofstream{dir / "dropped.yaml", std::ios::binary}
        << "stages:\n  - {name: a, role: utility, prompt: '{{input}}'}\n";
    const std::string dropped = (dir / "dropped.yaml").string();
    CHECK(home.run({"symphonies", "delete", "dropped"}, &out, &err) == 1);
    CHECK(last_line(err) ==
          "apogee symphonies: 'dropped' is a spec file, with no config entry "
          "to delete -- remove " +
              dropped + " yourself");
    // Named by its path, the same refusal for the same file.
    CHECK(home.run({"symphonies", "delete", dropped}, &out, &err) == 1);
    CHECK(last_line(err) == "apogee symphonies: '" + dropped +
                                "' is a spec file, with no config entry to delete -- remove " +
                                dropped + " yourself");
    // A spec file of that name that does not read says why, as `show` does.
    std::ofstream{dir / "broken.yaml", std::ios::binary} << "stages: [\n";
    CHECK(home.run({"symphonies", "delete", "broken"}, &out, &err) == 1);
    CHECK(last_line(err).starts_with("apogee symphonies: " + (dir / "broken.yaml").string()));
    CHECK(home.run({"symphonies", "delete", "nope"}, &out, &err) == 1);
    CHECK(last_line(err).starts_with("apogee symphonies: no symphony named 'nope'"));
    CHECK(home.home.config_text() == before);
}
