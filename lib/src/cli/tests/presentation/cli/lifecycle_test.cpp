#include <CLI/CLI.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "backends/model_roster.h"
#include "cli/complete_protocol.h"
#include "cli/complete_sources.h"
#include "cli/line_tokens.h"
#include "cli/registry.h"
#include "cli/root.h"
#include "cli/uninstall.h"
#include "contracts/config.h"
#include "contracts/layout.h"
#include "contracts/paths.h"
#include "operations/backend_names.h"
#include "operations/serve_service.h"
#include "platform/child_process.h"
#include "platform/platform.h"
#include "support/channel_guard.h"
#include "support/env_guard.h"
#include "support/fake_launchd.h"
#include "support/file_link.h"

/// The lifecycle surfaces: shell completion, and what uninstall plans to remove.
namespace {

using apogee::commands::CompletionRequest;

/// A config with two backends, parsed rather than hand-built so the test is
/// exercising the same shape a user's file produces.
[[nodiscard]] apogee::harness::Config two_backends() {
    return apogee::harness::parse_config(R"(
backends:
  claude:
    type: anthropic
    model: claude-sonnet-5
  local:
    type: llamacpp
    model_path: /models/x.gguf
)",
                                         "test");
}

[[nodiscard]] const apogee::commands::CommandSpec& commands() {
    // A small hand-built tree, for the walking rules alone. Anything about what
    // the real commands declare goes through `real_tree()` instead: this is a
    // second list, and could pass while the real registration was broken.
    using apogee::commands::CommandSpec;
    using apogee::commands::ValueKind;
    using apogee::commands::ValueSpec;
    static const ValueSpec kBackend{.kind = ValueKind::Backend};
    // A session's `-m` (45a): a model to run, the provider shelves with it.
    static const ValueSpec kModel{.kind = ValueKind::Model};
    static const ValueSpec kText{.kind = ValueKind::Text, .hint = "a word"};
    static const ValueSpec kPath{.kind = ValueKind::Path};
    static const CommandSpec kRoot{
        // The root's own flags live on the root node, so `apogee --<TAB>`
        // needs no special case at the call site.
        .name = "",
        .flags = {"--config", "--help", "--version", "-V", "-h"},
        .values = {{"--config", kPath}},
        .subcommands =
            {
                CommandSpec{.name = "chat",
                            .flags = {"--help", "--model", "--search", "--tools", "-h", "-m"},
                            .values = {{"--model", kModel}, {"-m", kModel}}},
                CommandSpec{.name = "check", .flags = {"--fix", "--help", "--no-color", "-h"}},
                CommandSpec{.name = "chats", .flags = {"--help", "-h"}},
                CommandSpec{.name = "complete",
                            .flags = {"--help", "--image", "--model", "--tools", "-h", "-m"},
                            .values = {{"--image", kPath}, {"--model", kModel}, {"-m", kModel}},
                            .positionals = {kText}},
                CommandSpec{.name = "config", .flags = {"--help", "-h"}},
                CommandSpec{.name = "knowledge",
                            .flags = {"--db", "--help", "-h"},
                            .values = {{"--db", kText}},
                            .aliases = {"kn"},
                            .subcommands = {CommandSpec{.name = "list",
                                                        .flags = {"--help", "--status", "-h"},
                                                        .values = {{"--status", kText}}},
                                            CommandSpec{.name = "query",
                                                        .flags = {"--help", "-h"},
                                                        .positionals = {kText}}}},
                CommandSpec{.name = "uninstall",
                            .flags = {"--help", "--keep-data", "--yes", "-h", "-y"}},
                CommandSpec{.name = "version", .flags = {"--help", "-h"}},
            },
    };
    return kRoot;
}

/// The tree the real registry declares, read the way `apogee __complete`
/// reads it.
[[nodiscard]] const apogee::commands::CommandSpec& real_tree() {
    static const apogee::commands::CommandSpec kTree = [] {
        // The real root, so its own flags (`--config`) are in the tree too.
        const apogee::commands::RootCommand root{apogee::commands::default_registry()};
        return apogee::commands::specs_from_app(root.app());
    }();
    return kTree;
}

[[nodiscard]] std::vector<std::string> complete_line(std::vector<std::string> words,
                                                     std::string current = "") {
    CompletionRequest request;
    request.words = std::move(words);
    request.current = std::move(current);
    return completion_candidates(request, two_backends(), real_tree());
}

[[nodiscard]] bool contains(const std::vector<std::string>& haystack, std::string_view needle) {
    return std::find(haystack.begin(), haystack.end(), needle) != haystack.end();
}

[[nodiscard]] bool contains_path(const std::vector<std::filesystem::path>& haystack,
                                 const std::filesystem::path& needle) {
    return std::find(haystack.begin(), haystack.end(), needle) != haystack.end();
}

/// A throwaway directory, claimed by atomic creation. See check_test.cpp for
/// why picking a name and hoping is not enough under parallel ctest.
struct TempDir {
    std::filesystem::path path;

    TempDir() {
        static int counter = 0;
        const std::filesystem::path base = std::filesystem::temp_directory_path();
        for (int attempt = 0;; ++attempt) {
            const std::filesystem::path candidate =
                base /
                ("apogee-lifecycle-" + std::to_string(++counter) + "-" + std::to_string(attempt));
            std::error_code code;
            if (std::filesystem::create_directory(candidate, code) && !code) {
                path = candidate;
                return;
            }
        }
    }

    ~TempDir() {
        std::error_code code;
        std::filesystem::remove_all(path, code);
    }

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;
};

/// A user home of the test's own, for every uninstall case. `plan_uninstall`
/// looks for the shell completions under the home directory and
/// `execute_uninstall` deletes what it finds -- so planned against the real
/// home, running the suite uninstalled the developer's own completions, and
/// "plans nothing" failed whenever `make install` had just put them back
/// (found in A4, 2026-10-03).
struct UserHome {
    apogee::testing::TempDir dir{"lifecycle-user-home-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard home{"HOME", dir.path().string()};
    apogee::testing::EnvGuard profile{"USERPROFILE", dir.path().string()};

    /// The folders a plan looks for completion stubs under: this home, and a
    /// Documents folder inside it -- never the developer's own, which on
    /// Windows is a known folder no variable redirects (57k).
    [[nodiscard]] apogee::commands::CompletionRoots roots() const {
        return {.home = dir.path(), .documents = dir.path() / "Documents"};
    }
};

}  // namespace

TEST_CASE("the model flag completes to live backend names", "[commands][completion]") {
    // The acceptance criterion, and the whole reason the protocol is a verb
    // rather than a generated file: these names come from the user's config,
    // so a completion baked at build time could never know them.
    CompletionRequest request;
    request.words = {"complete", "--model"};
    request.current = "";

    const std::vector<std::string> candidates =
        completion_candidates(request, two_backends(), commands());

    CHECK(contains(candidates, "claude"));
    CHECK(contains(candidates, "local"));
    CHECK(candidates.size() == 2);
}

TEST_CASE("the short model flag completes too", "[commands][completion]") {
    CompletionRequest request;
    request.words = {"complete", "-m"};
    request.current = "cl";

    const std::vector<std::string> candidates =
        completion_candidates(request, two_backends(), commands());
    REQUIRE(candidates.size() == 1);
    CHECK(candidates.front() == "claude");
}

TEST_CASE("after -m, <backend>: completes that entry's roster, once the colon is typed",
          "[commands][completion][pins]") {
    // 34: `-m codex:gpt-5.5` from the cache, never fetched; a bare `-m`
    // offers no `<backend>:` pairs.
    const apogee::testing::TempDir home{"pins-" + std::to_string(std::random_device{}())};
    const apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    apogee::backends::RosterCache cache;
    cache.rosters["codex-cli"] = apogee::backends::ProviderRoster{
        {{"gpt-5.5", "GPT-5.5"}, {"gpt-5.6-terra", "Terra"}}, "2026-10-10"};
    REQUIRE(apogee::backends::save_roster_cache(cache).empty());
    const apogee::harness::Config config = apogee::harness::parse_config(R"(
backends:
  codex:
    type: codex-cli
  local-ollama:
    type: ollama-cli
    model: llama3
)",
                                                                         "test");
    CompletionRequest request;
    request.words = {"complete", "-m"};
    request.current = "codex:gpt-5.6";
    CHECK(completion_candidates(request, config, commands()) ==
          std::vector<std::string>{"codex:gpt-5.6-terra"});
    // An empty word is the map (45a): the keys, then the roster's `codex:`
    // -- no pair, and no bare roster id until one is typed.
    request.current = "";
    CHECK(completion_candidates(request, config, commands()) ==
          std::vector<std::string>{"codex", "local-ollama", "codex:"});
    request.current = "gpt";
    CHECK(completion_candidates(request, config, commands()) ==
          std::vector<std::string>{"gpt-5.5", "gpt-5.6-terra"});
    // An entry whose type has no roster offers nothing after its colon.
    request.current = "local-ollama:";
    CHECK(completion_candidates(request, config, commands()).empty());
}

TEST_CASE("after -m, a fetched Gemini roster offers its ids, and past the colon its aliases too",
          "[commands][completion][pins][M63]") {
    // M63: the CLI's own ids bare on their sole owner, the carried aliases
    // beside them -- from the cache, never fetched.
    const apogee::testing::TempDir home{"m63-pins-" + std::to_string(std::random_device{}())};
    const apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    apogee::backends::RosterCache cache;
    cache.rosters["gemini-cli"] = apogee::backends::ProviderRoster{
        {{"gemini-2.5-pro", "Gemini 2.5 Pro"}, {"gemini-2.5-flash", "Gemini 2.5 Flash"}},
        "2026-12-01"};
    REQUIRE(apogee::backends::save_roster_cache(cache).empty());
    const apogee::harness::Config config = apogee::harness::parse_config(R"(
backends:
  gemini:
    type: gemini-cli
)",
                                                                         "test");
    CompletionRequest request;
    request.words = {"complete", "-m"};
    request.current = "gemini-2.5-";
    CHECK(completion_candidates(request, config, commands()) ==
          std::vector<std::string>{"gemini-2.5-flash", "gemini-2.5-pro"});
    request.current = "fla";
    CHECK(completion_candidates(request, config, commands()) ==
          std::vector<std::string>{"flash", "flash-lite"});
    request.current = "gemini:";
    CHECK(completion_candidates(request, config, commands()) ==
          std::vector<std::string>{"gemini:flash", "gemini:flash-lite", "gemini:gemini-2.5-flash",
                                   "gemini:gemini-2.5-pro", "gemini:pro"});
    // The offer is a contract (ADR 0007): each final candidate resolves.
    for (const std::string word : {"gemini-2.5-", "fla", "gemini:"}) {
        request.current = word;
        for (const std::string& candidate : completion_candidates(request, config, commands())) {
            INFO(candidate);
            CHECK(apogee::commands::resolve_session_model(config, candidate).backend == "gemini");
        }
    }
}

TEST_CASE(
    "a fetched Gemini roster's notes say each row's own source: its ids fetched, its "
    "aliases built in",
    "[commands][completion][pins][M63]") {
    // M63 keeps the carried aliases beside the fetched ids; a menu note says
    // where its row came from, as `models list` does -- never the fetch's
    // date over an alias it never fetched (v0.2.2's second docs pass).
    const apogee::testing::TempDir home{"m63-notes-" + std::to_string(std::random_device{}())};
    const apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    apogee::backends::RosterCache cache;
    cache.rosters["gemini-cli"] = apogee::backends::ProviderRoster{
        {{"gemini-2.5-pro", "Gemini 2.5 Pro"}, {"gemini-2.5-flash", "Gemini 2.5 Flash"}},
        "2026-12-01"};
    REQUIRE(apogee::backends::save_roster_cache(cache).empty());
    const apogee::backends::RosterCache known = apogee::backends::known_rosters();
    const apogee::backends::ProviderRoster* merged = known.roster_for("gemini-cli");
    REQUIRE(merged != nullptr);
    REQUIRE_FALSE(merged->reviewed_at.empty());
    const apogee::harness::Config config = apogee::harness::parse_config(R"(
backends:
  gemini:
    type: gemini-cli
)",
                                                                         "test");
    const std::string fetched = "gemini-cli's roster · fetched 2026-12-01";
    const std::string carried = "gemini-cli's built-in list · reviewed " + merged->reviewed_at;
    const std::vector<apogee::commands::CandidateNote> notes = apogee::commands::model_notes(
        config, {"gemini-2.5-pro", "flash", "gemini:gemini-2.5-pro", "gemini:flash", "gemini:"});
    REQUIRE(notes.size() == 5);
    CHECK(notes[0].group == fetched);
    CHECK(notes[1].group == carried);
    CHECK(notes[2].group == fetched);
    CHECK(notes[3].group == carried);
    CHECK(notes[4].group == fetched);  // the shelf is the fetched roster
    CHECK(notes[4].description == "5 models");
}

TEST_CASE("config verbs taking a backend complete to backend names", "[commands][completion]") {
    // Through the real registry: what makes these complete is the type the
    // command declares on its positional, not a list in the protocol.
    for (const std::string_view verb :
         {"set-default", "set-default-embedding", "set-default-extraction", "delete-backend"}) {
        INFO(verb);
        const std::vector<std::string> candidates = complete_line({"config", std::string{verb}});
        CHECK(contains(candidates, "claude"));
        CHECK(contains(candidates, "local"));
    }
}

TEST_CASE("an empty line completes to subcommands", "[commands][completion]") {
    CompletionRequest request;
    request.current = "";

    const std::vector<std::string> candidates =
        completion_candidates(request, two_backends(), commands());
    CHECK(contains(candidates, "chat"));
    CHECK(contains(candidates, "check"));
    CHECK(contains(candidates, "uninstall"));
}

TEST_CASE("every registered command reaches completion with no per-shell edit",
          "[commands][completion]") {
    // The completion list is DERIVED from the real registry, never maintained
    // beside it. `RootContext::command_names` says why: a second list goes
    // stale the first time a command is added, and the symptom -- tab
    // completion quietly missing a command -- is one nobody files a bug about.
    //
    // Asserted against the actual registry rather than the hand-written
    // CommandSpec list above, because that list is itself a second list and
    // could pass while the real path was broken.
    CLI::App app{"apogee"};
    apogee::commands::RootContext context;
    apogee::commands::CommandRegistry registry = apogee::commands::default_registry();
    registry.bind_all(app, context);

    const apogee::commands::CommandSpec specs = apogee::commands::specs_from_app(app);

    CompletionRequest request;
    request.current = "";
    const std::vector<std::string> candidates =
        completion_candidates(request, two_backends(), specs);

    // Every command the registry knows about, offered -- including the four
    // shells' stubs, which only ever call back into `apogee __complete`.
    for (const std::string_view name : registry.names()) {
        if (name.starts_with("__")) {
            continue;  // protocol commands are hidden on purpose
        }
        INFO("command: " << name);
        CHECK(contains(candidates, std::string{name}));
    }

    // And the one this item added, named explicitly so the assertion cannot
    // pass by iterating an empty list.
    CHECK(contains(candidates, "models"));
}

