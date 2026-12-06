#include "cli/tui_parity.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "cli/registry.h"
#include "cli/root.h"
#include "cli/tui_runner.h"
#include "support/fake_command.h"

/// The shell is a mode (ADR 0010, 37a): every root subcommand the binary
/// registers has its place in the full-screen shell classified -- drawn by a
/// view, backfilled by a named item, covered by the exec line, or carved out
/// with the reason the exec line refuses it by. Adding a subcommand without
/// placing it fails here, which is the only way the table stays true.
namespace {

using apogee::commands::ShellSurfaceKind;

[[nodiscard]] std::string joined(const std::vector<std::string>& lines) {
    std::string out;
    for (const std::string& line : lines) {
        out += line + "\n";
    }
    return out;
}

}  // namespace

TEST_CASE("every root subcommand has its place in the shell classified", "[cli][tui][parity]") {
    const apogee::commands::RootCommand root{apogee::commands::default_registry()};
    REQUIRE(root.app().get_subcommands({}).size() >= 20);  // the real set, not a stub
    const std::vector<std::string> violations = apogee::commands::shell_law_violations(root.app());
    INFO(joined(violations));
    CHECK(violations.empty());
}

TEST_CASE("an unclassified subcommand breaks the law, named; an empty registry never passes",
          "[cli][tui][parity]") {
    // The planted violation: a command no row places.
    apogee::commands::CommandRegistry registry = apogee::commands::default_registry();
    registry.add(std::make_unique<apogee::testing::FakeCommand>("frobnicate", "A planted one"));
    const apogee::commands::RootCommand planted{std::move(registry)};
    const std::vector<std::string> found = apogee::commands::shell_law_violations(planted.app());
    REQUIRE(found.size() == 1);
    CHECK(found.front().starts_with("'frobnicate' has no shell classification"));

    // Nothing registered: a violation, never a vacuous pass -- and every row
    // then names a command that does not exist.
    const apogee::commands::RootCommand empty{apogee::commands::CommandRegistry{}};
    const std::vector<std::string> none = apogee::commands::shell_law_violations(empty.app());
    REQUIRE_FALSE(none.empty());
    CHECK(none.front() == "no subcommands registered -- the law would pass vacuously");
}

