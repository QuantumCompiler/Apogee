#include "cli/complete_sources.h"

#include <CLI/CLI.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "agentloop/graph_context.h"
#include "agentloop/retriever.h"
#include "backends/factory.h"
#include "backends/llama_runtime.h"
#include "cli/chat_session.h"
#include "cli/command.h"
#include "cli/config_cmd.h"
#include "cli/embed.h"
#include "cli/graph.h"
#include "cli/helpers.h"
#include "cli/models_pull.h"
#include "cli/permissions.h"
#include "cli/registry.h"
#include "cli/root.h"
#include "cli/task_cmd.h"
#include "contracts/assets.h"
#include "contracts/config.h"
#include "contracts/config_edit.h"
#include "contracts/layout.h"
#include "contracts/mcp_serve.h"
#include "embedstore/store.h"
#include "harness/harness.h"
#include "knowledge/record.h"
#include "logger/session.h"
#include "machine/json_reporter.h"
#include "models/quantize.h"
#include "modelstore/store.h"
#include "operations/backend_fields.h"
#include "operations/collections.h"
#include "platform/child_process.h"
#include "platform/pid_lock.h"
#include "secrets/grants.h"
#include "secrets/people.h"
#include "secrets/resolve.h"
#include "support/draft_head_configs.h"
#include "support/env_guard.h"
#include "support/mlx_model.h"
#include "tasks/ledger.h"
#include "tasks/task.h"
#include "tools/toolsets.h"
#include "training/convert.h"
#include "training/datasets.h"
#include "training/manifest.h"
#include "training/mlx_convert.h"
#include "training/pipeline.h"
#include "training/python_env.h"
#include "training/trainer.h"

/// Where each name kind's list comes from, against a real data directory --
/// and every fixed word list against the validator it stands beside, so the
/// words offered are the words accepted.
namespace {

namespace c = apogee::commands;

void write_file(const std::filesystem::path& path, const std::string& bytes = "x") {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream{path, std::ios::binary} << bytes;
}

[[nodiscard]] bool has(const std::vector<std::string>& list, std::string_view word) {
    return std::find(list.begin(), list.end(), word) != list.end();
}

struct Home {
    apogee::testing::TempDir root{"complete-src-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", root.path().string()};
    std::filesystem::path home = root.path();
    apogee::harness::Config config = apogee::harness::parse_config(R"(
backends:
  claude:
    type: anthropic
    model: claude-sonnet-5
mcp_servers:
  files:
    command: /bin/echo
embeddings:
  notes:
    retriever: lexical
)",
                                                                   "test");

    [[nodiscard]] c::NameList names(std::string_view kind,
                                    std::vector<std::string> positionals = {},
                                    std::map<std::string, std::string> flags = {}) const {
        c::CompletionContext context;
        context.config = &config;
        context.positionals = std::move(positionals);
        context.flags = std::move(flags);
        return c::list_names(kind, context);
    }
};

/// The quoted words of the first `choices=[...]` after `marker` in `text`.
[[nodiscard]] std::vector<std::string> python_choices(const std::string& text,
                                                      std::string_view marker) {
    const std::size_t at = text.find(marker);
    REQUIRE(at != std::string::npos);
    const std::size_t open = text.find("choices=[", at);
    const std::size_t close = text.find(']', open);
    REQUIRE(open != std::string::npos);
    std::vector<std::string> out;
    const std::string list = text.substr(open, close - open);
    for (std::size_t quote = list.find('"'); quote != std::string::npos;) {
        const std::size_t end = list.find('"', quote + 1);
        out.push_back(list.substr(quote + 1, end - quote - 1));
        quote = list.find('"', end + 1);
    }
    return out;
}

/// `apogee <args>` in process, against the data directory `APOGEE_HOME`
/// names: its exit code, its stdout and stderr together in `said`.
int run_apogee(const std::vector<std::string>& args, std::string* said = nullptr) {
    const std::ostringstream out;
    std::streambuf* old_out = std::cout.rdbuf(out.rdbuf());
    std::streambuf* old_err = std::cerr.rdbuf(out.rdbuf());
    int code = -1;
    {
        c::RootCommand command{c::default_registry()};
        std::vector<const char*> argv{"apogee"};
        for (const std::string& arg : args) {
            argv.push_back(arg.c_str());
        }
        code = command.run(static_cast<int>(argv.size()), argv.data());
    }
    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);
    if (said != nullptr) {
        *said = out.str();
    }
    return code;
}

/// `run_apogee` with `input` on stdin, for a session verb that reads it.
int run_apogee_fed(const std::vector<std::string>& args, const std::string& input,
                   std::string* said = nullptr) {
    const std::istringstream fed{input};
    std::streambuf* old_in = std::cin.rdbuf(fed.rdbuf());
    const int code = run_apogee(args, said);
    std::cin.rdbuf(old_in);
    std::cin.clear();
    return code;
}

/// CLI-M36's probe home (2026-11-22): two mock backends, `m` the default; a
/// config deny of write_file; agents under each tool policy; a suite that
/// pins its chat member, `helper`, to the notes tools, and one that pins it
/// to the web tools, which write nothing; five allowed hosts -- one
/// canonical only once lowercased, a URL, one shaped like a tool, and one
/// whose canonical name is shaped like a tool -- and a search instance.
/// `default_suite` runs the notes suite with no flags.
struct GrantHome {
    Home home;
    std::filesystem::path path = home.home / "config" / "config.yaml";
    apogee::harness::Config config;
    c::CommandSpec tree = c::specs_from_app(c::RootCommand{c::default_registry()}.app());

    explicit GrantHome(bool default_suite = false) {
        write(default_suite);
    }

    void write(bool default_suite) {
        const std::string yaml =
            std::string{"models:\n  default: m\n"} +
            (default_suite ? "  default_suite: pinned\n" : "") +
            "backends:\n  m:\n    type: mock\n  helper:\n    type: mock\n"
            "permissions:\n  write_file: deny\n"
            "agents:\n  narrow:\n    tools: read-only\n  wide:\n    tools: all\n"
            "  mute:\n    tools: none\n"
            "suites:\n  pinned:\n    members:\n      chat:\n        backend: helper\n"
            "        toolset: [notes]\n"
            "  webbed:\n    members:\n      chat:\n        backend: helper\n"
            "        toolset: [web]\n"
            "tools:\n  allowed_hosts:\n    - docs.python.org\n    - Example.COM.\n"
            "    - https://not-a-host.example/path\n    - my_host\n    - side_door.\n"
            "  search:\n    url: http://127.0.0.1:8888\n"
            "memory:\n  recall: false\n";
        write_file(path, yaml);
        config = apogee::harness::parse_config(yaml, "test");
    }

    /// What Tab offers after `words`, through the real `__complete` path.
    [[nodiscard]] c::Completion offer(const std::vector<std::string>& words,
                                      const std::string& current = "") const {
        return c::complete_words({.words = words, .current = current}, config, tree,
                                 c::default_completion_sources());
    }

    /// `apogee --config <this config> <args>`.
    int run(std::vector<std::string> args, std::string* said = nullptr) const {
        args.insert(args.begin(), {"--config", path.string()});
        return run_apogee(args, said);
    }
};

/// The writers this host registers, sorted, without `out`.
[[nodiscard]] std::vector<std::string> writers_without(
    std::initializer_list<std::string_view> out = {}) {
    std::vector<std::string> kept;
    for (std::string& tool :
         c::offered_tool_names(apogee::platform::supports_child_processes(), {})) {
        if (std::ranges::find(out, std::string_view{tool}) == out.end()) {
            kept.push_back(std::move(tool));
        }
    }
    std::ranges::sort(kept);
    return kept;
}

/// The tools of `candidates` (those `destructive_tool_names` lists), and the
/// rest -- the websites -- each sorted.
[[nodiscard]] std::vector<std::string> tools_of(const std::vector<std::string>& candidates,
                                                bool tools = true) {
    std::vector<std::string> out;
    for (const std::string& name : candidates) {
        const auto writers = apogee::tools::destructive_tool_names();
        if ((std::ranges::find(writers, std::string_view{name}) != writers.end()) == tools) {
            out.push_back(name);
        }
    }
    std::ranges::sort(out);
    return out;
}

/// The value `line` gives the first of `spellings`, `--x=v` read as well.
[[nodiscard]] std::string line_value(const std::vector<std::string>& line,
                                     std::initializer_list<std::string_view> spellings) {
    for (std::size_t i = 0; i < line.size(); ++i) {
        for (const std::string_view spelling : spellings) {
            if (line[i] == spelling && i + 1 < line.size()) {
                return line[i + 1];
            }
            if (line[i].starts_with(std::string{spelling} + "=")) {
                return line[i].substr(spelling.size() + 1);
            }
        }
    }
    return {};
}

[[nodiscard]] const std::string& bundled_script(std::string_view name) {
    for (const apogee::harness::BundledScript& script :
         apogee::harness::bundled_training_scripts()) {
        if (script.name == name) {
            static std::string text;
            text = std::string{script.text};
            return text;
        }
    }
    FAIL("no bundled " << name);
    static const std::string none;
    return none;
}

}  // namespace

TEST_CASE("every name kind has a source, and an unknown one is refused",
          "[commands][completion][sources]") {
    const Home home;
    for (const std::string_view kind : c::kNameValues) {
        INFO(kind);
        CHECK_NOTHROW((void)home.names(kind));
    }
    CHECK_THROWS_AS((void)home.names("NOT_A_KIND"), std::invalid_argument);
}

TEST_CASE("the store's models complete by name and by handle, per format",
          "[commands][completion][sources]") {
    const Home home;
    const std::filesystem::path models = home.home / "models";
    write_file(models / "org--both" / "gguf" / "111111111111" / "both-F16.gguf");
    write_file(models / "org--both" / "safetensors" / "222222222222" / "config.json", "{}");
    write_file(models / "org--both" / "safetensors" / "222222222222" / "model.safetensors");
    write_file(models / "org--gguf" / "gguf" / "333333333333" / "g.gguf");

    const std::vector<std::string> any = home.names(c::kModelValue).names;
    CHECK(has(any, "org--both"));
    CHECK(has(any, "org--gguf"));
    CHECK(has(any, "org--both/gguf/111111111111"));
    CHECK(has(any, "org--both/safetensors/222222222222"));

    // `convert` reads SafeTensors, `quantize` GGUFs: each offers only those.
    const c::NameList snapshots = home.names(c::kSnapshotValue);
    CHECK(snapshots.paths);
    CHECK(has(snapshots.names, "org--both/safetensors/222222222222"));
    CHECK_FALSE(has(snapshots.names, "org--gguf"));
    const c::NameList ggufs = home.names(c::kGgufValue);
    CHECK(ggufs.paths);
    CHECK(has(ggufs.names, "org--gguf"));
    CHECK_FALSE(has(ggufs.names, "org--both/safetensors/222222222222"));

    // `--from` offers the ids of the model already on the line.
    CHECK(home.names(c::kSnapshotIdValue, {"org--both"}).names ==
          std::vector<std::string>{"222222222222"});
    CHECK(home.names(c::kGgufIdValue, {"org--gguf"}).names ==
          std::vector<std::string>{"333333333333"});
    CHECK(home.names(c::kGgufIdValue).names.empty());  // no model named yet

    // `models info` shows a backend or stored weights (M4): by handle, and
    // since APG-33 a whole model too -- its one set, or a summary of each.
    const std::vector<std::string> info = home.names(c::kBackendOrWeightsValue).names;
    CHECK(has(info, "claude"));
    CHECK(has(info, "org--both/gguf/111111111111"));
    CHECK(has(info, "org--both/safetensors/222222222222"));
    CHECK(has(info, "org--gguf/gguf/333333333333"));
    CHECK(has(info, "org--both"));
    CHECK(has(info, "org--gguf"));
}

TEST_CASE("delete offers backends whose model is stored; add-backend the stored GGUFs none has",
          "[commands][completion][sources]") {
    // M7, from the user's delete transcript: `models delete gemma-4-E2B-F16`
    // -- a backend's name -- and `config add-backend` hand-typing what the
    // store already knows.
    Home home;
    const std::filesystem::path models = home.home / "models";
    const std::filesystem::path registered =
        models / "org--m" / "gguf" / "111111111111" / "m-F16.gguf";
    // Not GGUFs at all: completion reads directories and the config, never a
    // header, so what the files hold cannot matter.
    write_file(registered, "not a gguf");
    write_file(models / "org--m" / "gguf" / "222222222222" / "m-Q4_K_M.gguf", "not a gguf");
    write_file(models / "org--m" / "gguf" / "222222222222" / "m-Q4_K_M-mmproj.gguf", "x");
    write_file(models / "org--x" / "gguf" / "333333333333" / "claude.gguf", "not a gguf");
    apogee::harness::BackendConfig local;
    local.type = apogee::harness::BackendType::LlamaCpp;
    local.model_path = registered.string();
    home.config.backends["m-f16"] = local;
    apogee::harness::BackendConfig elsewhere;
    elsewhere.type = apogee::harness::BackendType::LlamaCpp;
    elsewhere.model_path = "/models/elsewhere.gguf";
    home.config.backends["elsewhere"] = elsewhere;

    const std::vector<std::string> deletable = home.names(c::kModelOrBackendValue).names;
    CHECK(has(deletable, "org--m"));
    CHECK(has(deletable, "org--m/gguf/222222222222"));
    CHECK(has(deletable, "m-f16"));
    // A backend with nothing in the store is nothing to delete.
    CHECK_FALSE(has(deletable, "claude"));
    CHECK_FALSE(has(deletable, "elsewhere"));

    // The stored GGUFs no backend points at, by file name -- never a
    // projector, never one a backend has, never a name already taken.
    CHECK(home.names(c::kNewBackendValue).names == std::vector<std::string>{"m-Q4_K_M"});
}

