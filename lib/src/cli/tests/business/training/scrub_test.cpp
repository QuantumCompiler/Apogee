#include "training/scrub.h"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <utility>
#include <vector>

/// The scrub's table (61a): every pattern and path rule, the known secrets
/// found by position, characters kept whole, and the counts.
namespace {

using apogee::training::FindSecrets;
using apogee::training::scrub;
using apogee::training::ScrubPaths;

/// A finder over `secrets` the way the real one answers: positions only.
FindSecrets finder_of(std::vector<std::string> secrets) {
    return [secrets = std::move(secrets)](std::string_view text) {
        std::vector<std::pair<std::size_t, std::size_t>> spans;
        for (const std::string& secret : secrets) {
            for (std::size_t at = text.find(secret); at != std::string_view::npos;
                 at = text.find(secret, at + secret.size())) {
                spans.emplace_back(at, secret.size());
            }
        }
        return spans;
    };
}

std::string scrubbed(std::string_view text, const ScrubPaths& paths = {}) {
    return scrub(text, {}, paths).text;
}

}  // namespace

TEST_CASE("the scrub replaces a known secret by position, and counts it",
          "[training][scrub][61a]") {
    const auto result =
        scrub("token is abc-PLANTED-123456 here", finder_of({"abc-PLANTED-123456"}), ScrubPaths{});
    CHECK(result.text == "token is [secret] here");
    CHECK(result.counts.secret == 1);
    CHECK(result.counts.pattern == 0);
}

TEST_CASE("the scrub's pattern table", "[training][scrub][61a]") {
    struct Row {
        std::string_view in;
        std::string_view out;
    };

    const std::vector<Row> rows{
        // Provider key prefixes.
        {"key sk-ant-api03-PLANTED end", "key [secret] end"},
        {"sk-proj-abcdefghijklmnopqrstu", "[secret]"},
        {"AIzaSyA1234567890abcdefghijklmnopqrstu", "[secret]"},
        {"ghp_abcdefghijklmnopqrstuvwxyz0123", "[secret]"},
        {"github_pat_11ABCDEFG0123456789abcdef", "[secret]"},
        {"glpat-abcdefghij0123456789", "[secret]"},
        {"xoxb-1234567890-abcdef", "[secret]"},
        {"AKIAABCDEFGHIJKLMNOP", "[secret]"},
        {"hf_abcdefghijklmnopqrstuvwxyzABCDEF", "[secret]"},
        // Too short, or inside a word: left.
        {"sk-short", "sk-short"},
        {"risk-assessment-for-everyone-here", "risk-assessment-for-everyone-here"},
        // A private-key block, whole.
        {"a\n-----BEGIN RSA PRIVATE KEY-----\nMIIE\nabc\n-----END RSA PRIVATE KEY-----\nb",
         "a\n[secret]\nb"},
        {"-----BEGIN PUBLIC KEY-----\nabc\n-----END PUBLIC KEY-----",
         "-----BEGIN PUBLIC KEY-----\nabc\n-----END PUBLIC KEY-----"},
        // A bearer header keeps its word.
        {"Authorization: Bearer abc.def-ghi_jkl", "Authorization: Bearer [secret]"},
        {"the bearer of bad news", "the bearer of bad news"},
        // KEY= and TOKEN= lines, and a JSON field named so.
        {"export OPENAI_API_KEY=abc123\nPATH=/bin", "export OPENAI_API_KEY=[secret]\nPATH=/bin"},
        {"GITHUB_TOKEN = 'xyz'", "GITHUB_TOKEN = '[secret]'"},
        {R"({"api_key": "value-1", "name": "n"})", R"({"api_key": "[secret]", "name": "n"})"},
        {R"({"apiKey":"v"})", R"({"apiKey":"[secret]"})"},
        {"db_password=hunter2;", "db_password=[secret];"},
        // Never a word that merely ends so.
        {"monkey=banana", "monkey=banana"},
        {R"({"max_tokens": 5})", R"({"max_tokens": 5})"},
    };
    for (const Row& row : rows) {
        INFO(row.in);
        CHECK(scrubbed(row.in) == row.out);
    }
}

