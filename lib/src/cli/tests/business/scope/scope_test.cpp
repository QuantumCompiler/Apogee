#include "scope/scope.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "agent/tool.h"
#include "contracts/config.h"
#include "contracts/layout.h"
#include "support/env_guard.h"
#include "tasks/policy.h"

/// The one narrowing (59f): the config an app sees, the tools it is offered,
/// the commands and tasks it may start, and what approval refuses. Every
/// door calls these; nothing else decides a scope.
namespace {

namespace sc = apogee::scope;
using apogee::agent::GateRequest;
using apogee::agent::Permission;
using apogee::agent::Tool;
using apogee::agent::ToolOutcome;
using apogee::agent::ToolRegistry;
using apogee::harness::Config;
using apogee::secrets::AppScope;

bool has(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

Config two_backends() {
    Config config;
    config.backends["mock"].type = apogee::harness::BackendType::Mock;
    config.backends["other"].type = apogee::harness::BackendType::Mock;
    config.backends["cli"].type = apogee::harness::BackendType::ClaudeCli;
    config.models.default_backend = "mock";
    config.models.default_utility = "other";
    config.embeddings["resumes"];
    config.embeddings["private"];
    config.auto_rag = "private";
    apogee::harness::NamedGraphConfig graph;
    graph.collections = {"resumes"};
    config.graphs.emplace_back("jobs", graph);
    apogee::harness::NamedGraphConfig other_graph;
    other_graph.collections = {"private"};
    config.graphs.emplace_back("diary", other_graph);
    config.agents["writer"];
    config.agents["admin"];
    config.memory.recall = true;
    return config;
}

ToolRegistry every_kind() {
    ToolRegistry out;
    const auto run = [](std::string_view) { return ToolOutcome{"ok", false}; };
    Tool read;
    read.name = "read_file";
    read.run = run;
    out.add(read);
    Tool edit;
    edit.name = "edit_file";
    edit.writes = true;
    edit.edits = true;
    edit.run = run;
    out.add(edit);
    Tool shell;
    shell.name = "run_command";
    shell.writes = true;
    shell.run = run;
    out.add(shell);
    Tool fetch;
    fetch.name = "fetch_url";
    fetch.outbound = true;
    fetch.describe_target = [](std::string_view) { return std::string{"example.org"}; };
    fetch.run = run;
    out.add(fetch);
    return out;
}

AppScope only(std::vector<std::string> backends) {
    AppScope scope;
    scope.backends = std::move(backends);
    return scope;
}

}  // namespace

TEST_CASE("the default scope is the default backend, written out, and its own tools",
          "[scope][59f][60c]") {
    const Config config = two_backends();
    const AppScope scope = sc::default_scope(config);
    CHECK(scope.backends == std::vector<std::string>{"mock"});
    CHECK(scope.collections.empty());
    // 60c: an app may offer its own tools by default; no server class.
    CHECK(scope.tools == std::vector<std::string>{"client"});
    CHECK(scope.commands.empty());
    CHECK(scope.tasks.empty());
}

TEST_CASE("narrowing keeps only what the scope names, never what the config lacks",
          "[scope][59f]") {
    const Config config = two_backends();
    AppScope scope = only({"other", "absent"});
    scope.collections = {"resumes", "future"};
    scope.tasks = {"agent:writer", "agent:nobody"};
    const Config narrowed = sc::narrow_config(config, scope);
    // Backends: the scope's that the config holds, the default re-pointed.
    CHECK(narrowed.backend_names() == std::vector<std::string>{"other"});
    CHECK(narrowed.models.default_backend == "other");
    // A helper role outside the scope is cleared, never left pointing out.
    CHECK(narrowed.models.default_utility == "other");
    // Collections and the graphs over them; auto_rag outside is gone.
    CHECK(narrowed.embeddings.size() == 1);
    CHECK(narrowed.embeddings.contains("resumes"));
    REQUIRE(narrowed.graphs.size() == 1);
    CHECK(narrowed.graphs.front().first == "jobs");
    CHECK(narrowed.auto_rag.empty());
    // The agents the task kinds name; recall off.
    CHECK(narrowed.agents.size() == 1);
    CHECK(narrowed.agents.contains("writer"));
    CHECK_FALSE(narrowed.memory.recall);

    // The default kept when it is in scope; a utility outside cleared.
    const Config kept = sc::narrow_config(config, only({"mock"}));
    CHECK(kept.models.default_backend == "mock");
    CHECK(kept.models.default_utility.empty());
    CHECK(kept.agents.empty());
    CHECK(kept.embeddings.empty());
    CHECK(kept.graphs.empty());
}

TEST_CASE("a tool's class follows its gate", "[scope][59f]") {
    const ToolRegistry tools = every_kind();
    CHECK(sc::tool_class(*tools.find("read_file")) == "read");
    CHECK(sc::tool_class(*tools.find("edit_file")) == "edit");
    CHECK(sc::tool_class(*tools.find("run_command")) == "write");
    CHECK(sc::tool_class(*tools.find("fetch_url")) == "outbound");
    for (const std::string& name : tools.names()) {
        const Tool& tool = *tools.find(name);
        CHECK(apogee::agent::gated(tool) == (sc::tool_class(tool) != "read"));
    }
}

TEST_CASE("narrowing tools offers only the scope's classes", "[scope][59f]") {
    const ToolRegistry tools = every_kind();
    CHECK(sc::narrow_tools(tools, AppScope{}).empty());
    AppScope read;
    read.tools = {"read"};
    CHECK(sc::narrow_tools(tools, read).names() == std::vector<std::string>{"read_file"});
    AppScope writer;
    writer.tools = {"read", "edit", "write"};
    CHECK(sc::narrow_tools(tools, writer).size() == 3);
    CHECK(sc::narrow_tools(tools, writer).find("fetch_url") == nullptr);
}

TEST_CASE("a granted class is a standing grant the config's deny still beats", "[scope][59f]") {
    AppScope scope;
    scope.tools = {"write", "edit"};
    const auto config_says = [](Permission level) {
        return [level](const GateRequest&) { return level; };
    };
    const GateRequest write{.tool = "run_command", .target = "ls"};
    CHECK(sc::scoped_permission(config_says(Permission::Ask), scope)(write) == Permission::Allow);
    CHECK(sc::scoped_permission(config_says(Permission::Deny), scope)(write) == Permission::Deny);
    // A website is the config's list alone: a prompt is never possible.
    const GateRequest site{.tool = "fetch_url", .target = "example.org", .outbound = true};
    CHECK(sc::scoped_permission(config_says(Permission::Ask), scope)(site) == Permission::Deny);
    AppScope outbound;
    outbound.tools = {"outbound"};
    CHECK(sc::scoped_permission(config_says(Permission::Allow), outbound)(site) ==
          Permission::Allow);
    CHECK(sc::scoped_permission(config_says(Permission::Ask), outbound)(site) == Permission::Deny);
    CHECK(sc::scoped_permission(config_says(Permission::Allow), scope)(site) == Permission::Deny);
}

TEST_CASE("commands are matched by word prefix, and some families are never an app's",
          "[scope][59f]") {
    AppScope scope;
    scope.commands = {"models list", "embed"};
    CHECK(sc::command_refusal({"models", "list", "--output-format", "json"}, scope).empty());
    CHECK(sc::command_refusal({"embed", "ingest", "x"}, scope).empty());
    const std::string refused = sc::command_refusal({"models", "pull", "x"}, scope);
    CHECK(has(refused, "models pull"));
    CHECK(has(refused, "apps scope"));
    CHECK(has(refused, "--allow \"command:models pull\""));
    CHECK_FALSE(sc::command_refusal({}, scope).empty());
    // Whatever the scope says.
    AppScope everything;
    everything.commands = {"apps", "devices", "auth", "config", "reset", "uninstall", "serve"};
    for (const char* family :
         {"apps", "devices", "auth", "config", "reset", "uninstall", "serve"}) {
        const std::string never = sc::command_refusal({family, "list"}, everything);
        CHECK(has(never, "never an app's"));
    }
}

TEST_CASE("a task is held to its kind, agent, recipe, backend and grants", "[scope][59f]") {
    AppScope scope = only({"mock"});
    scope.tasks = {"goal", "agent:writer"};
    scope.tools = {"read", "write"};
    CHECK(sc::task_refusal(sc::TaskAsk{.model = "mock"}, scope).empty());
    CHECK(has(sc::task_refusal(sc::TaskAsk{.recipe = "triage"}, scope), "task:recipe:triage"));
    CHECK(sc::task_refusal(sc::TaskAsk{.agent = "writer"}, scope).empty());
    CHECK(has(sc::task_refusal(sc::TaskAsk{.agent = "admin"}, scope), "task:agent:admin"));
    CHECK(has(sc::task_refusal(sc::TaskAsk{.model = "other"}, scope), "backend:other"));
    CHECK(has(sc::task_refusal(sc::TaskAsk{}, AppScope{}), "task:goal"));

    // Grants: a class outside the scope is refused by the scope; one past the
    // config's ceiling by grant_refusal's own words.
    const ToolRegistry tools = every_kind();
    apogee::harness::PermissionsConfig permissions;
    permissions.levels["run_command"] = apogee::harness::PermissionLevel::Deny;
    const apogee::tasks::GrantScope ceiling{
        .available = &tools, .offered = &tools, .permissions = &permissions};
    CHECK(
        has(sc::task_refusal(sc::TaskAsk{.grants = {"edit_file"}}, scope, &ceiling), "tools:edit"));
    const std::string past =
        sc::task_refusal(sc::TaskAsk{.grants = {"run_command"}}, scope, &ceiling);
    CHECK(past == apogee::tasks::grant_refusal({"run_command"}, ceiling));
    CHECK_FALSE(past.empty());
}

TEST_CASE("approval refuses what the config lacks, a vendor CLI and a never-an-app family",
          "[scope][59f]") {
    const Config config = two_backends();
    const sc::ApproveContext context{
        .config = &config,
        .is_command =
            [](std::string_view words) {
                return words == "models list" || words == "embed ingest" || words == "apps";
            },
        .recipe_exists = [](std::string_view name) { return name == "triage"; }};
    CHECK(sc::scope_refusal_on_approve(only({"mock"}), context).empty());
    CHECK(has(sc::scope_refusal_on_approve(only({"nobody"}), context), "nobody"));
    CHECK(has(sc::scope_refusal_on_approve(only({"cli"}), context), "vendor CLI"));
    AppScope future;
    future.collections = {"not-yet"};  // a collection may not exist yet
    CHECK(sc::scope_refusal_on_approve(future, context).empty());
    AppScope tools;
    tools.tools = {"telepathy"};
    CHECK(has(sc::scope_refusal_on_approve(tools, context), "telepathy"));
    AppScope commands;
    commands.commands = {"models list", "embed ingest"};
    CHECK(sc::scope_refusal_on_approve(commands, context).empty());
    commands.commands = {"models fly"};
    CHECK(has(sc::scope_refusal_on_approve(commands, context), "models fly"));
    commands.commands = {"apps"};
    CHECK(has(sc::scope_refusal_on_approve(commands, context), "never an app's"));
    AppScope tasks;
    tasks.tasks = {"goal", "recipe:triage", "agent:writer"};
    CHECK(sc::scope_refusal_on_approve(tasks, context).empty());
    tasks.tasks = {"recipe:nope"};
    CHECK(has(sc::scope_refusal_on_approve(tasks, context), "nope"));
    tasks.tasks = {"agent:nope"};
    CHECK(has(sc::scope_refusal_on_approve(tasks, context), "nope"));
}

TEST_CASE("allow and deny items edit a scope, one flag shape for every part", "[scope][59f]") {
    AppScope scope = only({"mock"});
    CHECK(sc::apply_scope_items(scope,
                                {"backend:other", "tools:read", "command:models list", "task:goal",
                                 "collection:resumes"},
                                {})
              .empty());
    CHECK(scope.backends == std::vector<std::string>{"mock", "other"});
    CHECK(scope.tools == std::vector<std::string>{"read"});
    CHECK(scope.commands == std::vector<std::string>{"models list"});
    CHECK(scope.tasks == std::vector<std::string>{"goal"});
    CHECK(scope.collections == std::vector<std::string>{"resumes"});
    // Allowing twice is one entry; deny removes it.
    CHECK(sc::apply_scope_items(scope, {"tools:read"}, {"backend:mock"}).empty());
    CHECK(scope.tools == std::vector<std::string>{"read"});
    CHECK(scope.backends == std::vector<std::string>{"other"});
    CHECK(has(sc::apply_scope_items(scope, {"weather:sunny"}, {}), "weather"));
    CHECK(has(sc::apply_scope_items(scope, {"backend:"}, {}), "backend:"));
}

TEST_CASE("the scope is said in plain words before a code", "[scope][59f]") {
    const std::string words =
        sc::describe_scope("portfolio", "this machine", only({"mock"}), "/srv/work");
    CHECK(has(words, "portfolio on this machine may use backend 'mock' for completions"));
    CHECK(has(words, "It may not use tools, read collections, run commands or start tasks"));
    AppScope wide = only({"mock"});
    wide.tools = {"read", "write"};
    const std::string tools = sc::describe_scope("portfolio", "this machine", wide, "/srv/work");
    CHECK(has(tools, "read files under /srv/work"));
    CHECK(has(tools, "write files and run shell commands under /srv/work"));
    // 60c: its own tools said plainly, and never as a server class.
    AppScope own = only({"mock"});
    own.tools = {"client"};
    const std::string offers = sc::describe_scope("portfolio", "this machine", own, "/srv/work");
    CHECK(has(offers, "It may not use tools"));
    CHECK(has(offers, "It may offer its own tools; Apogee never runs them."));
    CHECK_FALSE(has(tools, "its own tools"));
}

TEST_CASE("an app's own tools are the client class, and a scope without it drops them",
          "[scope][60c]") {
    apogee::agent::Tool own;
    own.name = "search_postings";
    own.runs = apogee::agent::ToolRuns::Client;
    own.run = [](std::string_view) { return apogee::agent::ToolOutcome{}; };
    CHECK(sc::tool_class(own) == "client");
    apogee::agent::ToolRegistry registry;
    registry.add(own);
    AppScope with = only({"mock"});
    with.tools = {"client"};
    CHECK(sc::narrow_tools(registry, with).find("search_postings") != nullptr);
    CHECK(sc::narrow_tools(registry, only({"mock"})).find("search_postings") == nullptr);
    AppScope denied = with;
    CHECK(sc::apply_scope_items(denied, {}, {"tools:client"}).empty());
    CHECK_FALSE(sc::has_tool_class(denied, "client"));
}

TEST_CASE("a scope that lost any part is narrowed", "[scope][59f]") {
    AppScope wide = only({"mock", "other"});
    wide.tools = {"read"};
    CHECK(sc::still_covers(wide, only({"mock"})));
    CHECK(sc::still_covers(wide, wide));
    CHECK_FALSE(sc::still_covers(only({"mock"}), wide));
    AppScope no_tools = only({"mock", "other"});
    CHECK_FALSE(sc::still_covers(no_tools, wide));
    CHECK(sc::still_covers(only({"MOCK"}), only({"mock"})));
}

TEST_CASE("never an app's families are the administering families plus the server's ground",
          "[scope][62g]") {
    std::vector<std::string> expected = sc::administer_families();
    for (const char* ground : {"reset", "uninstall", "serve", "train"}) {
        expected.emplace_back(ground);
    }
    CHECK(sc::never_an_apps_families() == expected);
    for (const char* family : {"apps", "audit", "auth", "config", "devices", "people"}) {
        CHECK(std::ranges::find(sc::administer_families(), family) !=
              sc::administer_families().end());
    }
    // The audit is the owner's record: an app is never handed it (62g).
    AppScope scope;
    scope.commands = {"audit"};
    CHECK(sc::command_refusal({"audit", "list"}, scope, "portfolio").find("never an app's") !=
          std::string::npos);
}

TEST_CASE("what an app asks for beyond its scope is the part not yet approved", "[scope][62h]") {
    AppScope approved;
    approved.backends = {"mock"};
    approved.tools = {"read"};
    // Nothing asked: nothing more.
    CHECK(sc::asks_for(AppScope{}, approved) == AppScope{});
    // A subset of what is approved, in another case: nothing more.
    AppScope subset;
    subset.backends = {"MOCK"};
    subset.tools = {"read"};
    CHECK(sc::asks_for(subset, approved) == AppScope{});
    // More of each kind: exactly the more, in the asked order.
    AppScope more;
    more.backends = {"mock", "other"};
    more.collections = {"resumes"};
    more.tools = {"read", "write"};
    more.commands = {"models list"};
    more.tasks = {"goal", "recipe:triage"};
    AppScope wanted;
    wanted.backends = {"other"};
    wanted.collections = {"resumes"};
    wanted.tools = {"write"};
    wanted.commands = {"models list"};
    wanted.tasks = {"goal", "recipe:triage"};
    CHECK(sc::asks_for(more, approved) == wanted);
    // A name the config has dropped is still what was asked: the config
    // narrows a scope, never what an app asked for.
    AppScope dropped;
    dropped.backends = {"gone"};
    CHECK(sc::asks_for(dropped, approved).backends == std::vector<std::string>{"gone"});
}

// ---- 63a: a person's access, the composed ceiling ----

namespace {

/// `mock` and `other` local, `cloud` metered, `cli` a vendor CLI.
Config household() {
    Config config = two_backends();
    config.backends["cloud"].type = apogee::harness::BackendType::OpenAI;
    return config;
}

sc::MeteredCheck metered_cloud() {
    return [](std::string_view backend) { return backend == "cloud"; };
}

bool holds(const std::vector<std::string>& list, std::string_view item) {
    return std::ranges::find(list, item) != list.end();
}

}  // namespace

TEST_CASE("each preset expands against the config: local backends only, written out",
          "[scope][63a]") {
    const Config config = household();
    const AppScope family = sc::preset_access("family", config, metered_cloud());
    CHECK(family.backends == std::vector<std::string>{"mock", "other"});
    CHECK(family.collections.size() == 2);
    CHECK(family.tools == std::vector<std::string>{"read", "outbound"});
    CHECK(family.tasks == std::vector<std::string>{"goal"});
    CHECK(holds(family.commands, "models list"));
    CHECK_FALSE(holds(family.commands, "chats"));

    const AppScope full = sc::preset_access("full", config, metered_cloud(), {"tidy"});
    CHECK(full.backends == family.backends);
    CHECK(full.tools == std::vector<std::string>{"read", "edit", "write", "outbound"});
    CHECK(holds(full.tasks, "recipe:tidy"));
    CHECK(holds(full.tasks, "agent:writer"));
    for (const std::string& command : full.commands) {
        CHECK(sc::access_refusal(AppScope{.commands = {command}}, config, metered_cloud(), {})
                  .empty());
        // Nothing reading a person's records, and nothing in no preset.
        CHECK_FALSE(command.starts_with("chats"));
        CHECK_FALSE(command.starts_with("knowledge"));
        CHECK_FALSE(command.starts_with("models pull"));
        CHECK_FALSE(command.starts_with("review"));
    }

    const AppScope limited = sc::preset_access("limited", config, metered_cloud());
    CHECK(limited.backends == std::vector<std::string>{"mock"});
    CHECK(limited.collections.empty());
    CHECK(limited.tools.empty());
    CHECK(limited.commands.empty());
    CHECK(limited.tasks.empty());
    CHECK_FALSE(sc::preset_keeps("limited"));
    CHECK(sc::preset_keeps("family"));

    // Limited's default must be local: a metered default leaves it nothing.
    Config cloudy = household();
    cloudy.models.default_backend = "cloud";
    CHECK(sc::preset_access("limited", cloudy, metered_cloud()).backends.empty());
    // Unknown is metered: with no answer, nothing is local.
    CHECK(sc::preset_access("family", config, {}).backends.empty());
}

TEST_CASE("an access refuses the never-a-member families and a metered backend", "[scope][63a]") {
    const Config config = household();
    for (const char* family :
         {"people", "devices", "apps", "auth", "config", "reset", "uninstall", "serve", "train"}) {
        const std::string refused = sc::access_refusal(
            AppScope{.commands = {std::string{family} + " list"}}, config, metered_cloud(), {});
        CHECK(has(refused, "never a member's"));
    }
    CHECK(has(sc::access_refusal(AppScope{.backends = {"cloud"}}, config, metered_cloud(), {}),
              "local models"));
    CHECK(has(sc::access_refusal(AppScope{.backends = {"cli"}}, config, metered_cloud(), {}),
              "vendor CLI"));
    CHECK(has(sc::access_refusal(AppScope{.backends = {"nope"}}, config, metered_cloud(), {}),
              "no backend named"));
    CHECK(sc::access_refusal(AppScope{.backends = {"other"}}, config, metered_cloud(), {}).empty());
    // A family in no preset may still be granted by name.
    CHECK(sc::access_refusal(AppScope{.commands = {"models pull"}}, config, metered_cloud(), {})
              .empty());
}

TEST_CASE("the double narrowing is one composed scope", "[scope][63a]") {
    const Config config = household();
    const AppScope access{.backends = {"mock", "other"},
                          .collections = {"resumes"},
                          .tools = {"read"},
                          .commands = {"models list", "graph"},
                          .tasks = {"goal"}};
    const AppScope scope{.backends = {"other", "cloud"},
                         .collections = {"resumes", "private"},
                         .tools = {"read", "write", "client"},
                         .commands = {"models", "graph query"},
                         .tasks = {"goal", "agent:writer"}};
    const AppScope composed = sc::compose(access, scope);
    CHECK(composed.backends == std::vector<std::string>{"other"});
    CHECK(composed.collections == std::vector<std::string>{"resumes"});
    CHECK(composed.tools == std::vector<std::string>{"read", "client"});
    CHECK(composed.commands == std::vector<std::string>{"models list", "graph query"});
    CHECK(composed.tasks == std::vector<std::string>{"goal"});

    // Narrowing twice and narrowing once by the composition agree.
    const Config twice = sc::effective(config, &access, &scope);
    const Config once = sc::narrow_config(config, composed);
    CHECK(twice.backends.size() == once.backends.size());
    CHECK(twice.backends.contains("other"));
    CHECK_FALSE(twice.backends.contains("mock"));
    CHECK(twice.models.default_backend == once.models.default_backend);
    CHECK(twice.embeddings.size() == once.embeddings.size());
    CHECK_FALSE(twice.memory.recall);
    // The owner: no narrowing at all.
    CHECK(sc::effective(config, nullptr, nullptr).backends.size() == config.backends.size());
    CHECK(sc::effective(config, nullptr, nullptr).memory.recall);
    // A command the scope allows but the access does not is refused.
    CHECK_FALSE(sc::command_refusal({"models", "pull"}, composed).empty());
    CHECK(sc::command_refusal({"models", "list"}, composed).empty());
}

TEST_CASE("an app's scope beyond its person is refused at approval, naming the access line",
          "[scope][63a]") {
    const Config config = household();
    const AppScope access{.backends = {"mock"}, .tools = {"read"}};
    sc::ApproveContext context{.config = &config, .ceiling = &access, .person = "bob"};
    CHECK(sc::scope_refusal_on_approve(AppScope{.backends = {"mock"}, .tools = {"client"}}, context)
              .empty());
    const std::string refused =
        sc::scope_refusal_on_approve(AppScope{.backends = {"other"}}, context);
    CHECK(has(refused, "beyond bob's access"));
    CHECK(has(refused, "people access bob --allow backend:other"));
    // The owner's app: no ceiling but the config.
    context.ceiling = nullptr;
    CHECK(sc::scope_refusal_on_approve(AppScope{.backends = {"other"}}, context).empty());
}

TEST_CASE("what an app's scope holds beyond a narrowed access is listed, its own tools never",
          "[scope][63a]") {
    const AppScope scope{.backends = {"mock", "other"},
                         .tools = {"read", "client"},
                         .commands = {"models list", "graph"}};
    const AppScope access{.backends = {"mock"}, .tools = {"read"}, .commands = {"models"}};
    const AppScope over = sc::beyond(scope, access);
    CHECK(over.backends == std::vector<std::string>{"other"});
    CHECK(over.tools.empty());
    CHECK(over.commands == std::vector<std::string>{"graph"});
    CHECK(sc::any(over));
    CHECK_FALSE(sc::any(sc::beyond(sc::compose(access, scope), access)));
}

TEST_CASE("a person's access is said in plain words, Limited keeping nothing", "[scope][63a]") {
    const Config config = household();
    const std::string family = sc::describe_access(
        "bob", sc::preset_access("family", config, metered_cloud()), true, "/srv");
    CHECK(has(family, "bob may use backends 'mock' and 'other'"));
    CHECK_FALSE(has(family, "cloud"));
    CHECK_FALSE(has(family, "kept"));
    const std::string limited = sc::describe_access(
        "carol", sc::preset_access("limited", config, metered_cloud()), false, "/srv");
    CHECK(has(limited, "Nothing of theirs is kept"));
}

// --- 63f: the one visibility rule -------------------------------------------

namespace {

void store_at(const std::filesystem::path& path) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream{path} << "x";
}

bool lists(const std::vector<std::string>& names, std::string_view name) {
    return std::ranges::find(names, name) != names.end();
}

}  // namespace