TEST_CASE("collections, datasets, kits, regimes, recipes and runs complete from the data directory",
          "[commands][completion][sources]") {
    const Home home;
    {
        const apogee::embedstore::Store store{c::collection_path("notes")};
    }
    CHECK(has(home.names(c::kCollectionValue).names, "notes"));
    // A graph target is a named graph or a collection.
    CHECK(has(home.names(c::kGraphValue).names, "notes"));

    write_file(apogee::harness::training_datasets_dir() / "alpha.jsonl", "{}\n");
    const c::NameList datasets = home.names(c::kDatasetValue);
    CHECK(has(datasets.names, "alpha"));
    CHECK(datasets.paths);
    // `datasets info` and `delete` take a name, never a path (CLI-M55): the
    // same names, and no file names when none matches.
    const c::NameList names_only = home.names(c::kDatasetNameValue);
    CHECK(has(names_only.names, "alpha"));
    CHECK_FALSE(names_only.paths);
    // A hand-placed file the read rule refuses (`...jsonl` lists as `..`; a
    // `\` on every platform) is offered by neither kind, since both verbs
    // refuse it; a spaced name the read rule takes is offered.
    write_file(apogee::harness::training_datasets_dir() / "...jsonl", "{}\n");
    write_file(apogee::harness::training_datasets_dir() / "my set.jsonl", "{}\n");
#ifndef _WIN32
    write_file(apogee::harness::training_datasets_dir() / "back\\slash.jsonl", "{}\n");
#endif
    for (const std::string_view kind : {c::kDatasetValue, c::kDatasetNameValue}) {
        INFO(kind);
        const std::vector<std::string> offered = home.names(kind).names;
        CHECK(has(offered, "my set"));
        CHECK_FALSE(has(offered, ".."));
        CHECK_FALSE(has(offered, "back\\slash"));
    }
    {
        // At Tab through the command tree: no dataset matches `zz`, so
        // `datasets info` and `delete` say what they want, and `train run
        // --dataset` falls back to the shell's file names.
        const apogee::testing::EnvGuard protocol{c::kCompletionProtocolVar, "2"};
        std::string said;
        for (const std::string verb : {"info", "delete"}) {
            INFO(verb);
            REQUIRE(run_apogee({"__complete", "datasets", verb, "zz"}, &said) == 0);
            CHECK(said.starts_with(":hint "));
        }
        REQUIRE(run_apogee({"__complete", "train", "run", "snap", "--dataset", "zz"}, &said) == 0);
        CHECK(said == ":files\n");
    }
    {
        // `datasets info` and `delete` read a dash-led word as a flag until
        // `--` (CLI-M45's rule, `drop_misread_names`): a listed `-h` is
        // offered after `--` only, and a name holding a line break, which a
        // stub would split in two, never.
        write_file(apogee::harness::training_datasets_dir() / "-h.jsonl", "{}\n");
#ifndef _WIN32
        write_file(apogee::harness::training_datasets_dir() / "a\nb.jsonl", "{}\n");
#endif
        const auto offered = [](std::vector<std::string> words) {
            words.insert(words.begin(), "__complete");
            std::string said;
            REQUIRE(run_apogee(words, &said) == 0);
            std::vector<std::string> lines;
            std::istringstream in{said};
            for (std::string line; std::getline(in, line);) {
                lines.push_back(line);
            }
            return lines;
        };
        std::vector<std::string> lines = offered({"datasets", "delete", ""});
        CHECK(has(lines, "my set"));
        CHECK_FALSE(has(lines, "-h"));
        CHECK_FALSE(has(lines, "a"));
        CHECK_FALSE(has(lines, "b"));
        lines = offered({"datasets", "delete", "--", ""});
        CHECK(has(lines, "-h"));
        CHECK_FALSE(has(lines, "a"));
        CHECK_FALSE(has(lines, "b"));
    }

    // The bundled kits, before seeding has put them anywhere.
    const std::vector<std::string> kits = home.names(c::kKitValue).names;
    for (const apogee::harness::BundledKit& kit : apogee::harness::bundled_kits()) {
        CHECK(has(kits, kit.name));
    }

    // The shipped regimes likewise (42a), and a spec of the user's beside them.
    write_file(apogee::harness::training_regimes_dir() / "quick.yaml", "kits: [reasoning]\n");
    const c::NameList regimes = home.names(c::kRegimeValue);
    CHECK(has(regimes.names, "foundation"));
    CHECK(has(regimes.names, "quick"));
    CHECK(regimes.paths);  // a spec file's path is a regime too

    // The task recipes likewise (40c): the shipped ones before seeding has
    // put them anywhere, and a recipe of the user's beside them.
    const c::NameList shipped = home.names(c::kRecipeValue);
    for (const apogee::harness::BundledRecipe& recipe : apogee::harness::bundled_recipes()) {
        CHECK(has(shipped.names, recipe.name));
    }
    write_file(apogee::harness::recipes_dir() / "standup.yaml", "goal: Write today's standup.\n");
    CHECK(has(home.names(c::kRecipeValue).names, "standup"));

    apogee::training::RunManifest run;
    run.run_id = "20260924-090000";
    run.status = "complete";
    REQUIRE(
        apogee::training::write_manifest(apogee::harness::training_dir() / "runs" / run.run_id, run)
            .empty());
    CHECK(has(home.names(c::kRunValue).names, "20260924-090000"));

    CHECK(home.names(c::kServerValue).names == std::vector<std::string>{"files"});
}

TEST_CASE("a collection or graph word offers only names the verb reads as one name",
          "[commands][completion][sources][M45]") {
    // ADR 0007's offer-is-a-contract rule, for collections (CLI-M45): a
    // store named with a line break is never offered (a stub reads one
    // candidate per line, so `a\nb` was offered as `a` and `b`), a comma
    // list never offers a name holding a comma (the verb splits `c,d`), and
    // a dash-led name only after `--`, where the verb reads it as a name --
    // the Mac app's Graph list asks `graph stats -- ''` that way (APP-M21).
    const Home home;
    for (const std::string name : {"notes", "c,d", "-x"}) {
        const apogee::embedstore::Store store{c::collection_path(name)};
    }
#ifndef _WIN32
    {
        const apogee::embedstore::Store store{c::collection_path("a\nb")};
    }
    // A hand-made `a\b.db`, legal on POSIX, which no reader takes.
    {
        const apogee::embedstore::Store store{apogee::harness::embeddings_dir() / "a\\b.db"};
    }
#endif
    const auto offered = [](std::vector<std::string> words) {
        words.insert(words.begin(), "__complete");
        std::string said;
        REQUIRE(run_apogee(words, &said) == 0);
        std::vector<std::string> lines;
        std::istringstream in{said};
        for (std::string line; std::getline(in, line);) {
            lines.push_back(line);
        }
        return lines;
    };
    const auto check_never_split = [](const std::vector<std::string>& lines) {
        CHECK_FALSE(has(lines, "a"));
        CHECK_FALSE(has(lines, "b"));
        CHECK_FALSE(has(lines, "a\\b"));
    };

    const std::vector<std::string> plain = offered({"embed", "query", ""});
    CHECK(has(plain, "notes"));
    CHECK(has(plain, "c,d"));
    CHECK_FALSE(has(plain, "-x"));
    check_never_split(plain);

    const std::vector<std::string> ended = offered({"embed", "query", "--", ""});
    CHECK(has(ended, "notes"));
    CHECK(has(ended, "c,d"));
    CHECK(has(ended, "-x"));
    check_never_split(ended);
    // After `--` a dash-led word is a name being typed, never a flag.
    CHECK(offered({"embed", "query", "--", "-"}) == std::vector<std::string>{"-x"});

    const std::vector<std::string> graphs = offered({"graph", "stats", "--", ""});
    CHECK(has(graphs, "notes"));
    CHECK(has(graphs, "c,d"));
    CHECK(has(graphs, "-x"));
    check_never_split(graphs);
    const std::vector<std::string> graphs_plain = offered({"graph", "stats", ""});
    CHECK(has(graphs_plain, "notes"));
    CHECK_FALSE(has(graphs_plain, "-x"));
    check_never_split(graphs_plain);

    // A flag's value cannot follow `--`: a dash-led name is left out there.
    const std::vector<std::string> rag = offered({"chat", "--rag", ""});
    CHECK(has(rag, "notes"));
    CHECK_FALSE(has(rag, "-x"));
    check_never_split(rag);

    const std::vector<std::string> list =
        offered({"config", "add-graph", "g", "--collections", ""});
    CHECK(list == std::vector<std::string>{"notes"});
    CHECK(offered({"config", "add-graph", "g", "--collections", "notes,"}).empty());

    // Past `--`, the words left are positionals: a verb's subcommands are
    // not offered there, and past the last positional nothing is, no flag.
    CHECK(offered({"embed", "--", ""}).empty());
    CHECK(offered({"config", "add-graph", "--", "g", ""}).empty());
    CHECK_FALSE(offered({"config", "add-graph", "g", ""}).empty());  // its flags, before `--`
}

TEST_CASE("names that exist but none of which the verb reads are not none yet",
          "[commands][completion][sources][M45]") {
    const Home home;
    {
        const apogee::embedstore::Store store{c::collection_path("-x")};
    }
    const c::NameList dashed = home.names(c::kCollectionValue);
    CHECK(dashed.names.empty());
    CHECK(dashed.none.empty());
}

TEST_CASE("completing a record id never opens a --db written as a path",
          "[commands][completion][sources][M45]") {
    // CLI-M45: the record kind opened `--db`'s store to list its ids, and a
    // store open writes the schema into what it opens -- a <TAB> after
    // `--db ../app` would have rewritten a database outside the home.
    const Home home;
    // An empty file is a database SQLite would write a schema into.
    const std::filesystem::path foreign = home.home / "outside" / "foreign.db";
    write_file(foreign, "");
    std::filesystem::create_directories(apogee::harness::embeddings_dir());
    for (const std::string& pathed :
         {std::string{"../outside/foreign"}, (foreign.parent_path() / "foreign").string()}) {
        INFO(pathed);
        CHECK(home.names(c::kRecordValue, {}, {{"--db", pathed}}).names.empty());
    }
    CHECK(std::filesystem::file_size(foreign) == 0);
    CHECK_FALSE(std::filesystem::exists(foreign.parent_path() / "foreign.db-wal"));
}

TEST_CASE("completing a record id never creates the collection it looks in",
          "[commands][completion][sources]") {
    // Opening a knowledge store creates its database; a <TAB> must not.
    const Home home;
    const c::NameList records = home.names(c::kRecordValue, {}, {{"--db", "decisions"}});
    CHECK(records.names.empty());
    CHECK(records.none.find("decisions") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(c::collection_path("decisions")));
    CHECK_FALSE(std::filesystem::exists(c::collection_path("knowledge")));
}

TEST_CASE("every config key completion offers is one config get answers",
          "[commands][completion][sources]") {
    const Home home;
    const std::filesystem::path config_path = home.home / "config" / "config.yaml";
    write_file(config_path, R"(backends:
  claude:
    type: anthropic
    model: claude-sonnet-5
mcp_servers:
  files:
    command: /bin/echo
embeddings:
  notes:
    retriever: lexical
)");
    const std::vector<std::string> keys = c::config_keys(home.config);
    CHECK(has(keys, "backends.claude.model"));
    CHECK(has(keys, "mcp_servers.files.command"));
    CHECK(has(keys, "embeddings.notes.retriever"));
    CHECK(has(keys, "permissions.write_file"));
    CHECK(has(keys, "attachments.graph"));  // 27p's block, set or not
    for (const std::string& key : keys) {
        INFO(key);
        std::ostringstream out;
        std::ostringstream err;
        std::streambuf* old_out = std::cout.rdbuf(out.rdbuf());
        std::streambuf* old_err = std::cerr.rdbuf(err.rdbuf());
        int code = -1;
        {
            c::RootCommand command{c::default_registry()};
            const std::string path = config_path.string();
            std::vector<const char*> argv{"apogee", "--config", path.c_str(),
                                          "config", "get",      key.c_str()};
            code = command.run(static_cast<int>(argv.size()), argv.data());
        }
        std::cout.rdbuf(old_out);
        std::cerr.rdbuf(old_err);
        CHECK(code == 0);
    }
}

TEST_CASE("config get's completion offers every key it reads, each once",
          "[commands][completion][sources]") {
    // The reverse of the case above (55g): completion left out five scalars
    // `config get` reads -- memory.recall among them -- and eight fields of
    // every backend. Both now come from the tables the reads are declared
    // in, so each is offered the day it is read.
    const Home home;
    const std::vector<std::string> keys = c::config_keys(home.config);
    for (const apogee::harness::SettableScalar& scalar : apogee::harness::settable_scalars()) {
        INFO(scalar.key);
        CHECK(has(keys, scalar.key));
    }
    // M33: the allowed hosts are read as `tools.disabled` is, one per line.
    for (const std::string_view key :
         {"memory.recall", "knowledge.auto_capture", "tools.search.provider", "tools.search.url",
          "tools.search.results", "tools.allowed_hosts"}) {
        INFO(key);
        CHECK(has(keys, key));
    }
    for (const std::string_view role : apogee::harness::models_role_fields()) {
        INFO(role);
        CHECK(has(keys, "models." + std::string{role}));
    }
    CHECK(has(keys, "models.default_video"));
    CHECK(has(keys, "models.default_suite"));
    for (const std::string& name : home.config.backend_names()) {
        for (const std::string_view field : apogee::harness::backend_entry_keys()) {
            INFO(field);
            CHECK(has(keys, "backends." + name + "." + std::string{field}));
        }
    }
    std::vector<std::string> sorted = keys;
    std::ranges::sort(sorted);
    CHECK(std::ranges::adjacent_find(sorted) == sorted.end());
}

