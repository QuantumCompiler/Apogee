#include "cli/remote_parity.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "cli/registry.h"
#include "cli/root.h"
#include "support/fake_command.h"

/// The network door's classification (59d): every leaf the binary registers
/// has its door -- a command, a job, its own door, or refused with its
/// reason -- and the classification is the door's one source of refusals.
namespace {

using apogee::commands::RemoteRow;
using apogee::httpserver::DoorKind;
using apogee::httpserver::DoorVerdict;

[[nodiscard]] std::string joined(const std::vector<std::string>& lines) {
    std::string out;
    for (const std::string& line : lines) {
        out += line + "\n";
    }
    return out;
}

[[nodiscard]] DoorVerdict door(std::vector<std::string> argv) {
    return apogee::commands::remote_door(argv);
}

}  // namespace

TEST_CASE("every leaf command has its network door classified", "[cli][remote][parity]") {
    const apogee::commands::RootCommand root{apogee::commands::default_registry()};
    REQUIRE(root.app().get_subcommands({}).size() >= 20);
    const std::vector<std::string> violations = apogee::commands::remote_law_violations(root.app());
    INFO(joined(violations));
    CHECK(violations.empty());
    CHECK(apogee::commands::remote_rows().size() >= 150);
}

TEST_CASE("a planted unclassified verb and a planted stale row each break the law, named",
          "[cli][remote][parity]") {
    apogee::commands::CommandRegistry registry = apogee::commands::default_registry();
    registry.add(std::make_unique<apogee::testing::FakeCommand>("frobnicate", "A planted one"));
    const apogee::commands::RootCommand planted{std::move(registry)};
    const std::vector<std::string> found = apogee::commands::remote_law_violations(planted.app());
    REQUIRE(found.size() == 1);
    CHECK(found.front().starts_with("'frobnicate' has no network-door classification"));

    const apogee::commands::RootCommand root{apogee::commands::default_registry()};
    std::vector<RemoteRow> rows{apogee::commands::remote_rows().begin(),
                                apogee::commands::remote_rows().end()};
    rows.push_back(RemoteRow{"models teleport", DoorKind::Command});
    rows.push_back(RemoteRow{"models list", DoorKind::Command});
    rows.push_back(RemoteRow{"models info", DoorKind::Refused});
    std::vector<std::string> stale = apogee::commands::remote_law_violations(root.app(), rows);
    INFO(joined(stale));
    CHECK(std::ranges::count(stale,
                             "the network door classifies 'models teleport', which no "
                             "longer exists") == 1);
    CHECK(std::ranges::count(stale, "the network door classifies 'models list' twice") == 1);
    CHECK(std::ranges::count(stale,
                             "'models info' is refused on the network door with no "
                             "reason said") == 1);

    // Nothing registered: never a vacuous pass.
    const apogee::commands::RootCommand empty{apogee::commands::CommandRegistry{}};
    const std::vector<std::string> none = apogee::commands::remote_law_violations(empty.app());
    REQUIRE_FALSE(none.empty());
    CHECK(none.front() == "no subcommands registered -- the law would pass vacuously");
}

TEST_CASE("each job either takes stream-json or is relayed, and the law holds it",
          "[cli][remote][parity]") {
    const apogee::commands::RootCommand root{apogee::commands::default_registry()};
    std::vector<RemoteRow> rows{apogee::commands::remote_rows().begin(),
                                apogee::commands::remote_rows().end()};
    for (RemoteRow& row : rows) {
        if (row.words == "video generate") {
            row.streams = false;  // it takes stream-json: relaying it is stale
        }
        if (row.words == "graph build") {
            row.streams = true;  // it prints text
        }
    }
    const std::vector<std::string> found =
        apogee::commands::remote_law_violations(root.app(), rows);
    INFO(joined(found));
    CHECK(std::ranges::count(found,
                             "'video generate' takes --output-format stream-json, and is "
                             "relayed as text -- mark it streamed") == 1);
    CHECK(std::ranges::count(found,
                             "'graph build' is a streamed job, and takes no "
                             "--output-format stream-json") == 1);
    CHECK(door({"video", "generate", "a heron"}).streams);
    // A pipeline's log followed from a device (65c): a streamed job.
    CHECK(door({"train", "pipeline", "attach", "pipe-x"}).kind == DoorKind::Job);
    CHECK(door({"train", "pipeline", "attach", "pipe-x"}).streams);
    CHECK(door({"models", "pull", "org/m"}).streams);
    CHECK_FALSE(door({"graph", "build", "x"}).streams);
}

TEST_CASE("the door refuses the ground under the server, other programs' protocols and secrets",
          "[cli][remote][parity]") {
    for (const std::vector<std::string>& argv :
         std::vector<std::vector<std::string>>{{"serve"},
                                               {"reset", "--yes"},
                                               {"uninstall"},
                                               {"update"},
                                               {"chats", "recall", "x"},
                                               {"mcp", "serve"},
                                               {"__mcp-tools"},
                                               {"__quantize"},
                                               {"__device-tools", "--grant", "."},
                                               {"config", "init"},
                                               {"auth", "add", "anthropic"},
                                               {"devices", "pair"},
                                               {"tui"},
                                               {"agents", "edit", "a"},
                                               {"symphonies", "edit", "s"},
                                               {"acp"},
                                               {"acp", "registration"},
                                               {"serve", "service", "install"},
                                               {"serve", "service", "restart"},
                                               {"serve", "service", "status"}}) {
        const DoorVerdict verdict = door(argv);
        INFO(argv.front() << " " << (argv.size() > 1 ? argv.at(1) : ""));
        CHECK(verdict.kind == DoorKind::Refused);
        CHECK_FALSE(verdict.reason.empty());
    }
    // Root flags are serve's own, whatever follows.
    for (const std::vector<std::string>& argv :
         std::vector<std::vector<std::string>>{{"--config", "/etc/other.json", "models", "list"},
                                               {"--custom=/x/config/c.json", "check"},
                                               {"--dev", "models", "list"},
                                               {"-V"}}) {
        const DoorVerdict verdict = door(argv);
        CHECK(verdict.kind == DoorKind::Refused);
        CHECK(verdict.reason.find("root flag") != std::string::npos);
    }
    // Words no row begins: refused, naming none.
    CHECK(door({"models"}).kind == DoorKind::Refused);
    CHECK(door({"chats", "--json", "recall"}).kind == DoorKind::Refused);
    CHECK(door({}).kind == DoorKind::Refused);
}

