#include "cli/served_notice.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "cli/serve_reload.h"
#include "contracts/suggested_command.h"
#include "httpserver/admin_auth.h"
#include "runtime/serve_record.h"
#include "support/cli_home.h"
#include "support/env_guard.h"
#include "support/fake_transport.h"

/// The notice a config change gives a running server (62b), and `serve
/// reload`'s client: no record means nothing asked and nothing said, a dead
/// pid means silence, a live server means one reload and one line, a
/// refusal or no answer names `serve reload`, and one change is asked about
/// once.
namespace {

using apogee::commands::clear_notice_baseline;
using apogee::commands::notice_baseline;
using apogee::commands::served_notice;
using apogee::commands::ServeReloadProbe;
using apogee::runtime::ServeRecord;
using apogee::testing::FakeTransport;
using Catch::Matchers::ContainsSubstring;

constexpr std::string_view kMinimal =
    "{\"backends\": {\"mock\": {\"type\": \"mock\", \"model\": \"mock-1\"}}, "
    "\"models\": {\"default\": \"mock\"}}\n";

struct Fixture {
    apogee::testing::TempDir home{"served-notice-" + std::to_string(std::random_device{}())};
    std::filesystem::path config = home.path() / "config" / "config.json";

    Fixture() {
        std::filesystem::create_directories(config.parent_path());
        write(kMinimal);
    }

    ~Fixture() {
        clear_notice_baseline();
    }

    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;
    Fixture(Fixture&&) = delete;
    Fixture& operator=(Fixture&&) = delete;

    void write(std::string_view text) const {
        std::ofstream{config, std::ios::trunc} << text;
    }

    void serve(long pid) const {
        (void)apogee::httpserver::load_or_create_admin_token(config);
        ServeRecord out;
        out.pid = pid;
        out.instance = "inst-" + std::to_string(pid);
        out.address.scheme = "http";
        out.address.host = "127.0.0.1";
        out.address.port = 54000;
        out.address.url = "http://127.0.0.1:54000";
        out.admin.url = out.address.url + "/v1/admin";
        out.config = config.string();
        (void)apogee::runtime::write_record(config, out);
    }

    [[nodiscard]] ServeReloadProbe probe(FakeTransport& transport, std::set<long> alive) const {
        ServeReloadProbe out;
        out.config_path = config;
        out.transport = &transport;
        out.running = [alive = std::move(alive)](long pid) { return alive.contains(pid); };
        return out;
    }
};

std::string report(const nlohmann::json& applied,
                   const nlohmann::json& held = nlohmann::json::array(),
                   const nlohmann::json& restart = nlohmann::json::array()) {
    return nlohmann::json{{"object", "reload"},   {"reloaded", true},
                          {"trigger", "cli"},     {"at", "2026-12-05T10:00:00Z"},
                          {"applied", applied},   {"needs_restart", restart},
                          {"held_by_flag", held}, {"refused", nullptr}}
        .dump();
}

const std::string kApplied = report(
    nlohmann::json::array({{{"field", "models.default"}, {"from", "mock"}, {"to", "mock2"}}}));

}  // namespace

TEST_CASE("with no server running nothing is asked and nothing is said",
          "[62b][cli][served_notice]") {
    const Fixture fixture;
    FakeTransport transport{{FakeTransport::Reply{.body = kApplied}}};
    // No baseline: nothing compared.
    CHECK(served_notice(fixture.probe(transport, {})).empty());

    notice_baseline(fixture.config);
    CHECK(served_notice(fixture.probe(transport, {})).empty());  // unchanged
    fixture.write("{\"models\": {}}\n");
    CHECK(served_notice(fixture.probe(transport, {})).empty());  // no record
    CHECK(transport.attempts() == 0);
    CHECK_FALSE(std::filesystem::exists(fixture.config.parent_path() / "servers"));

    // A record whose pid is not running: silence.
    fixture.serve(9001);
    fixture.write(std::string{kMinimal});
    CHECK(served_notice(fixture.probe(transport, {})).empty());
    CHECK(transport.attempts() == 0);
}

TEST_CASE("a live server is asked once, and one line says it applied the change",
          "[62b][cli][served_notice]") {
    const Fixture fixture;
    fixture.serve(9002);
    FakeTransport transport{{FakeTransport::Reply{.body = kApplied}}};
    notice_baseline(fixture.config);
    fixture.write("{\"backends\": {\"mock\": {\"type\": \"mock\"}}, \"models\": {}}\n");
    CHECK(served_notice(fixture.probe(transport, {9002})) == "the running server applied this");
    REQUIRE(transport.attempts() == 1);
    const apogee::backends::HttpRequest& asked = transport.requests().front();
    CHECK(asked.method == "POST");
    CHECK(asked.url == "http://127.0.0.1:54000/v1/admin/reload");
    CHECK(nlohmann::json::parse(asked.body).at("trigger") == "cli");
    CHECK(asked.no_proxy);
    CHECK(asked.headers.front().value.starts_with("Bearer "));

    // The same change is not asked about again.
    CHECK(served_notice(fixture.probe(transport, {9002})).empty());
    CHECK(transport.attempts() == 1);
}