TEST_CASE("every fixed word list is the one its validator accepts",
          "[commands][completion][sources]") {
    using apogee::agentloop::valid_retriever;
    for (const std::string_view name : apogee::agentloop::retriever_names()) {
        CHECK(valid_retriever(name));
    }
    for (const std::string_view name : apogee::agentloop::ingest_retriever_names()) {
        CHECK(valid_retriever(name));
    }
    for (const std::string_view name : apogee::secrets::slot_names()) {
        CHECK(apogee::secrets::slot_type(name).has_value());
    }
    // `--graph` on chat and complete, and `attachments.graph` (27p).
    for (const std::string_view name : apogee::harness::attachment_graph_method_names()) {
        CHECK(apogee::harness::attachment_graph_method_from_string(name).has_value());
    }
    CHECK(apogee::secrets::slot_names().size() == 3);
    const apogee::training::HostShape mac{.apple_silicon = true};
    for (const std::string_view name : apogee::training::trainer_names()) {
        INFO(name);
        CHECK(apogee::training::select_trainer(name, mac).error.empty());
    }
    for (const std::string_view name : c::format_names()) {
        CHECK(c::output_format_from_string(name).has_value());
        CHECK(c::input_format_from_string(name).has_value());
    }
    for (const std::string_view name : apogee::harness::agent_tool_policy_names()) {
        CHECK(apogee::harness::agent_tool_policy_from_string(name).has_value());
    }
    for (const std::string_view name : apogee::harness::agent_output_format_names()) {
        CHECK(apogee::harness::agent_output_format_from_string(name).has_value());
    }
    for (const std::string_view name : apogee::training::create_source_names()) {
        CHECK(apogee::training::create_source_from_string(name).has_value());
    }
    for (const std::string_view name : apogee::knowledge::valid_statuses()) {
        CHECK(apogee::knowledge::is_valid_status(name));
    }
    for (const std::string_view name : apogee::training::requirement_set_names()) {
        CHECK(apogee::training::requirement_set_from_string(name).has_value());
    }
    CHECK(has(apogee::models::quant_type_names(), "Q4_K_M"));
}

TEST_CASE("the words the Python drivers validate are the ones offered",
          "[commands][completion][sources]") {
    // `datasets prepare --format` and `--method` are decided by the drivers;
    // completion offers C++ lists, held here to the drivers' own choices.
    std::vector<std::string> formats =
        python_choices(bundled_script("prepare_dataset.py"), "\"--format\"");
    // "" is the driver's "detect it", the default -- not a word to offer.
    std::erase(formats, std::string{});
    const auto offered = apogee::training::prepare_formats();
    CHECK(std::vector<std::string>(offered.begin(), offered.end()) == formats);

    for (const std::string_view driver : {"train_mlx.py", "train_peft.py"}) {
        INFO(driver);
        const std::vector<std::string> methods =
            python_choices(bundled_script(driver), "\"--method\"");
        const auto accepted = apogee::harness::lora_methods();
        CHECK(std::vector<std::string>(accepted.begin(), accepted.end()) == methods);
    }
}

TEST_CASE("a model suite completes from the config's suites, never the eval suites",
          "[commands][completion][sources][suites]") {
    // 27d: MODEL_SUITE is the `suites:` names -- what `--suite` and the suite
    // verbs take -- and the training track's SUITE stays its own.
    Home home;
    CHECK(home.names(c::kModelSuiteValue).names.empty());
    CHECK(home.names(c::kModelSuiteValue).none.find("config add-suite") != std::string::npos);
    home.config = apogee::harness::parse_config(
        "backends:\n  a:\n    type: mock\nsuites:\n  research:\n    members:\n      chat: a\n"
        "  fast:\n    members:\n      chat: a\n",
        "test");
    CHECK(home.names(c::kModelSuiteValue).names == std::vector<std::string>{"fast", "research"});
    CHECK_FALSE(has(home.names(c::kSuiteValue).names, "research"));
}

TEST_CASE("a --suite that takes off offers it, and execute's never does",
          "[commands][completion][sources][suites]") {
    // ADR 0007, both ways: `chat --suite off` is accepted, so it is offered;
    // `execute --suite off` is refused, so it is not.
    Home home;
    home.config = apogee::harness::parse_config(
        "backends:\n  a:\n    type: mock\nsuites:\n  fast:\n    members:\n      chat: a\n", "test");
    const std::vector<std::string> or_off = home.names(c::kModelSuiteOrOffValue).names;
    CHECK(or_off == std::vector<std::string>{"fast", "off"});
    for (const std::string& name : or_off) {
        INFO(name);
        apogee::harness::Config probe = home.config;
        CHECK(c::select_suite(probe, name).empty());
    }
    CHECK_FALSE(has(home.names(c::kModelSuiteValue).names, "off"));
}

TEST_CASE("halt and cancel offer the tasks each takes, by the verbs' own test",
          "[commands][completion][sources][task]") {
    const Home home;
    const std::filesystem::path root = apogee::harness::tasks_dir();
    namespace t = apogee::tasks;
    const std::vector<std::string_view> statuses{t::kPlanning,  t::kRunning,  t::kHalted,
                                                 t::kCancelled, t::kStalled,  t::kFailed,
                                                 t::kDone,      t::kExhausted};
    // One task per status, saved again before each verb is tried on it.
    const auto save_all = [&] {
        for (std::size_t i = 0; i < statuses.size(); ++i) {
            t::Task task;
            task.id = "task-20261006-12000" + std::to_string(i);
            task.goal = "goal";
            task.status = std::string{statuses[i]};
            REQUIRE(t::save_task(root, task).empty());
        }
    };
    const auto id_of = [&](std::string_view status) {
        const auto at = std::ranges::find(statuses, status);
        return "task-20261006-12000" + std::to_string(at - statuses.begin());
    };
    save_all();
    const std::vector<std::string> haltable = home.names(c::kHaltableTaskValue).names;
    const std::vector<std::string> cancellable = home.names(c::kCancellableTaskValue).names;
    CHECK(haltable.size() == 3);
    CHECK(has(haltable, id_of(t::kPlanning)));
    CHECK(has(haltable, id_of(t::kRunning)));
    CHECK(has(haltable, id_of(t::kHalted)));
    CHECK(cancellable.size() == 6);
    CHECK_FALSE(has(cancellable, id_of(t::kDone)));
    CHECK_FALSE(has(cancellable, id_of(t::kExhausted)));
    // Status still offers every one.
    CHECK(home.names(c::kTaskValue).names.size() == statuses.size());

    // The offer is the contract: each offered id the verb takes, each other
    // one it refuses.
    for (const auto& [verb, offered] : {std::pair{std::string{"halt"}, haltable},
                                        std::pair{std::string{"cancel"}, cancellable}}) {
        for (const std::string_view status : statuses) {
            save_all();
            const std::string id = id_of(status);
            INFO(verb << " " << status);
            std::string said;
            CHECK((run_apogee({"task", verb, id}, &said) == 0) == has(offered, id));
        }
    }
}

TEST_CASE("resume offers the unfinished tasks started in the folder it runs in",
          "[commands][completion][sources][task]") {
    // `task resume` refuses a finished task and one started elsewhere; Tab,
    // run in the same folder, offers neither -- by the verb's own test.
    const Home home;
    const std::filesystem::path root = apogee::harness::tasks_dir();
    namespace t = apogee::tasks;
    const std::filesystem::path here = std::filesystem::current_path();
    const std::filesystem::path elsewhere = home.home / "elsewhere";
    std::filesystem::create_directories(elsewhere);
    const std::vector<std::pair<std::string_view, std::filesystem::path>> made{
        {t::kHalted, here},      {t::kStalled, here},     {t::kFailed, here},
        {t::kCancelled, here},   {t::kDone, here},        {t::kExhausted, here},
        {t::kHalted, elsewhere}, {t::kRunning, elsewhere}};
    std::vector<t::Task> tasks;
    for (std::size_t i = 0; i < made.size(); ++i) {
        t::Task task;
        task.id = "task-20261006-13000" + std::to_string(i);
        task.goal = "goal";
        task.status = std::string{made[i].first};
        task.working_directory = made[i].second.string();
        task.session_id = "20261006-130000-abcd";
        REQUIRE(t::save_task(root, task).empty());
        tasks.push_back(task);
    }
    const std::vector<std::string> offered = home.names(c::kResumableTaskValue).names;
    CHECK(offered.size() == 4);
    for (const t::Task& task : tasks) {
        const bool resumable = task.status != t::kDone && task.status != t::kExhausted &&
                               task.working_directory == here.string();
        CHECK(has(offered, task.id) == resumable);
    }

    // The verb, both ways: an offered task gets past every refusal of its
    // record (here, to its missing conversation); any other is refused by
    // exactly the test completion asked.
    const std::filesystem::path config_path = home.home / "config" / "config.yaml";
    write_file(config_path, "backends:\n  m:\n    type: mock\nmodels:\n  default: m\n");
    for (const t::Task& task : tasks) {
        INFO(task.id << " " << task.status << " in " << task.working_directory);
        std::string said;
        CHECK(run_apogee({"--config", config_path.string(), "task", "resume", task.id}, &said) ==
              1);
        const std::string refusal = c::task_resume_refusal(task, here);
        if (has(offered, task.id)) {
            CHECK(refusal.empty());
            CHECK(said.find("cannot be read") != std::string::npos);
        } else {
            REQUIRE_FALSE(refusal.empty());
            CHECK(said.find(refusal) != std::string::npos);
        }
    }
}

TEST_CASE("pipeline resume offers only the runs resume takes, and status every run",
          "[commands][completion][sources][train][pipeline]") {
    // `train pipeline resume` refuses, before it looks for a spec, a run a
    // live process holds (57g), a complete run, a cycle pass (57h) and a run
    // whose snapshot is gone; Tab offers none of them -- by the verb's own
    // test -- while `pipeline status` reads every run. Found by the v0.2.1
    // docs pass's completion audit.
    const Home home;
    namespace tr = apogee::training;
    const std::filesystem::path pipelines = apogee::harness::training_dir() / tr::kPipelinesDirName;
    // The snapshot each run trains from, and one deleted since a run began.
    const std::filesystem::path snapshot = home.home / "snapshot";
    write_file(snapshot / "config.json", "{}");
    const std::filesystem::path deleted = home.home / "deleted-snapshot";
    std::vector<tr::PipelineRunManifest> runs;
    const auto save = [&](const std::string& id, std::string_view status,
                          const std::filesystem::path& base) {
        tr::PipelineRunManifest run;
        run.pipeline_run_id = id;
        run.spec_name = "skills";
        run.status = std::string{status};
        run.base_model = base.string();
        run.started_at = "2026-11-22T09:00:00Z";
        REQUIRE(tr::write_pipeline_manifest(pipelines / id, run).empty());
        runs.push_back(run);
        return id;
    };
    const std::string complete = save("pipe-20261122-090000", tr::kPipelineComplete, snapshot);
    const std::string cycle = save("cycle-20261122-090000", tr::kPipelineAborted, snapshot);
    const std::string held = save("pipe-20261122-100000", tr::kPipelineRunning, snapshot);
    const std::string failed = save("pipe-20261122-110000", tr::kPipelineFailed, snapshot);
    // A run whose process died mid-run: its lock names a process that is
    // gone, so a resume takes it over (57g).
    const std::string crashed = save("pipe-20261122-120000", tr::kPipelineRunning, snapshot);
    // A failed run whose snapshot was deleted since (`models delete`): no
    // spec brings it back.
    const std::string gone = save("pipe-20261122-130000", tr::kPipelineFailed, deleted);
    write_file(pipelines / crashed / tr::kPipelineLockFileName, "999999999\n" + crashed + "\n");
    apogee::platform::PidLock::Refusal refusal;
    const std::optional<apogee::platform::PidLock> lock = apogee::platform::PidLock::acquire(
        pipelines / held / tr::kPipelineLockFileName, held, false, refusal);
    REQUIRE(lock.has_value());

    const c::CommandSpec tree = c::specs_from_app(c::RootCommand{c::default_registry()}.app());
    const auto offered = [&](const std::string& verb) {
        return c::complete_words({.words = {"train", "pipeline", verb}, .current = ""}, home.config,
                                 tree, c::default_completion_sources())
            .candidates;
    };
    const std::vector<std::string> resumable = offered("resume");
    CHECK(resumable.size() == 2);
    CHECK(has(resumable, failed));
    CHECK(has(resumable, crashed));
    CHECK_FALSE(has(resumable, complete));
    CHECK_FALSE(has(resumable, cycle));
    CHECK_FALSE(has(resumable, held));
    CHECK_FALSE(has(resumable, gone));
    // Status reads every one.
    const std::vector<std::string> every = offered("status");
    CHECK(every.size() == runs.size());
    for (const tr::PipelineRunManifest& run : runs) {
        CHECK(has(every, run.pipeline_run_id));
    }

    // The verb, both ways: an offered run gets past every refusal of its
    // record (here, to the spec it cannot find); any other is refused by
    // exactly the test completion asked. What is left after the record --
    // a spec found or named, its stage count -- needs a spec, which
    // completion cannot know without one (the line RESUMABLE_TASK draws).
    const std::filesystem::path config_path = home.home / "config" / "config.yaml";
    write_file(config_path, "backends:\n  m:\n    type: mock\nmodels:\n  default: m\n");
    for (const tr::PipelineRunManifest& run : runs) {
        INFO(run.pipeline_run_id << " " << run.status);
        std::string said;
        CHECK(run_apogee({"--config", config_path.string(), "train", "pipeline", "resume",
                          run.pipeline_run_id},
                         &said) == 1);
        const std::string why = tr::resume_refusal(run, apogee::harness::training_dir());
        if (has(resumable, run.pipeline_run_id)) {
            CHECK(why.empty());
            CHECK(said.find("pass --pipeline <spec> to resume " + run.pipeline_run_id) !=
                  std::string::npos);
        } else {
            REQUIRE_FALSE(why.empty());
            CHECK(said.find(why) != std::string::npos);
        }
    }
    std::string said;
    CHECK(run_apogee({"--config", config_path.string(), "train", "pipeline", "resume", gone},
                     &said) == 1);
    CHECK(said.find("the run's snapshot is gone: " + deleted.string()) != std::string::npos);
}