TEST_CASE("sessions and tasks name their own doors; commands and jobs run",
          "[cli][remote][parity]") {
    for (const char* session : {"chat", "execute", "complete"}) {
        const DoorVerdict verdict = door({session, "-m", "mock"});
        CHECK(verdict.kind == DoorKind::Session);
        CHECK(verdict.reason.find("/v1/harness/machine") != std::string::npos);
    }
    for (const char* verb : {"run", "resume"}) {
        const DoorVerdict verdict = door({"task", verb, "x"});
        CHECK(verdict.kind == DoorKind::Task);
        CHECK(verdict.reason.find("59e") != std::string::npos);
    }
    for (const std::vector<std::string>& argv :
         std::vector<std::vector<std::string>>{{"models", "list", "--output-format", "json"},
                                               {"chats", "list"},
                                               {"task", "list"},
                                               {"task", "halt", "t"},
                                               {"check", "--fix"},
                                               {"knowledge", "list"},
                                               {"config", "add-backend", "m", "--type", "mock"},
                                               {"__complete", "models", ""},
                                               {"__machine-schema"},
                                               {"task", "recipes"}}) {
        const DoorVerdict verdict = door(argv);
        INFO(argv.front());
        CHECK(verdict.kind == DoorKind::Command);
        CHECK(verdict.reason.empty());
    }
    // The training precedent runs as jobs through the door (the user's call,
    // 2026-11-29), and so do the verbs that run for minutes.
    for (const std::vector<std::string>& argv :
         std::vector<std::vector<std::string>>{{"train", "run", "x"},
                                               {"bootstrap"},
                                               {"voice", "say", "hi"},
                                               {"review", "mr", "1"},
                                               {"symphonies", "play", "s"},
                                               {"config", "set-default-video", "p"},
                                               {"models", "pull", "org/m"},
                                               {"embed", "ingest", "c"}}) {
        INFO(argv.front());
        CHECK(door(argv).kind == DoorKind::Job);
    }
}

TEST_CASE("the classification a device reads is the table's", "[cli][remote][parity]") {
    const nlohmann::json rows = apogee::commands::remote_commands_json();
    REQUIRE(rows.size() == apogee::commands::remote_rows().size());
    bool saw_reset = false;
    for (const nlohmann::json& row : rows) {
        if (row.at("words") == "reset") {
            saw_reset = true;
            CHECK(row.at("door") == "refused");
            CHECK_FALSE(row.at("reason").get<std::string>().empty());
        }
        if (row.at("door") == "job") {
            CHECK((row.at("stream") == "stream-json" || row.at("stream") == "relay"));
        }
        if (row.at("door") == "command") {
            CHECK_FALSE(row.contains("reason"));
        }
    }
    CHECK(saw_reset);
}

TEST_CASE("the door refuses __capabilities, naming the caller's own route (59g)",
          "[cli][remote][capabilities][59g]") {
    const DoorVerdict verdict = apogee::commands::remote_door({"__capabilities"});
    CHECK(verdict.kind == DoorKind::Refused);
    CHECK(verdict.reason.find("GET /v1/harness/capabilities") != std::string::npos);
}

TEST_CASE("serve status is refused on the network door, as serve is",
          "[cli][remote][parity][62a]") {
    const apogee::httpserver::DoorVerdict status =
        apogee::commands::remote_door({"serve", "status"});
    CHECK(status.kind == apogee::httpserver::DoorKind::Refused);
    CHECK(status.words == "serve status");
    CHECK(status.reason.find("this machine's own server") != std::string::npos);
    const apogee::httpserver::DoorVerdict reload =
        apogee::commands::remote_door({"serve", "reload"});
    CHECK(reload.kind == apogee::httpserver::DoorKind::Refused);
    CHECK(reload.words == "serve reload");
    const apogee::httpserver::DoorVerdict serve = apogee::commands::remote_door({"serve"});
    CHECK(serve.kind == apogee::httpserver::DoorKind::Refused);
    CHECK(serve.words == "serve");
}

TEST_CASE("serve activity is refused on the network door, with serve",
          "[cli][remote][parity][62e]") {
    const apogee::httpserver::DoorVerdict activity =
        apogee::commands::remote_door({"serve", "activity", "phone"});
    CHECK(activity.kind == apogee::httpserver::DoorKind::Refused);
    CHECK(activity.words == "serve activity");
    CHECK(activity.reason.find("this machine's own server") != std::string::npos);
}

TEST_CASE("audit list is refused on the network door, in the admin family",
          "[cli][remote][parity][62f]") {
    const apogee::httpserver::DoorVerdict audit =
        apogee::commands::remote_door({"audit", "list", "--outcome", "refused"});
    CHECK(audit.kind == apogee::httpserver::DoorKind::Refused);
    CHECK(audit.words == "audit list");
    CHECK(audit.reason.find("admin family") != std::string::npos);
}
