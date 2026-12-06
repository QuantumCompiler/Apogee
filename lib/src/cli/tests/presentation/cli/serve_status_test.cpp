#include "cli/serve_status.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "contracts/layout.h"
#include "httpserver/admin_auth.h"
#include "runtime/serve_record.h"
#include "support/cli_home.h"
#include "support/env_guard.h"
#include "support/fake_transport.h"

/// `apogee serve status` (62a), over a scripted transport: running, not
/// running (nothing created), stale, unresponsive (refused, timed out,
/// another instance, the token refused), two servers, the text and JSON
/// forms, and the admin token in neither.
namespace {

using apogee::commands::render_serve_status;
using apogee::commands::serve_status_document;
using apogee::commands::ServeStatusProbe;
using apogee::runtime::ServeRecord;
using apogee::testing::FakeTransport;
using Catch::Matchers::ContainsSubstring;

constexpr std::string_view kMinimal =
    "{\"backends\": {\"mock\": {\"type\": \"mock\", \"model\": \"mock-1\"}}, "
    "\"models\": {\"default\": \"mock\"}}\n";

struct Fixture {
    apogee::testing::TempDir home{"serve-status-" + std::to_string(std::random_device{}())};
    std::filesystem::path config = home.path() / "config" / "config.json";
    std::string token;

    void make_token() {
        token = apogee::httpserver::load_or_create_admin_token(config);
    }

    [[nodiscard]] ServeRecord record(long pid, const std::string& instance, int port) const {
        ServeRecord out;
        out.pid = pid;
        out.instance = instance;
        out.version = "0.2.4";
        out.channel = "dev";
        out.started = "2026-12-05T10:00:00Z";
        out.address.scheme = "http";
        out.address.host = "127.0.0.1";
        out.address.port = port;
        out.address.url = "http://127.0.0.1:" + std::to_string(port);
        out.admin.url = out.address.url + "/v1/admin";
        out.admin.token_file = apogee::httpserver::admin_token_path(config).string();
        out.config = config.string();
        out.served = {"mock"};
        out.default_backend = "mock";
        return out;
    }

    void write(const ServeRecord& record) const {
        (void)apogee::runtime::write_record(config, record);
    }
};

std::string live_body(const std::string& instance, int sessions = 0, int open = 1) {
    return nlohmann::json{
        {"instance", instance},
        {"started", "2026-12-05T10:00:00Z"},
        {"uptime_seconds", 3725},
        {"version", "0.2.4"},
        {"backends", {{{"name", "mock"}, {"default", true}, {"state", "nothing_to_load"}}}},
        {"sessions", {{"live", sessions}}},
        {"connections", {{"open", open}, {"in_flight", 1}}},
        {"jobs", {{"running", 0}}}}
        .dump();
}

apogee::runtime::ProcessProbe alive(std::set<long> pids) {
    return [pids = std::move(pids)](long pid) { return pids.contains(pid); };
}

}  // namespace

TEST_CASE("serve status on a home that never served says so and creates nothing",
          "[cli][serve][serve_status]") {
    const Fixture fixture;
    FakeTransport transport{{}};
    const nlohmann::json document = serve_status_document(
        ServeStatusProbe{.config_path = fixture.config, .transport = &transport, .running = {}});
    CHECK(document.at("schema") == 1);
    CHECK(document.at("running") == false);
    CHECK(document.at("servers").empty());
    CHECK(transport.attempts() == 0);
    CHECK_FALSE(std::filesystem::exists(fixture.config.parent_path()));
    CHECK_THAT(render_serve_status(document, fixture.config),
               ContainsSubstring("no server is running for this install (" +
                                 fixture.config.parent_path().string() + ")"));

    // The command itself, on a home with a config and nothing else: exit 0,
    // the sentence, and no servers/ and no admin-token made.
    const apogee::testing::CliHome cli{std::string{kMinimal}, "config.json"};
    std::string out;
    std::string err;
    CHECK(cli.run({"serve", "status"}, &out, &err) == 0);
    CHECK_THAT(out, ContainsSubstring("no server is running for this install"));
    CHECK(cli.run({"serve", "status", "--output-format", "json"}, &out, &err) == 0);
    CHECK(nlohmann::json::parse(out).at("running") == false);
    CHECK_FALSE(std::filesystem::exists(cli.config_path().parent_path() / "servers"));
    CHECK_FALSE(std::filesystem::exists(cli.config_path().parent_path() / "admin-token"));
}