TEST_CASE("allow and deny offer the tools this build offers, and set-permission every tool",
          "[commands][completion][sources][permissions][57k]") {
    // Where no program can be started (Windows, today) run_command is never
    // registered, so `--allow`, `--deny` and a task's grant refuse it (57k):
    // their offer lacks it there. `config set-permission` takes it on every
    // host, so TOOL keeps it. The kind reads the build's answer from the
    // context -- the platform's by default -- which the test sets to see
    // either side on any host.
    const Home home;
    namespace tl = apogee::tools;
    const auto offered = [&](bool programs) {
        c::CompletionContext context;
        context.config = &home.config;
        context.child_processes = programs;
        return c::list_names(c::kOfferedToolValue, context).names;
    };
    CHECK_FALSE(has(offered(false), "run_command"));
    CHECK(has(offered(false), "write_file"));
    CHECK(has(offered(true), "run_command"));
    for (const bool programs : {false, true}) {
        c::CompletionContext context;
        context.config = &home.config;
        context.child_processes = programs;
        CHECK(has(c::list_names(c::kToolValue, context).names, "run_command"));
    }
    // Unset, the context holds the platform's answer.
    CHECK(home.names(c::kOfferedToolValue).names ==
          offered(apogee::platform::supports_child_processes()));

    // The offer is the contract, on either side: each offered tool is one
    // the build registers, so --allow and --deny take it; each other writer
    // is refused saying why -- the words a task's grant refuses with too.
    for (const bool programs : {false, true}) {
        tl::ToolsetOptions options;
        options.child_processes = programs;
        const std::vector<std::string> registered = tl::native_tool_names(options);
        const std::vector<std::string> names = offered(programs);
        for (const std::string_view tool : tl::destructive_tool_names()) {
            INFO(tool << (programs ? " where programs start" : " where none can"));
            const bool is_offered = has(names, tool);
            CHECK(c::name_gated(tool, registered, {}, false, programs).error.empty() == is_offered);
            CHECK(tl::why_not_offered(tool, programs).empty() == is_offered);
        }
    }
}

TEST_CASE("allow and deny offer no tool of a toolset the config switches off",
          "[commands][completion][sources][permissions]") {
    // `tools.disabled` keeps a toolset out of every session's registry, on
    // every host: --allow and --deny refuse its tools as none the run asks
    // about, and a task's grant as none of the task's. TOOL keeps them --
    // a `permissions:` entry may name a tool switched off today.
    const Home home;
    const std::string yaml =
        "models:\n  default: m\nbackends:\n  m:\n    type: mock\ntools:\n  disabled: [fs]\n";
    const std::filesystem::path config_path = home.home / "config" / "config.yaml";
    write_file(config_path, yaml);
    const apogee::harness::Config config = apogee::harness::parse_config(yaml, "test");
    c::CompletionContext context;
    context.config = &config;
    const std::vector<std::string> offered = c::list_names(c::kOfferedToolValue, context).names;
    for (const std::string_view tool : {"write_file", "edit_file", "delete_file"}) {
        INFO(tool);
        CHECK_FALSE(has(offered, tool));
        CHECK(has(c::list_names(c::kToolValue, context).names, tool));
    }
    CHECK(has(offered, "write_note"));
    CHECK(has(offered, "delete_note"));

    // The verbs, both ways, on this host: each offered writer is taken by
    // --allow and --deny, each other refused; and a task's grant of one
    // left out is refused before any task is made.
    for (const std::string_view tool : apogee::tools::destructive_tool_names()) {
        const bool is_offered = has(offered, tool);
        for (const std::string flag : {"--allow", "--deny"}) {
            INFO(flag << " " << tool);
            std::string said;
            const int code = run_apogee({"--config", config_path.string(), "complete", "--tools",
                                         flag, std::string{tool}, "hi"},
                                        &said);
            INFO(said);
            CHECK((code == 0) == is_offered);
        }
        if (!is_offered) {
            INFO("task run --allow " << tool);
            std::string said;
            CHECK(run_apogee({"--config", config_path.string(), "task", "run", "Write the report",
                              "--tools", "--allow", std::string{tool}},
                             &said) == 1);
            CHECK(said.find("--allow " + std::string{tool} + ": ") != std::string::npos);
            CHECK(apogee::tasks::list_tasks(apogee::harness::tasks_dir()).empty());
        }
    }
}

TEST_CASE("a task's grant offers the writers its own ceiling takes, and the verb refuses the rest",
          "[commands][completion][sources][permissions][task][CLI-M36]") {
    // `task run --allow` refuses a writer the config denies, one its agent's
    // policy leaves out and one outside the suite's pin on the task's
    // backend; Tab offered all six whatever the line or config said (the
    // probes of 2026-11-22). Now the offer is the ceiling's, read from the
    // line before the cursor -- each case held three ways: the expected
    // set; the ceiling `drive` itself composes over its full registry,
    // tool by tool; and each writer left out run as the verb, refused
    // with no task made.
    GrantHome grant;
    write_file(apogee::harness::recipes_dir() / "narrow-digest.yaml",
               "goal: Digest the notes.\ntools: true\nagent: narrow\n");
    const std::vector<std::string> notes{"delete_note", "write_note"};
    const std::vector<std::string> undenied = writers_without({"write_file"});

    struct Case {
        std::vector<std::string> line;
        bool default_suite = false;
        std::vector<std::string> offered{};
        std::string none{};
    };

    const std::vector<Case> cases{
        // The config's deny.
        {.line = {}, .offered = undenied},
        // Each agent's policy.
        {.line = {"--agent", "narrow"},
         .none = "the agent 'narrow' runs with tools: read-only, so a task under it is granted "
                 "nothing"},
        {.line = {"--agent", "mute"},
         .none = "the agent 'mute' runs with tools: none, so a task under it is granted nothing"},
        {.line = {"--agent", "wide"}, .offered = undenied},
        // A recipe's agent, and a typed one over it.
        {.line = {"--recipe", "narrow-digest"}, .none = "the agent 'narrow' runs with tools:"},
        {.line = {"--recipe", "narrow-digest", "--agent", "wide"}, .offered = undenied},
        // The suite's pin, however the backend in play is its member.
        {.line = {"--suite", "pinned"}, .offered = notes},
        {.line = {"--suite=pinned"}, .offered = notes},
        {.line = {"-m", "helper", "--suite", "pinned"}, .offered = notes},
        {.line = {"--model", "helper", "--suite", "pinned"}, .offered = notes},
        {.line = {}, .default_suite = true, .offered = notes},
        // A pin that leaves no writer says so -- whatever the agent allows.
        {.line = {"--suite", "webbed"}, .none = "the suite 'webbed' gives helper only web"},
        {.line = {"--agent", "wide", "--suite", "webbed"},
         .none = "the suite 'webbed' gives helper only web"},
        // ... and what lifts it: no suite, or a backend outside it.
        {.line = {"--suite", "off"}, .default_suite = true, .offered = undenied},
        {.line = {"-m", "m", "--suite", "pinned"}, .offered = undenied},
        {.line = {"-m", "m"}, .default_suite = true, .offered = undenied},
        {.line = {"-m", "helper"}, .offered = undenied},
    };
    for (const Case& each : cases) {
        std::string described;
        for (const std::string& word : each.line) {
            described += " " + word;
        }
        INFO("task run" << described << (each.default_suite ? " (default_suite: pinned)" : ""));
        grant.write(each.default_suite);
        const bool recipe = !line_value(each.line, {"--recipe"}).empty();
        std::vector<std::string> words{"task", "run"};
        if (!recipe) {
            words.emplace_back("Write the report");
        }
        words.emplace_back("--tools");
        words.insert(words.end(), each.line.begin(), each.line.end());
        words.emplace_back("--allow");
        const c::Completion got = grant.offer(words);
        CHECK(got.candidates == each.offered);
        if (each.offered.empty()) {
            INFO(got.hint);
            CHECK(got.hint.find(each.none) != std::string::npos);
        }

        // The ceiling `drive` composes: the backend `task run` chooses, its
        // whole registry (`make_built_in_tools`) pinned, the agent's policy.
        const std::string suite = line_value(each.line, {"--suite"});
        apogee::harness::Config probe = grant.config;
        if (!suite.empty()) {
            REQUIRE(c::select_suite(probe, suite).empty());
        }
        const std::string backend =
            c::task_chat_backend(grant.config, line_value(each.line, {"-m", "--model"}), suite);
        std::string agent_name = line_value(each.line, {"--agent"});
        if (agent_name.empty() && recipe) {
            agent_name = "narrow";
        }
        const std::optional<apogee::harness::AgentConfig> agent =
            agent_name.empty() ? std::nullopt : apogee::harness::resolve_agent(probe, agent_name);
        const apogee::agent::ToolRegistry available = c::pin_toolset(
            c::make_built_in_tools(c::BuiltInToolOptions{.config = &probe}), probe, backend);
        const apogee::agent::ToolRegistry offered =
            agent.has_value() ? c::apply_tool_policy(available, agent->tools) : available;
        for (const std::string_view tool : apogee::tools::destructive_tool_names()) {
            INFO(tool);
            const std::string refused =
                c::task_grant_refusal(probe, {std::string{tool}}, available, offered, agent_name,
                                      agent.has_value() ? &*agent : nullptr);
            CHECK(has(got.candidates, tool) == refused.empty());
            if (has(got.candidates, tool)) {
                continue;
            }
            // The verb, on its refusal side: exit 1, the rule's words, and
            // no task made.
            std::vector<std::string> args(words);
            args.emplace_back(tool);
            std::string said;
            CHECK(grant.run(args, &said) == 1);
            INFO(said);
            CHECK(said.find(refused) != std::string::npos);
            CHECK(apogee::tasks::list_tasks(apogee::harness::tasks_dir()).empty());
        }
    }
}

TEST_CASE("a task's grant is read up to the cursor: an agent typed after it is not seen",
          "[commands][completion][sources][permissions][task][CLI-M36]") {
    // PRECISION's precedent (`--mlx` after `--type` cannot be seen): the
    // protocol hands over the words before the cursor, so `--agent narrow`
    // typed later on the line is not among them. The offer is then the
    // one the line so far allows -- narrower than the line will finally
    // allow, never wider than what is typed.
    const GrantHome grant;
    CHECK(grant.offer({"task", "run", "Write the report", "--tools", "--allow"}).candidates ==
          writers_without({"write_file"}));
    // A `--tools` not yet typed empties nothing: it may follow, or a recipe
    // bring it.
    CHECK(grant.offer({"task", "run", "Write the report", "--allow"}).candidates ==
          writers_without({"write_file"}));
}

TEST_CASE("a grant's offer never errors: an unknown agent or suite drops its filter",
          "[commands][completion][sources][permissions][task][CLI-M36]") {
    const GrantHome grant;
    for (const std::vector<std::string>& line :
         std::vector<std::vector<std::string>>{{"--agent", "nobody"},
                                               {"--suite", "nobody"},
                                               {"--recipe", "nobody"},
                                               {"-m", "nobody"}}) {
        INFO(line.front() << " " << line.back());
        std::vector<std::string> words{"task", "run", "Write the report", "--tools"};
        words.insert(words.end(), line.begin(), line.end());
        words.emplace_back("--allow");
        CHECK(grant.offer(words).candidates == writers_without({"write_file"}));
    }
    // A config that does not load: the list without its filters, and
    // nothing printed but candidates.
    write_file(grant.path, "backends: [unclosed\n");
    std::string said;
    CHECK(run_apogee({"--config", grant.path.string(), "__complete", "task", "run", "x", "--tools",
                      "--agent", "narrow", "--allow", ""},
                     &said) == 0);
    std::string expected;
    for (const std::string& tool : writers_without()) {
        expected += tool + "\n";
    }
    CHECK(said == expected);
}

TEST_CASE("complete's --allow and --deny follow its suite's pin; the session verbs keep the rest",
          "[commands][completion][sources][permissions][CLI-M36]") {
    // `complete` runs once, so the suite's toolset pin on its backend is
    // fixed: its --allow and --deny refuse a writer outside it, and Tab
    // offered all six (2026-11-22). A session verb checks its flags against
    // the unpinned registry, since `/suite` and `/model` can move the pin
    // mid-session -- so its offer stays whole. A config deny narrows none of
    // them: the session still asks.
    const GrantHome grant{true};
    const std::vector<std::string> notes{"delete_note", "write_note"};
    for (const std::string flag : {"--allow", "--deny"}) {
        for (const std::vector<std::string>& line :
             std::vector<std::vector<std::string>>{{"-m", "helper"}, {"--model", "helper"}, {}}) {
            INFO("complete " << (line.empty() ? "" : line.front() + " helper ") << flag);
            std::vector<std::string> words{"complete"};
            words.insert(words.end(), line.begin(), line.end());
            words.emplace_back("--tools");
            words.emplace_back(flag);
            CHECK(tools_of(grant.offer(words).candidates) == notes);
            for (const std::string& tool : writers_without({"delete_note", "write_note"})) {
                INFO(tool);
                std::vector<std::string> args(words);
                args.push_back(tool);
                args.emplace_back("hi");
                std::string said;
                CHECK(grant.run(args, &said) == 1);
                CHECK(said.find(flag + ": '" + tool + "' is not a tool this chat asks about") !=
                      std::string::npos);
            }
        }
        // A backend outside the suite lifts the pin; a config-denied writer
        // is offered, and runs.
        INFO("complete -m m " << flag);
        CHECK(tools_of(grant.offer({"complete", "-m", "m", "--tools", flag}).candidates) ==
              writers_without());
        std::string said;
        CHECK(grant.run({"complete", "-m", "m", "--tools", flag, "write_file", "hi"}, &said) == 0);
        // The session verbs keep the unpinned list, as they take it.
        CHECK(tools_of(grant.offer({"chat", "--suite", "pinned", "-m", "helper", "--tools", flag})
                           .candidates) == writers_without());
    }
    // Under --all-backends every backend runs under its own pin: offered is
    // what each of them takes, so no run refuses it.
    const std::vector<std::string> every =
        tools_of(grant.offer({"complete", "--all-backends", "--tools", "--allow"}).candidates);
    CHECK(every == notes);
    for (const std::string& tool : writers_without()) {
        INFO("complete --all-backends --allow " << tool);
        std::string said;
        CHECK(grant.run({"complete", "--all-backends", "--tools", "--allow", tool, "hi"}, &said) ==
              0);
        CHECK((said.find("is not a tool this chat asks about") == std::string::npos) ==
              has(every, tool));
    }
    std::string said;
    CHECK(run_apogee_fed({"--config", grant.path.string(), "chat", "--suite", "pinned", "-m",
                          "helper", "--tools", "--deny", "edit_file"},
                         "", &said) == 0);
    INFO(said);
}