TEST_CASE("what a flag holds and what needs a restart are said", "[62b][cli][served_notice]") {
    const Fixture fixture;
    fixture.serve(9003);
    FakeTransport transport{{FakeTransport::Reply{
        .body =
            report(nlohmann::json::array(),
                   nlohmann::json::array({{{"field", "models.default"}, {"flag", "-m"}}}),
                   nlohmann::json::array({{{"field", "serve.tls_cert"},
                                           {"why", "the TLS identity is read at startup"}}}))}}};
    notice_baseline(fixture.config);
    fixture.write("{}\n");
    CHECK(served_notice(fixture.probe(transport, {9003})) ==
          "the running server reloaded -- needs a restart: serve.tls_cert (the TLS identity is "
          "read at startup) -- held_by_flag: models.default (-m)");
}

TEST_CASE("a refusal or no answer is said, naming serve reload", "[62b][cli][served_notice]") {
    const Fixture fixture;
    fixture.serve(9004);
    const std::string fix = " -- " + apogee::harness::printed_program() + " serve reload";
    SECTION("refused") {
        const std::string refused =
            nlohmann::json{
                {"error",
                 {{"message", "config.json: parse error at line 1"},
                  {"type", "config_refused"},
                  {"reload", {{"reloaded", false}, {"refused", {{"why", "parse error"}}}}}}}}
                .dump();
        FakeTransport transport{{FakeTransport::Reply{.status = 409, .body = refused}}};
        notice_baseline(fixture.config);
        fixture.write("{ broken");
        CHECK(served_notice(fixture.probe(transport, {9004})) ==
              "the running server has not applied this: config.json: parse error at line 1" + fix);
    }
    SECTION("no answer") {
        FakeTransport transport{{FakeTransport::Reply{.transport_error = true}}};
        notice_baseline(fixture.config);
        fixture.write("{}\n");
        const std::string line = served_notice(fixture.probe(transport, {9004}));
        CHECK_THAT(line, ContainsSubstring("has not applied this: no answer on "
                                           "http://127.0.0.1:54000"));
        CHECK(line.ends_with(fix));
    }
}

TEST_CASE("the reload document as text: a line per field, never a secret",
          "[62b][cli][serve_reload]") {
    using apogee::commands::render_reload;
    CHECK(render_reload(nlohmann::json::parse(report(nlohmann::json::array()))) ==
          "nothing changed\n");
    const nlohmann::json applied =
        nlohmann::json::array({{{"field", "models.default"}, {"from", "mock"}, {"to", "mock2"}},
                               {{"field", "backends.mock.api_key"},
                                {"from", nullptr},
                                {"to", nullptr},
                                {"redacted", true}}});
    CHECK(render_reload(nlohmann::json::parse(report(applied))) ==
          "applied models.default: \"mock\" -> \"mock2\"\n"
          "applied backends.mock.api_key (a secret; not shown)\n"
          "nothing else differs\n");
    const nlohmann::json held = nlohmann::json::array({{{"field", "auto_rag"}, {"flag", "--rag"}}});
    const nlohmann::json restart =
        nlohmann::json::array({{{"field", "serve.tls_key"}, {"why", "read at startup"}}});
    CHECK(render_reload(nlohmann::json::parse(report(nlohmann::json::array(), held, restart))) ==
          "held by --rag: auto_rag\nneeds a restart: serve.tls_key -- read at startup\n");
    CHECK(render_reload(nlohmann::json{{"refused", {{"why", "bad file"}}}}) ==
          "refused: bad file -- still serving the old set\n");
}

TEST_CASE("serve reload with no server running says so and exits non-zero, creating nothing",
          "[62b][cli][serve_reload]") {
    const apogee::testing::CliHome cli{std::string{kMinimal}, "config.json"};
    std::string out;
    std::string err;
    CHECK(cli.run({"serve", "reload"}, &out, &err) != 0);
    CHECK(out.empty());
    CHECK_THAT(err, ContainsSubstring("no server is running for this install"));
    CHECK_FALSE(std::filesystem::exists(cli.config_path().parent_path() / "servers"));
    CHECK_FALSE(std::filesystem::exists(cli.config_path().parent_path() / "admin-token"));
}

TEST_CASE("a config verb with no server running says nothing more than it did",
          "[62b][cli][served_notice]") {
    const apogee::testing::CliHome cli{std::string{kMinimal}, "config.json"};
    std::string out;
    std::string err;
    REQUIRE(cli.run({"config", "add-backend", "mock2", "--type", "mock", "--model", "mock-2"}, &out,
                    &err) == 0);
    CHECK(err.find("running server") == std::string::npos);
    REQUIRE(cli.run({"config", "set-default", "mock2"}, &out, &err) == 0);
    CHECK(out == "models.default = mock2\n");
    CHECK(err.empty());
    CHECK_FALSE(std::filesystem::exists(cli.config_path().parent_path() / "servers"));
}