TEST_CASE("a partial subcommand filters", "[commands][completion]") {
    CompletionRequest request;
    request.current = "ch";

    const std::vector<std::string> candidates =
        completion_candidates(request, two_backends(), commands());
    CHECK(contains(candidates, "chat"));
    CHECK(contains(candidates, "chats"));
    CHECK(contains(candidates, "check"));
    CHECK_FALSE(contains(candidates, "version"));
}

TEST_CASE("completion survives a config with no backends", "[commands][completion]") {
    // A broken or empty config must make completion unhelpful, never
    // disruptive: this runs while the user is mid-keystroke.
    CompletionRequest request;
    request.words = {"complete", "--model"};
    request.current = "";

    const std::vector<std::string> candidates =
        completion_candidates(request, apogee::harness::Config{}, commands());
    CHECK(candidates.empty());
}

TEST_CASE("a prefix filter is a prefix, not a substring", "[commands][completion]") {
    // `filter_prefix` matching anywhere would offer "claude" for the input
    // "aud", which is not how any shell's completion behaves.
    using apogee::commands::filter_prefix;
    const std::vector<std::string> names{"claude", "local", "cloud"};

    CHECK(filter_prefix(names, "cl").size() == 2);
    CHECK(filter_prefix(names, "aud").empty());
    CHECK(filter_prefix(names, "").size() == 3);
    CHECK(filter_prefix(names, "zzz").empty());
    // A prefix longer than a candidate must not read past its end.
    CHECK(filter_prefix(names, "claudexyz").empty());
}

TEST_CASE("uninstall names the user data it would destroy", "[commands][uninstall]") {
    const UserHome user_home;
    // The prompt's whole job. "Remove ~/.apogee?" does not convey that fifty
    // conversations are inside it, and this is not an undoable action.
    TempDir home;
    REQUIRE(apogee::harness::seed_data_directory(home.path).ok());

    std::ofstream{home.path / "sessions" / "chat.json"} << "{}";

    const apogee::commands::UninstallPlan plan =
        apogee::commands::plan_uninstall(home.path, {}, user_home.roots());

    CHECK(plan.touches_user_data());
    CHECK(contains(plan.user_data, "sessions"));
    // models/ is empty, so it is not raised -- a warning about nothing trains
    // the user to click through the one that matters.
    CHECK_FALSE(contains(plan.user_data, "models"));

    const std::string described = apogee::commands::describe_plan(plan);
    CHECK(described.find("YOUR OWN DATA") != std::string::npos);
    CHECK(described.find("sessions/") != std::string::npos);
    CHECK(described.find("cannot be undone") != std::string::npos);
}

TEST_CASE("an empty install raises no user-data warning", "[commands][uninstall]") {
    const UserHome user_home;
    TempDir home;
    REQUIRE(apogee::harness::seed_data_directory(home.path).ok());

    const apogee::commands::UninstallPlan plan =
        apogee::commands::plan_uninstall(home.path, {}, user_home.roots());

    CHECK_FALSE(plan.touches_user_data());
    CHECK(apogee::commands::describe_plan(plan).find("YOUR OWN DATA") == std::string::npos);
}

TEST_CASE("uninstall removes the tree and reports what it removed", "[commands][uninstall]") {
    const UserHome user_home;
    TempDir home;
    REQUIRE(apogee::harness::seed_data_directory(home.path).ok());
    std::ofstream{home.path / "sessions" / "chat.json"} << "{}";

    apogee::commands::UninstallPlan plan =
        apogee::commands::plan_uninstall(home.path, {}, user_home.roots());

    std::vector<std::string> errors;
    std::vector<std::string> notes;
    const std::vector<std::string> removed =
        apogee::commands::execute_uninstall(plan, errors, notes);

    CHECK(errors.empty());
    CHECK(contains(removed, home.path.string()));
    CHECK_FALSE(std::filesystem::exists(home.path));
}

TEST_CASE("uninstall --keep-data leaves the data directory alone", "[commands][uninstall]") {
    const UserHome user_home;
    // The flag exists for reinstalling without losing conversations, so the
    // one thing it must never do is take them with it.
    TempDir home;
    REQUIRE(apogee::harness::seed_data_directory(home.path).ok());

    apogee::commands::UninstallPlan plan =
        apogee::commands::plan_uninstall(home.path, {}, user_home.roots());
    plan.data_directory.clear();  // what the --keep-data flag does
    plan.user_data.clear();

    std::vector<std::string> errors;
    std::vector<std::string> notes;
    (void)apogee::commands::execute_uninstall(plan, errors, notes);

    CHECK(std::filesystem::exists(home.path));
    CHECK(std::filesystem::exists(home.path / "sessions"));
}

TEST_CASE("an already-removed install plans nothing and says so", "[commands][uninstall]") {
    const UserHome user_home;
    const apogee::commands::UninstallPlan plan =
        apogee::commands::plan_uninstall("/nonexistent/apogee-home", {}, user_home.roots());

    CHECK(plan.data_directory.empty());
    CHECK(plan.binary.empty());
    CHECK(apogee::commands::describe_plan(plan).find("already removed") != std::string::npos);
}

TEST_CASE("uninstall finds the completions under the home directory, and only there",
          "[commands][uninstall]") {
    // What makes the guard above necessary, pinned: the completions are found
    // through the home directory, so a test that plans an uninstall against
    // the real one plans to delete the developer's own.
    const UserHome user_home;
    const std::filesystem::path zsh =
        user_home.dir.path() / ".local" / "share" / "zsh" / "site-functions" / "_apogee";
    std::filesystem::create_directories(zsh.parent_path());
    std::ofstream{zsh} << "#compdef apogee\n";

    // The command's roots are the home directory's -- the variable the guard
    // sets -- so it is the guard's home a plan searches.
    CHECK(apogee::commands::completion_roots().home == user_home.dir.path());
    const apogee::commands::UninstallPlan plan =
        apogee::commands::plan_uninstall("/nonexistent/apogee-home", {}, user_home.roots());

    REQUIRE(plan.completions.size() == 1);
    CHECK(plan.completions.front() == zsh);
    CHECK(apogee::commands::describe_plan(plan).find("already removed") == std::string::npos);
}

TEST_CASE("the PowerShell stub is looked for where install.ps1 put it, a redirected Documents",
          "[commands][uninstall][57k][57l]") {
    // install.ps1 writes under [Environment]::GetFolderPath('MyDocuments'),
    // which OneDrive's backup or a folder-redirection policy moves away from
    // USERPROFILE\Documents: uninstall looked only there and left the stub
    // behind, dot-sourced by the profile, after the binary was gone (57k).
    // A stub written before the redirect is still at <home>/Documents, so
    // both are looked for (57l).
    const UserHome user_home;
    const std::filesystem::path redirected = user_home.dir.path() / "OneDrive" / "Documents";
    const apogee::commands::CompletionRoots roots{.home = user_home.dir.path(),
                                                  .documents = redirected};
    const std::filesystem::path stub = redirected / "PowerShell" / "Completions" / "apogee.ps1";
    const std::filesystem::path unredirected =
        user_home.dir.path() / "Documents" / "PowerShell" / "Completions" / "apogee.ps1";
    // Windows PowerShell 5.1's folder: install.ps1 never writes there.
    const std::filesystem::path elsewhere =
        redirected / "WindowsPowerShell" / "Completions" / "apogee.ps1";

    const std::vector<std::filesystem::path> candidates =
        apogee::commands::completion_stub_paths(roots);
    CHECK(contains_path(candidates, stub));
    CHECK(contains_path(candidates, unredirected));
    CHECK_FALSE(contains_path(candidates, elsewhere));

    for (const std::filesystem::path& path : {stub, unredirected, elsewhere}) {
        std::filesystem::create_directories(path.parent_path());
        std::ofstream{path} << "# apogee completion\n";
    }
    const apogee::commands::UninstallPlan plan =
        apogee::commands::plan_uninstall("/nonexistent/apogee-home", {}, roots);
    REQUIRE(plan.completions.size() == 2);
    CHECK(contains_path(plan.completions, stub));
    CHECK(contains_path(plan.completions, unredirected));
    std::vector<std::string> errors;
    std::vector<std::string> notes;
    const std::vector<std::string> removed =
        apogee::commands::execute_uninstall(plan, errors, notes);
    CHECK(errors.empty());
    CHECK(contains(removed, stub.string()));
    CHECK(contains(removed, unredirected.string()));
    CHECK_FALSE(std::filesystem::exists(stub));
    CHECK_FALSE(std::filesystem::exists(unredirected));
    CHECK(std::filesystem::exists(elsewhere));

    // No Documents folder to ask: the stub under the home's Documents is
    // still looked for, and the others.
    const std::vector<std::filesystem::path> homeless =
        apogee::commands::completion_stub_paths({.home = user_home.dir.path(), .documents = {}});
    CHECK(homeless.size() == 6);
    CHECK(contains_path(homeless, unredirected));
    // The command asks the platform for the folder: the known folder on
    // Windows, `<home>/Documents` elsewhere.
    CHECK(apogee::commands::completion_roots().documents ==
          apogee::platform::documents_directory());
}

TEST_CASE("an unredirected Documents folder is one candidate, and one file is planned once",
          "[commands][uninstall][57l]") {
    // Off Windows, and on Windows with no redirect, the Documents folder IS
    // <home>/Documents: one candidate, never the same stub twice.
    const UserHome user_home;
    const std::filesystem::path stub =
        user_home.dir.path() / "Documents" / "PowerShell" / "Completions" / "apogee.ps1";
    const std::vector<std::filesystem::path> candidates =
        apogee::commands::completion_stub_paths(user_home.roots());
    CHECK(std::count(candidates.begin(), candidates.end(), stub) == 1);
    CHECK(candidates.size() == 6);

    // Two candidates that reach one file -- here a ~/.zfunc linked to
    // oh-my-zsh's completions folder -- plan it once, so the second removal
    // never fails on the file the first removed.
    const std::filesystem::path omz = user_home.dir.path() / ".oh-my-zsh" / "completions";
    std::filesystem::create_directories(omz);
    std::ofstream{omz / "_apogee"} << "#compdef apogee\n";
    const apogee::testing::LinkMade made =
        apogee::testing::make_directory_link(omz, user_home.dir.path() / ".zfunc");
    INFO(made.why);
    REQUIRE(made.made);
    const apogee::commands::UninstallPlan plan =
        apogee::commands::plan_uninstall("/nonexistent/apogee-home", {}, user_home.roots());
    REQUIRE(plan.completions.size() == 1);
    std::vector<std::string> errors;
    std::vector<std::string> notes;
    (void)apogee::commands::execute_uninstall(plan, errors, notes);
    CHECK(errors.empty());
    CHECK_FALSE(std::filesystem::exists(omz / "_apogee"));
}

TEST_CASE("uninstall finds zsh's stub in every directory an installer chooses, and nowhere else",
          "[commands][uninstall][57l]") {
    // `make install` puts _apogee in the first of ~/.zfunc,
    // ~/.oh-my-zsh/completions and ~/.local/share/zsh/site-functions on the
    // user's fpath, and install.sh now does too: uninstall planned only the
    // last, and zsh kept loading a stub that calls a binary that is gone.
    const UserHome user_home;
    const std::filesystem::path home = user_home.dir.path();
    const std::vector<std::filesystem::path> chosen{
        home / ".zfunc" / "_apogee",
        home / ".oh-my-zsh" / "completions" / "_apogee",
        home / ".local" / "share" / "zsh" / "site-functions" / "_apogee",
    };
    // A framework's plugin folder on the fpath -- the 2026-09-06 lesson --
    // and a system one: no installer writes either, so neither is planned.
    const std::vector<std::filesystem::path> foreign{
        home / ".oh-my-zsh" / "plugins" / "vscode" / "_apogee",
        home / ".oh-my-zsh" / "custom" / "_apogee",
        home / ".local" / "share" / "zsh" / "functions" / "_apogee",
    };
    for (const std::vector<std::filesystem::path>& set : {chosen, foreign}) {
        for (const std::filesystem::path& path : set) {
            std::filesystem::create_directories(path.parent_path());
            std::ofstream{path} << "#compdef apogee\n";
        }
    }

    const apogee::commands::UninstallPlan plan =
        apogee::commands::plan_uninstall("/nonexistent/apogee-home", {}, user_home.roots());
    REQUIRE(plan.completions.size() == chosen.size());
    for (const std::filesystem::path& path : chosen) {
        INFO(path.string());
        CHECK(contains_path(plan.completions, path));
        CHECK(apogee::commands::describe_plan(plan).find("completion    " + path.string()) !=
              std::string::npos);
    }
    std::vector<std::string> errors;
    std::vector<std::string> notes;
    (void)apogee::commands::execute_uninstall(plan, errors, notes);
    CHECK(errors.empty());
    for (const std::filesystem::path& path : chosen) {
        CHECK_FALSE(std::filesystem::exists(path));
    }
    for (const std::filesystem::path& path : foreign) {
        INFO(path.string());
        CHECK(std::filesystem::exists(path));
    }

    // The dev channel's install writes no stubs, so its uninstall plans none
    // of them either.
    for (const std::filesystem::path& path : chosen) {
        std::ofstream{path} << "#compdef apogee\n";
    }
    const apogee::testing::BakedChannelGuard dev{apogee::harness::Channel::Dev};
    CHECK(apogee::commands::completion_stub_paths(user_home.roots()).empty());
    CHECK(apogee::commands::plan_uninstall("/nonexistent/apogee-home", {}, user_home.roots())
              .completions.empty());
}