TEST_CASE("deny offers each host the gate lists, once and canonical, as the verb takes it",
          "[commands][completion][sources][permissions][outbound][CLI-M36]") {
    // `--deny` takes a website too -- the one way to refuse, for a session, a
    // host the config lets through -- and Tab offered none (2026-11-22). The
    // raw list would offer what --deny refuses (a URL) and a host as
    // written rather than as it is kept. So each listed host `name_gated`
    // reads as a website is offered by its canonical name, once.
    const GrantHome grant;
    const std::vector<std::string> hosts{"127.0.0.1", "docs.python.org", "example.com", "my_host",
                                         "side_door"};
    for (const std::string verb : {"chat", "execute", "acp", "tui", "complete"}) {
        INFO(verb);
        const std::vector<std::string> offered =
            grant.offer({verb, "--tools", "--deny"}).candidates;
        CHECK(tools_of(offered) == writers_without());
        CHECK(tools_of(offered, false) == hosts);
    }
    // The in-shell sessions bind the same table on an app of their own.
    for (const c::SessionMode mode : {c::SessionMode::Chat, c::SessionMode::Execute}) {
        CLI::App app;
        c::bind_session_flags(app, std::make_shared<c::SessionFlags>(), mode);
        const std::vector<std::string> offered =
            c::complete_words({.words = {"--tools", "--deny"}, .current = ""}, grant.config,
                              c::specs_from_app(app), c::default_completion_sources())
                .candidates;
        CHECK(tools_of(offered, false) == hosts);
    }

    // The verb, both ways: each offered host is taken; each listed entry
    // left out, refused.
    for (const std::string& host : hosts) {
        INFO(host);
        std::string said;
        CHECK(grant.run({"complete", "--tools", "--deny", host, "hi"}, &said) == 0);
        // Denied, it is refused though the config lists it.
        const auto approvals = std::make_shared<c::SessionApprovals>();
        REQUIRE(c::seed_approvals(*approvals, c::PermissionPresets{.deny = {host}},
                                  writers_without(), c::listed_hosts(grant.config))
                    .refused.empty());
        const apogee::agent::GateRequest reach{"fetch_url", host, "", true};
        CHECK(c::make_permission_checker(grant.config, nullptr)(reach) ==
              apogee::agent::Permission::Allow);
        CHECK(c::make_permission_checker(grant.config, approvals)(reach) ==
              apogee::agent::Permission::Deny);
    }
    // A URL is no website's name: Tab never offers it, since the verb
    // refuses it. (`my_host` and `side_door.`'s `side_door`, shaped like
    // tools, are offered and taken since CLI-M39: the config lists them.)
    for (const std::string listed : {"https://not-a-host.example/path"}) {
        INFO(listed);
        std::string said;
        CHECK(grant.run({"complete", "--tools", "--deny", listed, "hi"}, &said) == 1);
        CHECK(said.find("--deny: '" + listed + "' is not a tool this chat asks about") !=
              std::string::npos);
    }

    // Any other host is typed, under a hint that names both; --allow stays
    // tools-only (26o), and --allow-host free text.
    const c::Completion typed = grant.offer({"chat", "--tools", "--deny"}, "wiki.internal");
    CHECK(typed.candidates.empty());
    CHECK(typed.hint.starts_with("--deny TOOL_OR_WEBSITE: Refuse a tool or website"));
    CHECK(tools_of(grant.offer({"chat", "--tools", "--allow"}).candidates, false).empty());
    const c::Completion free = grant.offer({"chat", "--tools", "--allow-host"});
    CHECK(free.candidates.empty());
    CHECK(free.hint.starts_with("--allow-host TEXT"));
}

TEST_CASE("delete-allowed-host offers each entry it removes, by its own match, once",
          "[commands][completion][sources][permissions][config][CLI-M36][CLI-M40]") {
    // The raw list offered `Example.COM.` as written and could offer a host
    // twice (CLI-M36). Now each entry is offered as the verb's own match
    // takes it (CLI-M40): a host canonical, once -- `my_host` among them --
    // and a malformed entry as written, which the verb now removes; and
    // each one offered is removed.
    const GrantHome grant;
    const std::vector<std::string> offered =
        grant.offer({"config", "delete-allowed-host"}).candidates;
    CHECK(offered == std::vector<std::string>{"docs.python.org", "example.com",
                                              "https://not-a-host.example/path", "my_host",
                                              "side_door"});
    for (const std::string& host : offered) {
        INFO(host);
        std::string said;
        CHECK(grant.run({"config", "delete-allowed-host", host}, &said) == 0);
    }
    CHECK(apogee::harness::load_config(grant.path).tools.allowed_hosts.empty());
    const apogee::harness::Config left = apogee::harness::load_config(grant.path);
    c::CompletionContext context;
    context.config = &left;
    const c::NameList none = c::list_names(c::kAllowedHostValue, context);
    CHECK(none.names.empty());
    CHECK(none.none == "no allowed hosts yet -- 'apogee config add-allowed-host'");
    // Only an empty entry left: nothing a shell can insert is offered, and
    // the hint says why rather than that the list is empty.
    apogee::harness::Config empty_entry;
    empty_entry.tools.allowed_hosts = {""};
    context.config = &empty_entry;
    const c::NameList blank = c::list_names(c::kAllowedHostValue, context);
    CHECK(blank.names.empty());
    CHECK(blank.none.find("each one left is empty") != std::string::npos);
}

TEST_CASE("where no program can start, no grant or deny kind offers run_command",
          "[commands][completion][sources][permissions][57k][CLI-M36]") {
    const GrantHome grant;
    const auto names = [&](std::string_view kind, std::vector<std::string> command, bool programs) {
        c::CompletionContext context;
        context.config = &grant.config;
        context.command = std::move(command);
        context.child_processes = programs;
        return c::list_names(kind, context).names;
    };
    for (const auto& [kind, command] :
         std::vector<std::pair<std::string_view, std::vector<std::string>>>{
             {c::kOfferedToolValue, {"complete"}},
             {c::kOfferedToolValue, {"chat"}},
             {c::kToolOrWebsiteValue, {"complete"}},
             {c::kToolOrWebsiteValue, {"chat"}},
             {c::kTaskGrantToolValue, {"task", "run"}}}) {
        INFO(kind << " on " << command.back());
        CHECK_FALSE(has(names(kind, command, false), "run_command"));
        CHECK(has(names(kind, command, true), "run_command"));
    }
}

TEST_CASE("each flag that takes less than its neighbours declares its own kind",
          "[commands][completion][sources][names]") {
    // ADR 0007's offer-is-a-contract rule, at the declaration: the narrower
    // kinds above mean nothing unless the arguments that take less declare
    // them -- and the ones that take more keep the wider kind.
    const c::CommandSpec tree = c::specs_from_app(c::RootCommand{c::default_registry()}.app());
    const auto node = [&](const std::vector<std::string>& path) {
        const c::CommandSpec* at = &tree;
        for (const std::string& name : path) {
            const auto next = std::ranges::find(at->subcommands, name, &c::CommandSpec::name);
            REQUIRE(next != at->subcommands.end());
            at = &*next;
        }
        return at;
    };
    const auto flag_kind = [](const c::CommandSpec& spec, const std::string& flag) {
        const auto value = spec.values.find(flag);
        REQUIRE(value != spec.values.end());
        return value->second.source;
    };
    const auto first_positional_kind = [](const c::CommandSpec* spec) {
        REQUIRE_FALSE(spec->positionals.empty());
        return spec->positionals.front().source;
    };

    // Chat-style --allow takes a tool the session offers; --deny that or a
    // website the gate lists (CLI-M36).
    for (const std::string verb : {"chat", "execute", "acp", "tui", "complete"}) {
        INFO(verb);
        const c::CommandSpec* spec = node({verb});
        CHECK(flag_kind(*spec, "--allow") == c::kOfferedToolValue);
        CHECK(flag_kind(*spec, "--deny") == c::kToolOrWebsiteValue);
    }
    // The in-shell sessions bind the same table on an app of their own.
    for (const c::SessionMode mode : {c::SessionMode::Chat, c::SessionMode::Execute}) {
        CLI::App app;
        c::bind_session_flags(app, std::make_shared<c::SessionFlags>(), mode);
        const c::CommandSpec spec = c::specs_from_app(app);
        CHECK(flag_kind(spec, "--allow") == c::kOfferedToolValue);
        CHECK(flag_kind(spec, "--deny") == c::kToolOrWebsiteValue);
    }
    // A task's grant is held to the task's own ceiling (CLI-M36).
    CHECK(flag_kind(*node({"task", "run"}), "--allow") == c::kTaskGrantToolValue);
    // A permissions: entry may name run_command on any host.
    CHECK(first_positional_kind(node({"config", "set-permission"})) == c::kToolValue);

    CHECK(first_positional_kind(node({"train", "pipeline", "resume"})) ==
          c::kResumablePipelineRunValue);
    CHECK(first_positional_kind(node({"train", "pipeline", "status"})) == c::kPipelineRunValue);
}

TEST_CASE("symphonies edit offers names, delete only config entries",
          "[commands][completion][sources][symphonies]") {
    // `edit` takes a starter, an entry or a spec file by name, never a path;
    // `delete` removes a config entry and refuses the rest.
    Home home;
    const std::filesystem::path config_path = home.home / "config" / "config.yaml";
    write_file(config_path,
               "backends:\n  a:\n    type: mock\nsymphonies:\n  mine:\n    stages:\n"
               "      - {name: one, role: chat, prompt: 'Say {{input}}'}\n");
    write_file(apogee::harness::symphonies_dir() / "filed.yaml",
               "stages:\n  - {name: one, role: chat, prompt: 'Say {{input}}'}\n");
    home.config = apogee::harness::load_config(config_path);

    const c::NameList named = home.names(c::kSymphonyNameValue);
    CHECK_FALSE(named.paths);
    CHECK(has(named.names, "mine"));
    CHECK(has(named.names, "filed"));
    CHECK(has(named.names, "summarize-verify"));
    CHECK(home.names(c::kSymphonyValue).paths);  // `show`, `play`: a path too

    const std::vector<std::string> entries = home.names(c::kSymphonyEntryValue).names;
    CHECK(entries == std::vector<std::string>{"mine"});
    // Every other name the catalog holds, delete refuses.
    for (const std::string& name : named.names) {
        if (has(entries, name)) {
            continue;
        }
        INFO(name);
        CHECK(run_apogee({"--config", config_path.string(), "symphonies", "delete", name}) == 1);
    }
    // An editor that changes nothing: each name is found, nothing written.
    // Where this build starts no child (Windows: run_foreground, like
    // start_child, has no implementation there yet) each name is still
    // found -- edit gets as far as the editor and says it cannot open one.
    const apogee::testing::EnvGuard editor{"EDITOR", "true"};
    const bool editors_run = apogee::platform::supports_child_processes();
    for (const std::string& name : named.names) {
        INFO(name);
        std::string said;
        const int status =
            run_apogee({"--config", config_path.string(), "symphonies", "edit", name}, &said);
        INFO(said);
        if (editors_run) {
            CHECK(status == 0);
            CHECK(said.find("no change") != std::string::npos);
        } else {
            CHECK(status == 1);
            CHECK(said.find("could not open the editor") != std::string::npos);
        }
    }
    for (const std::string& name : entries) {
        CHECK(run_apogee({"--config", config_path.string(), "symphonies", "delete", name}) == 0);
    }
}

