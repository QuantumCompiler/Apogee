#include "cli/update_notice.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cli/registry.h"
#include "cli/root.h"
#include "contracts/cancellation.h"
#include "releases/notifier.h"
#include "support/cli_home.h"
#include "support/env_guard.h"

/// The update notifier's hook (64a): one pass after a command -- at most one
/// lookup in 24 hours over a fake clock, one line when a newer release is
/// out, the record kept under the root's cache -- and the pin that the
/// suite itself can never reach the network through it.
namespace {

using apogee::commands::NoticeSeams;
using apogee::releases::Lookup;
using apogee::releases::LookupOutcome;
using std::chrono::hours;
using std::chrono::system_clock;

/// A host answering every lookup with `latest`, counting them.
class CountingHost final : public apogee::releases::ReleaseHost {
public:
    CountingHost(int& lookups, std::string latest)
        : lookups_(lookups), latest_(std::move(latest)) {}

    Lookup lookup(std::string_view /*tag*/, const apogee::harness::CancellationToken&) override {
        ++lookups_;
        if (latest_.empty()) {
            return {.outcome = LookupOutcome::Unreachable,
                    .release = std::nullopt,
                    .error = "offline",
                    .retry_at = std::nullopt};
        }
        return {
            .outcome = LookupOutcome::Found,
            .release =
                apogee::releases::Release{.tag = "v" + latest_, .version = latest_, .assets = {}},
            .error = {},
            .retry_at = std::nullopt};
    }

    apogee::models::ByteSource download(const apogee::releases::Release&,
                                        const apogee::releases::ReleaseAsset&,
                                        const apogee::harness::CancellationToken&) override {
        return {};
    }

private:
    int& lookups_;
    std::string latest_;
};

struct Notifier {
    apogee::testing::TempDir dir{"notice-" + std::to_string(std::random_device{}())};
    int lookups = 0;
    std::string latest = "0.2.2";
    system_clock::time_point now{std::chrono::seconds{1764000000}};
    bool enabled = true;
    NoticeSeams seams;
    std::ostringstream notes;
    std::streambuf* old_cerr = nullptr;

    Notifier() {
        seams.facts = {.release_channel = true,
                       .release_binary = true,
                       .terminal = true,
                       .opted_out = false,
                       .skipped_command = false,
                       .cache_present = true};
        seams.record = dir.path() / "update-check.json";
        seams.installed = "0.2.1";
        seams.enabled = [this]() { return enabled; };
        seams.host = [this]() { return std::make_unique<CountingHost>(lookups, latest); };
        seams.now = [this]() { return now; };
        old_cerr = std::cerr.rdbuf(notes.rdbuf());
    }

    ~Notifier() {
        std::cerr.rdbuf(old_cerr);
    }

    Notifier(const Notifier&) = delete;
    Notifier& operator=(const Notifier&) = delete;
    Notifier(Notifier&&) = delete;
    Notifier& operator=(Notifier&&) = delete;
};

}  // namespace

TEST_CASE("at most one lookup a day, and one line on stderr when a newer release is out",
          "[commands][update][notifier][64a]") {
    Notifier n;
    const std::string said = apogee::commands::notice_after_command(n.seams);
    CHECK(said == "0.2.2 is out (0.2.1 is installed) -- run: apogee update");
    CHECK(n.notes.str() ==
          "apogee update: 0.2.2 is out (0.2.1 is installed) -- run: apogee update\n");
    CHECK(n.lookups == 1);
    const auto record = apogee::releases::read_check_record(n.seams.record);
    REQUIRE(record.has_value());
    CHECK(record->checked == n.now);
    CHECK(record->latest == "0.2.2");

    // Within the day: nothing looked up, nothing said.
    n.now += hours{23};
    CHECK(apogee::commands::notice_after_command(n.seams).empty());
    CHECK(n.lookups == 1);
    // A day on: looked up again, said again.
    n.now += hours{1};
    CHECK_FALSE(apogee::commands::notice_after_command(n.seams).empty());
    CHECK(n.lookups == 2);
}