TEST_CASE("uninstall removes a linked data row as the link, and what it points at survives",
          "[commands][uninstall][links][57k]") {
    // The data directory's `models` row moved to another drive and linked
    // back: Windows x64's uninstall emptied the store through the junction
    // while removing the data directory. Only the link goes.
    const UserHome user_home;
    TempDir home;
    REQUIRE(apogee::harness::seed_data_directory(home.path).ok());
    TempDir drive;
    const std::filesystem::path store = drive.path / "models";
    std::filesystem::create_directories(store / "org--m" / "gguf" / "0123");
    std::ofstream{store / "org--m" / "gguf" / "0123" / "m.gguf"} << "weights";
    std::filesystem::remove(home.path / "models");
    const apogee::testing::LinkMade made =
        apogee::testing::make_directory_link(store, home.path / "models");
    INFO(made.why);
    REQUIRE(made.made);

    apogee::commands::UninstallPlan plan =
        apogee::commands::plan_uninstall(home.path, {}, user_home.roots());
    std::vector<std::string> errors;
    std::vector<std::string> notes;
    (void)apogee::commands::execute_uninstall(plan, errors, notes);

    CHECK(errors.empty());
    CHECK_FALSE(std::filesystem::exists(std::filesystem::symlink_status(home.path)));
    std::ifstream weights{store / "org--m" / "gguf" / "0123" / "m.gguf"};
    CHECK(std::string{std::istreambuf_iterator<char>{weights}, {}} == "weights");
}

TEST_CASE("a running binary Windows renames aside ends the uninstall at exit 0, saying so",
          "[commands][uninstall][binary][57k]") {
    // Windows will not delete a running image, so every Windows uninstall
    // removed the data as confirmed and then ended `could not remove
    // …apogee.exe: Access is denied.` and exit 1. The binary is renamed aside
    // and the run says when it goes; only a removal that truly failed is one.
    const UserHome user_home;
    TempDir dir;
    const std::filesystem::path binary = dir.path / "apogee.exe";
    std::ofstream{binary} << "a program";
    const std::filesystem::path aside = dir.path / "apogee.exe.uninstalled-42";

    // The plan says it up front, where the platform renames rather than
    // deletes -- and a stand-in plan says it on any host.
    const apogee::commands::UninstallPlan planned =
        apogee::commands::plan_uninstall("/nonexistent/apogee-home", binary, user_home.roots());
    CHECK(planned.binary == binary);
    CHECK(planned.binary_renamed_aside == !apogee::platform::running_binary_deletable());
    apogee::commands::UninstallPlan windows;
    windows.binary = binary;
    windows.binary_renamed_aside = true;
    CHECK(apogee::commands::describe_plan(windows).find(
              "(Windows cannot delete a running program: it is renamed aside, and the last line "
              "says when it goes)") != std::string::npos);
    CHECK((apogee::commands::describe_plan(planned).find("Windows cannot delete") !=
           std::string::npos) == planned.binary_renamed_aside);

    struct Run {
        int code = -1;
        std::string out;
        std::string err;
        std::vector<std::string> removed;
    };

    const auto uninstall = [&](const apogee::platform::OwnBinaryRemoval& outcome) {
        TempDir home;
        REQUIRE(apogee::harness::seed_data_directory(home.path).ok());
        apogee::commands::UninstallPlan plan =
            apogee::commands::plan_uninstall(home.path, binary, user_home.roots());
        std::vector<std::string> errors;
        std::vector<std::string> notes;
        std::vector<std::filesystem::path> asked;
        Run run;
        run.removed = apogee::commands::execute_uninstall(
            plan, errors, notes, [&](const std::filesystem::path& path) {
                // The binary last: the data is already gone when it is asked.
                CHECK_FALSE(std::filesystem::exists(home.path));
                asked.push_back(path);
                return outcome;
            });
        CHECK(asked == std::vector<std::filesystem::path>{binary});
        std::ostringstream out;
        std::ostringstream err;
        run.code = apogee::commands::report_uninstall(run.removed, notes, errors, out, err);
        run.out = out.str();
        run.err = err.str();
        CHECK(contains(run.removed, home.path.string()));
        return run;
    };

    const Run restart = uninstall({.outcome = apogee::platform::OwnBinaryOutcome::DeletedAtRestart,
                                   .aside = aside,
                                   .error = {}});
    CHECK(restart.code == 0);
    CHECK(restart.err.empty());
    CHECK(restart.out.ends_with("renamed " + binary.string() + " to " + aside.string() +
                                ": Windows cannot delete a running program, and deletes it at "
                                "the next restart\n"));
    CHECK_FALSE(contains(restart.removed, binary.string()));

    const Run yours = uninstall(
        {.outcome = apogee::platform::OwnBinaryOutcome::RenamedAside, .aside = aside, .error = {}});
    CHECK(yours.code == 0);
    CHECK(yours.err.empty());
    CHECK(yours.out.ends_with("renamed " + binary.string() + " to " + aside.string() +
                              ": Windows cannot delete a running program -- delete " +
                              aside.string() + " after this command exits\n"));
    CHECK(yours.out.find("Access is denied") == std::string::npos);

    const Run failed = uninstall({.outcome = apogee::platform::OwnBinaryOutcome::Failed,
                                  .aside = {},
                                  .error = "it could not be renamed aside: Access is denied."});
    CHECK(failed.code == 1);
    CHECK(failed.err == "could not remove " + binary.string() +
                            ": it could not be renamed aside: Access is denied.\n");

    // The platform's own remover on a binary no process runs: deleted.
    TempDir home;
    REQUIRE(apogee::harness::seed_data_directory(home.path).ok());
    apogee::commands::UninstallPlan plan =
        apogee::commands::plan_uninstall(home.path, binary, user_home.roots());
    std::vector<std::string> errors;
    std::vector<std::string> notes;
    const std::vector<std::string> removed =
        apogee::commands::execute_uninstall(plan, errors, notes);
    CHECK(errors.empty());
    CHECK(notes.empty());
    CHECK(contains(removed, binary.string()));
    CHECK_FALSE(std::filesystem::exists(binary));
}

TEST_CASE("every user-data directory in the contract is one uninstall warns about",
          "[commands][uninstall]") {
    const UserHome user_home;
    // Enumerated from harness/layout.h rather than restated, so a new
    // user-owned directory is covered by the prompt automatically. A second
    // list here is the drift this whole area exists to prevent.
    TempDir home;
    REQUIRE(apogee::harness::seed_data_directory(home.path).ok());

    for (const apogee::harness::LayoutEntry& entry : apogee::harness::data_directories()) {
        if (!entry.user_data) {
            continue;
        }
        std::ofstream{home.path / entry.relative_path / "something"} << "x";
    }

    const apogee::commands::UninstallPlan plan =
        apogee::commands::plan_uninstall(home.path, {}, user_home.roots());

    for (const apogee::harness::LayoutEntry& entry : apogee::harness::data_directories()) {
        if (!entry.user_data) {
            continue;
        }
        INFO(entry.relative_path);
        CHECK(contains(plan.user_data, entry.relative_path));
    }
}

TEST_CASE("a dash completes the flags of the command in play", "[commands][completion][flags]") {
    // The gap a user reported: subcommands and backend names completed, but
    // typing `--` after a command offered nothing at all. Flags are the most
    // common thing anyone tab-completes.
    CompletionRequest request;
    request.words = {"complete"};
    request.current = "--";

    const std::vector<std::string> candidates =
        completion_candidates(request, two_backends(), commands());

    CHECK(contains(candidates, "--model"));
    CHECK(contains(candidates, "--image"));
    CHECK(contains(candidates, "--tools"));
    // Another command's flags must not leak in.
    CHECK_FALSE(contains(candidates, "--keep-data"));
    // Nor may a short flag answer a long-flag prefix.
    CHECK_FALSE(contains(candidates, "-m"));
}

TEST_CASE("a partial flag filters", "[commands][completion][flags]") {
    CompletionRequest request;
    request.words = {"uninstall"};
    request.current = "--k";

    const std::vector<std::string> candidates =
        completion_candidates(request, two_backends(), commands());
    REQUIRE(candidates.size() == 1);
    CHECK(candidates.front() == "--keep-data");
}

TEST_CASE("a single dash offers short flags too", "[commands][completion][flags]") {
    CompletionRequest request;
    request.words = {"complete"};
    request.current = "-";

    const std::vector<std::string> candidates =
        completion_candidates(request, two_backends(), commands());
    CHECK(contains(candidates, "-m"));
    CHECK(contains(candidates, "--model"));
}

TEST_CASE("the root's own flags complete before any subcommand", "[commands][completion][flags]") {
    CompletionRequest request;
    request.current = "--";

    const std::vector<std::string> candidates =
        completion_candidates(request, two_backends(), commands());
    CHECK(contains(candidates, "--config"));
    CHECK(contains(candidates, "--version"));
    // A subcommand's flag must not appear at the root.
    CHECK_FALSE(contains(candidates, "--keep-data"));
}

TEST_CASE("a flag expecting a value still wins over flag completion",
          "[commands][completion][flags]") {
    // `-m <TAB>` wants backend names, not more flags -- the word before the
    // cursor decides.
    CompletionRequest request;
    request.words = {"complete", "-m"};
    request.current = "";

    const std::vector<std::string> candidates =
        completion_candidates(request, two_backends(), commands());
    CHECK(contains(candidates, "claude"));
    CHECK_FALSE(contains(candidates, "--tools"));
}

namespace {

/// Every node of `node`'s tree with its path, parents before children.
void collect_paths(
    const apogee::commands::CommandSpec& node, std::vector<std::string> path,
    std::vector<std::pair<std::vector<std::string>, const apogee::commands::CommandSpec*>>& out) {
    out.emplace_back(path, &node);
    for (const apogee::commands::CommandSpec& child : node.subcommands) {
        std::vector<std::string> deeper = path;
        deeper.push_back(child.name);
        collect_paths(child, deeper, out);
    }
}

[[nodiscard]] std::string joined(const std::vector<std::string>& words) {
    std::string out;
    for (const std::string& word : words) {
        out += (out.empty() ? "" : " ") + word;
    }
    return out;
}

}  // namespace

TEST_CASE("every visible subcommand completes under its parent, at every depth",
          "[commands][completion][tree]") {
    // The report: `apogee models <TAB>` offered nothing. The protocol read the
    // top level of the parser and kept `config`'s verbs by hand -- four behind
    // by the time anyone looked. Now every parent in the real tree must offer
    // exactly its children, so a verb added anywhere is covered by this loop.
    std::vector<std::pair<std::vector<std::string>, const apogee::commands::CommandSpec*>> nodes;
    collect_paths(real_tree(), {}, nodes);

    std::size_t parents = 0;
    std::size_t deepest = 0;
    for (const auto& [path, node] : nodes) {
        if (node->subcommands.empty()) {
            continue;
        }
        ++parents;
        deepest = std::max(deepest, path.size());
        INFO("apogee " << joined(path) << " <TAB>");
        std::vector<std::string> expected;
        for (const apogee::commands::CommandSpec& child : node->subcommands) {
            expected.push_back(child.name);
        }
        CHECK(complete_line(path) == expected);
    }
    // Not vacuous: the tree has verbs two levels down (`train pipeline run`).
    CHECK(parents >= 10);
    CHECK(deepest >= 2);
    CHECK(contains(complete_line({"models"}), "pull"));
    CHECK(contains(complete_line({"train", "pipeline"}), "resume"));
    CHECK(contains(complete_line({"config"}), "add-graph"));
}

TEST_CASE("every command's own flags complete at its own depth", "[commands][completion][tree]") {
    std::vector<std::pair<std::vector<std::string>, const apogee::commands::CommandSpec*>> nodes;
    collect_paths(real_tree(), {}, nodes);
    for (const auto& [path, node] : nodes) {
        INFO("apogee " << joined(path) << " -<TAB>");
        CHECK(complete_line(path, "-") == node->flags);
    }
    CHECK(contains(complete_line({"models", "pull"}, "--"), "--safetensors"));
    // A parent's flags do not leak into its children, nor the other way.
    CHECK_FALSE(contains(complete_line({"models", "pull"}, "--"), "--config"));
    CHECK_FALSE(contains(complete_line({}, "--"), "--safetensors"));
}

TEST_CASE("hidden commands are never offered, at any depth", "[commands][completion][tree]") {
    const std::vector<std::string> top = complete_line({});
    CHECK_FALSE(contains(top, "__complete"));
    CHECK_FALSE(contains(top, "__mcp-tools"));
    for (const std::string& name : top) {
        CHECK_FALSE(name.starts_with("__"));
    }
}

TEST_CASE("an alias walks like the name it stands for", "[commands][completion][tree]") {
    // Recognised on the line, never offered: offering `kn` beside `knowledge`
    // would double what the user reads.
    CHECK(complete_line({"kn"}) == complete_line({"knowledge"}));
    CHECK_FALSE(complete_line({"knowledge"}).empty());
    CHECK_FALSE(contains(complete_line({}), "kn"));

    CompletionRequest request;
    request.words = {"kn"};
    const std::vector<std::string> candidates =
        completion_candidates(request, two_backends(), commands());
    CHECK(candidates == std::vector<std::string>{"list", "query"});
}

TEST_CASE("a flag's value is never mistaken for a subcommand", "[commands][completion][tree]") {
    // `knowledge --db list <TAB>`: `list` is the value of --db, so the verbs
    // are still on offer. Descending into `list` would offer nothing.
    CompletionRequest request;
    request.words = {"knowledge", "--db", "list"};
    request.current = "";
    CHECK(completion_candidates(request, two_backends(), commands()) ==
          std::vector<std::string>{"list", "query"});

    // `--db=list` carries its own value, so the next word is free again and
    // does descend: these are `list`'s flags, not `knowledge`'s.
    request.words = {"knowledge", "--db=x", "list"};
    request.current = "--";
    CHECK(completion_candidates(request, two_backends(), commands()) ==
          std::vector<std::string>{"--help", "--status"});
    request.words = {"knowledge", "--db=x"};
    request.current = "";
    CHECK(completion_candidates(request, two_backends(), commands()) ==
          std::vector<std::string>{"list", "query"});
}

TEST_CASE("a positional completes by what it declares, once", "[commands][completion][tree]") {
    // `train rollback <backend>`: declared BACKEND, so it completes; once
    // given, there is no second positional and nothing more is offered.
    CHECK(complete_line({"train", "rollback"}) == std::vector<std::string>{"claude", "local"});
    CHECK(complete_line({"train", "rollback"}, "lo") == std::vector<std::string>{"local"});
    // Every positional given: only a flag can follow, so flags are offered.
    CHECK(complete_line({"models", "info", "claude"}) ==
          std::vector<std::string>{"--help", "--output-format", "--quiet", "-h", "-q"});
    // A positional that is a file or free text offers nothing, which hands
    // the word back to the shell's own file completion.
    CHECK(complete_line({"models", "delete"}).empty());
    CHECK(complete_line({"embed", "ingest", "notes"}).empty());
}