TEST_CASE("create's --stage-* flags offer the stages the line makes, and create takes each",
          "[commands][completion][sources][symphonies]") {
    // APG-32: every `--stage`/`--play` before the cursor, by the verb's own
    // reading, in play order -- else `--from`'s stages, else the
    // skeleton's -- bare for `--stage-image`, with their `=` for a setting.
    Home home;
    const std::filesystem::path config_path = home.home / "config" / "config.yaml";
    write_file(config_path, "backends:\n  a:\n    type: mock\n");
    home.config = apogee::harness::load_config(config_path);
    const c::CommandSpec tree = c::specs_from_app(c::RootCommand{c::default_registry()}.app());
    const auto offer = [&](std::vector<std::string> words, const std::string& current = "") {
        words.insert(words.begin(), {"symphonies", "create", "shot"});
        return c::complete_words({.words = words, .current = current}, home.config, tree,
                                 c::default_completion_sources())
            .candidates;
    };
    const std::vector<std::string> line{
        "--input-image",        "--stage", "audit:vision:See {{input}}", "--play",
        "sum:summarize-verify", "--stage", "fix:chat:a: b {{audit}}"};
    std::vector<std::string> with = line;
    with.emplace_back("--stage-image");
    CHECK(offer(with) == std::vector<std::string>{"audit", "sum", "fix"});
    CHECK(offer(with, "f") == std::vector<std::string>{"fix"});
    with.back() = "--stage-answer-tokens";
    CHECK(offer(with) == std::vector<std::string>{"audit=", "sum=", "fix="});
    with.back() = "--stage-brief-tokens";
    CHECK(offer(with, "a") == std::vector<std::string>{"audit="});
    with.back() = "--stage-schema";
    CHECK(offer(with) == std::vector<std::string>{"audit=", "sum=", "fix="});
    CHECK(offer({"--from", "summarize-verify", "--stage-image"}) ==
          std::vector<std::string>{"summarize", "verify"});
    CHECK(offer({"--stage-image"}) == std::vector<std::string>{"answer"});
    // A value the verb would refuse names no stage.
    CHECK(offer({"--stage", "nocolons", "--stage-image"}) == std::vector<std::string>{"answer"});
    const std::vector<std::string> flags = offer({}, "--stage-");
    for (const std::string_view flag :
         {"--stage-image", "--stage-answer-tokens", "--stage-brief-tokens", "--stage-schema"}) {
        INFO(flag);
        CHECK(std::ranges::find(flags, flag) != flags.end());
    }

    // The offer is a contract: create takes each name it offered.
    std::vector<std::string> args{"--config", config_path.string(), "symphonies", "create", "shot"};
    args.insert(args.end(), line.begin(), line.end());
    args.insert(args.end(), {"--stage-image", "audit", "--stage-answer-tokens", "fix=4000",
                             "--stage-brief-tokens", "audit=2000", "--stage-schema",
                             R"(fix={"type": "object"})"});
    std::string said;
    const int status = run_apogee(args, &said);
    INFO(said);
    REQUIRE(status == 0);
    const apogee::harness::Config written = apogee::harness::load_config(config_path);
    const apogee::harness::SymphonySpec* shot = written.find_symphony("shot");
    REQUIRE(shot != nullptr);
    REQUIRE(shot->stages.size() == 3);
    CHECK(shot->stages[0].image);
    CHECK(shot->stages[0].brief_tokens == 2000);
    CHECK(shot->stages[1].play == "summarize-verify");
    CHECK(shot->stages[2].answer_tokens == 4000);
    CHECK(shot->stages[2].schema == R"({"type": "object"})");
}

TEST_CASE("convert --type offers the precisions of the engine the line names",
          "[commands][completion][sources][models]") {
    // The parser takes both engines' precisions; the command, one engine's
    // -- the one `--mlx` chooses. Each offered word passes that check.
    const Home home;
    const std::vector<std::string> gguf = home.names(c::kConvertPrecisionValue).names;
    CHECK(gguf == apogee::training::converter_out_types());
    const std::vector<std::string> mlx =
        home.names(c::kConvertPrecisionValue, {}, {{"--mlx", ""}}).names;
    CHECK(mlx == apogee::training::mlx_precision_names());
    for (const std::string& name : mlx) {
        INFO(name);
        CHECK(apogee::training::find_mlx_precision(name) != nullptr);
    }
    CHECK_FALSE(has(gguf, "4bit"));
    CHECK_FALSE(has(mlx, "q8_0"));
}

TEST_CASE("the store's MLX models complete as its GGUFs do, by name, handle and backend",
          "[commands][completion][sources][mlx]") {
    // 27b's rows: a stored MLX model is a model, a set of weights, the model
    // file of a backend -- and, while none points at it, a new backend's name.
    Home home;
    const std::filesystem::path models = home.home / "models";
    const std::filesystem::path pulled =
        models / "mlx-community--Llama-3.2-1B-Instruct-4bit" / "mlx" / "aaaaaaaaaaaa";
    const std::filesystem::path converted = models / "org--m" / "mlx" / "bbbbbbbbbbbb";
    apogee::testing::write_mlx_model(pulled);
    apogee::testing::write_mlx_model(converted, {.bits = 8});
    const std::string pulled_handle = "mlx-community--Llama-3.2-1B-Instruct-4bit/mlx/aaaaaaaaaaaa";
    const std::string converted_handle = "org--m/mlx/bbbbbbbbbbbb";

    const std::vector<std::string> any = home.names(c::kModelValue).names;
    CHECK(has(any, "org--m"));
    CHECK(has(any, converted_handle));
    CHECK(has(any, pulled_handle));
    // `convert` reads SafeTensors and `quantize` GGUFs: neither offers MLX.
    CHECK_FALSE(has(home.names(c::kSnapshotValue).names, converted_handle));
    CHECK_FALSE(has(home.names(c::kGgufValue).names, converted_handle));
    const std::vector<std::string> info = home.names(c::kBackendOrWeightsValue).names;
    CHECK(has(info, converted_handle));
    CHECK(has(info, pulled_handle));

    // Nothing points at either: both are new names, as add-backend fills them.
    std::vector<std::string> fresh = home.names(c::kNewBackendValue).names;
    std::ranges::sort(fresh);
    CHECK(fresh == std::vector<std::string>{"Llama-3.2-1B-Instruct-4bit", "m-8bit"});

    // A backend over one: deletable by its name, and no longer a new name.
    apogee::harness::BackendConfig fast;
    fast.type = apogee::harness::BackendType::Mlx;
    fast.model_path = converted.string() + "/";
    home.config.backends["fast"] = fast;
    const std::vector<std::string> deletable = home.names(c::kModelOrBackendValue).names;
    CHECK(has(deletable, "fast"));
    CHECK(has(deletable, converted_handle));
    CHECK_FALSE(has(deletable, "claude"));
    CHECK(home.names(c::kNewBackendValue).names ==
          std::vector<std::string>{"Llama-3.2-1B-Instruct-4bit"});

    // The offer is the contract: what delete and info are offered, they take.
    const apogee::models::StoreRoots roots = apogee::models::StoreRoots::at(models);
    for (const std::string& name : deletable) {
        INFO(name);
        CHECK(c::plan_delete(roots, home.config, name).ok);
    }
    const std::filesystem::path config_path = home.home / "config" / "config.yaml";
    write_file(config_path, "backends:\n  claude:\n    type: anthropic\n    model: x\n");
    for (const std::string& name : {pulled_handle, converted_handle}) {
        INFO(name);
        CHECK(run_apogee({"--config", config_path.string(), "models", "info", name, "-q"}) == 0);
    }
    for (const std::string name : {"Llama-3.2-1B-Instruct-4bit", "m-8bit"}) {
        INFO(name);
        std::string said;
        CHECK(run_apogee({"--config", config_path.string(), "config", "add-backend", name},
                         &said) == 0);
        CHECK(said.find("filled from the store") != std::string::npos);
    }
}

TEST_CASE(
    "set-backend --draft offers the store's drafters that pair with the entry on the line, "
    "and each is taken",
    "[commands][completion][sources][mlx][drafter]") {
    // 53i: what `config set-backend <name> --draft` is offered is asked as
    // the editor asks it -- the pairing and mlx-vlm's word -- so nothing
    // offered is refused, and every drafter it takes is offered.
    Home home;
    const std::filesystem::path models = home.home / "models";
    const auto mlx = [&models](const std::string& model, const char* config, const char* kind,
                               const std::string& bases) {
        const std::filesystem::path dir = models / model / "mlx" / "aaaaaaaaaaaa";
        apogee::testing::write_mlx_model(dir, {.bits = 0});
        write_file(dir / "config.json", config);
        write_file(dir / "apogee-snapshot.json",
                   std::string{R"({"ref": "r", "source": "convert", "files": [], "kind": ")"} +
                       kind + "\"" + (bases.empty() ? "" : R"(, "bases": [")" + bases + "\"]") +
                       "}");
        return dir;
    };
    const std::filesystem::path base =
        mlx("Gemma4-E4B-Instruct", apogee::testing::kGemma4BaseE4BConfig, "vision", "");
    (void)mlx("Gemma4-12B-Instruct", apogee::testing::kGemma4Base12BConfig, "vision", "");
    (void)mlx("Gemma4-E4B-Assistant", apogee::testing::kGemma4AssistantE4BConfig, "drafter",
              "Gemma4-E4B-Instruct");
    (void)mlx("Gemma4-12B-Assistant", apogee::testing::kGemma4Assistant12BConfig, "drafter",
              "Gemma4-12B-Instruct");
    // mlx-vlm in the environment, drafting Gemma 4's assistant alone.
    const std::filesystem::path vlm =
        home.home / "training" / "venv" / "lib" / "python3.99" / "site-packages" / "mlx_vlm";
    write_file(vlm / "__init__.py", "");
    write_file(vlm / "speculative" / "drafters" / "gemma4_assistant" / "__init__.py",
               "class Model:\n    pass\n");
    apogee::harness::BackendConfig e4b;
    e4b.type = apogee::harness::BackendType::Mlx;
    e4b.model_path = base.string();
    home.config.backends["e4b"] = e4b;

    const c::NameList offered = home.names(c::kDrafterValue, {"e4b"});
    CHECK(offered.names == std::vector<std::string>{"Gemma4-E4B-Assistant/mlx/aaaaaaaaaaaa"});
    CHECK(offered.paths);
    // Nothing named, or nothing beside it: said, never a guess.
    CHECK(home.names(c::kDrafterValue).names.empty());
    CHECK(home.names(c::kDrafterValue).none.find("name an mlx backend") != std::string::npos);
    // The 12B's base, whose drafter this mlx-vlm does not draft: none offered.
    const c::NameList twelve = home.names(
        c::kDrafterValue, {"e4b"},
        {{"--model-path", (models / "Gemma4-12B-Instruct" / "mlx" / "aaaaaaaaaaaa").string()}});
    CHECK(twelve.names.empty());
    CHECK(twelve.none.find("no stored drafter pairs with") != std::string::npos);

    // The offer is the contract: set-backend takes it, by its handle.
    const std::filesystem::path config_path = home.home / "config" / "config.yaml";
    write_file(config_path,
               "backends:\n  e4b:\n    type: mlx\n    model_path: " + base.string() + "\n");
    std::string said;
    CHECK(run_apogee({"--config", config_path.string(), "config", "set-backend", "e4b", "--draft",
                      offered.names.front()},
                     &said) == 0);
    INFO(said);
    CHECK(said.find("set draft; drafter " +
                    (models / "Gemma4-E4B-Assistant" / "mlx" / "aaaaaaaaaaaa").string() +
                    " beside " + base.string()) != std::string::npos);

    // `models convert <a draft head>` is offered what it takes: MLX's
    // precisions, no --model-type and no registration levels.
    const std::string head = "Gemma4-E4B-Assistant/safetensors/bbbbbbbbbbbb";
    apogee::testing::write_mlx_model(models / head, {.bits = 0, .format = "pt"});
    write_file(models / head / "config.json", apogee::testing::kGemma4AssistantE4BConfig);
    CHECK(home.names(c::kConvertPrecisionValue, {head}).names ==
          apogee::training::mlx_precision_names());
    CHECK(home.names(c::kMlxModelTypeValue, {head}).names.empty());
    CHECK(home.names(c::kMlxModelTypeValue, {head}).none.find("--model-type does not apply") !=
          std::string::npos);
    CHECK(home.names(c::kRegisterLevelValue, {head}, {{"--mlx", ""}}).names.empty());
    // A model of its own is offered as before.
    CHECK_FALSE(
        home.names(c::kRegisterLevelValue, {"Gemma4-E4B-Instruct"}, {{"--mlx", ""}}).names.empty());
}

TEST_CASE("chats complete newest first, the store by format then name, the rest in the one order",
          "[commands][completion][sources][order]") {
    // The per-kind treatment table (45a).
    const Home home;
    apogee::logger::Session older;
    older.chat_id = "20260101-000000-aaaa";
    older.custom_name = "alpha";
    older.backend = "claude";
    apogee::logger::save(older);
    apogee::logger::Session newer;
    newer.chat_id = "20260102-000000-zzzz";
    newer.custom_name = "Zed";
    newer.backend = "claude";
    apogee::logger::save(newer);
    // Chats: the saved order -- never alphabetical, where `alpha` would lead.
    const c::Completion chats =
        c::complete_words({.words = {"chat", "--resume"}, .current = ""}, home.config,
                          c::specs_from_app(c::RootCommand{c::default_registry()}.app()),
                          c::default_completion_sources());
    const std::vector<apogee::logger::Session> saved = apogee::logger::list_sessions();
    REQUIRE(saved.size() == 2);
    std::vector<std::string> expected;
    for (const apogee::logger::Session& session : saved) {
        expected.push_back(session.chat_id);
        expected.push_back(session.custom_name);
    }
    CHECK(chats.candidates == expected);

    // The store: SafeTensors, then GGUF; within each, case-insensitively.
    const std::filesystem::path models = home.home / "models";
    write_file(models / "org--Zeta" / "gguf" / "111111111111" / "z.gguf");
    write_file(models / "org--alpha" / "gguf" / "222222222222" / "a.gguf");
    write_file(models / "org--Mid" / "safetensors" / "333333333333" / "config.json", "{}");
    write_file(models / "org--Mid" / "safetensors" / "333333333333" / "model.safetensors");
    const c::NameList store = home.names(c::kModelValue);
    CHECK(store.as_listed);
    CHECK(store.names == std::vector<std::string>{"org--Mid", "org--Mid/safetensors/333333333333",
                                                  "org--alpha", "org--alpha/gguf/222222222222",
                                                  "org--Zeta", "org--Zeta/gguf/111111111111"});

    // Everything else in the one order: case-insensitive, `Llama` by its letter.
    std::vector<std::string> names{"qwen", "Llama", "glm", "Gemma", "alpha"};
    c::order_names(names);
    CHECK(names == std::vector<std::string>{"alpha", "Gemma", "glm", "Llama", "qwen"});
}