TEST_CASE("nothing newer, or no answer, says nothing -- and an attempt still counts for the day",
          "[commands][update][notifier][64a]") {
    Notifier n;
    n.latest = "0.2.1";
    CHECK(apogee::commands::notice_after_command(n.seams).empty());
    n.latest.clear();  // offline
    n.now += hours{25};
    CHECK(apogee::commands::notice_after_command(n.seams).empty());
    CHECK(n.lookups == 2);
    const auto record = apogee::releases::read_check_record(n.seams.record);
    REQUIRE(record.has_value());
    CHECK(record->checked == n.now);
    n.now += hours{1};
    CHECK(apogee::commands::notice_after_command(n.seams).empty());
    CHECK(n.lookups == 2);  // offline costs one attempt a day
    CHECK(n.notes.str().empty());
}

TEST_CASE("a closed gate or the setting off looks nothing up and writes no record",
          "[commands][update][notifier][64a]") {
    Notifier n;
    SECTION("off a terminal") {
        n.seams.facts.terminal = false;
    }
    SECTION("APOGEE_NO_UPDATE_CHECK") {
        n.seams.facts.opted_out = true;
    }
    SECTION("a skipped command") {
        n.seams.facts.skipped_command = true;
    }
    SECTION("a dev build") {
        n.seams.facts.release_channel = false;
    }
    SECTION("update.check false") {
        n.enabled = false;
    }
    CHECK(apogee::commands::notice_after_command(n.seams).empty());
    CHECK(n.lookups == 0);
    CHECK_FALSE(std::filesystem::exists(n.seams.record));
    CHECK(n.notes.str().empty());
}

TEST_CASE("the suite can never reach the network through the notifier",
          "[commands][update][notifier][64a]") {
    // The facts of THIS process -- the suite's own environment, however it
    // was started, under a terminal too (cli.unit_suite_under_a_tty): the
    // program running is the test binary, never the channel's `apogee`, and
    // the run's hermetic home sets APOGEE_NO_UPDATE_CHECK. Either alone keeps
    // the gate shut.
    const apogee::releases::NoticeFacts facts =
        apogee::commands::notice_facts({"models", "list"}, {"models", "list"});
    CHECK_FALSE(facts.release_binary);
    CHECK(facts.opted_out);
    CHECK_FALSE(apogee::releases::notice_allowed(facts));
    {
        const apogee::testing::EnvUnsetGuard unset{"APOGEE_NO_UPDATE_CHECK"};
        CHECK_FALSE(apogee::releases::notice_allowed(
            apogee::commands::notice_facts({"models", "list"}, {"models", "list"})));
    }

    // And through the root, over a real command, the host is never even made.
    const apogee::testing::CliHome home{"backends:\n  x:\n    type: mock\n"};
    std::filesystem::create_directories(home.home() / "cache");
    bool made = false;
    apogee::commands::RootCommand root{apogee::commands::default_registry()};
    root.set_update_host([&made]() -> std::unique_ptr<apogee::releases::ReleaseHost> {
        made = true;
        return nullptr;
    });
    const apogee::testing::EnvGuard apogee_home{"APOGEE_HOME", home.home().string()};
    const std::string config = home.config_path().string();
    const std::vector<const char*> argv{"apogee", "--config", config.c_str(),
                                        "config", "get",      "update.check"};
    std::ostringstream out;
    std::streambuf* old_out = std::cout.rdbuf(out.rdbuf());
    const int code = root.run(static_cast<int>(argv.size()), argv.data());
    std::cout.rdbuf(old_out);
    CHECK(code == 0);
    CHECK(out.str() == "true\n");
    CHECK_FALSE(made);
    CHECK_FALSE(std::filesystem::exists(home.home() / "cache" / "update-check.json"));
}