TEST_CASE("what each person's retrieval reaches: shared handed out, their own, never another's",
          "[scope][63f]") {
    const apogee::testing::TempDir home{"scope-63f-" + std::to_string(std::random_device{}())};
    const apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    const std::string alice = "p_a11ce00000000001";
    const std::string bob = "p_b0b0000000000001";
    store_at(home.path() / "embeddings" / "handbook.db");
    store_at(home.path() / "embeddings" / "payroll.db");
    store_at(home.path() / "people" / alice / "embeddings" / "diary.db");
    store_at(home.path() / "people" / bob / "embeddings" / "recipes.db");
    Config config;
    config.embeddings["handbook"];
    config.embeddings["payroll"];
    config.graphs.emplace_back("both", apogee::harness::NamedGraphConfig{});
    config.graphs.back().second.collections = {"handbook", "payroll"};
    config.graphs.emplace_back("handbook-only", apogee::harness::NamedGraphConfig{});
    config.graphs.back().second.collections = {"handbook"};
    const AppScope bobs{.collections = {"handbook"}};

    struct Row {
        const char* who;
        std::string person;
        const AppScope* access;
        const char* name;
        bool shared;
        bool own;
    };

    const std::vector<Row> rows{
        // Shared, handed out or not.
        {"bob, handed out", bob, &bobs, "handbook", true, false},
        {"bob, not handed out", bob, &bobs, "payroll", false, false},
        // A member's own.
        {"bob, his own", bob, &bobs, "recipes", false, true},
        {"bob, alice's own", bob, &bobs, "diary", false, false},
        // The owner: every shared one, no member's own.
        {"owner, shared", "", nullptr, "payroll", true, false},
        {"owner, alice's own", "", nullptr, "diary", false, false},
        // A graph spanning one withheld collection is withheld.
        {"bob, a spanning graph", bob, &bobs, "both", false, false},
        {"bob, a graph within his", bob, &bobs, "handbook-only", true, false},
        {"owner, a spanning graph", "", nullptr, "both", true, false},
    };
    for (const Row& row : rows) {
        INFO(row.who << ": " << row.name);
        const sc::VisibleCollections seen = sc::visible_collections(row.person, config, row.access);
        CHECK(lists(seen.shared, row.name) == row.shared);
        CHECK(lists(seen.own, row.name) == row.own);
    }

    // The reach a member's request runs under carries both.
    const apogee::harness::CollectionReach reach = sc::reach_for(bob, config, bobs, true);
    CHECK(reach.person == bob);
    CHECK(lists(reach.shared, "handbook"));
    CHECK(lists(reach.shared, "handbook-only"));
    CHECK_FALSE(lists(reach.shared, "payroll"));
    CHECK_FALSE(lists(reach.shared, "both"));
}