TEST_CASE("backend-valued flags are the ones declared so, not the ones spelled so",
          "[commands][completion][tree]") {
    // The spelling rule this replaced offered backends for any `--model`, and
    // `config add-backend --model` takes a vendor model id (claude-sonnet-5),
    // while `--judge` and `--teacher` -- backend names -- offered nothing.
    CHECK(complete_line({"config", "add-backend", "x", "--model"}).empty());
    CHECK(complete_line({"train", "eval", "run-1", "--judge"}) ==
          std::vector<std::string>{"claude", "local"});
    CHECK(complete_line({"datasets", "synth", "d", "--teacher"}) ==
          std::vector<std::string>{"claude", "local"});
    CHECK(complete_line({"chat", "--rerank"}) == std::vector<std::string>{"claude", "local"});
    CHECK(complete_line({"graph", "build", "notes", "-m"}, "cl") ==
          std::vector<std::string>{"claude"});
    // A value flag that is not a backend hands the word to the shell.
    CHECK(complete_line({"chat", "--system"}).empty());
}

namespace {

[[nodiscard]] apogee::commands::Completion complete_full(
    std::vector<std::string> words, std::string current = "",
    const apogee::commands::CompletionSources& sources = {}) {
    CompletionRequest request;
    request.words = std::move(words);
    request.current = std::move(current);
    return apogee::commands::complete_words(request, two_backends(), real_tree(), sources);
}

/// A stand-in for the data directory: fixed names per kind, the path kinds
/// marked, and the two that read the line echoing what they were given.
[[nodiscard]] apogee::commands::CompletionSources fake_sources() {
    namespace c = apogee::commands;
    return [](std::string_view kind, const c::CompletionContext& context) {
        c::NameList list;
        if (kind == c::kCollectionValue) {
            list.names = {"meetings", "docs", "notes"};
        } else if (kind == c::kSnapshotValue || kind == c::kGgufValue || kind == c::kKitValue) {
            list.names = {"org--repo", "org--repo/gguf/111111111111"};
            list.paths = true;
        } else if (kind == c::kSnapshotIdValue) {
            if (!context.positionals.empty()) {
                list.names = {context.positionals.front() + "-set"};
            }
        } else if (kind == c::kRecordValue) {
            const auto db = context.flags.find("--db");
            list.names = {(db == context.flags.end() ? std::string{"default"} : db->second) +
                          "-record"};
        } else if (kind == c::kChatValue) {
            throw std::runtime_error("an unreadable chat");
        } else if (kind == c::kServerValue) {
            list.none = "no MCP servers configured";
        }
        return list;
    };
}

}  // namespace

TEST_CASE("a fixed set of values completes from the parser's own validator",
          "[commands][completion][values]") {
    // `--type` is validated against CLI::IsMember; `--help` shows the set, and
    // completion reads the same set -- nothing restated here.
    const std::vector<std::string> types = complete_line({"config", "add-backend", "x", "--type"});
    CHECK(contains(types, "anthropic"));
    CHECK(contains(types, "llamacpp"));
    CHECK(contains(types, "ollama-cli"));
    CHECK(complete_line({"config", "add-backend", "x", "-t"}, "cl") ==
          std::vector<std::string>{"claude-cli"});
    CHECK(complete_line({"config", "set-permission", "write_file"}) ==
          std::vector<std::string>{"ask", "allow", "deny"});
    // models convert's precisions come from the converter's own list -- and,
    // with `--mlx` before `--type`, from mlx-lm's: the one the command takes.
    const apogee::commands::CompletionSources live = apogee::commands::default_completion_sources();
    const std::vector<std::string> precisions =
        complete_full({"models", "convert", "snap", "--type"}, "", live).candidates;
    CHECK(contains(precisions, "f16"));
    CHECK(contains(precisions, "q8_0"));
    CHECK_FALSE(contains(precisions, "4bit"));
    const std::vector<std::string> mlx =
        complete_full({"models", "convert", "snap", "--mlx", "-t"}, "", live).candidates;
    CHECK(contains(mlx, "4bit"));
    CHECK_FALSE(contains(mlx, "q8_0"));
    // A snapshot directory is one accepted form: files once no name matches.
    CHECK(complete_full({"models", "convert"}, "./", fake_sources()).files);
    // A word of the set may hold a colon: `--on-question`'s forms (27i).
    CHECK(complete_line({"task", "run", "goal", "--on-question"}) ==
          std::vector<std::string>{"fail", "answer:"});
    CHECK(complete_line({"task", "run", "goal", "--on-question"}, "a") ==
          std::vector<std::string>{"answer:"});
}

TEST_CASE("a flag that takes no value leaves the next word to the line",
          "[commands][completion][flags]") {
    // The report: `models pull <repo> --safetensors --<TAB>` showed
    // --safetensors' own description, and --register never appeared. Every
    // boolean flag was read as taking the word after it.
    const std::vector<std::string> after =
        complete_line({"models", "pull", "org/repo", "--safetensors"}, "--");
    CHECK(contains(after, "--register"));
    CHECK(contains(after, "--register-with"));
    CHECK(complete_line({"models", "convert", "snap", "--register"}, "--register-") ==
          std::vector<std::string>{"--register-with"});
    CHECK(contains(complete_line({"chat", "--raw"}, "--"), "--model"));
    CHECK(contains(complete_line({"uninstall", "-y"}, "--"), "--keep-data"));
    // A positional after a flag is still that positional.
    CHECK(complete_full({"models", "pull", "--safetensors"}).hint.starts_with("ref "));
    // `update`'s flags (64a), every one; the parity gate's hidden host none.
    const std::vector<std::string> update = complete_line({"update"}, "--");
    for (const char* flag : {"--check", "--version", "--yes", "--minimal", "--output-format"}) {
        INFO(flag);
        CHECK(contains(update, flag));
    }
    CHECK_FALSE(contains(update, "--release-folder"));
    CHECK(complete_line({"update", "--output-format"}) == std::vector<std::string>{"text", "json"});
    // A release is typed: no list is fetched to offer one.
    const apogee::commands::Completion version = complete_full({"update", "--version"});
    CHECK(version.candidates.empty());
    CHECK_FALSE(version.files);
    CHECK(version.hint.starts_with("--version TAG"));
}

namespace {

[[nodiscard]] std::vector<std::string> spellings_of(const CLI::Option& option) {
    std::vector<std::string> spellings;
    for (const std::string& name : option.get_snames()) {
        spellings.push_back("-" + name);
    }
    for (const std::string& name : option.get_lnames()) {
        spellings.push_back("--" + name);
    }
    return spellings;
}

/// Holds `spec` to the parser it was read from, at every depth: a spelling
/// takes the next word exactly when CLI11 expects a value after it.
void check_values_against(const CLI::App& app, const apogee::commands::CommandSpec& spec,
                          const std::string& path, std::size_t& flags) {
    for (const CLI::Option* option : app.get_options()) {
        // Hidden from --help, so hidden from completion too (46b's refusing
        // `--api-key`), as a hidden subcommand is.
        if (!option->nonpositional() || option->get_group().empty()) {
            continue;
        }
        const bool takes_value = option->get_expected_max() > 0;
        flags += takes_value ? 0 : 1;
        for (const std::string& spelling : spellings_of(*option)) {
            INFO("apogee" << path << " " << spelling);
            CHECK(spec.values.contains(spelling) == takes_value);
        }
    }
    for (const CLI::App* sub : app.get_subcommands({})) {
        if (sub->get_group().empty()) {
            continue;
        }
        const auto child = std::ranges::find(spec.subcommands, sub->get_name(),
                                             &apogee::commands::CommandSpec::name);
        REQUIRE(child != spec.subcommands.end());
        check_values_against(*sub, *child, path + " " + sub->get_name(), flags);
    }
}

}  // namespace

TEST_CASE("a spelling takes the next word exactly when the parser expects one",
          "[commands][completion][flags]") {
    const apogee::commands::RootCommand root{apogee::commands::default_registry()};
    std::size_t flags = 0;
    check_values_against(root.app(), apogee::commands::specs_from_app(root.app()), "", flags);
    // Every --help, every --yes: a walk that found none checked nothing.
    CHECK(flags > 100);
}

TEST_CASE("free text says what it wants instead of offering file names",
          "[commands][completion][values]") {
    // The report: `config add-backend --model na<TAB>` did nothing, and a bare
    // `--model <TAB>` listed the working directory -- a model id is neither.
    const apogee::commands::Completion model =
        complete_full({"config", "add-backend", "--model"}, "na");
    CHECK(model.candidates.empty());
    CHECK_FALSE(model.files);
    CHECK(model.hint == "--model TEXT: Model name");

    // A new backend's name is free text that offers the store's unregistered
    // GGUFs (M7): with none to offer, it says what it wants, never files.
    const apogee::commands::Completion name = complete_full({"config", "add-backend"});
    CHECK(name.hint ==
          "name NEW_BACKEND: Name for the new backend -- a stored GGUF's name fills in the rest");
    CHECK_FALSE(name.files);

    const apogee::commands::Completion size =
        complete_full({"config", "add-backend", "x", "--context-size"});
    CHECK(size.hint.starts_with("--context-size INT"));
}

TEST_CASE("a path, and only a path, completes files", "[commands][completion][values]") {
    CHECK(complete_full({"config", "add-backend", "x", "--model-path"}).files);
    CHECK(complete_full({"embed", "ingest", "notes"}).files);
    CHECK(complete_full({"models", "quantize"}, "./", fake_sources()).files);
    CHECK(complete_full({"--config"}).files);
    CHECK_FALSE(complete_full({"models", "delete"}).files);
    CHECK_FALSE(complete_full({"chat", "--system"}).files);
}

TEST_CASE("a backend word with no backends configured says so", "[commands][completion][values]") {
    CompletionRequest request;
    request.words = {"config", "set-default"};
    const apogee::commands::Completion completion =
        apogee::commands::complete_words(request, apogee::harness::Config{}, real_tree());
    CHECK(completion.candidates.empty());
    CHECK_FALSE(completion.files);
    CHECK(completion.hint.find("no backends configured") != std::string::npos);
}

TEST_CASE("every argument in the real tree can say what it is", "[commands][completion][values]") {
    // A hint is what TAB shows for free text, so an argument without one would
    // be the silent TAB this replaced. And a Choice with no members would
    // offer nothing while claiming a fixed set.
    std::vector<std::pair<std::vector<std::string>, const apogee::commands::CommandSpec*>> nodes;
    collect_paths(real_tree(), {}, nodes);
    std::size_t values = 0;
    for (const auto& [path, node] : nodes) {
        for (const auto& [spelling, value] : node->values) {
            INFO("apogee " << joined(path) << " " << spelling);
            CHECK_FALSE(value.hint.empty());
            if (value.kind == apogee::commands::ValueKind::Choice) {
                CHECK_FALSE(value.choices.empty());
                // A set declared twice (`words_value` and `CLI::IsMember` on
                // one option) is offered twice and printed twice in help.
                std::vector<std::string> sorted = value.choices;
                std::ranges::sort(sorted);
                CHECK(std::ranges::adjacent_find(sorted) == sorted.end());
            }
            ++values;
        }
        for (const apogee::commands::ValueSpec& value : node->positionals) {
            INFO("apogee " << joined(path) << " <positional>");
            CHECK_FALSE(value.hint.empty());
        }
    }
    CHECK(values > 100);
}

TEST_CASE("the directive line is sent only to a stub that asks for it",
          "[commands][completion][values]") {
    using apogee::commands::Completion;
    using apogee::commands::render_completion;
    const Completion values{.candidates = {"pull", "list"}};
    const Completion files{.files = true};
    const Completion hint{.hint = "--model TEXT: Model\nname"};

    // Bare: exactly the old contract, one candidate per line and nothing else,
    // so an older stub never offers a directive as a completion.
    CHECK(render_completion(values, false) == "pull\nlist\n");
    CHECK(render_completion(files, false).empty());
    CHECK(render_completion(hint, false).empty());

    CHECK(render_completion(values, true) == ":values\npull\nlist\n");
    CHECK(render_completion(files, true) == ":files\n");
    // One line, whatever the description held: the stubs read lines.
    CHECK(render_completion(hint, true) == ":hint --model TEXT: Model name\n");
    CHECK(render_completion(Completion{}, true) == ":values\n");
}

TEST_CASE("a name completes to what exists, filtered by what is typed",
          "[commands][completion][names]") {
    // `--rag <TAB>` offered the collection's hint and nothing else; the
    // collections on disk are the useful answer.
    CHECK(complete_full({"complete", "--rag"}, "", fake_sources()).candidates ==
          std::vector<std::string>{"docs", "meetings", "notes"});
    CHECK(complete_full({"embed", "query"}, "n", fake_sources()).candidates ==
          std::vector<std::string>{"notes"});
    // The kind is read from the declaration, at any depth.
    CHECK(complete_full({"knowledge", "query", "q", "--db"}, "d", fake_sources()).candidates ==
          std::vector<std::string>{"docs"});
}

TEST_CASE("a name-or-path word offers names, then files once none match",
          "[commands][completion][names]") {
    const apogee::commands::Completion names =
        complete_full({"models", "convert"}, "org", fake_sources());
    CHECK(names.candidates == std::vector<std::string>{"org--repo", "org--repo/gguf/111111111111"});
    CHECK_FALSE(names.files);
    // `./`, `~/`, an absolute path: nothing by that name, so the shell's files.
    CHECK(complete_full({"datasets", "synth", "d", "--kit"}, "./", fake_sources()).files);
    CHECK(complete_full({"train", "run"}, "/", fake_sources()).files);
}

TEST_CASE("a name with nothing to offer says what it wants and why",
          "[commands][completion][names]") {
    const apogee::commands::Completion none = complete_full({"mcp", "enable"}, "", fake_sources());
    CHECK(none.candidates.empty());
    CHECK_FALSE(none.files);
    CHECK(none.hint.find("SERVER") != std::string::npos);
    CHECK(none.hint.find("no MCP servers configured") != std::string::npos);
    // Without a source at all -- a test, an older caller -- the hint alone.
    const apogee::commands::Completion bare = complete_full({"mcp", "enable"});
    CHECK(bare.candidates.empty());
    CHECK(bare.hint.find("SERVER") != std::string::npos);
}

TEST_CASE("a comma list completes its last word and skips what it holds",
          "[commands][completion][names]") {
    CHECK(complete_full({"config", "add-graph", "g", "--collections"}, "docs,", fake_sources())
              .candidates == std::vector<std::string>{"docs,meetings", "docs,notes"});
    CHECK(
        complete_full({"config", "add-graph", "g", "--collections"}, "docs,notes,m", fake_sources())
            .candidates == std::vector<std::string>{"docs,notes,meetings"});
}