TEST_CASE("the scrub's path table", "[training][scrub][61a]") {
    const ScrubPaths paths{.home = "/Users/taylor",
                           .user = "taylor",
                           .host = "taylors-mbp.local",
                           .cwd = "/Users/taylor/work/app"};

    struct Row {
        std::string_view in;
        std::string_view out;
    };

    const std::vector<Row> rows{
        {"open /Users/taylor/notes.txt", "open ~/notes.txt"},
        {"cd /Users/taylor", "cd ~"},
        {"in /Users/taylor/work/app/src/main.cpp", "in ./src/main.cpp"},
        {"/Users/taylorx/file", "/Users/taylorx/file"},
        {"/home/taylor/x", "/home/<user>/x"},
        {"ssh taylor@server", "ssh <user>@server"},
        {"taylor said hello", "taylor said hello"},
        {"on taylors-mbp.local now", "on <host> now"},
        {"on taylors-mbp now", "on <host> now"},
    };
    for (const Row& row : rows) {
        INFO(row.in);
        CHECK(scrubbed(row.in, paths) == row.out);
    }
}

TEST_CASE("a Windows home is found however it is spelled: plain, JSON-escaped or with /",
          "[training][scrub][61a]") {
    // A tool call's arguments are JSON text, where every `\` is doubled: the
    // home `C:\Users\p` stands there as `C:\\Users\\p`, and it is the person's
    // home all the same (PR #16's windows-arm64 run, 2026-12-09).
    const ScrubPaths paths{
        .home = R"(C:\Users\p)", .user = "p", .host = {}, .cwd = R"(C:\Users\p\work\app)"};

    struct Row {
        std::string_view in;
        std::string_view out;
    };

    const std::vector<Row> rows{
        {R"(open C:\Users\p\notes.txt)", R"(open ~\notes.txt)"},
        {R"({"path":"C:\\Users\\p\\work\\x.txt"})", R"({"path":"~\\work\\x.txt"})"},
        {R"({"path":"C:\\Users\\p\\work\\app\\main.cpp"})", R"({"path":".\\main.cpp"})"},
        {"open C:/Users/p/notes.txt", "open ~/notes.txt"},
        {R"({"path":"C:\\Users\\px\\x"})", R"({"path":"C:\\Users\\px\\x"})"},
    };
    for (const Row& row : rows) {
        INFO(row.in);
        const auto result = scrub(row.in, FindSecrets{}, paths);
        CHECK(result.text == row.out);
        if (row.in != row.out) {
            CHECK(result.counts.path == 1);
        }
    }
}

TEST_CASE("the scrub keeps characters whole and lists the paths it could not rewrite",
          "[training][scrub][61a]") {
    const ScrubPaths paths{.home = "/home/josé", .user = "josé", .host = {}, .cwd = {}};
    const auto result =
        scrub("café /home/josé/é.txt é sk-ant-api03-PLANTEDé /etc/passwd", FindSecrets{}, paths);
    CHECK(result.text == "café ~/é.txt é [secret]é /etc/passwd");
    CHECK(result.counts.path == 1);
    CHECK(result.counts.pattern == 1);
    CHECK(result.counts.unrewritten == std::vector<std::string>{"/etc/passwd"});
    // A URL is not a path, and neither is a rewritten one.
    CHECK(scrub("see https://example.com/a/b and ~/x/y", {}, {}).counts.unrewritten.empty());
}

TEST_CASE("credential files are named by their names", "[training][scrub][61a]") {
    using apogee::training::credential_file;
    for (const std::string_view yes :
         {".env", "app/.env", ".env.local", "server.pem", "tls.key", "/home/a/.ssh/id_ed25519",
          "credentials.json", "secrets/token.txt", "C:\\x\\secrets\\a"}) {
        INFO(yes);
        CHECK(credential_file(yes));
    }
    for (const std::string_view no : {"main.cpp", "README.md", "env.txt", "keys.md"}) {
        INFO(no);
        CHECK_FALSE(credential_file(no));
    }
    CHECK(apogee::training::withheld_mark("/a/b/.env") == "[withheld: .env]");
}