TEST_CASE("a running server is asked over loopback with the token, through no proxy",
          "[cli][serve][serve_status]") {
    Fixture fixture;
    fixture.make_token();
    fixture.write(fixture.record(4242, "inst-a", 54989));
    const std::string served_body = nlohmann::json{
        {"object", "served"},
        {"served", {{"default", "mock"}, {"snapshot", "0123456789abcdef"}}},
        {"matches_file", false},
        {"drift",
         {{{"field", "permissions.run_command"},
           {"served", nullptr},
           {"on_disk", "allow"},
           {"status", "unapplied"}}}}}.dump();
    FakeTransport transport{{FakeTransport::Reply{.body = live_body("inst-a", 1, 2)},
                             FakeTransport::Reply{.body = served_body}}};
    const nlohmann::json document = serve_status_document(ServeStatusProbe{
        .config_path = fixture.config, .transport = &transport, .running = alive({4242})});
    CHECK(document.at("running") == true);
    REQUIRE(document.at("servers").size() == 1);
    const nlohmann::json& server = document.at("servers").at(0);
    CHECK(server.at("state") == "running");
    CHECK(server.at("problem").is_null());
    CHECK(server.at("record").at("pid") == 4242);
    CHECK(server.at("record").at("address").at("port") == 54989);
    CHECK(server.at("record").at("admin").at("token_file") ==
          apogee::httpserver::admin_token_path(fixture.config).string());
    CHECK(server.at("live").at("sessions").at("live") == 1);
    CHECK(server.at("live").at("connections").at("open") == 2);

    // What it serves against the file (62b), from GET /served.
    CHECK(server.at("served").at("snapshot") == "0123456789abcdef");
    REQUIRE(server.at("drift").size() == 1);
    CHECK(server.at("drift").at(0).at("field") == "permissions.run_command");
    REQUIRE(transport.attempts() == 2);
    CHECK(transport.requests().at(1).url == "http://127.0.0.1:54989/v1/admin/served");
    CHECK(transport.requests().at(1).no_proxy);
    const apogee::backends::HttpRequest& asked = transport.requests().front();
    CHECK(asked.method == "GET");
    CHECK(asked.url == "http://127.0.0.1:54989/v1/admin/status");
    CHECK(asked.no_proxy);
    CHECK(asked.connect_timeout == std::chrono::seconds{2});
    CHECK(asked.timeout == std::chrono::seconds{5});
    CHECK_FALSE(asked.follow_redirects);
    REQUIRE(asked.headers.size() == 1);
    CHECK(asked.headers.front().name == "Authorization");
    CHECK(asked.headers.front().value == "Bearer " + fixture.token);

    // The token is sent, and said nowhere.
    const std::string text = render_serve_status(document, fixture.config);
    CHECK(document.dump().find(fixture.token) == std::string::npos);
    CHECK(text.find(fixture.token) == std::string::npos);
    CHECK_THAT(text, ContainsSubstring("running  pid 4242  http://127.0.0.1:54989 (loopback)"));
    CHECK_THAT(text, ContainsSubstring("(up 1h 2m)"));
    CHECK_THAT(text, ContainsSubstring("serving mock -- default mock"));
    CHECK_THAT(text, ContainsSubstring("the config file differs: permissions.run_command "
                                       "(unapplied) -- 'apogee serve reload' applies what a "
                                       "reload can"));
    CHECK_THAT(text, ContainsSubstring("sessions 1 live; connections 2 open, 1 in flight"));
    CHECK_THAT(text,
               ContainsSubstring("token in " +
                                 apogee::httpserver::admin_token_path(fixture.config).string()));
}