TEST_CASE("a suite member flag completes past its key's = and after its commas",
          "[commands][completion][values][suites]") {
    // `--toolset ROLE=fs,git`: the roles with their `=`, then the toolsets
    // after it -- after each comma too, one already listed not again.
    const std::vector<std::string> toolset = {"config", "add-suite", "s", "--toolset"};
    CHECK(contains(complete_line(toolset), "chat="));
    CHECK(complete_line(toolset, "u") == std::vector<std::string>{"utility="});
    const std::vector<std::string> after_key = complete_line(toolset, "chat=");
    CHECK(after_key.size() == apogee::harness::suite_toolset_names().size());
    CHECK(contains(after_key, "chat=fs"));
    CHECK(complete_line(toolset, "chat=fs,g") ==
          std::vector<std::string>{"chat=fs,git", "chat=fs,graph"});
    CHECK_FALSE(contains(complete_line(toolset, "chat=fs,"), "chat=fs,fs"));
    CHECK(complete_line(toolset, "nope=").empty());
    // `--consultable ROLE,ROLE`: the roles after each comma.
    CHECK(
        complete_line({"config", "set-suite", "s", "--consultable"}, "utility,") ==
        std::vector<std::string>{"utility,extraction", "utility,vision", "utility,transcription"});
    // `--validate SEAM=VALUE`: each seam's own values, the seam alone its default.
    const std::vector<std::string> validate = {"config", "set-suite", "s", "--validate"};
    CHECK(complete_line(validate, "tool_args=") ==
          std::vector<std::string>{"tool_args=", "tool_args=on", "tool_args=off"});
    CHECK(complete_line(validate, "answers=") ==
          std::vector<std::string>{"answers=", "answers=request", "answers=always"});
    CHECK(contains(complete_line(validate), "off"));
}

TEST_CASE("a fixed set the parser splits at commas completes its last word",
          "[commands][completion][values]") {
    // `--register-with Q4_K_M,<TAB>`: the parser splits the word, so the
    // levels after the comma complete, and one already listed is not offered.
    const std::vector<std::string> pull = {"models", "pull", "org/repo", "--safetensors",
                                           "--register-with"};
    CHECK(contains(complete_line(pull), "Q4_K_M"));
    CHECK(complete_line(pull, "Q4_K_M,Q") ==
          std::vector<std::string>{"Q4_K_M,Q2_K", "Q4_K_M,Q3_K_M", "Q4_K_M,Q5_K_M", "Q4_K_M,Q6_K",
                                   "Q4_K_M,Q8_0"});
    // convert's levels are each engine's own since M16, answered by the live
    // sources rather than a fixed set -- and split at commas the same way.
    const apogee::commands::CompletionSources live = apogee::commands::default_completion_sources();
    CHECK(complete_full({"models", "convert", "snap", "--register-with"}, "Q8_0,Q4", live)
              .candidates == std::vector<std::string>{"Q8_0,Q4_K_M"});
    CHECK(complete_full({"models", "convert", "snap", "--mlx", "--register-with"}, "4bit,8", live)
              .candidates == std::vector<std::string>{"4bit,8bit"});
    // A set that takes one word is not a list.
    CHECK(complete_line({"models", "convert", "snap", "--type"}, "f16,").empty());
}

TEST_CASE("a list that depends on the line reads the line", "[commands][completion][names]") {
    // `--from <TAB>` offers the ids of the model already named...
    CHECK(complete_full({"models", "convert", "org--repo", "--from"}, "", fake_sources())
              .candidates == std::vector<std::string>{"org--repo-set"});
    // ...and a record id is looked up in the collection `--db` names, before
    // or after it on the line.
    CHECK(
        complete_full({"knowledge", "info", "--db", "decisions"}, "", fake_sources()).candidates ==
        std::vector<std::string>{"decisions-record"});
    CHECK(complete_full({"knowledge", "info"}, "", fake_sources()).candidates ==
          std::vector<std::string>{"default-record"});
}

TEST_CASE("a source that fails offers nothing, quietly", "[commands][completion][names]") {
    // A corrupt chat file must make TAB unhelpful, never print into the line.
    const apogee::commands::Completion failed =
        complete_full({"chats", "info"}, "", fake_sources());
    CHECK(failed.candidates.empty());
    CHECK_FALSE(failed.files);
    CHECK(failed.hint.find("CHAT") != std::string::npos);
}

namespace {

/// The arguments that are free text on purpose, reviewed 2026-09-24: prompts
/// and messages, names for things being created, dates, patterns, and values
/// with no listing to read (a vendor model id, a Hugging Face repository, an
/// entity in a graph -- and since 27l a relation in one, or a question). Everything else must
/// complete to something. A new TEXT argument fails the test below until it is tagged -- or added
/// here, on purpose.
const std::vector<std::string> kFreeText{
    "agents create name", "agents create --description", "agents create --save-name",
    "agents create --save-subdir", "analyze INPUT", "analyze --input", "analyze --save-name",
    "chat -s", "chat --system", "chat --allow-host", "chats title title", "complete prompt",
    "complete -s", "complete --system", "complete --context", "complete --allow-host", "execute -s",
    "execute --system", "execute --allow-host", "acp -s", "acp --system", "acp --allow-host",
    "config add-backend --api-key", "config add-backend --model",
    "config add-backend --embedding-model", "config add-backend --system-prompt",
    "config add-allowed-host host", "config add-graph name", "config add-suite name",
    "config add-suite --description", "datasets prepare --map", "datasets prepare --split",
    "datasets create name", "datasets create --since", "datasets create --until",
    "datasets export name", "datasets export --since", "datasets export --until",
    "datasets synth name", "datasets synth --topic", "datasets pull ref", "embed query text",
    "embed delete --source", "graph show ENTITY", "graph path FROM", "graph path TO",
    "graph path --relation", "graph explain NODE", "graph neighbors NODE",
    "graph neighbors --relation", "graph query QUESTION", "knowledge capture TEXT",
    "knowledge capture --source", "knowledge query TEXT", "mcp create name", "mcp create --args",
    "mcp test tool", "mcp test arguments", "models convert --base-name", "models pull --base-name",
    "serve --bind",
    // A device's name being made, and an address it reaches this server at
    // in place of this machine's own -- a VPN name, a proxy (59a).
    "devices pair --name", "devices pair --address",
    // An app's name is the operator's to give, and the address the app
    // reaches the server at (59f), as a device's are.
    "apps pair --name", "apps pair --address",
    // A new name the operator gives a paired device or app (62h): its old
    // one completes; the new one is the person's to type.
    "devices rename new_name", "apps rename new_name",
    // A new member's name and a person's new name (63a): the owner's to give.
    "people add name", "people rename new_name",
    // A merge request on a remote forge (48c):
    // a URL or owner/repo#12, nothing local to offer.
    "review mr ref",
    // A scalar's value (52e): a word, a number or an address by its key --
    // the key completes from the declared table; its value is typed.
    "config set value",
    // A sweep's start (a date) and a new target's name, host and remote
    // paths (48d).
    "review sweep --since", "review targets add name", "review targets add --host",
    "review targets add --owner", "review targets add --repo", "task run goal",
    "task run --require", "task run --input", "symphonies create name",
    "symphonies create --description", "symphonies create --input-description",
    "symphonies create --stage", "symphonies create --play", "symphonies play --input",
    "config rename-backend new-name", "config set-backend --model",
    "config set-backend --embedding-model", "config set-backend --system-prompt",
    "config set-backend --host", "models rename new-name", "tui -s", "tui --system",
    "tui --allow-host",
    // A clip's description and its frame size (49c).
    "video generate prompt", "video generate --resolution",
    // What to say (50a).
    "voice say text",
    // What a composed video is about (50c), and how to edit it (50d).
    "video compose brief", "video compose --edit",
    // A release to install (64a): its tag, typed -- offering the published
    // ones would be a network read, which completion never makes (ADR 0007).
    "update --version",
    // The audit's filters (62f): a time, a kind with a name, an action's
    // first words and a name acted on -- what was recorded, read from no
    // list completion could offer without reading the log.
    "audit list --since", "audit list --until", "audit list --actor", "audit list --action",
    "audit list --target",
    // What a member may spend and what each used (63c): a limit and a price
    // are the owner's own figures, a day a date -- no list could offer them.
    "people access --limit", "config set-backend --price", "usage --since"};

/// The type names CLI11 gives a number: an untagged value of any other type
/// is free text.
const std::set<std::string> kNumberTypes{"INT", "UINT", "FLOAT"};

}  // namespace

TEST_CASE("every argument completes to something, or is free text on purpose",
          "[commands][completion][names]") {
    // The report (2026-09-24): "I need more thorough tab auto complete
    // coverage across the application." 134 arguments said only what they
    // were; most name something that exists -- a collection, a chat, a model,
    // a run -- or take one of a known set of words. This holds the line: an
    // untagged TEXT argument must be one of the reviewed free-text ones.
    std::vector<std::pair<std::vector<std::string>, const apogee::commands::CommandSpec*>> nodes;
    collect_paths(real_tree(), {}, nodes);
    std::set<std::string> used_kinds;
    std::vector<std::string> free_seen;
    const auto consider = [&](const std::string& where, const apogee::commands::ValueSpec& value) {
        if (value.kind == apogee::commands::ValueKind::Names) {
            used_kinds.insert(value.source);
        }
        // A number is not free text; any other untagged value is, whatever
        // type name it shows -- `--play` once hid behind
        // `NAME:SYMPHONY[:INPUT]`, read as a `NAME` nobody had reviewed.
        if (value.kind != apogee::commands::ValueKind::Text || kNumberTypes.contains(value.type)) {
            return;  // named, chosen, a path, a backend -- or a number
        }
        INFO(where << " is free text: tag it, or add it to kFreeText on purpose");
        CHECK(std::find(kFreeText.begin(), kFreeText.end(), where) != kFreeText.end());
        free_seen.push_back(where);
    };
    for (const auto& [path, node] : nodes) {
        for (const auto& [spelling, value] : node->values) {
            consider(joined(path) + " " + spelling, value);
        }
        for (const apogee::commands::ValueSpec& value : node->positionals) {
            consider(joined(path) + " " + value.hint.substr(0, value.hint.find(' ')), value);
        }
    }
    // The list names only what is still free text: an entry for an argument
    // that was tagged or removed is stale.
    for (const std::string& entry : kFreeText) {
        INFO(entry << " is on kFreeText but is not free text in the tree");
        CHECK(std::find(free_seen.begin(), free_seen.end(), entry) != free_seen.end());
    }
    // And every name kind is declared somewhere: a kind nothing uses is a
    // registration with no argument behind it.
    for (const std::string_view kind : apogee::commands::kNameValues) {
        INFO(kind);
        CHECK(used_kinds.contains(std::string{kind}));
    }
}

// --- Install channels (M10) ---------------------------------------------------

TEST_CASE("a channel build's uninstall plans its own root, never another, flags or not",
          "[commands][uninstall][channels]") {
    // The guardrail: a dev-channel uninstall takes `.apogee-dev` and never the
    // release root, with a root flag on the line or not -- and leaves the
    // release install's completions, which a dev install never wrote.
    const UserHome user_home;
    const apogee::testing::EnvUnsetGuard no_override{"APOGEE_HOME"};
    const std::filesystem::path home = user_home.dir.path();
    REQUIRE(apogee::harness::seed_data_directory(home / ".apogee").ok());
    REQUIRE(apogee::harness::seed_data_directory(home / ".apogee-dev").ok());
    const std::filesystem::path stub =
        home / ".local" / "share" / "bash-completion" / "completions" / "apogee";
    std::filesystem::create_directories(stub.parent_path());
    std::ofstream{stub} << "# release stub\n";

    std::vector<std::optional<apogee::harness::RootFlag>> flags{std::nullopt};
    for (const apogee::harness::Channel channel : apogee::harness::kChannels) {
        flags.emplace_back(apogee::harness::RootFlag{.channel = channel, .custom_config = {}});
    }
    flags.emplace_back(apogee::harness::RootFlag{
        .channel = std::nullopt, .custom_config = home / "elsewhere" / "config" / "config.yaml"});

    for (const std::optional<apogee::harness::RootFlag>& flag : flags) {
        INFO((flag ? flag->spelling() : std::string{"no flag"}));
        const apogee::harness::RootFlagScope scope{flag};
        {
            const apogee::testing::BakedChannelGuard dev{apogee::harness::Channel::Dev};
            const apogee::commands::UninstallPlan plan = apogee::commands::plan_uninstall(
                apogee::harness::install_home(), {}, user_home.roots());
            CHECK(plan.data_directory == home / ".apogee-dev");
            CHECK(plan.completions.empty());
        }
        const apogee::commands::UninstallPlan release = apogee::commands::plan_uninstall(
            apogee::harness::install_home(), {}, user_home.roots());
        CHECK(release.data_directory == home / ".apogee");
        CHECK(contains_path(release.completions, stub));
    }
    // Planning removed nothing.
    CHECK(std::filesystem::exists(home / ".apogee"));
    CHECK(std::filesystem::exists(home / ".apogee-dev"));
}

TEST_CASE("the root flags complete, and the custom flag completes a path",
          "[commands][completion][channels]") {
    // ADR 0007: a new flag is offered the moment it exists -- read out of the
    // live parser, so nothing here lists them for completion's sake.
    const std::vector<std::string> flags = complete_line({}, "--");
    for (const std::string_view flag : {"--release", "--dev", "--test", "--custom", "--config"}) {
        INFO(flag);
        CHECK(contains(flags, flag));
    }

    CompletionRequest request;
    request.words = {"--custom"};
    const apogee::commands::Completion value =
        apogee::commands::complete_words(request, two_backends(), real_tree());
    CHECK(value.files);
    CHECK(value.candidates.empty());

    // After a channel flag, the verbs, as after no flag at all.
    CHECK(contains(complete_line({"--dev"}), "models"));
}

TEST_CASE("a root flag on the completion line is read before the verb, and only there",
          "[commands][completion][channels]") {
    const UserHome user_home;
    const apogee::testing::EnvUnsetGuard no_override{"APOGEE_HOME"};
    const std::string custom =
        (user_home.dir.path() / "elsewhere" / "config" / "config.yaml").string();
    using apogee::commands::typed_root_flag;

    const auto dev = typed_root_flag({"--dev", "models", "delete"}, real_tree());
    REQUIRE(dev.has_value());
    CHECK(dev->channel == apogee::harness::Channel::Dev);

    // A value-taking root flag's value is never mistaken for the verb.
    const auto after_config =
        typed_root_flag({"--config", "x.yaml", "--test", "chat"}, real_tree());
    REQUIRE(after_config.has_value());
    CHECK(after_config->channel == apogee::harness::Channel::Test);

    for (const std::vector<std::string>& line :
         {std::vector<std::string>{"--custom", custom, "chat"},
          std::vector<std::string>{"--custom=" + custom, "chat"}}) {
        const auto flag = typed_root_flag(line, real_tree());
        REQUIRE(flag.has_value());
        CHECK_FALSE(flag->channel.has_value());
        CHECK(flag->custom_config == custom);
    }

    // Doubtful lines complete from the default root: two flags, a flag after
    // the verb (CLI11 takes no root flag there), the value still being typed.
    CHECK_FALSE(typed_root_flag({"--dev", "--test", "chat"}, real_tree()).has_value());
    CHECK_FALSE(typed_root_flag({"models", "--dev"}, real_tree()).has_value());
    CHECK_FALSE(typed_root_flag({"--custom"}, real_tree()).has_value());

    // One the chain would refuse is no flag either -- completion never errors.
    const apogee::testing::EnvGuard other{"APOGEE_HOME", user_home.dir.path().string()};
    CHECK_FALSE(typed_root_flag({"--dev", "chat"}, real_tree()).has_value());
}

