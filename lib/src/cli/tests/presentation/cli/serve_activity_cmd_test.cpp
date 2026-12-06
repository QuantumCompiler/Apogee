#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <random>
#include <set>
#include <sstream>
#include <string>

#include "cli/serve_activity.h"
#include "httpserver/admin_auth.h"
#include "runtime/serve_record.h"
#include "support/cli_home.h"
#include "support/env_guard.h"
#include "support/fake_transport.h"

/// `apogee serve activity` (62e), over a scripted loopback reply: the route's
/// body printed unchanged as JSON, the text form (connected rows first, a
/// line per request in flight), `NAME` narrowing to one row, an unknown
/// name, no server running (62a's words, exit 1, nothing created), and the
/// admin token sent and said nowhere.
namespace {

using apogee::commands::narrow_activity;
using apogee::commands::ReadFormat;
using apogee::commands::render_activity;
using apogee::commands::run_serve_activity;
using apogee::commands::ServeActivityProbe;
using apogee::runtime::ServeRecord;
using apogee::testing::FakeTransport;
using Catch::Matchers::ContainsSubstring;

constexpr std::string_view kMinimal =
    "{\"backends\": {\"mock\": {\"type\": \"mock\", \"model\": \"mock-1\"}}, "
    "\"models\": {\"default\": \"mock\"}}\n";

struct Fixture {
    apogee::testing::TempDir home{"serve-activity-" + std::to_string(std::random_device{}())};
    std::filesystem::path config = home.path() / "config" / "config.json";
    std::string token;

    Fixture() {
        token = apogee::httpserver::load_or_create_admin_token(config);
        ServeRecord record;
        record.pid = 4242;
        record.instance = "inst-a";
        record.version = "0.2.4";
        record.channel = "dev";
        record.started = "2026-12-05T10:00:00Z";
        record.address.scheme = "http";
        record.address.host = "127.0.0.1";
        record.address.port = 54989;
        record.address.url = "http://127.0.0.1:54989";
        record.admin.url = record.address.url + "/v1/admin";
        record.admin.token_file = apogee::httpserver::admin_token_path(config).string();
        record.config = config.string();
        record.served = {"mock"};
        record.default_backend = "mock";
        (void)apogee::runtime::write_record(config, record);
    }

    [[nodiscard]] ServeActivityProbe probe(FakeTransport& transport) const {
        return ServeActivityProbe{
            .config_path = config, .transport = &transport, .running = [](long pid) {
                return std::set<long>{4242}.contains(pid);
            }};
    }
};

/// A document as the route writes it: compact, keys sorted.
std::string document_body() {
    const nlohmann::json phone{
        {"key", "device:phone"},
        {"kind", "device"},
        {"name", "phone"},
        {"revoked", false},
        {"addresses", {"10.0.0.7"}},
        {"connected", true},
        {"connected_since", "2026-12-05T10:01:00Z"},
        {"last_seen", "2026-12-05T10:02:00Z"},
        {"in_flight",
         {{{"method", "POST"},
           {"route", "/v1/chat/completions"},
           {"backend", "mock"},
           {"session_id", "20261205-100100-0001"},
           {"state", "running"},
           {"started", "2026-12-05T10:02:30Z"}}}},
        {"sessions",
         {{{"session_id", "20261205-100100-0001"},
           {"backend", "mock"},
           {"turns", 2},
           {"last_active", "2026-12-05T10:02:00Z"},
           {"state", "running"}}}},
        {"requests", {{"ok", 2}, {"refused", 0}, {"failed", 0}, {"cancelled", 0}}},
        {"backends",
         {{{"name", "mock"},
           {"requests", 2},
           {"prompt_tokens", 0},
           {"completion_tokens", 0},
           {"estimated", {{"prompt_tokens", 30}, {"completion_tokens", 12}}},
           {"last_used", "2026-12-05T10:02:00Z"}}}},
        {"tools", {{"read_file", 3}}}};
    nlohmann::json anonymous = phone;
    anonymous["key"] = "anonymous:10.0.0.9";
    anonymous["kind"] = "anonymous";
    anonymous["name"] = nullptr;
    anonymous["connected"] = false;
    anonymous["in_flight"] = nlohmann::json::array();
    anonymous["sessions"] = nlohmann::json::array();
    anonymous["requests"] = {{"ok", 0}, {"refused", 1}, {"failed", 0}, {"cancelled", 0}};
    anonymous["backends"] = nlohmann::json::array();
    anonymous["tools"] = nlohmann::json::object();
    anonymous["addresses"] = {"10.0.0.9"};
    return nlohmann::json{{"object", "activity"},
                          {"since", "2026-12-05T10:00:00Z"},
                          {"window_seconds", 300},
                          {"rows", {anonymous, phone}}}
        .dump();
}

}  // namespace

TEST_CASE("serve activity's JSON is the route's body, unchanged, asked with the token",
          "[cli][serve][serve_activity][62e]") {
    const Fixture fixture;
    FakeTransport transport{{FakeTransport::Reply{.body = document_body()}}};
    std::ostringstream out;
    CHECK(run_serve_activity(fixture.probe(transport), "", ReadFormat::Json, out) == 0);
    CHECK(out.str() == document_body() + "\n");
    REQUIRE(transport.attempts() == 1);
    const apogee::backends::HttpRequest& asked = transport.requests().front();
    CHECK(asked.method == "GET");
    CHECK(asked.url == "http://127.0.0.1:54989/v1/admin/activity");
    CHECK(asked.no_proxy);
    CHECK_FALSE(asked.follow_redirects);
    REQUIRE(asked.headers.size() == 1);
    CHECK(asked.headers.front().value == "Bearer " + fixture.token);
    CHECK(out.str().find(fixture.token) == std::string::npos);
}