TEST_CASE("a dead pid is stale, and is not asked", "[cli][serve][serve_status]") {
    Fixture fixture;
    fixture.make_token();
    fixture.write(fixture.record(77, "inst-dead", 50001));
    FakeTransport transport{{}};
    const nlohmann::json document = serve_status_document(ServeStatusProbe{
        .config_path = fixture.config, .transport = &transport, .running = alive({})});
    CHECK(transport.attempts() == 0);
    CHECK(document.at("running") == false);
    const nlohmann::json& server = document.at("servers").at(0);
    CHECK(server.at("state") == "stale");
    CHECK_THAT(server.at("problem").get<std::string>(), ContainsSubstring("pid 77 is not running"));
    const std::string text = render_serve_status(document, fixture.config);
    CHECK_THAT(text, ContainsSubstring("stale  pid 77"));
    CHECK_THAT(text, ContainsSubstring("check --fix"));
    // A read deletes nothing.
    CHECK(std::filesystem::exists(apogee::runtime::record_path(fixture.config, 77)));
}

TEST_CASE("a live pid that does not answer as itself is unresponsive, saying why",
          "[cli][serve][serve_status]") {
    Fixture fixture;
    fixture.make_token();
    fixture.write(fixture.record(10, "inst-x", 50010));
    const auto state_with = [&fixture](FakeTransport::Reply reply) {
        FakeTransport transport{{std::move(reply)}};
        const nlohmann::json document = serve_status_document(ServeStatusProbe{
            .config_path = fixture.config, .transport = &transport, .running = alive({10})});
        CHECK(document.at("running") == false);
        const nlohmann::json& server = document.at("servers").at(0);
        CHECK(server.at("state") == "unresponsive");
        CHECK(server.at("live").is_null());
        return server.at("problem").get<std::string>();
    };
    CHECK_THAT(state_with(FakeTransport::Reply{.transport_error = true,
                                               .error_message = "Connection refused"}),
               ContainsSubstring("no answer on http://127.0.0.1:50010 (Connection refused)"));
    CHECK_THAT(state_with(FakeTransport::Reply{.transport_error = true,
                                               .error_message = "Timeout was reached"}),
               ContainsSubstring("no answer on"));
    CHECK_THAT(state_with(FakeTransport::Reply{.body = live_body("inst-other")}),
               ContainsSubstring("another server answers on http://127.0.0.1:50010"));
    CHECK_THAT(state_with(FakeTransport::Reply{.status = 401, .body = "{}"}),
               ContainsSubstring("refused this install's admin token"));
    CHECK_THAT(state_with(FakeTransport::Reply{.body = "<html>"}),
               ContainsSubstring("did not answer as Apogee"));
}

TEST_CASE("a live record with no token beside the config is unresponsive, and makes no token",
          "[cli][serve][serve_status]") {
    const Fixture fixture;
    fixture.write(fixture.record(11, "inst-y", 50011));
    FakeTransport transport{{}};
    const nlohmann::json document = serve_status_document(ServeStatusProbe{
        .config_path = fixture.config, .transport = &transport, .running = alive({11})});
    CHECK(transport.attempts() == 0);
    CHECK(document.at("servers").at(0).at("state") == "unresponsive");
    CHECK_FALSE(std::filesystem::exists(apogee::httpserver::admin_token_path(fixture.config)));
}

TEST_CASE("an https record is asked with its pin", "[cli][serve][serve_status]") {
    Fixture fixture;
    fixture.make_token();
    ServeRecord record = fixture.record(12, "inst-t", 50012);
    record.address.scheme = "https";
    record.address.url = "https://127.0.0.1:50012";
    record.address.pin = "sha256//AAAA";
    record.admin.url = record.address.url + "/v1/admin";
    fixture.write(record);
    FakeTransport transport{{FakeTransport::Reply{.body = live_body("inst-t")}}};
    const nlohmann::json document = serve_status_document(ServeStatusProbe{
        .config_path = fixture.config, .transport = &transport, .running = alive({12})});
    CHECK(document.at("servers").at(0).at("state") == "running");
    REQUIRE(transport.attempts() == 2);
    CHECK(transport.requests().front().pinned_public_key == "sha256//AAAA");
    CHECK(transport.requests().at(1).pinned_public_key == "sha256//AAAA");
    CHECK(transport.requests().front().url == "https://127.0.0.1:50012/v1/admin/status");
}