TEST_CASE("completion offers the names in the root the line's flag chose",
          "[commands][completion][channels]") {
    // ADR 0007: what completion offers, the command accepts. Under `--dev`
    // the command reads the dev root's config, so TAB must too.
    const UserHome user_home;
    const apogee::testing::EnvUnsetGuard no_override{"APOGEE_HOME"};
    const apogee::testing::EnvUnsetGuard no_config{"APOGEE_CONFIG"};
    const std::filesystem::path home = user_home.dir.path();
    for (const auto& [root, backend] :
         {std::pair{".apogee", "only-in-release"}, std::pair{".apogee-dev", "only-in-dev"}}) {
        std::filesystem::create_directories(home / root / "config");
        std::ofstream{home / root / "config" / "config.yaml"} << "backends:\n  " << backend
                                                              << ":\n    type: mock\n";
    }

    const auto offered = [](const std::vector<std::string>& words) {
        const std::ostringstream captured;
        std::streambuf* old_out = std::cout.rdbuf(captured.rdbuf());
        std::vector<const char*> argv{"apogee", "__complete"};
        for (const std::string& word : words) {
            argv.push_back(word.c_str());
        }
        int code = -1;
        {
            apogee::commands::RootCommand root{apogee::commands::default_registry()};
            code = root.run(static_cast<int>(argv.size()), argv.data());
        }
        std::cout.rdbuf(old_out);
        CHECK(code == 0);
        return captured.str();
    };

    const std::string plain = offered({"complete", "-m", ""});
    CHECK(plain.find("only-in-release") != std::string::npos);
    CHECK(plain.find("only-in-dev") == std::string::npos);

    const std::string dev = offered({"--dev", "complete", "-m", ""});
    CHECK(dev.find("only-in-dev") != std::string::npos);
    CHECK(dev.find("only-in-release") == std::string::npos);

    // The answer's flag lasted as long as the answer.
    CHECK_FALSE(apogee::harness::root_flag().has_value());
}

TEST_CASE("a model word is the map before the territory: keys, each roster behind its colon",
          "[commands][completion][namespaces]") {
    // 45a: the first Tab offers the configured keys and one `<key>:` per
    // roster; past a colon, that shelf; a typed word, everything -- each
    // band in the one order, every final candidate one the parser accepts.
    const apogee::testing::TempDir home{"namespaces-" + std::to_string(std::random_device{}())};
    const apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    apogee::backends::RosterCache cache;
    cache.rosters["anthropic"] = apogee::backends::ProviderRoster{
        {{"claude-sonnet-5-5", "Sonnet"}, {"claude-opus-5-5", "Opus"}, {"shared-1", "Shared"}},
        "2026-10-14"};
    cache.rosters["codex-cli"] = apogee::backends::ProviderRoster{
        {{"gpt-5.5", "GPT-5.5"}, {"shared-1", "Shared"}}, "2026-10-14"};
    REQUIRE(apogee::backends::save_roster_cache(cache).empty());
    const apogee::harness::Config config = apogee::harness::parse_config(R"(
backends:
  work:
    type: anthropic
    model: claude-opus-5-5
  claude:
    type: anthropic
    model: claude-sonnet-5-5
  codex:
    type: codex-cli
  Llama:
    type: mock
  glm:
    type: mock
)",
                                                                         "test");
    CompletionRequest request;
    request.words = {"complete", "-m"};

    // The map: keys case-insensitively, then the shelves -- no roster id.
    request.current = "";
    const std::vector<std::string> map = completion_candidates(request, config, commands());
    CHECK(map == std::vector<std::string>{"claude", "codex", "glm", "Llama", "work",
                                          "claude:", "codex:", "work:"});

    // A typed word matches everything, bands kept: keys, shelves, ids.
    request.current = "c";
    CHECK(completion_candidates(request, config, commands()) ==
          std::vector<std::string>{"claude", "codex", "claude:", "codex:", "claude-opus-5-5",
                                   "claude-sonnet-5-5"});
    // An id two configured types list is no bare word -- it runs on neither
    // alone -- and stays behind each shelf.
    request.current = "sh";
    CHECK(completion_candidates(request, config, commands()).empty());
    request.current = "codex:";
    CHECK(completion_candidates(request, config, commands()) ==
          std::vector<std::string>{"codex:gpt-5.5", "codex:shared-1"});
    request.current = "work:claude-o";
    CHECK(completion_candidates(request, config, commands()) ==
          std::vector<std::string>{"work:claude-opus-5-5"});

    // Insertion validity: every final candidate, typed, is one the session
    // resolves; every shelf leads to some.
    std::vector<std::string> finals;
    for (const std::string word : {"", "c", "g", "w", "L", "claude:", "codex:", "work:"}) {
        request.current = word;
        for (const std::string& candidate : completion_candidates(request, config, commands())) {
            finals.push_back(candidate);
        }
    }
    for (const std::string& candidate : finals) {
        INFO(candidate);
        if (candidate.ends_with(':')) {
            request.current = candidate;
            CHECK_FALSE(completion_candidates(request, config, commands()).empty());
            continue;
        }
        const apogee::commands::SessionModel resolved =
            apogee::commands::resolve_session_model(config, candidate);
        CHECK(resolved.refusal.empty());
        CHECK_FALSE(resolved.backend.empty());
    }

    // The wire is as it was: `:values`, then a bare candidate a line.
    request.current = "";
    CHECK(apogee::commands::render_completion(
              apogee::commands::complete_words(request, config, commands()), true) ==
          ":values\nclaude\ncodex\nglm\nLlama\nwork\nclaude:\ncodex:\nwork:\n");
}

namespace {

/// One line typed at a PowerShell prompt, `^` where the cursor is, and the
/// words the stub must send `apogee __complete` for a Tab there (CLI-M37):
/// the words before the cursor, then the word under it cut at the cursor --
/// what the zsh stub sends, the word cut as bash cuts it -- each in brackets,
/// so an empty word shows as `[]`.
struct PowerShellLine {
    std::string_view typed;
    std::string_view sent;
};

constexpr std::array kPowerShellLines{
    // A mid-line Tab completes the word at the cursor, never the line's last.
    PowerShellLine{.typed = "apogee chat -m ^ --tools", .sent = "[chat][-m][]"},
    PowerShellLine{.typed = "apogee chat -m cl^ --tools", .sent = "[chat][-m][cl]"},
    PowerShellLine{.typed = "apogee chat -m cl^audy --tools", .sent = "[chat][-m][cl]"},
    PowerShellLine{.typed = "apogee models delete org^ --yes", .sent = "[models][delete][org]"},
    PowerShellLine{.typed = "apogee config add-backend x --type ^ --model m",
                   .sent = "[config][add-backend][x][--type][]"},
    // A cursor right after a flag types the flag, and the next word is no value.
    PowerShellLine{.typed = "apogee chat -m^ --tools", .sent = "[chat][-m]"},
    // A cursor touching a word's start is a fresh word, as bash sends it.
    PowerShellLine{.typed = "apogee chat -m ^cl --tools", .sent = "[chat][-m][]"},
    // Offsets are the elements', so text before the command shifts nothing.
    PowerShellLine{.typed = "cd x; apogee models ^", .sent = "[models][]"},
    PowerShellLine{.typed = "apogee models ^", .sent = "[models][]"},
    PowerShellLine{.typed = "apogee  chat   -m  ^", .sent = "[chat][-m][]"},
    PowerShellLine{.typed = "apogee ^", .sent = "[]"},
    PowerShellLine{.typed = "apogee mod^", .sent = "[mod]"},
    PowerShellLine{.typed = "apogee config add-suite s --consultable vision,ut^",
                   .sent = "[config][add-suite][s][--consultable][vision,ut]"},
    PowerShellLine{.typed = "apogee config add-suite s --consultable vision,^",
                   .sent = "[config][add-suite][s][--consultable][vision,]"},
    // CLI-M42: a word as the command will get it, its quotes removed -- a
    // string's value before the cursor, and under it while a quote is open.
    PowerShellLine{.typed = "apogee 'models' ^", .sent = "[models][]"},
    PowerShellLine{.typed = "apogee \"models\" ^", .sent = "[models][]"},
    PowerShellLine{.typed = "apogee chat --system 'Be brief' -m ^",
                   .sent = "[chat][--system][Be brief][-m][]"},
    PowerShellLine{.typed = "apogee chat -m 'cl^", .sent = "[chat][-m][cl]"},
    PowerShellLine{.typed = "apogee chat -m \"cl^", .sent = "[chat][-m][cl]"},
};

/// A line the fake `apogee` answers with `answer`, and what PowerShell then
/// offers and makes of the line once the first offer is chosen.
struct PowerShellAnswer {
    std::string_view label;
    std::string_view typed;
    std::string_view answer;
    std::string_view offered;
    std::string_view chosen;
};

constexpr std::array kPowerShellAnswers{
    // A comma list: the protocol answers the whole word, and PowerShell
    // replaces only what follows the last comma, so the head is trimmed off.
    PowerShellAnswer{.label = "comma",
                     .typed = "apogee config add-suite s --consultable vision,ut^",
                     .answer = "vision,utility",
                     .offered = "utility",
                     .chosen = "apogee config add-suite s --consultable vision,utility"},
    PowerShellAnswer{.label = "after a comma",
                     .typed = "apogee config add-suite s --consultable vision,^",
                     .answer = "vision,utility",
                     .offered = "utility",
                     .chosen = "apogee config add-suite s --consultable vision,utility"},
    // A quoted word is one token, which PowerShell replaces whole: no trim,
    // and the candidate back inside the quote it opened (CLI-M42).
    PowerShellAnswer{.label = "quoted",
                     .typed = "apogee config add-suite s --consultable 'vision,ut'^",
                     .answer = "vision,utility",
                     .offered = "'vision,utility'",
                     .chosen = "apogee config add-suite s --consultable 'vision,utility'"},
    // CLI-M42: a candidate inserted as the line will read it -- quoted where
    // a bare word would not run as this one word, or where the typed word
    // opened a quote, any quote in it doubled.
    PowerShellAnswer{.label = "a space",
                     .typed = "apogee embed query my^",
                     .answer = "my notes",
                     .offered = "'my notes'",
                     .chosen = "apogee embed query 'my notes'"},
    PowerShellAnswer{.label = "a quote",
                     .typed = "apogee embed query it^",
                     .answer = "it's",
                     .offered = "'it''s'",
                     .chosen = "apogee embed query 'it''s'"},
    // Off Windows pwsh globs a native command's bare word and expands a
    // leading `~`: a candidate holding either is quoted too.
    PowerShellAnswer{.label = "a glob",
                     .typed = "apogee config delete-allowed-host ^",
                     .answer = "*.example.com",
                     .offered = "'*.example.com'",
                     .chosen = "apogee config delete-allowed-host '*.example.com'"},
    PowerShellAnswer{.label = "a tilde",
                     .typed = "apogee embed query ^",
                     .answer = "~x",
                     .offered = "'~x'",
                     .chosen = "apogee embed query '~x'"},
    PowerShellAnswer{.label = "an open quote",
                     .typed = "apogee chat -m 'cl^",
                     .answer = "claudy",
                     .offered = "'claudy'",
                     .chosen = "apogee chat -m 'claudy'"},
};

/// `typed` without its `^`, and the column the `^` marked.
[[nodiscard]] std::pair<std::string, std::size_t> at_cursor(std::string_view typed) {
    std::string line{typed};
    const std::size_t cursor = line.find('^');
    line.erase(cursor, 1);
    return {line, cursor};
}

/// `text` as a PowerShell single-quoted string.
[[nodiscard]] std::string powershell_literal(std::string_view text) {
    std::string quoted = "'";
    for (const char c : text) {
        quoted += c;
        if (c == '\'') {
            quoted += '\'';
        }
    }
    return quoted + "'";
}

/// What one Tab offered: the texts it inserts in order, the names it lists
/// (the candidates as answered), the first one's type, and the line once the
/// first is chosen -- PowerShell's own replacement range applied.
struct TabOffer {
    std::string texts;
    std::string items;
    std::string type;
    std::string chosen;
};

/// The driver's lines, `<label>\t<texts>\t<items>\t<type>\t<chosen>`, by label.
[[nodiscard]] std::map<std::string, TabOffer, std::less<>> tab_offers(const std::string& out) {
    std::map<std::string, TabOffer, std::less<>> offers;
    std::istringstream lines{out};
    std::string line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        std::vector<std::string> fields;
        for (std::size_t start = 0;;) {
            const std::size_t tab = line.find('\t', start);
            fields.push_back(line.substr(start, tab - start));
            if (tab == std::string::npos) {
                break;
            }
            start = tab + 1;
        }
        if (fields.size() == 5) {
            offers[fields[0]] = TabOffer{
                .texts = fields[1], .items = fields[2], .type = fields[3], .chosen = fields[4]};
        }
    }
    return offers;
}

/// The `apogee` a stub's case puts first on PATH in `bin` (CLI-M37, shared
/// with CLI-M41's bash case): it answers by saying the words it was sent, each
/// in brackets, on one line -- or, for a case that asks through
/// APOGEE_FAKE_ANSWER, that answer's own lines, or (`none`) nothing.
void write_fake_apogee(const std::filesystem::path& bin) {
    std::filesystem::create_directories(bin);
    const std::filesystem::path fake = bin / "apogee";
    std::ofstream{fake, std::ios::binary} << R"(#!/bin/sh
case "${APOGEE_FAKE_ANSWER-}" in
'') ;;
none) exit 0 ;;
*) printf '%s\n' "$APOGEE_FAKE_ANSWER"; exit 0 ;;
esac
line=
for word in "$@"; do line="$line[$word]"; done
printf '%s\n' "$line"
)";
    std::filesystem::permissions(fake, std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::add);
}

}  // namespace

