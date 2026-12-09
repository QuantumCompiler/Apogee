#include "operations/dataset_core.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "contracts/layout.h"
#include "contracts/paths.h"
#include "contracts/types.h"
#include "logger/session.h"
#include "support/env_guard.h"
#include "training/datasets.h"

/// A sessions dataset reads its owner's chats (63g): with a member present,
/// `datasets create --from sessions` holds only the owner's; a member's join
/// only when the owner names them **and** that member has turned on
/// `datasets consent` themselves -- a member's own run included -- and the
/// consent is a file in the member's root, never the shared config.
namespace {

using apogee::harness::ChatMessage;
using Catch::Matchers::ContainsSubstring;

constexpr std::string_view kBob = "p_00000000000000b0";

struct Home {
    apogee::testing::TempDir dir{"dataset-core-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", dir.path().string()};
    apogee::training::DatasetStore store{dir.path() / "training" / "datasets"};

    Home() {
        REQUIRE(apogee::harness::seed_data_directory(dir.path()).ok());
        REQUIRE(apogee::harness::seed_person(kBob).ok());
    }

    static void chat(std::string_view question, std::string_view answer) {
        apogee::logger::Session session;
        session.chat_id = apogee::logger::new_chat_id();
        session.backend = "mock";
        session.started_at = "2026-12-06T10:00:00Z";
        session.messages = {ChatMessage::user(std::string{question}),
                            ChatMessage::assistant(std::string{answer})};
        REQUIRE(apogee::logger::save(session) == apogee::logger::Saved::Written);
    }

    [[nodiscard]] std::string create(std::string_view name, std::string_view person = {}) const {
        apogee::commands::DatasetCreateRequest request;
        request.name = std::string{name};
        request.source = apogee::training::CreateSource::Sessions;
        request.filter.person = std::string{person};
        request.person_name = "bob";
        const apogee::commands::DatasetCreateResult result =
            apogee::commands::create_dataset(store, request);
        std::ifstream in{result.path, std::ios::binary};
        std::ostringstream text;
        text << in.rdbuf();
        return text.str();
    }
};

}  // namespace

TEST_CASE("a sessions dataset holds only the owner's chats while a member's are there",
          "[dataset_core][63g]") {
    const Home home;
    Home::chat("owner question", "owner answer");
    {
        const apogee::harness::ProcessPersonScope as_bob{std::string{kBob}};
        Home::chat("bob question", "bob answer");
    }
    const std::string lines = home.create("mine");
    CHECK_THAT(lines, ContainsSubstring("owner question"));
    CHECK_THAT(lines, !ContainsSubstring("bob"));
}

TEST_CASE("a member's chats join only with their own consent, which they give and withdraw",
          "[dataset_core][63g]") {
    const Home home;
    Home::chat("owner question", "owner answer");
    {
        const apogee::harness::ProcessPersonScope as_bob{std::string{kBob}};
        Home::chat("bob question", "bob answer");
    }
    CHECK_FALSE(apogee::commands::datasets_consented(kBob));
    try {
        (void)home.create("theirs", kBob);
        FAIL("a member's chats were read without their consent");
    } catch (const std::runtime_error& e) {
        CHECK_THAT(e.what(), ContainsSubstring("datasets consent on"));
        CHECK_THAT(e.what(), ContainsSubstring("bob"));
    }
    CHECK_FALSE(home.store.exists("theirs"));

    // Bob says yes, as himself: a file in his root, owner-only.
    {
        const apogee::harness::ProcessPersonScope as_bob{std::string{kBob}};
        apogee::commands::set_datasets_consent(true);
    }
    CHECK(apogee::commands::datasets_consented(kBob));
    const std::filesystem::path file = apogee::harness::datasets_consent_path(kBob);
    REQUIRE(std::filesystem::is_regular_file(file));
#if !defined(_WIN32)
    CHECK((std::filesystem::status(file).permissions() & std::filesystem::perms::all) ==
          (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));
#endif
    const std::string lines = home.create("theirs", kBob);
    CHECK_THAT(lines, ContainsSubstring("bob question"));
    CHECK_THAT(lines, !ContainsSubstring("owner question"));

    // Withdrawn: refused again.
    {
        const apogee::harness::ProcessPersonScope as_bob{std::string{kBob}};
        apogee::commands::set_datasets_consent(false);
    }
    CHECK_FALSE(apogee::commands::datasets_consented(kBob));
    CHECK_THROWS_WITH(home.create("again", kBob), ContainsSubstring("datasets consent on"));
}

TEST_CASE("a member's own sessions dataset needs their consent too; the owner gives none",
          "[dataset_core][63g]") {
    const Home home;
    {
        const apogee::harness::ProcessPersonScope as_bob{std::string{kBob}};
        Home::chat("bob question", "bob answer");
        CHECK_THROWS_WITH(home.create("own"), ContainsSubstring("datasets consent on"));
        apogee::commands::set_datasets_consent(true);
        CHECK_THAT(home.create("own"), ContainsSubstring("bob question"));
    }
    // The owner's chats are the owner's to train on: there is nothing to
    // consent to, and saying so writes nothing.
    CHECK_THROWS_WITH(apogee::commands::set_datasets_consent(true),
                      ContainsSubstring("a member's"));
    CHECK_FALSE(std::filesystem::exists(home.dir.path() / "datasets-consent"));
}
