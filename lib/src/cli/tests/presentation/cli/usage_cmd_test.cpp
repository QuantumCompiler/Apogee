#include "cli/usage_cmd.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "contracts/layout.h"
#include "contracts/paths.h"
#include "machine/json_reporter.h"
#include "secrets/people.h"
#include "support/cli_home.h"
#include "usage/ledger.h"

/// `apogee usage` (63c), run in process against a throwaway home whose
/// ledger is seeded as `serve` writes it: the text and the document, a
/// person, a grouping, a day to start from, an empty ledger and a person
/// nobody has -- and a member's own process held to their own row.
namespace {

constexpr std::string_view kConfig = R"(
models:
  default: mock
backends:
  mock:
    type: mock
)";

bool has(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

apogee::usage::UsageRow row(std::string person, std::string credential, std::string backend,
                            bool metered, apogee::usage::UsageCounts counts) {
    apogee::usage::UsageRow out;
    out.person = std::move(person);
    out.credential = std::move(credential);
    out.credential_kind = "device";
    out.backend = std::move(backend);
    out.metered = metered;
    out.counts = counts;
    return out;
}

}  // namespace

TEST_CASE("usage reads what serve counted, as text and as the document", "[usage][63c]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    std::string out;
    std::string err;
    // An empty ledger is an answer: the owner's row, all zero.
    REQUIRE(home.run({"usage", "--output-format", "json"}, &out, &err) == 0);
    nlohmann::json empty = nlohmann::json::parse(out);
    CHECK(empty.at("object") == "usage");
    REQUIRE(empty.at("people").size() == 1);
    CHECK(empty.at("people").at(0).at("id") == "owner");
    CHECK(empty.at("people").at(0).at("used").at("calls") == 0);

    apogee::secrets::PeopleRegistry people{apogee::secrets::people_path(home.config_path())};
    const apogee::secrets::Person bob =
        people.add("bob", "family", apogee::secrets::AppScope{}, true);
    REQUIRE(people
                .set_allowance("bob",
                               apogee::secrets::Allowance{
                                   .cloud = {"household"},
                                   .limit =
                                       apogee::secrets::AllowanceLimit{
                                           .unit = "tokens", .amount = 1000, .period = "day"},
                                   .files_root = {}})
                .outcome == apogee::secrets::PeopleOutcome::Done);
    apogee::usage::Ledger ledger{apogee::harness::usage_dir()};
    REQUIRE(ledger.add(row(bob.id, "bobphone", "household", true,
                           {.requests = 4,
                            .calls = 3,
                            .prompt_tokens = 300,
                            .completion_tokens = 900,
                            .refusals = 1})));
    REQUIRE(ledger.add(row(bob.id, "bobphone", "mock", false, {.requests = 1, .calls = 1})));
    REQUIRE(ledger.add(row("anonymous", "", "mock", false, {.requests = 2, .calls = 2})));

    out.clear();
    REQUIRE(home.run({"usage", "--person", "bob", "--period", "day", "--output-format", "json"},
                     &out, &err) == 0);
    const nlohmann::json bobs = nlohmann::json::parse(out);
    REQUIRE(bobs.at("people").size() == 1);
    const nlohmann::json& person = bobs.at("people").at(0);
    CHECK(person.at("name") == "bob");
    CHECK(person.at("used").at("calls") == 4);
    CHECK(person.at("used").at("requests") == 5);
    CHECK(person.at("remaining") == 0);
    CHECK(person.at("over") == 200);
    CHECK(person.at("refusals") == 1);
    CHECK(person.at("limit").at("text") == "tokens:1000/day");
    CHECK(person.at("by_backend").size() == 2);
    CHECK(person.at("by_credential").size() == 1);
    CHECK_FALSE(person.contains("days"));

    // Everyone: the owner, the member, and the anonymous callers counted.
    out.clear();
    REQUIRE(home.run({"usage", "--output-format", "json"}, &out, &err) == 0);
    CHECK(nlohmann::json::parse(out).at("people").size() == 3);

    // The text, grouped by day from a day back.
    out.clear();
    const std::string yesterday =
        apogee::usage::add_days(apogee::usage::local_day(ledger.now()), -1);
    REQUIRE(home.run({"usage", "--person", "bob", "--since", yesterday, "--by", "day"}, &out,
                     &err) == 0);
    CHECK(has(out, "bob"));
    CHECK(has(out, "5 requests, 4 calls, 1,200 tokens, 1 refused"));
    CHECK(has(out, "limit tokens:1000/day, 0 tokens left"));
    CHECK(has(out, "over by 200"));
    CHECK(has(out, apogee::usage::local_day(ledger.now())));

    // A person nobody has, and a word that is not one.
    CHECK(home.run({"usage", "--person", "carol"}, &out, &err) == 1);
    CHECK(has(err, "no person named 'carol'"));
    CHECK(home.run({"usage", "--since", "yesterday"}, &out, &err) == 1);
    CHECK(home.run({"usage", "--by", "model"}, &out, &err) != 0);
}

TEST_CASE("a member's own process reads their own usage alone", "[usage][63c]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    apogee::secrets::PeopleRegistry people{apogee::secrets::people_path(home.config_path())};
    const apogee::secrets::Person bob =
        people.add("bob", "family", apogee::secrets::AppScope{}, true);
    (void)people.add("carol", "family", apogee::secrets::AppScope{}, true);
    apogee::harness::set_process_person(bob.id);

    struct Reset {
        Reset() = default;

        ~Reset() {
            apogee::harness::set_process_person({});
        }

        Reset(const Reset&) = delete;
        Reset& operator=(const Reset&) = delete;
        Reset(Reset&&) = delete;
        Reset& operator=(Reset&&) = delete;
    } reset;

    // The root clears the person on every run (only a scope file sets it),
    // so the verb's body is driven directly, as a member child runs it.
    std::ostringstream out;
    apogee::operations::UsageQuery query;
    REQUIRE(apogee::commands::run_usage(home.config_path(), query,
                                        apogee::commands::ReadFormat::Json, out) == 0);
    const nlohmann::json own = nlohmann::json::parse(out.str());
    REQUIRE(own.at("people").size() == 1);
    CHECK(own.at("people").at(0).at("id") == bob.id);
    for (const char* other : {"owner", "carol", "anonymous"}) {
        INFO(other);
        query.person = other;
        std::ostringstream ignored;
        CHECK(apogee::commands::run_usage(home.config_path(), query,
                                          apogee::commands::ReadFormat::Json, ignored) == 1);
    }
    query.person = "bob";
    std::ostringstream again;
    CHECK(apogee::commands::run_usage(home.config_path(), query, apogee::commands::ReadFormat::Text,
                                      again) == 0);
    CHECK(has(again.str(), "bob"));
}