TEST_CASE("the PowerShell stub completes the word at the cursor, under either argument passing",
          "[commands][completion][powershell]") {
    if (!apogee::platform::supports_child_processes()) {
        SKIP("no child processes on this platform");
    }
    const std::string pwsh = apogee::platform::find_on_path("pwsh");
    if (pwsh.empty()) {
        SKIP("no pwsh on PATH: the PowerShell stub cannot run here");
    }

    // The stub itself, dot-sourced into `pwsh -NoProfile`, with an `apogee`
    // that answers by saying the words it was sent -- or, for a case that asks
    // through APOGEE_FAKE_ANSWER, a candidate of its own, or (`none`) nothing.
    const apogee::testing::TempDir work{"lifecycle-pwsh-" + std::to_string(std::random_device{}())};
    const std::filesystem::path bin = work.path() / "bin";
    write_fake_apogee(bin);
    std::ofstream{work.path() / "attached-note.txt"} << "a file to complete\n";
    const std::filesystem::path stub =
        std::filesystem::path{APOGEE_SOURCE_DIR}.parent_path() / "completions" / "apogee.ps1";
    REQUIRE(std::filesystem::exists(stub));

    // Each Tab through TabExpansion2, PowerShell's own completion entry point,
    // which applies the stub as a Tab at a prompt does.
    std::string driver = "$env:PATH = " + powershell_literal(bin.string()) +
                         " + [System.IO.Path]::PathSeparator + $env:PATH\n. " +
                         powershell_literal(stub.string()) + "\n" + R"ps(
function Show([string]$Label, [string]$Line, [int]$Column) {
    $found = TabExpansion2 -inputScript $Line -cursorColumn $Column
    $offered = @($found.CompletionMatches | Where-Object { $_.CompletionText })
    $texts = ($offered | ForEach-Object { $_.CompletionText }) -join '|'
    $items = ($offered | ForEach-Object { $_.ListItemText }) -join '|'
    $type = ''
    $chosen = ''
    if ($offered.Count -gt 0) {
        $type = [string]$offered[0].ResultType
        $chosen = $Line.Substring(0, $found.ReplacementIndex) + $offered[0].CompletionText +
            $Line.Substring($found.ReplacementIndex + $found.ReplacementLength)
    }
    [Console]::Out.WriteLine("$Label`t$texts`t$items`t$type`t$chosen")
}
)ps";
    // The table twice: Standard passing (pwsh 7.3 and later), then Legacy --
    // Windows PowerShell 5.1's rules, under which an empty argument is dropped.
    for (const std::string_view mode : {"Standard", "Legacy"}) {
        driver += "$global:PSNativeCommandArgumentPassing = '" + std::string{mode} + "'\n";
        for (std::size_t index = 0; index < kPowerShellLines.size(); ++index) {
            const auto [line, cursor] = at_cursor(kPowerShellLines[index].typed);
            driver += "Show '" + std::string{mode} + ":" + std::to_string(index) + "' " +
                      powershell_literal(line) + " " + std::to_string(cursor) + "\n";
        }
    }
    driver += "$global:PSNativeCommandArgumentPassing = 'Standard'\n";
    for (const PowerShellAnswer& answered : kPowerShellAnswers) {
        const auto [line, cursor] = at_cursor(answered.typed);
        driver += "$env:APOGEE_FAKE_ANSWER = " + powershell_literal(answered.answer) + "\nShow " +
                  powershell_literal(answered.label) + " " + powershell_literal(line) + " " +
                  std::to_string(cursor) + "\n";
    }
    // The bare protocol: an empty answer leaves the word to PowerShell's own
    // path completion.
    driver += "$env:APOGEE_FAKE_ANSWER = 'none'\nShow 'nothing' 'apogee chat --attach ' 21\n";
    const std::filesystem::path script = work.path() / "driver.ps1";
    std::ofstream{script, std::ios::binary} << driver;

    // pwsh's caches and module data under the test's own folder, never the
    // developer's home, and .NET's diagnostics sockets off; no telemetry and
    // no update check. It starts in the folder, so a path completes from it.
    apogee::platform::ChildCommand command;
    command.program = pwsh;
    command.arguments = {"-NoProfile", "-NonInteractive", "-File", script.string()};
    command.working_directory = work.path().string();
    const std::filesystem::path home_dir = work.path() / "home";
    std::filesystem::create_directories(home_dir);
    const std::string home = home_dir.string();
    command.unset_environment = {"HOME",
                                 "XDG_CACHE_HOME",
                                 "XDG_CONFIG_HOME",
                                 "XDG_DATA_HOME",
                                 "APOGEE_FAKE_ANSWER",
                                 "DOTNET_EnableDiagnostics",
                                 "POWERSHELL_TELEMETRY_OPTOUT",
                                 "POWERSHELL_UPDATECHECK"};
    command.extra_environment = {{"HOME", home},
                                 {"XDG_CACHE_HOME", home + "/.cache"},
                                 {"XDG_CONFIG_HOME", home + "/.config"},
                                 {"XDG_DATA_HOME", home + "/.local/share"},
                                 {"DOTNET_EnableDiagnostics", "0"},
                                 {"POWERSHELL_TELEMETRY_OPTOUT", "1"},
                                 {"POWERSHELL_UPDATECHECK", "Off"}};
    const apogee::platform::CapturedRun ran = apogee::platform::run_captured(
        command, apogee::platform::CapturedLimits{.timeout = std::chrono::minutes{2}});
    INFO("pwsh's run: " << ran.error);
    INFO("pwsh's stderr: " << ran.tail);
    REQUIRE(ran.status == 0);
    const std::map<std::string, TabOffer, std::less<>> offers = tab_offers(ran.out);

    for (const std::string_view mode : {"Standard", "Legacy"}) {
        for (std::size_t index = 0; index < kPowerShellLines.size(); ++index) {
            const PowerShellLine& line = kPowerShellLines[index];
            INFO(mode << " passing, Tab at the ^ of `" << line.typed << "`");
            const auto found = offers.find(std::string{mode} + ":" + std::to_string(index));
            REQUIRE(found != offers.end());
            // The name listed is the fake's answer, the words it was sent.
            CHECK(found->second.items == "[__complete]" + std::string{line.sent});
            CHECK(found->second.type == "ParameterValue");
        }
    }

    for (const PowerShellAnswer& answered : kPowerShellAnswers) {
        INFO("Tab at the ^ of `" << answered.typed << "`, answered `" << answered.answer << "`");
        const auto found = offers.find(answered.label);
        REQUIRE(found != offers.end());
        CHECK(found->second.texts == answered.offered);
        CHECK(found->second.chosen == answered.chosen);
    }

    const auto nothing = offers.find("nothing");
    REQUIRE(nothing != offers.end());
    INFO("offered for an empty answer: " << nothing->second.texts);
    CHECK(nothing->second.texts.find("attached-note.txt") != std::string::npos);
}

namespace {

/// One Tab in bash (CLI-M41): what the caller's shell has set and the line or
/// words bash hands `_apogee`, as bash text run in a subshell of its own, the
/// call bash makes (with readline's word as `$2` where a row says so), and
/// what `COMPREPLY` then holds, joined with `|`. A Tab the fake `apogee` does
/// not answer replies with the words the stub sent it, one bracket a word --
/// so `[models][]` is two words arriving split, and `[models ]` one joined.
/// That reply is a candidate like any other, so since CLI-M42 it comes back
/// escaped as the line must read it: `\[models\]\[\]`.
struct BashTab {
    std::string_view label;
    std::string_view setup;
    std::string_view call = "_apogee";
    std::string_view replied;
};

constexpr std::array kBashTabs{
    BashTab{.label = "a fresh word",
            .setup = "COMP_LINE='apogee '",
            .replied = R"(\[__complete\]\[\])"},
    BashTab{.label = "below the top level",
            .setup = "COMP_LINE='apogee models '",
            .replied = R"(\[__complete\]\[models\]\[\])"},
    BashTab{.label = "a flag's value",
            .setup = "COMP_LINE='apogee chat -m '",
            .replied = R"(\[__complete\]\[chat\]\[-m\]\[\])"},
    BashTab{.label = "a value being typed",
            .setup = "COMP_LINE='apogee chat -m cl'",
            .replied = R"(\[__complete\]\[chat\]\[-m\]\[cl\])"},
    // Mid-line: the words up to the cursor, never past it.
    BashTab{.label = "mid-line",
            .setup = "COMP_LINE='apogee chat -m cl --tools'; COMP_POINT=17",
            .replied = R"(\[__complete\]\[chat\]\[-m\]\[cl\])"},
    // No COMP_LINE -- a caller driving the function by hand: COMP_WORDS.
    BashTab{.label = "from COMP_WORDS",
            .setup = "unset COMP_LINE COMP_POINT; COMP_WORDS=(apogee chat -m ''); COMP_CWORD=3",
            .replied = R"(\[__complete\]\[chat\]\[-m\]\[\])"},
    // Two candidates are two words, never one line of both pasted in.
    BashTab{.label = "two candidates",
            .setup = R"(export APOGEE_FAKE_ANSWER=$':values\nchat\nconfig'; COMP_LINE='apogee c')",
            .replied = "chat|config"},
    // A binary too old to say what its lines are sends bare candidates.
    BashTab{.label = "a binary with no directive line",
            .setup = R"(export APOGEE_FAKE_ANSWER=$'chat\nconfig'; COMP_LINE='apogee c')",
            .replied = "chat|config"},
    // Past a `:`, each candidate loses what bash will not replace: readline's
    // word, `$2` -- found as readline finds it when a caller passes none.
    BashTab{
        .label = "past a word-break",
        .setup =
            R"(export APOGEE_FAKE_ANSWER=$':values\nllama3.2:3b\nllama3.2:1b'; COMP_LINE='apogee models pull llama3.2:')",
        .replied = "3b|1b"},
    BashTab{
        .label = "past a word-break, readline's word given",
        .setup =
            R"(export APOGEE_FAKE_ANSWER=$':values\nllama3.2:3b\nllama3.2:1b'; COMP_LINE='apogee models pull llama3.2:')",
        .call = "_apogee apogee '' :",
        .replied = "3b|1b"},
    // CLI-M42: an escaped `:` is no word-break, so readline replaces the whole
    // word, and the candidate keeps it -- never `3b`, which would destroy it.
    BashTab{
        .label = "an escaped colon",
        .setup =
            R"(export APOGEE_FAKE_ANSWER=$':values\nllama3.2:3b'; COMP_LINE='apogee models pull llama3.2\:')",
        .call = R"(_apogee apogee 'llama3.2\:' pull)",
        .replied = "llama3.2:3b"},
    BashTab{
        .label = "an escaped colon, by hand",
        .setup =
            R"(export APOGEE_FAKE_ANSWER=$':values\nllama3.2:3b'; COMP_LINE='apogee models pull llama3.2\:')",
        .replied = "llama3.2:3b"},
    // Inside a quote, readline's word starts after it, `:` and all.
    BashTab{
        .label = "a colon inside a quote",
        .setup =
            R"(export APOGEE_FAKE_ANSWER=$':values\nllama3.2:3b'; COMP_LINE="apogee models pull 'llama3.2:")",
        .call = "_apogee apogee llama3.2: pull",
        .replied = "llama3.2:3b"},
    // An answer line is a candidate as it stands, never matched against the
    // folder, which holds fileA.txt and fileB.txt -- and, since CLI-M42,
    // escaped, so the line does not glob it either.
    BashTab{
        .label = "a candidate shaped like a glob",
        .setup =
            R"(export APOGEE_FAKE_ANSWER=$':values\nfile*'; COMP_LINE='apogee chat --attach f')",
        .replied = R"(file\*)"},
    // What the caller's own shell has set changes nothing.
    BashTab{.label = "a caller's IFS",
            .setup = R"(IFS=$'\n'; COMP_LINE='apogee chat -m ')",
            .replied = R"(\[__complete\]\[chat\]\[-m\]\[\])"},
    BashTab{
        .label = "a caller's nullglob",
        .setup =
            R"(shopt -s nullglob; export APOGEE_FAKE_ANSWER=$':values\nnomatch*\nchat'; COMP_LINE='apogee c')",
        .replied = R"(nomatch\*|chat)"},
    BashTab{
        .label = "a caller's failglob",
        .setup =
            R"(shopt -s failglob; export APOGEE_FAKE_ANSWER=$':values\nnomatch*'; COMP_LINE='apogee c')",
        .replied = R"(nomatch\*)"},
    BashTab{.label = "a caller's set -u, and an empty answer",
            .setup = "set -u; export APOGEE_FAKE_ANSWER=:values; COMP_LINE='apogee models list '",
            .replied = ""},
    BashTab{.label = "a caller's set -u, and no answer at all",
            .setup = "set -u; export APOGEE_FAKE_ANSWER=none; COMP_LINE='apogee chat --attach '",
            .replied = ""},
    BashTab{
        .label = "a caller's set -u, and a quoted line",
        .setup =
            R"(set -u; export APOGEE_FAKE_ANSWER=$':values\nit\'s'; COMP_LINE="apogee embed query 'it")",
        .call = "_apogee apogee it query",
        .replied = R"(it'\''s)"},
    // A caller's `set -e`: a Tab never closes the shell -- not when the
    // binary fails, nor where bash 3.2 has no compopt.
    BashTab{.label = "a caller's set -e, and a binary that fails",
            .setup =
                R"(set -e; apogee() { printf ':values\nchat\n'; return 1; }; COMP_LINE='apogee c')",
            .replied = "chat"},
    BashTab{.label = "a caller's set -e, and an empty answer",
            .setup = "set -e; export APOGEE_FAKE_ANSWER=:values; COMP_LINE='apogee models list '",
            .replied = ""},
    // CLI-M42: each word sent as the command will get it -- one level of
    // quoting removed, nothing expanded or run.
    BashTab{.label = "a quoted verb",
            .setup = R"(COMP_LINE="apogee 'models' ")",
            .replied = R"(\[__complete\]\[models\]\[\])"},
    BashTab{.label = "a quoted value with a blank",
            .setup = R"(COMP_LINE="apogee chat --system 'Be brief' -m ")",
            .replied = R"(\[__complete\]\[chat\]\[--system\]\[Be\ brief\]\[-m\]\[\])"},
    BashTab{.label = "an escaped blank",
            .setup = R"(COMP_LINE='apogee embed query my\ notes ')",
            .replied = R"(\[__complete\]\[embed\]\[query\]\[my\ notes\]\[\])"},
    BashTab{.label = "double quotes' four escapes",
            .setup = R"(COMP_LINE='apogee chat --system "a\"b\\c\$d\`e\f" -m ')",
            .replied = R"(\[__complete\]\[chat\]\[--system\]\[a\"b\\c\$d\`e\\f\]\[-m\]\[\])"},
    BashTab{
        .label = "a substitution, never run",
        .setup = R"sh(COMP_LINE='apogee chat --system "$(touch EVALUATED)" $HOME -m ')sh",
        .replied =
            R"(\[__complete\]\[chat\]\[--system\]\[\$\(touch\ EVALUATED\)\]\[\$HOME\]\[-m\]\[\])"},
    // The word under the cursor, inside the quote it opened, and the reply
    // inside it too, for readline to close.
    BashTab{.label = "an open single quote",
            .setup = R"(COMP_LINE="apogee chat -m 'cl")",
            .call = "_apogee apogee cl -m",
            .replied = "[__complete][chat][-m][cl]"},
    BashTab{.label = "an open double quote",
            .setup = R"(COMP_LINE='apogee chat -m "a\"b')",
            .call = R"(_apogee apogee 'a\"b' -m)",
            .replied = R"([__complete][chat][-m][a\"b])"},
    BashTab{.label = "an open $' quote",
            .setup = R"(COMP_LINE="apogee chat -m \$'cl")",
            .call = "_apogee apogee cl -m",
            .replied = "[__complete][chat][-m][cl]"},
    // Readline takes the `'` after `it\` for a closing quote, so its word is
    // the whole `$'it\'s`, replaced quote and all: the reply lands bare.
    BashTab{.label = "a $' quote readline reads as closed",
            .setup = R"(COMP_LINE="apogee chat -m \$'it\\'s")",
            .call = R"(_apogee apogee "\$'it\\'s" -m)",
            .replied = R"(\[__complete\]\[chat\]\[-m\]\[it\'s\])"},
    // Each candidate quoted for where it lands.
    BashTab{
        .label = "a candidate with a blank",
        .setup =
            R"(export APOGEE_FAKE_ANSWER=$':values\nmy notes'; COMP_LINE='apogee embed query my')",
        .replied = R"(my\ notes)"},
    BashTab{
        .label = "a candidate a bare line would split",
        .setup =
            R"(export APOGEE_FAKE_ANSWER=$':values\nhttps://x.test/a?b=1&c=2'; COMP_LINE='apogee config delete-allowed-host ht')",
        .replied = R"(https://x.test/a\?b=1\&c=2)"},
    BashTab{.label = "a candidate with a leading tilde",
            .setup = R"(export APOGEE_FAKE_ANSWER=$':values\n~x'; COMP_LINE='apogee embed query ')",
            .replied = R"(\~x)"},
    BashTab{
        .label = "a comma list, kept bare",
        .setup =
            R"(export APOGEE_FAKE_ANSWER=$':values\nvision,utility'; COMP_LINE='apogee config add-suite s --consultable vision,ut')",
        .replied = "vision,utility"},
    BashTab{
        .label = "a candidate inside a double quote",
        .setup =
            R"(export APOGEE_FAKE_ANSWER=$':values\nsay "$x" `y` \\'; COMP_LINE='apogee chat --system "sa')",
        .call = "_apogee apogee sa --system",
        .replied = R"(say \"\$x\" \`y\` \\)"},
    BashTab{
        .label = "a candidate inside a $' quote",
        .setup =
            R"(export APOGEE_FAKE_ANSWER=$':values\nit\'s \\ "q"'; COMP_LINE="apogee chat --system \$'it")",
        .call = "_apogee apogee it --system",
        .replied = R"(it\'s \\ "q")"},
};

/// A bash on this host, and the version it says it is.
struct HostBash {
    std::string program;
    std::string version;
};

/// The bashes this host has, each once by version: PATH's, then macOS's own
/// `/bin/bash` where it is another -- 3.2 on a Mac, Homebrew's bash first.
[[nodiscard]] std::vector<HostBash> host_bashes() {
    std::vector<HostBash> found;
    for (const std::string& program :
         {apogee::platform::find_on_path("bash"), std::string{"/bin/bash"}}) {
        std::error_code code;
        if (program.empty() || !std::filesystem::exists(program, code)) {
            continue;
        }
        apogee::platform::ChildCommand command;
        command.program = program;
        command.arguments = {"--norc", "--noprofile", "-c", R"(printf %s "$BASH_VERSION")"};
        command.unset_environment = {"BASH_ENV", "ENV", "SHELLOPTS", "BASHOPTS"};
        const apogee::platform::CapturedRun ran = apogee::platform::run_captured(
            command, apogee::platform::CapturedLimits{.timeout = std::chrono::seconds{30}});
        if (ran.status != 0 || ran.out.empty()) {
            continue;
        }
        if (std::ranges::none_of(
                found, [&ran](const HostBash& seen) { return seen.version == ran.out; })) {
            found.push_back(HostBash{.program = program, .version = ran.out});
        }
    }
    return found;
}

/// The driver's lines, `<row>\t<COMPREPLY joined with |>`, by row.
[[nodiscard]] std::map<std::string, std::string, std::less<>> bash_replies(const std::string& out) {
    std::map<std::string, std::string, std::less<>> replies;
    std::istringstream lines{out};
    std::string line;
    while (std::getline(lines, line)) {
        const std::size_t tab = line.find('\t');
        if (tab != std::string::npos) {
            replies[line.substr(0, tab)] = line.substr(tab + 1);
        }
    }
    return replies;
}

}  // namespace

