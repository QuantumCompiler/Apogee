#include "operations/read_views.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "contracts/config.h"
#include "harness/roles.h"

/// A role's view (65b): the one builder `GET /v1/admin/backends`' `roles` and
/// `models status`'s `roles` both read, so the two doors say one word per rung.
namespace {

using apogee::harness::Config;
using apogee::harness::ModelRole;
using apogee::harness::Resolution;
using apogee::harness::ResolvedFrom;
using apogee::operations::resolved_from_word;
using apogee::operations::role_entry;
using apogee::operations::role_view;

Config clerk_default() {
    return apogee::harness::parse_config(
        "models:\n  default: clerk\n  default_utility: ghost\nbackends:\n  clerk:\n    type: "
        "mock\n",
        "<test>");
}

}  // namespace

TEST_CASE("each rung has its one machine word, as the admin plane has served it",
          "[operations][read_views][roles]") {
    // Stable words: a new rung adds one, never renames one.
    const std::vector<std::pair<ResolvedFrom, std::string_view>> words{
        {ResolvedFrom::Nothing, "nothing"},          {ResolvedFrom::Override, "override"},
        {ResolvedFrom::EntryBackend, "entry"},       {ResolvedFrom::Suite, "suite"},
        {ResolvedFrom::RolePointer, "role_pointer"}, {ResolvedFrom::Conversation, "conversation"},
        {ResolvedFrom::Default, "default"},
    };
    for (const auto& [from, word] : words) {
        CHECK(resolved_from_word(from) == word);
        const nlohmann::json view = role_view(Resolution{.key = "k", .from = from});
        CHECK(view == nlohmann::json{{"backend", "k"}, {"from", std::string{word}}});
    }
}

TEST_CASE("a role's view resolves through the one resolver, its keys as the admin plane serves",
          "[operations][read_views][roles]") {
    const Config config = clerk_default();
    CHECK(role_view(config, ModelRole::Chat) ==
          nlohmann::json{{"backend", "clerk"}, {"from", "default"}});
    CHECK(role_view(config, ModelRole::Utility) ==
          nlohmann::json{{"backend", "ghost"}, {"from", "role_pointer"}});
    // Nothing configured: an empty key, as the route has always said it.
    CHECK(role_view(Config{}, ModelRole::Embedding) ==
          nlohmann::json{{"backend", ""}, {"from", "nothing"}});
}

TEST_CASE("a role's entry is its view, named, with configured and helper as data",
          "[operations][read_views][roles]") {
    const Config config = clerk_default();
    const auto entry = [&](ModelRole role) {
        return role_entry(config, role, apogee::harness::resolve_backend(config, {.role = role}));
    };
    CHECK(entry(ModelRole::Chat) ==
          nlohmann::json{
              {"role", "chat"}, {"backend", "clerk"}, {"from", "default"}, {"configured", true}});
    CHECK(entry(ModelRole::Extraction) == nlohmann::json{{"role", "extraction"},
                                                         {"backend", "clerk"},
                                                         {"from", "default"},
                                                         {"configured", true}});
    // A pointer at a backend the config lacks: named, not configured.
    CHECK(entry(ModelRole::Utility) == nlohmann::json{{"role", "utility"},
                                                      {"backend", "ghost"},
                                                      {"from", "role_pointer"},
                                                      {"configured", false},
                                                      {"helper", true}});
    CHECK(entry(ModelRole::Vision).at("helper") == true);
    CHECK(entry(ModelRole::Transcription).at("helper") == true);
    // Nothing resolved: the backend is null, never an empty name.
    const Config empty;
    CHECK(role_entry(empty, ModelRole::Embedding,
                     apogee::harness::resolve_backend(empty, {.role = ModelRole::Embedding})) ==
          nlohmann::json{{"role", "embedding"},
                         {"backend", nullptr},
                         {"from", "nothing"},
                         {"configured", false}});
    // Every rung reaches the entry as the view says it.
    CHECK(role_entry(config, ModelRole::Vision,
                     Resolution{.key = "clerk", .from = ResolvedFrom::Conversation})
              .at("from") == "conversation");
}