// ---- CLI-M64: --mcp-serve offers only what its verb takes -------------------

namespace {

/// CLI-M64's home, the docs pass's probes of 2026-11-28 widened: a mock that
/// chats (`local`, the default) and one whose script bills (`billed`); an
/// embedder that bills nothing (`embed`) and one that bills (`paid`); an
/// `openai` entry with a test key in the environment, built and never sent;
/// a llamacpp entry with no model file (`nopath`, which cannot be built) and
/// one whose file is not there (`gguf`, built without reading it);
/// collections under no pin (`notes`), pinned lexical (`pinned`) and on
/// their own embedder (`own`); a named graph with a source tree (`shop`)
/// and one over a collection alone (`talk`). `embedder` is the embedding
/// role, none when empty -- so `notes` falls back to `local`, which cannot
/// embed.
struct ServedHome {
    Home home;
    std::filesystem::path path = home.home / "config" / "config.yaml";
    std::filesystem::path paid = home.home / "paid.json";
    std::filesystem::path project = home.home / "project";
    std::filesystem::path docs = home.home / "docs";
    apogee::testing::EnvGuard key{"APOGEE_M64_OPENAI_KEY", "sk-test-m64-never-sent"};
    apogee::harness::Config config;

    ServedHome() {
        write_file(paid, R"({"metered": true, "turns": [{"text": "paid"}]})");
        write_file(project / "app.py", "def checkout():\n    return 5\n");
        write_file(docs / "paint.md", "The painter mixed ultramarine pigment with oil.\n");
        write({});
    }

    void write(std::string_view embedder) {
        std::string yaml = "models:\n  default: local\n";
        if (!embedder.empty()) {
            yaml += "  default_embedding: " + std::string{embedder} + "\n";
        }
        yaml +=
            "backends:\n"
            "  local:\n    type: mock\n    model: mock-1\n"
            "  embed:\n    type: mock\n    embedding_model: mock-space\n"
            "  paid:\n    type: mock\n    embedding_model: paid-space\n    model_path: " +
            paid.string() +
            "\n"
            "  billed:\n    type: mock\n    model: mock-2\n    model_path: " +
            paid.string() +
            "\n"
            "  cloud:\n    type: openai\n    model: gpt-4o\n"
            "    api_key: ${APOGEE_M64_OPENAI_KEY}\n"
            "  nopath:\n    type: llamacpp\n"
            "  gguf:\n    type: llamacpp\n    model_path: " +
            (home.home / "models" / "absent.gguf").string() +
            "\n"
            "embeddings:\n"
            "  notes:\n    chunk_size: 512\n"
            "  pinned:\n    retriever: lexical\n"
            "  own:\n    backend: embed\n"
            "graphs:\n"
            "  shop:\n    sources:\n      - " +
            project.string() +  // native, `\` on Windows: found as listed (CLI-M66)
            "\n"
            "  talk:\n    collections: [notes]\n";
        write_file(path, yaml);
        config = apogee::harness::parse_config(yaml, path.string());
    }

    /// What Tab says after `words` -- the real `__complete` verb, run in
    /// process against this config as a stub asks it (the directive
    /// protocol, the cursor at a fresh word).
    struct Tab {
        std::vector<std::string> candidates;
        std::string hint;
    };

    [[nodiscard]] Tab tab(std::vector<std::string> words) const {
        const apogee::testing::EnvGuard protocol{"APOGEE_COMPLETION_PROTOCOL", "2"};
        words.insert(words.begin(), {"--config", path.string(), "__complete"});
        words.emplace_back("");
        std::string said;
        REQUIRE(run_apogee(words, &said) == 0);
        Tab got;
        std::istringstream lines{said};
        std::string directive;
        std::getline(lines, directive);
        if (directive.starts_with(":hint ")) {
            got.hint = directive.substr(6);
        } else {
            REQUIRE(directive == ":values");
            for (std::string line; std::getline(lines, line);) {
                got.candidates.push_back(line);
            }
        }
        return got;
    }

    /// `apogee --config <this config> <args>`.
    int run(std::vector<std::string> args, std::string* said) const {
        args.insert(args.begin(), {"--config", path.string()});
        return run_apogee(args, said);
    }

    [[nodiscard]] std::string text() const {
        std::ifstream in{path, std::ios::binary};
        return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
    }
};

/// `words` joined, for a case's INFO.
[[nodiscard]] std::string joined_line(const std::vector<std::string>& words) {
    std::string out;
    for (const std::string& word : words) {
        out += (out.empty() ? "" : " ") + (word.empty() ? std::string{"\"\""} : word);
    }
    return out;
}

/// `line` with `@source` and `@paid` -- anywhere in a word -- as `served`'s
/// project folder and billed script.
[[nodiscard]] std::vector<std::string> placed(std::vector<std::string> line,
                                              const ServedHome& served) {
    for (std::string& word : line) {
        for (const auto& [token, path] :
             {std::pair<std::string, std::string>{"@source", served.project.string()},
              std::pair<std::string, std::string>{"@paid", served.paid.string()}}) {
            if (const std::size_t at = word.find(token); at != std::string::npos) {
                word.replace(at, token.size(), path);
            }
        }
    }
    return line;
}

/// The hint for a kind whose offer is empty ends with the source's `none`.
void check_hint_says(const std::string& hint, const std::string& none) {
    INFO(hint);
    CHECK(hint.ends_with(" -- " + none));
}

}  // namespace

TEST_CASE("graph build --mcp-serve offers update only where the verb lists it",
          "[commands][completion][sources][mcp-serve][graph][CLI-M64]") {
    // `graph build notes --mcp-serve <TAB>` offered `update` on a collection,
    // and the verb refused it (the docs pass's probe, 2026-11-28). Now the
    // offer is the verb's own rules, `graph_build_refusal`, over the name
    // the line gives and whether it gives `--source` -- each case held three
    // ways: the offer and its hint; the rule called directly; and each value
    // run as the verb, the one left out refused with nothing written, the
    // one offered taken.
    struct Case {
        std::vector<std::string> line;
        std::string name{};
        bool offered = false;
        std::string says{};
    };

    const std::vector<Case> cases{
        // A collection lists ingest, through embed ingest.
        {.line = {"notes"}, .name = "notes", .says = "'notes' is a collection -- a named graph"},
        {.line = {"--graph", "notes"},
         .name = "notes",
         .says = "'notes' is a collection -- a named graph"},
        {.line = {"notes", "--source", "@source"},
         .name = "notes",
         .says = "'notes' is a collection -- a source tree builds into a named graph"},
        // A named graph with a source tree lists update.
        {.line = {"shop"}, .name = "shop", .offered = true},
        // A graph with no tree, or a name nothing holds, needs --source.
        {.line = {"talk"},
         .name = "talk",
         .says = "graph 'talk' has no source trees -- update re-parses them"},
        {.line = {"talk", "--source", "@source"}, .name = "talk", .offered = true},
        {.line = {"fresh"},
         .name = "fresh",
         .says = "graph 'fresh' has no source trees -- update re-parses them"},
        {.line = {"--graph", "fresh", "--source", "@source"}, .name = "fresh", .offered = true},
        // A line naming no graph yet: the table's word, as before.
        {.line = {}, .offered = true},
        {.line = {"--source", "@source"}, .offered = true},
    };
    for (const Case& listed : cases) {
        INFO("graph build " << joined_line(listed.line) << " --mcp-serve <TAB>");
        const ServedHome served;  // a home of its own: nothing a case writes reaches the next
        const Case each{.line = placed(listed.line, served),
                        .name = listed.name,
                        .offered = listed.offered,
                        .says = listed.says};
        std::vector<std::string> words{"graph", "build"};
        words.insert(words.end(), each.line.begin(), each.line.end());
        words.emplace_back("--mcp-serve");
        const ServedHome::Tab got = served.tab(words);
        CHECK(got.candidates ==
              (each.offered ? std::vector<std::string>{"update"} : std::vector<std::string>{}));

        // The verb's own rule, called directly, says the same.
        const bool sources = std::ranges::find(each.line, "--source") != each.line.end();
        const std::string refused =
            each.name.empty() ? std::string{}
                              : c::graph_build_refusal(served.config, each.name, sources,
                                                       std::vector<std::string>{"update"});
        CHECK(refused.empty() == each.offered);
        if (!each.offered) {
            CHECK(refused.starts_with(each.says));
            check_hint_says(got.hint, refused);
        }

        // The verb: what was left out is refused in the hint's words, with
        // nothing written; what was offered runs (a line naming no graph yet
        // runs once it names one).
        std::vector<std::string> args{"graph", "build"};
        args.insert(args.end(), each.line.begin(), each.line.end());
        args.insert(args.end(), {"--mcp-serve", "update", "-q"});
        if (each.name.empty()) {
            args.emplace_back("shop");
        }
        const std::string before = served.text();
        std::string said;
        const int code = served.run(args, &said);
        INFO(said);
        if (each.offered) {
            CHECK(code == 0);
            CHECK(served.text().find("mcp_serve: [update]") != std::string::npos);
        } else {
            CHECK(code == 1);
            CHECK(said.find(refused) != std::string::npos);
            CHECK(served.text() == before);
            CHECK_FALSE(std::filesystem::exists(apogee::agentloop::graph_db_path(each.name)));
        }
    }
}

TEST_CASE("embed ingest --mcp-serve offers ingest only where the collection's embedder may serve",
          "[commands][completion][sources][mcp-serve][embed][CLI-M64]") {
    // `embed ingest notes <dir> --mcp-serve <TAB>` offered `ingest` where the
    // collection's embedder could not be asked, and the verb refused it
    // (2026-11-28). Now the offer asks the verb's own question of the
    // collection as the run leaves it: the write `embed ingest` plans
    // (`ingest_write`, through `plan_collection_write`), then its embedder's
    // word through `collection_embedder_probe` (`ingest_embedder_answer`).
    struct Case {
        std::vector<std::string> line;
        std::string embedder{};
        bool offered = false;
        std::string says{};
    };

    const std::vector<Case> cases{
        // No embedder can be asked: `local`, the role's fallback, cannot embed.
        {.line = {"notes"},
         .says = "whether its embedder bills each call could not be asked (backend 'local' "
                 "cannot embed)"},
        // One local and unmetered by its word; one that bills.
        {.line = {"notes"}, .embedder = "embed", .offered = true},
        {.line = {"notes"}, .embedder = "paid", .says = "its embedder 'paid' bills each call"},
        // Pinned lexical, it embeds nothing; on its own embedder, the role
        // does not reach it.
        {.line = {"pinned"}, .offered = true},
        {.line = {"own"}, .embedder = "paid", .offered = true},
        // A new name: the entry the registration would write, under the role.
        {.line = {"fresh"}, .embedder = "embed", .offered = true},
        {.line = {"fresh"}, .embedder = "paid", .says = "its embedder 'paid' bills each call"},
        {.line = {"fresh"}, .says = "could not be asked (backend 'local' cannot embed)"},
        // The run's chunking shapes the entry, never its embedder.
        {.line = {"fresh", "--chunk-size", "256"}, .embedder = "embed", .offered = true},
        // `--retriever lexical` is this run's flag and no part of the entry
        // the served refresh runs under, so the verb asks the entry's
        // embedder all the same (ruled 2026-11-28; the ticket assumed the
        // flag shaped a new entry).
        {.line = {"fresh", "--retriever", "lexical"},
         .says = "could not be asked (backend 'local' cannot embed)"},
        // A name the read rule refuses: the plan's own words.
        {.line = {"../out"}, .says = "'../out' is not a plain collection name"},
    };
    for (const Case& each : cases) {
        INFO("embed ingest " << joined_line(each.line) << " <dir> --mcp-serve <TAB>, "
                             << (each.embedder.empty() ? "no embedding role"
                                                       : "embedding role " + each.embedder));
        ServedHome served;  // a home of its own: no store a case writes reaches the next
        served.write(each.embedder);
        const std::string& name = each.line.front();
        std::vector<std::string> words{"embed", "ingest", name, served.docs.string()};
        words.insert(words.end(), each.line.begin() + 1, each.line.end());
        words.emplace_back("--mcp-serve");
        const ServedHome::Tab got = served.tab(words);
        CHECK(got.candidates ==
              (each.offered ? std::vector<std::string>{"ingest"} : std::vector<std::string>{}));

        // The verb's own question, asked directly: the plan, then the
        // embedder's word on the collection as the run leaves it.
        const auto size = std::ranges::find(each.line, "--chunk-size");
        const c::CollectionWrite write = c::ingest_write(
            name, &served.config, served.path,
            c::ingest_chunking(served.config.find_embedding(name),
                               size == each.line.end()
                                   ? std::nullopt
                                   : std::optional<std::size_t>{std::stoul(*(size + 1))},
                               std::nullopt));
        const c::CollectionWritePlan plan = c::plan_collection_write(write);
        std::string refused = plan.refused() ? plan.words : std::string{};
        if (refused.empty()) {
            const c::CollectionEmbedderAnswer answer = c::ingest_embedder_answer(
                served.config, write, c::collection_embedder_probe(served.path));
            if (!answer.eligible()) {
                refused = apogee::harness::mcp_serve_collection_ineligible(
                    name, answer.embedder, answer.metered, answer.unknown);
            }
        }
        CHECK(refused.empty() == each.offered);
        if (!each.offered) {
            CHECK(refused.find(each.says) != std::string::npos);
            check_hint_says(got.hint, refused);
        }

        // The verb: left out, refused in the hint's words with nothing
        // ingested or edited; offered, taken and listed.
        std::vector<std::string> args{"embed", "ingest", name, served.docs.string()};
        args.insert(args.end(), each.line.begin() + 1, each.line.end());
        args.insert(args.end(), {"--mcp-serve", "ingest", "-q"});
        const std::string before = served.text();
        const bool stored = name != "../out" && std::filesystem::exists(c::collection_path(name));
        std::string said;
        const int code = served.run(args, &said);
        INFO(said);
        if (each.offered) {
            CHECK(code == 0);
            CHECK(said.find("lists ingest under mcp_serve") != std::string::npos);
        } else {
            CHECK(code == 1);
            CHECK(said.find(refused) != std::string::npos);
            CHECK(served.text() == before);
            if (name != "../out") {
                CHECK(std::filesystem::exists(c::collection_path(name)) == stored);
            }
        }
    }

    // A line naming no collection yet offers the table's word.
    const ServedHome served;
    CHECK(served.tab({"embed", "ingest", "--mcp-serve"}).candidates ==
          std::vector<std::string>{"ingest"});
}