TEST_CASE("the table is today's truth: the views, no backfill left, the exec line's refusals",
          "[cli][tui][parity]") {
    const auto kind = [](std::string_view command) {
        const apogee::commands::ShellSurface* surface =
            apogee::commands::find_shell_surface(command);
        REQUIRE(surface != nullptr);
        return surface->kind;
    };
    for (const char* view :
         {"chat",  "chats",     "models",    "config", "version", "tui",     "system",
          "check", "providers", "knowledge", "embed",  "graph",   "execute", "symphonies",
          "task",  "train",     "datasets",  "agents", "mcp",     "auth"}) {
        INFO(view);
        CHECK(kind(view) == ShellSurfaceKind::View);
    }
    // A pipeline's attach (65c) runs on the Train view's exec line.
    CHECK(apogee::commands::find_shell_surface("train")->detail.find("a pipeline's attach") !=
          std::string_view::npos);
    // Track 37 drew every backfill (37g the last): none is left pending.
    for (const apogee::commands::ShellSurface& surface : apogee::commands::shell_surfaces()) {
        INFO(surface.command);
        CHECK(surface.kind != ShellSurfaceKind::Backfill);
    }
    // `mcp serve` (54a) is a verb of the MCP view's command, run by the exec
    // line as typed; its hidden alias stays plumbing, named for what it is.
    CHECK(apogee::commands::exec_refusal({"mcp", "serve"}).empty());
    CHECK(kind("__mcp-tools") == ShellSurfaceKind::RunnerCovered);
    CHECK(std::string_view{apogee::commands::find_shell_surface("__mcp-tools")->detail}.find(
              "alias of mcp serve") != std::string_view::npos);
    // `graph list` (58b) is the Graph view's rows, and the exec line runs it.
    CHECK(apogee::commands::exec_refusal({"graph", "list"}).empty());
    CHECK(std::string_view{apogee::commands::find_shell_surface("graph")->detail}.find(
              "graph list") != std::string_view::npos);
    CHECK(kind("complete") == ShellSurfaceKind::RunnerCovered);
    CHECK(kind("analyze") == ShellSurfaceKind::RunnerCovered);
    for (const char* carved : {"serve", "uninstall", "update", "reset", "acp"}) {
        INFO(carved);
        CHECK(kind(carved) == ShellSurfaceKind::CarvedOut);
    }
    // `acp` (56a) is an agent host's stdio protocol: refused by word prefix,
    // so a verb under it is refused with it.
    CHECK(apogee::commands::exec_refusal({"acp"}).starts_with(
        "refused: 'acp' -- speaks the Agent Client Protocol to the host that started it"));
    // Its registration (56d) is refused with it -- the fields are pasted into
    // Xcode, never used inside the shell -- and the refusal says where they
    // print instead.
    const std::string registration = apogee::commands::exec_refusal({"acp", "registration"});
    CHECK(registration.starts_with("refused: 'acp' -- "));
    CHECK(registration.find("apogee acp registration") != std::string::npos);
    CHECK(registration.find("Settings › Xcode") != std::string::npos);
    CHECK(std::string_view{apogee::commands::find_shell_surface("acp")->detail}.find(
              "acp registration") != std::string_view::npos);
    CHECK(apogee::commands::find_shell_surface("nonsense") == nullptr);
    // `update` (64a) replaces the binary the shell is, and ends with a check
    // and a bootstrap of the install the shell stands on: refused in its
    // words, its flags with it.
    CHECK(std::string_view{apogee::commands::find_shell_surface("update")->detail} ==
          "replaces the running binary");
    CHECK(apogee::commands::exec_refusal({"update", "--check"})
              .starts_with("refused: 'update' -- replaces the binary the running shell is"));

    // The exec line's refusals: the doors, the `$EDITOR` verbs, the three.
    std::vector<std::string_view> refused;
    for (const apogee::commands::ShellRefusal& refusal : apogee::commands::shell_refusals()) {
        refused.push_back(refusal.words);
        CHECK_FALSE(refusal.reason.empty());
    }
    CHECK(refused == std::vector<std::string_view>{
                         "chat", "execute", "tui", "agents edit", "symphonies edit", "reset",
                         "uninstall", "update", "devices pair", "apps pair", "serve", "acp"});
    // A pairing code is said at a prompt, never into the shell (59a), and an
    // app's token likewise (59f).
    CHECK(apogee::commands::exec_refusal({"apps", "pair", "--name", "portfolio"})
              .starts_with("refused: 'apps pair' -- mints a live pairing code"));
    CHECK(apogee::commands::exec_refusal({"devices", "pair", "--name", "phone"})
              .starts_with("refused: 'devices pair' -- mints a live pairing code"));
    CHECK(apogee::commands::exec_refusal({"devices", "list"}).empty());
}