TEST_CASE("serve activity's text: connected rows first, in-flight lines beneath",
          "[cli][serve][serve_activity][62e]") {
    const Fixture fixture;
    FakeTransport transport{{FakeTransport::Reply{.body = document_body()}}};
    std::ostringstream out;
    CHECK(run_serve_activity(fixture.probe(transport), "", ReadFormat::Text, out) == 0);
    const std::string text = out.str();
    CHECK_THAT(text, ContainsSubstring("activity since 2026-12-05T10:00:00Z\n"));
    const std::size_t phone = text.find("device:phone  connected since 2026-12-05T10:01:00Z");
    const std::size_t flight = text.find(
        "  in flight: POST /v1/chat/completions on mock, session 20261205-100100-0001, running "
        "since 2026-12-05T10:02:30Z\n");
    const std::size_t anonymous = text.find("anonymous:10.0.0.9  not connected");
    REQUIRE(phone != std::string::npos);
    REQUIRE(flight != std::string::npos);
    REQUIRE(anonymous != std::string::npos);
    CHECK(phone < flight);
    CHECK(flight < anonymous);
    CHECK_THAT(text, ContainsSubstring("requests 2 ok, 0 refused, 0 failed, 0 cancelled"));
    CHECK_THAT(text, ContainsSubstring("mock 2 requests, 0 tokens + ~42 estimated"));
    CHECK_THAT(text, ContainsSubstring("tools read_file 3"));
    CHECK_THAT(text, ContainsSubstring("requests 0 ok, 1 refused"));
    CHECK(text.find(fixture.token) == std::string::npos);
}

TEST_CASE("serve activity NAME narrows to one row; an unknown name exits 1",
          "[cli][serve][serve_activity][62e]") {
    const Fixture fixture;
    {
        FakeTransport transport{{FakeTransport::Reply{.body = document_body()}}};
        std::ostringstream out;
        CHECK(run_serve_activity(fixture.probe(transport), "Phone", ReadFormat::Json, out) == 0);
        const nlohmann::json document = nlohmann::json::parse(out.str());
        REQUIRE(document.at("rows").size() == 1);
        CHECK(document.at("rows").at(0).at("key") == "device:phone");
        CHECK(document.at("since") == "2026-12-05T10:00:00Z");
    }
    {
        FakeTransport transport{{FakeTransport::Reply{.body = document_body()}}};
        std::ostringstream out;
        CHECK(run_serve_activity(fixture.probe(transport), "anonymous:10.0.0.9", ReadFormat::Text,
                                 out) == 0);
        CHECK(out.str().find("device:phone") == std::string::npos);
        CHECK_THAT(out.str(), ContainsSubstring("anonymous:10.0.0.9"));
    }
    FakeTransport transport{{FakeTransport::Reply{.body = document_body()}}};
    std::ostringstream out;
    CHECK(run_serve_activity(fixture.probe(transport), "tablet", ReadFormat::Text, out) == 1);
    CHECK(out.str().empty());
    CHECK_FALSE(narrow_activity(nlohmann::json::parse(document_body()), "tablet").has_value());
}

TEST_CASE("serve activity with no row yet says so", "[cli][serve][serve_activity][62e]") {
    const nlohmann::json empty{{"object", "activity"},
                               {"since", "2026-12-05T10:00:00Z"},
                               {"window_seconds", 300},
                               {"rows", nlohmann::json::array()}};
    CHECK_THAT(render_activity(empty), ContainsSubstring("no caller yet"));
}

TEST_CASE("a server that does not answer as itself is said, and exits 1",
          "[cli][serve][serve_activity][62e]") {
    const Fixture fixture;
    FakeTransport refused{{FakeTransport::Reply{.status = 401, .body = "{}"}}};
    std::ostringstream out;
    CHECK(run_serve_activity(fixture.probe(refused), "", ReadFormat::Json, out) == 1);
    CHECK(out.str().empty());
    FakeTransport older{{FakeTransport::Reply{.status = 404, .body = "{}"}}};
    CHECK(run_serve_activity(fixture.probe(older), "", ReadFormat::Json, out) == 1);
    FakeTransport gone{{FakeTransport::Reply{.transport_error = true}}};
    CHECK(run_serve_activity(fixture.probe(gone), "", ReadFormat::Text, out) == 1);
    CHECK(out.str().empty());
}

TEST_CASE("serve activity with no server running exits 1 in 62a's words, creating nothing",
          "[cli][serve][serve_activity][62e]") {
    const apogee::testing::CliHome cli{std::string{kMinimal}, "config.json"};
    std::string out;
    std::string err;
    CHECK(cli.run({"serve", "activity"}, &out, &err) == 1);
    CHECK(out.empty());
    CHECK_THAT(err, ContainsSubstring("no server is running for this install"));
    CHECK(cli.run({"serve", "activity", "phone", "--output-format", "json"}, &out, &err) == 1);
    CHECK_FALSE(std::filesystem::exists(cli.config_path().parent_path() / "servers"));
    CHECK_FALSE(std::filesystem::exists(cli.config_path().parent_path() / "admin-token"));
}