TEST_CASE("a collection's name is one between the shared ones and a person's own", "[scope][63f]") {
    const apogee::testing::TempDir home{"scope-63f-" + std::to_string(std::random_device{}())};
    const apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    const std::string bob = "p_b0b0000000000001";
    store_at(home.path() / "embeddings" / "handbook.db");
    store_at(home.path() / "people" / bob / "embeddings" / "recipes.db");
    Config config;
    config.embeddings["handbook"];
    config.embeddings["registered"];
    // A member's new own collection may not take a shared name, on disk or in the config.
    CHECK(has(sc::collection_name_clash("handbook", bob, config), "shared collection"));
    CHECK(has(sc::collection_name_clash("registered", bob, config), "shared collection"));
    CHECK(sc::collection_name_clash("garden", bob, config).empty());
    // The owner's new shared one may not take a member's own name -- said without the member
    // or anything of theirs.
    const std::string owners = sc::collection_name_clash("recipes", "", config);
    CHECK(has(owners, "a member's own collection"));
    CHECK_FALSE(has(owners, bob));
    CHECK(sc::collection_name_clash("garden", "", config).empty());
}

TEST_CASE("a member's own collection keeps auto_rag through the narrowing", "[scope][63f]") {
    Config config = two_backends();
    config.auto_rag = "recipes";
    const AppScope access{.backends = {"mock"}, .collections = {"resumes"}};
    CHECK(sc::narrow_config(config, access).auto_rag.empty());
    CHECK(sc::narrow_config(config, access, {"recipes"}).auto_rag == "recipes");
}

TEST_CASE("a member's own say over their chats is theirs whatever their access, never an app's",
          "[scope][63g]") {
    // 63g: `datasets consent` writes only the member's own root, so their
    // device runs it with no `command:` item; an app -- a member's included
    // -- is held to its scope as before, and so is every other datasets verb.
    const apogee::secrets::AppScope nothing;
    CHECK(sc::own_acts() == std::vector<std::string>{"datasets consent"});
    CHECK(sc::command_refusal({"datasets", "consent", "on"}, nothing, {}, "bob").empty());
    CHECK_FALSE(sc::command_refusal({"datasets", "create", "x"}, nothing, {}, "bob").empty());
    CHECK_FALSE(
        sc::command_refusal({"datasets", "consent", "on"}, nothing, "portfolio", "bob").empty());
    CHECK_FALSE(sc::command_refusal({"datasets", "consent", "on"}, nothing, "portfolio").empty());
}