TEST_CASE("every view names its door; a door missing, unsaid or misplaced is named",
          "[cli][tui][parity][door]") {
    // ADR 0012 (44d): a view is a promise a fresh install keeps, so each
    // names the view it is reached by -- `cli.tui_doors` walks them all.
    std::vector<std::string> doorless;
    for (const apogee::commands::ShellSurface& surface : apogee::commands::shell_surfaces()) {
        if (surface.kind == ShellSurfaceKind::View && surface.door.view.empty()) {
            doorless.emplace_back(surface.command);
        }
    }
    CHECK(doorless.empty());
    const apogee::commands::ShellSurface* execute = apogee::commands::find_shell_surface("execute");
    REQUIRE(execute != nullptr);
    CHECK(execute->door.view == "Session");
    CHECK(execute->door.seen == "Execute");
    CHECK(execute->door.condition.empty());  // unconditional since 44b

    const apogee::commands::RootCommand root{apogee::commands::default_registry()};
    std::vector<apogee::commands::ShellSurface> planted(apogee::commands::shell_surfaces().begin(),
                                                        apogee::commands::shell_surfaces().end());
    const auto row = [&planted](std::string_view command) -> apogee::commands::ShellSurface& {
        return *std::ranges::find(planted, command, &apogee::commands::ShellSurface::command);
    };
    // The regression that motivated it: the execute door gone from the row.
    row("execute").door = {};
    std::vector<std::string> found = apogee::commands::shell_law_violations(root.app(), planted);
    REQUIRE(found.size() == 1);
    CHECK(found.front().starts_with("'execute' is classified as a view with no door"));
    // A condition with nothing said where the door is absent.
    row("execute").door = {.view = "Session", .condition = "a suite or a default backend"};
    found = apogee::commands::shell_law_violations(root.app(), planted);
    REQUIRE(found.size() == 1);
    CHECK(found.front() ==
          "'execute''s door is conditional on a suite or a default backend, with nothing said "
          "where it is absent");
    // A door on a row that is no view.
    row("execute").door = {.view = "Session", .seen = "Execute"};
    row("serve").door = {.view = "Session"};
    found = apogee::commands::shell_law_violations(root.app(), planted);
    REQUIRE(found.size() == 1);
    CHECK(found.front() == "'serve' names a door, and is no view");
}

TEST_CASE("bare serve is refused on the exec line, and serve status runs there",
          "[cli][tui][parity][62a]") {
    using apogee::commands::exec_refusal;
    const std::string bare = exec_refusal({"serve"});
    CHECK(bare.starts_with("refused: 'serve' -- a daemon the shell would orphan"));
    // Every way of starting one is still refused: flags, and a word that is
    // no verb of serve's.
    CHECK(exec_refusal({"serve", "--port", "0"}).starts_with("refused: 'serve'"));
    CHECK(exec_refusal({"serve", "-v", "status"}).starts_with("refused: 'serve'"));
    CHECK(exec_refusal({"serve", "nonsense"}).starts_with("refused: 'serve'"));
    CHECK(exec_refusal({"--config", "x.json", "serve"}).starts_with("refused: 'serve'"));
    // Its status is a read: it runs.
    CHECK(exec_refusal({"serve", "status"}).empty());
    // The audit log (62f) is a read on the exec line.
    CHECK(exec_refusal({"audit", "list"}).empty());
    CHECK(
        exec_refusal({"audit", "list", "--outcome", "refused", "--output-format", "json"}).empty());
    // Its activity (62e) is a read too.
    CHECK(exec_refusal({"serve", "activity"}).empty());
    CHECK(exec_refusal({"serve", "activity", "phone", "--output-format", "json"}).empty());
    CHECK(exec_refusal({"serve", "status", "--output-format", "json"}).empty());
    CHECK(exec_refusal({"--config", "x.json", "serve", "status"}).empty());
    // So is its reload (62b): it asks the running server and ends.
    CHECK(exec_refusal({"serve", "reload"}).empty());
    CHECK(exec_refusal({"serve", "reload", "--output-format", "json"}).empty());
    // And the background service's verbs (62d): each writes a plist or runs
    // launchctl and ends; launchd owns the server, so nothing is orphaned.
    for (const char* verb : {"install", "start", "stop", "restart", "status", "uninstall"}) {
        CHECK(exec_refusal({"serve", "service", verb}).empty());
    }
    // A prefix refusal is unchanged: a verb under acp is refused with it.
    CHECK_FALSE(exec_refusal({"acp", "registration"}).empty());
    const auto serve = std::ranges::find(apogee::commands::shell_refusals(), "serve",
                                         &apogee::commands::ShellRefusal::words);
    REQUIRE(serve != apogee::commands::shell_refusals().end());
    CHECK(serve->exact);
}