TEST_CASE("two servers on one install are both listed", "[cli][serve][serve_status]") {
    Fixture fixture;
    fixture.make_token();
    fixture.write(fixture.record(21, "inst-1", 50021));
    fixture.write(fixture.record(22, "inst-2", 50022));
    FakeTransport transport{{FakeTransport::Reply{.body = live_body("inst-1")},
                             FakeTransport::Reply{.body = live_body("inst-2")}}};
    const nlohmann::json document = serve_status_document(ServeStatusProbe{
        .config_path = fixture.config, .transport = &transport, .running = alive({21, 22})});
    REQUIRE(document.at("servers").size() == 2);
    CHECK(document.at("servers").at(0).at("record").at("pid") == 21);
    CHECK(document.at("servers").at(1).at("record").at("pid") == 22);
    CHECK(document.at("servers").at(0).at("state") == "running");
    CHECK(document.at("servers").at(1).at("state") == "running");
    const std::string text = render_serve_status(document, fixture.config);
    CHECK_THAT(text, ContainsSubstring("pid 21"));
    CHECK_THAT(text, ContainsSubstring("pid 22"));
}

TEST_CASE("the command prints no token, text or JSON, and a corrupt record is named",
          "[cli][serve][serve_status][leak]") {
    const apogee::testing::CliHome cli{std::string{kMinimal}, "config.json"};
    const std::string token = apogee::httpserver::load_or_create_admin_token(cli.config_path());
    Fixture shaped;
    ServeRecord record = shaped.record(999999, "inst-gone", 50099);  // no such pid
    record.admin.token_file = apogee::httpserver::admin_token_path(cli.config_path()).string();
    (void)apogee::runtime::write_record(cli.config_path(), record);
    std::filesystem::create_directories(apogee::runtime::records_dir(cli.config_path()));
    std::ofstream{apogee::runtime::records_dir(cli.config_path()) / "5.json"} << "{broken";
    for (const std::vector<std::string>& args :
         {std::vector<std::string>{"serve", "status"},
          std::vector<std::string>{"serve", "status", "--output-format", "json"}}) {
        std::string out;
        std::string err;
        CHECK(cli.run(args, &out, &err) == 0);
        CHECK(out.find(token) == std::string::npos);
        CHECK(err.find(token) == std::string::npos);
        CHECK_THAT(out, ContainsSubstring("5.json"));
        CHECK_THAT(out, ContainsSubstring("stale"));
    }
}

TEST_CASE("a records directory that cannot be read is a user error naming it",
          "[cli][serve][serve_status]") {
    if (!apogee::harness::supports_private_modes()) {
        SKIP("no POSIX file modes on this platform");
    }
    const apogee::testing::CliHome cli{std::string{kMinimal}, "config.json"};
    const std::filesystem::path dir = apogee::runtime::records_dir(cli.config_path());
    std::filesystem::create_directories(dir);
    std::filesystem::permissions(dir, std::filesystem::perms::none,
                                 std::filesystem::perm_options::replace);
    std::string out;
    std::string err;
    const int code = cli.run({"serve", "status"}, &out, &err);
    std::filesystem::permissions(dir, std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace);
    CHECK(code == 1);
    CHECK_THAT(err, ContainsSubstring("apogee serve status: cannot read " + dir.string()));
}

TEST_CASE("a server older than the served route still reads, with no drift said",
          "[62b][cli][serve][serve_status]") {
    Fixture fixture;
    fixture.make_token();
    fixture.write(fixture.record(4243, "inst-o", 54990));
    FakeTransport transport{{FakeTransport::Reply{.body = live_body("inst-o")},
                             FakeTransport::Reply{.status = 404, .body = "{}"}}};
    const nlohmann::json document = serve_status_document(ServeStatusProbe{
        .config_path = fixture.config, .transport = &transport, .running = alive({4243})});
    const nlohmann::json& server = document.at("servers").at(0);
    CHECK(server.at("state") == "running");
    CHECK(server.at("served").is_null());
    CHECK(server.at("drift").is_null());
    const std::string text = render_serve_status(document, fixture.config);
    CHECK(text.find("config file") == std::string::npos);
}