TEST_CASE(
    "config set-backend --mcp-serve offers complete only where the entry's provider may serve",
    "[commands][completion][sources][mcp-serve][set-backend][CLI-M64]") {
    // `config set-backend paid --mcp-serve <TAB>` offered `complete` on an
    // OpenAI backend, and 54b's spend rule refused it (2026-11-28). Now the
    // offer is that rule, `backend_serve_refusal`, asked of the entry as the
    // line's field flags before the cursor leave it (`backend_as_edited`),
    // its one provider built through `provider_metered_probe`.
    struct Case {
        std::vector<std::string> line;
        bool offered = false;
        std::string says{};
        std::string verb_says{};
    };

    // A build without llama.cpp (CI's unit-test rows, -DAPOGEE_ENABLE_LLAMA=OFF)
    // cannot build a llama.cpp provider at all, so it cannot say the entry is
    // unbilled: there the verb refuses `complete`, and the offer leaves it out.
    const bool llama = apogee::backends::llama_available();
    const std::vector<Case> cases{
        // A mock that bills nothing, and one whose script bills.
        {.line = {"local"}, .offered = true},
        {.line = {"billed"},
         .says = "'billed' cannot serve complete: its provider bills each call"},
        // A cloud API bills; a provider that cannot be built cannot say.
        {.line = {"cloud"}, .says = "'cloud' cannot serve complete: its provider bills each call"},
        {.line = {"nopath"},
         .says = "whether its provider bills each call could not be asked (nopath: no model_path "
                 "configured"},
        // A llama.cpp entry is built without its weights: a file that is not
        // there is no reason to refuse -- where the build has llama.cpp.
        {.line = {"gguf"},
         .offered = llama,
         .says = llama ? ""
                       : "whether its provider bills each call could not be asked (gguf: "
                         "this build has no local inference"},
        // A name the config does not hold: the rule cannot ask it.
        {.line = {"nobody"},
         .says = "could not be asked (no backend of that name is configured)",
         .verb_says = "no backend named 'nobody'"},
        // The entry as the line's other flags leave it.
        {.line = {"local", "--model-path", "@paid"},
         .says = "'local' cannot serve complete: its provider bills each call"},
        {.line = {"local", "--model-path=@paid"},
         .says = "'local' cannot serve complete: its provider bills each call"},
        {.line = {"billed", "--model-path", ""}, .offered = true},
        {.line = {"gguf", "--type", "mock", "--model-path", ""}, .offered = true},
        {.line = {"local", "--type", "llamacpp"},
         .says = "could not be asked (local: no model_path configured"},
        // A line naming no backend yet: the table's word, as before.
        {.line = {}, .offered = true},
    };
    for (const Case& listed : cases) {
        INFO("config set-backend " << joined_line(listed.line) << " --mcp-serve <TAB>");
        const ServedHome served;  // a home of its own: no edit a case lands reaches the next
        const Case each{.line = placed(listed.line, served),
                        .offered = listed.offered,
                        .says = listed.says,
                        .verb_says = listed.verb_says};
        std::vector<std::string> words{"config", "set-backend"};
        words.insert(words.end(), each.line.begin(), each.line.end());
        words.emplace_back("--mcp-serve");
        const ServedHome::Tab got = served.tab(words);
        CHECK(got.candidates ==
              (each.offered ? std::vector<std::string>{"complete"} : std::vector<std::string>{}));
        if (each.line.empty()) {
            continue;  // nothing to run until a backend is named
        }

        // The rule `set_backend_fields` refuses by, asked directly of the
        // entry the edit would leave.
        const std::string& name = each.line.front();
        std::vector<c::BackendFieldEdit> edits;
        for (std::size_t i = 1; i < each.line.size(); ++i) {
            std::string flag = each.line[i];
            std::string value;
            if (const std::size_t equals = flag.find('='); equals != std::string::npos) {
                value = flag.substr(equals + 1);
                flag.resize(equals);
            } else {
                value = each.line[++i];
            }
            std::string field = flag.substr(2);
            std::ranges::replace(field, '-', '_');
            edits.push_back({.field = field, .value = value});
        }
        const std::string refused =
            c::backend_serve_refusal(c::backend_as_edited(served.text(), name, edits), name,
                                     {"complete"}, c::provider_metered_probe(served.path));
        CHECK(refused.empty() == each.offered);
        if (!each.offered) {
            CHECK(refused.find(each.says) != std::string::npos);
            check_hint_says(got.hint, refused);
        }

        // The verb: left out, refused with nothing edited; offered, written.
        std::vector<std::string> args{"config", "set-backend"};
        args.insert(args.end(), each.line.begin(), each.line.end());
        args.insert(args.end(), {"--mcp-serve", "complete"});
        const std::string before = served.text();
        std::string said;
        const int code = served.run(args, &said);
        INFO(said);
        if (each.offered) {
            CHECK(code == 0);
            CHECK(served.text().find("mcp_serve: [complete]") != std::string::npos);
        } else {
            CHECK(code == 1);
            CHECK(said.find(each.verb_says.empty() ? refused + " (nothing was edited)"
                                                   : each.verb_says) != std::string::npos);
            CHECK(served.text() == before);
        }
    }
}

TEST_CASE("the --mcp-serve offers build one provider, run none, and read no weights",
          "[commands][completion][sources][mcp-serve][CLI-M64]") {
    // The per-keystroke budget (ADR 0007, the ticket's default): the offer
    // reads the config and builds at most the one provider the line names --
    // never runs it, reads no weights, sends nothing.
    ServedHome served;
    // A llama.cpp entry over weights that are not there is still offered:
    // its construction never opens them. A build without llama.cpp cannot
    // build it at all, and so offers nothing for it.
    CHECK(served.tab({"config", "set-backend", "gguf", "--mcp-serve"}).candidates ==
          (apogee::backends::llama_available() ? std::vector<std::string>{"complete"}
                                               : std::vector<std::string>{}));
    // The collection's probe asks only its embedder's provider, and answers
    // as a build of every backend would.
    for (const std::string embedder : {"", "embed", "paid", "cloud", "nopath"}) {
        served.write(embedder);
        for (const std::string name : {"notes", "pinned", "own", "fresh"}) {
            INFO(name << " under the role " << embedder);
            apogee::harness::Config planned = served.config;
            if (planned.find_embedding(name) == nullptr) {
                planned.embeddings.emplace(name, apogee::harness::EmbeddingConfig{});
            }
            apogee::harness::Harness every{planned};
            apogee::backends::BuildOptions options;
            options.config_path = served.path;
            (void)apogee::backends::build_providers(every, options);
            const c::CollectionEmbedderAnswer whole =
                c::collection_embedder_answer(every, planned, name);
            const c::CollectionEmbedderAnswer one =
                c::collection_embedder_probe(served.path)(planned, name);
            CHECK(one.embedder == whole.embedder);
            CHECK(one.metered == whole.metered);
            CHECK(one.unknown == whole.unknown);
        }
    }
#ifndef _WIN32
    // A vendor CLI is built -- its binary found -- and never started: its
    // stand-in records a start, and none is recorded, for the backend's
    // offer or for a collection embedding through it.
    served.write({});
    const std::filesystem::path started = served.home.home / "started";
    const std::filesystem::path binary = served.home.home / "bin" / "claude";
    write_file(binary, "#!/bin/sh\necho started >> '" + started.string() + "'\n");
    std::filesystem::permissions(binary, std::filesystem::perms::owner_all);
    std::string yaml = served.text();
    const std::string marker = "embeddings:\n";
    yaml.insert(yaml.find(marker),
                "  vendor:\n    type: claude-cli\n    binary: " + binary.string() + "\n");
    yaml.insert(yaml.find(marker) + marker.size(), "  coded:\n    backend: vendor\n");
    write_file(served.path, yaml);
    const ServedHome::Tab backend = served.tab({"config", "set-backend", "vendor", "--mcp-serve"});
    CHECK(backend.candidates.empty());
    INFO(backend.hint);
    CHECK(backend.hint.find("'vendor' cannot serve complete") != std::string::npos);
    const ServedHome::Tab collection =
        served.tab({"embed", "ingest", "coded", served.docs.string(), "--mcp-serve"});
    CHECK(collection.candidates.empty());
    CHECK_FALSE(std::filesystem::exists(started));
#endif
}

TEST_CASE("the --mcp-serve flags declare their kinds, shown in --help",
          "[commands][completion][sources][names][mcp-serve][CLI-M64]") {
    const c::CommandSpec tree = c::specs_from_app(c::RootCommand{c::default_registry()}.app());
    const auto flag_of = [&](const std::vector<std::string>& path) {
        const c::CommandSpec* at = &tree;
        for (const std::string& name : path) {
            const auto next = std::ranges::find(at->subcommands, name, &c::CommandSpec::name);
            REQUIRE(next != at->subcommands.end());
            at = &*next;
        }
        const auto value = at->values.find("--mcp-serve");
        REQUIRE(value != at->values.end());
        return value->second;
    };
    CHECK(flag_of({"graph", "build"}).source == c::kServedGraphCallValue);
    CHECK(flag_of({"embed", "ingest"}).source == c::kServedCollectionCallValue);
    CHECK(flag_of({"config", "set-backend"}).source == c::kServedBackendCallValue);
    for (const std::vector<std::string>& path : std::vector<std::vector<std::string>>{
             {"graph", "build"}, {"embed", "ingest"}, {"config", "set-backend"}}) {
        INFO(joined_line(path));
        CHECK(flag_of(path).list);  // a comma list, as the table's was
        std::string said;
        std::vector<std::string> args = path;
        args.emplace_back("--help");
        REQUIRE(run_apogee(args, &said) == 0);
        CHECK(said.find("--mcp-serve " + flag_of(path).type) != std::string::npos);
        CHECK(said.find("--mcp-serve TEXT") == std::string::npos);
    }
}

TEST_CASE("the people kinds offer what their verbs accept: the owner never to remove or access",
          "[commands][completion][sources][people][63a][63c]") {
    // The offer is a contract (ADR 0007): `people remove` and `people access`
    // refuse the owner, so MEMBER offers the members alone; `usage --person`
    // takes `anonymous`, the open plane's callers, so USAGE_PERSON offers it.
    const Home home;
    const std::filesystem::path config_path = home.home / "config" / "config.json";
    c::CompletionContext context;
    context.config = &home.config;
    context.config_path = config_path;
    const c::NameList nobody = c::list_names(c::kMemberValue, context);
    CHECK(nobody.names.empty());
    CHECK(nobody.none == "no members -- 'apogee people add NAME' adds one");

    apogee::secrets::PeopleRegistry people{apogee::secrets::people_path(config_path)};
    (void)people.add("Alice", "family", apogee::secrets::AppScope{}, true);
    CHECK(c::list_names(c::kMemberValue, context).names == std::vector<std::string>{"Alice"});
    CHECK(c::list_names(c::kPersonValue, context).names ==
          std::vector<std::string>{"owner", "Alice"});
    CHECK(c::list_names(c::kPersonOrAllValue, context).names ==
          std::vector<std::string>{"all", "owner", "Alice"});
    CHECK(c::list_names(c::kUsagePersonValue, context).names ==
          std::vector<std::string>{"all", "owner", "anonymous", "Alice"});
}

TEST_CASE("people grants --forget offers a member's tools, and the owner's own in full",
          "[commands][completion][sources][people][63d]") {
    const Home home;
    const std::filesystem::path config_path = home.home / "config" / "config.json";
    apogee::secrets::PeopleRegistry people{apogee::secrets::people_path(config_path)};
    const apogee::secrets::Person alice =
        people.add("Alice", "family", apogee::secrets::AppScope{}, true);
    {
        apogee::secrets::GrantsStore hers{apogee::secrets::grants_path(config_path, alice.id)};
        (void)hers.add_tool("write_file");
        (void)hers.add_host("alice-site.example.com");
        apogee::secrets::GrantsStore mine{apogee::secrets::grants_path(config_path, "owner")};
        (void)mine.add_tool("edit_file");
        (void)mine.add_host("owner-site.example.com");
    }
    c::CompletionContext context;
    context.config = &home.config;
    context.config_path = config_path;
    context.positionals = {"Alice"};
    // Hers: the tools alone -- a website of hers is forgotten by name by her.
    CHECK(c::list_names(c::kGrantValue, context).names == std::vector<std::string>{"write_file"});
    context.positionals.clear();
    CHECK(c::list_names(c::kGrantValue, context).names ==
          std::vector<std::string>{"edit_file", "owner-site.example.com"});
    context.positionals = {"Nobody"};
    const c::NameList none = c::list_names(c::kGrantValue, context);
    CHECK(none.names.empty());
    CHECK(none.none == "no standing answers to forget");
}