TEST_CASE("the bash stub sends the words it is given, on every bash the host has",
          "[commands][completion][bash]") {
    if (!apogee::platform::supports_child_processes()) {
        SKIP("no child processes on this platform");
    }
    const std::vector<HostBash> bashes = host_bashes();
    if (bashes.empty()) {
        SKIP("no bash on PATH or at /bin/bash: the bash stub cannot run here");
    }

    // The stub itself, sourced into `bash --norc --noprofile`, with the fake
    // `apogee` first on PATH, in a folder a glob would match in.
    const apogee::testing::TempDir work{"lifecycle-bash-" + std::to_string(std::random_device{}())};
    const std::filesystem::path bin = work.path() / "bin";
    write_fake_apogee(bin);
    std::ofstream{work.path() / "fileA.txt"} << "a file a glob matches\n";
    std::ofstream{work.path() / "fileB.txt"} << "another\n";
    const std::filesystem::path stub =
        std::filesystem::path{APOGEE_SOURCE_DIR}.parent_path() / "completions" / "apogee.bash";
    REQUIRE(std::filesystem::exists(stub));

    // Each Tab in a subshell of its own, so what one caller sets reaches no
    // other, and a Tab the stub fails on prints no row.
    std::string driver = R"sh(source "$1"
PATH="$2:$PATH"
show() {
    set +u
    local IFS='|'
    printf '%s\t%s\n' "$1" "${COMPREPLY[*]}"
}
)sh";
    for (std::size_t index = 0; index < kBashTabs.size(); ++index) {
        driver += "(\n" + std::string{kBashTabs[index].setup} + "\n" +
                  std::string{kBashTabs[index].call} + "\nshow " + std::to_string(index) + "\n)\n";
    }
    driver += "exit 0\n";

    for (const HostBash& bash : bashes) {
        apogee::platform::ChildCommand command;
        command.program = bash.program;
        command.arguments = {"--norc", "--noprofile", "-c",        driver,
                             "_",      stub.string(), bin.string()};
        command.working_directory = work.path().string();
        command.unset_environment = {"APOGEE_FAKE_ANSWER", "BASH_ENV",   "ENV",
                                     "SHELLOPTS",          "BASHOPTS",   "COMP_LINE",
                                     "COMP_POINT",         "COMP_WORDS", "COMP_CWORD"};
        const apogee::platform::CapturedRun ran = apogee::platform::run_captured(
            command, apogee::platform::CapturedLimits{.timeout = std::chrono::minutes{1}});
        INFO("bash " << bash.version << " at " << bash.program);
        INFO("its run: " << ran.error);
        INFO("its stderr: " << ran.tail);
        REQUIRE(ran.status == 0);
        const std::map<std::string, std::string, std::less<>> replies = bash_replies(ran.out);

        // Nothing on a line is run: the substitution stayed text.
        CHECK_FALSE(std::filesystem::exists(work.path() / "EVALUATED"));
        for (std::size_t index = 0; index < kBashTabs.size(); ++index) {
            const BashTab& tab = kBashTabs[index];
            INFO("Tab with " << tab.label << ": " << tab.setup << "; " << tab.call);
            const auto found = replies.find(std::to_string(index));
            CHECK(found != replies.end());
            if (found != replies.end()) {
                CHECK(found->second == tab.replied);
            }
        }
    }
}

namespace {

/// Closed lines, split by the binary's one splitter (`line_tokens`) and by the
/// bash stub's tokenizer (CLI-M42): the same words from both, so the stub
/// sends what the exec line would run.
constexpr std::array<std::string_view, 15> kClosedLines{
    "a 'b c' d",
    R"("x\"y")",
    R"(a\ b)",
    "''",
    R"("$HOME")",
    "a'b c'd",
    R"('a\b')",
    R"("a\"b" "c\\d" "e\$f" "g\h" "i\`j")",
    R"(a\ b c\'d)",
    "$HOME ~ *.txt `x`",
    "  a\tb  ",
    R"(x '' "" y)",
    "models pull ",
    R"sh(chat --system "$(touch EVALUATED)" -m cl)sh",
    R"('it'\''s' "it's" 'say "hi"')",
};

}  // namespace

TEST_CASE("the bash stub splits a line as the binary's splitter does",
          "[commands][completion][bash][tokens]") {
    if (!apogee::platform::supports_child_processes()) {
        SKIP("no child processes on this platform");
    }
    const std::vector<HostBash> bashes = host_bashes();
    if (bashes.empty()) {
        SKIP("no bash on PATH or at /bin/bash: the bash stub cannot run here");
    }
    const std::filesystem::path stub =
        std::filesystem::path{APOGEE_SOURCE_DIR}.parent_path() / "completions" / "apogee.bash";
    REQUIRE(std::filesystem::exists(stub));
    const apogee::testing::TempDir work{"lifecycle-tokens-" +
                                        std::to_string(std::random_device{}())};

    // Each line's words as the binary splits it, one bracket a word, with the
    // empty word a trailing blank begins -- the word the stub completes.
    std::vector<std::string> expected;
    for (const std::string_view line : kClosedLines) {
        const apogee::commands::LineTokens split = apogee::commands::line_tokens(line);
        INFO("line_tokens on `" << line << "`");
        REQUIRE(split.error.empty());
        std::string words;
        for (const std::string& word : split.words) {
            words += "[" + word + "]";
        }
        if (split.trailing_space) {
            words += "[]";
        }
        expected.push_back(words);
    }

    const std::string driver = R"sh(source "$1"
shift
for line in "$@"; do
    __apogee_words "$line"
    out=
    for word in "${words[@]}"; do out="$out[$word]"; done
    printf '%s\n' "$out"
done
)sh";
    for (const HostBash& bash : bashes) {
        apogee::platform::ChildCommand command;
        command.program = bash.program;
        command.arguments = {"--norc", "--noprofile", "-c", driver, "_", stub.string()};
        command.arguments.insert(command.arguments.end(), kClosedLines.begin(), kClosedLines.end());
        command.working_directory = work.path().string();
        command.unset_environment = {"BASH_ENV", "ENV", "SHELLOPTS", "BASHOPTS"};
        const apogee::platform::CapturedRun ran = apogee::platform::run_captured(
            command, apogee::platform::CapturedLimits{.timeout = std::chrono::minutes{1}});
        INFO("bash " << bash.version << " at " << bash.program);
        INFO("its run: " << ran.error);
        INFO("its stderr: " << ran.tail);
        REQUIRE(ran.status == 0);
        std::istringstream lines{ran.out};
        std::string got;
        for (std::size_t index = 0; index < kClosedLines.size(); ++index) {
            INFO("the stub's tokenizer on `" << kClosedLines[index] << "`");
            REQUIRE(std::getline(lines, got));
            CHECK(got == expected[index]);
        }
        CHECK_FALSE(std::filesystem::exists(work.path() / "EVALUATED"));
    }
}

TEST_CASE("uninstall names this channel's background service and removes it first",
          "[commands][uninstall][serve_service]") {
    const UserHome user_home;
    TempDir home;
    REQUIRE(apogee::harness::seed_data_directory(home.path).ok());
    const apogee::testing::BakedChannelGuard dev{apogee::harness::Channel::Dev};
    const std::filesystem::path agents = user_home.dir.path() / "Library" / "LaunchAgents";
    std::filesystem::create_directories(agents);
    const std::filesystem::path plist = agents / "com.quantumcompiler.apogee-dev.serve.plist";
    const std::filesystem::path other = agents / "com.quantumcompiler.apogee.serve.plist";
    std::ofstream{plist} << "<plist/>";
    std::ofstream{other} << "<plist/>";

    const apogee::commands::UninstallPlan plan =
        apogee::commands::plan_uninstall(home.path, {}, user_home.roots());
    CHECK(plan.service_label == "com.quantumcompiler.apogee-dev.serve");
    CHECK(plan.service_plist == plist);
    const std::string prompt = apogee::commands::describe_plan(plan);
    CHECK(prompt.find("service       com.quantumcompiler.apogee-dev.serve") != std::string::npos);
    CHECK(prompt.find("removed first") != std::string::npos);

    apogee::testing::FakeLaunchd launchd;
    launchd.loaded["com.quantumcompiler.apogee-dev.serve"] = 77;
    std::vector<std::string> errors;
    std::vector<std::string> notes;
    const std::vector<std::string> removed =
        apogee::commands::execute_uninstall(plan, errors, notes, {}, &launchd);
    CHECK(errors.empty());
    REQUIRE_FALSE(removed.empty());
    CHECK(removed.front() == plist.string());  // first, before the data directory
    CHECK_FALSE(std::filesystem::exists(plist));
    CHECK(launchd.acts() ==
          std::vector<std::string>{"bootout gui/501/com.quantumcompiler.apogee-dev.serve",
                                   "enable gui/501/com.quantumcompiler.apogee-dev.serve"});
    // The release channel's service is not this binary's to touch.
    CHECK(std::filesystem::exists(other));
}

TEST_CASE("an install with no background service plans none and runs no launchctl",
          "[commands][uninstall][serve_service]") {
    const UserHome user_home;
    TempDir home;
    const apogee::commands::UninstallPlan plan =
        apogee::commands::plan_uninstall(home.path, {}, user_home.roots());
    CHECK(plan.service_plist.empty());
    apogee::testing::FakeLaunchd launchd;
    std::vector<std::string> errors;
    std::vector<std::string> notes;
    (void)apogee::commands::execute_uninstall(plan, errors, notes, {}, &launchd);
    CHECK(launchd.calls.empty());
}
