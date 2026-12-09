#include "httpserver/admin_auth.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "backends/mock.h"
#include "contracts/assets.h"
#include "contracts/config.h"
#include "contracts/layout.h"
#include "events/bus.h"
#include "harness/harness.h"
#include "httpserver/admin.h"
#include "httpserver/handler.h"
#include "httpserver/http_types.h"
#include "httpserver/jobs.h"
#include "httpserver/mux.h"
#include "support/env_guard.h"
#include "support/temp_mode_watch.h"

/// The bearer gate, exhaustively over header shapes, and the token file.
namespace {

using apogee::httpserver::admin_token_path;
using apogee::httpserver::bearer_of;
using apogee::httpserver::bearer_valid;
using apogee::httpserver::constant_time_equal;
using apogee::httpserver::generate_admin_token;
using apogee::httpserver::HttpRequest;
using apogee::httpserver::load_or_create_admin_token;
using apogee::httpserver::read_admin_token;
using apogee::httpserver::unauthorized_response;

HttpRequest with_authorization(std::string value) {
    HttpRequest request;
    request.method = "GET";
    request.path = "/v1/admin/backends";
    if (!value.empty()) {
        request.headers["authorization"] = std::move(value);
    }
    return request;
}

}  // namespace

TEST_CASE("the bearer is read from the header only, never the query", "[httpserver][auth]") {
    const std::string token = "0123456789abcdef";
    CHECK(bearer_valid(with_authorization("Bearer " + token), token));
    CHECK(
        bearer_valid(with_authorization("bearer " + token), token));  // scheme is case-insensitive
    CHECK(bearer_valid(with_authorization("Bearer   " + token + "  "), token));

    CHECK_FALSE(bearer_valid(with_authorization({}), token));
    CHECK_FALSE(bearer_valid(with_authorization("Basic " + token), token));
    CHECK_FALSE(bearer_valid(with_authorization(token), token));  // no scheme
    CHECK_FALSE(bearer_valid(with_authorization("Bearer "), token));
    CHECK_FALSE(bearer_valid(with_authorization("Bearer " + token + "x"), token));
    // One byte off, same length: the shape a timing attack probes.
    std::string almost = token;
    almost.back() = '0';
    CHECK_FALSE(bearer_valid(with_authorization("Bearer " + almost), token));

    // The right token in the query string is REFUSED: a query lands in
    // request logs, and a token in a log is not a secret.
    HttpRequest query = with_authorization({});
    query.query["token"] = token;
    query.query["access_token"] = token;
    CHECK_FALSE(bearer_valid(query, token));
    CHECK(bearer_of(query).empty());

    // An empty token opens nothing.
    CHECK_FALSE(bearer_valid(with_authorization("Bearer "), ""));
}

TEST_CASE("constant_time_equal compares whole strings", "[httpserver][auth]") {
    CHECK(constant_time_equal("abc", "abc"));
    CHECK_FALSE(constant_time_equal("abc", "abd"));
    CHECK_FALSE(constant_time_equal("abc", "ab"));
    CHECK_FALSE(constant_time_equal("", "a"));
    CHECK(constant_time_equal("", ""));
}

TEST_CASE("the 401 names the scheme and the way to find the token", "[httpserver][auth]") {
    const auto response = unauthorized_response();
    CHECK(response.status == 401);
    CHECK(response.headers.at("WWW-Authenticate").rfind("Bearer", 0) == 0);
    const nlohmann::json body = nlohmann::json::parse(response.body);
    CHECK(body["error"]["type"] == "authentication_error");
    CHECK(body["error"]["message"].get<std::string>().find("--print-admin-token") !=
          std::string::npos);
}

TEST_CASE("the token is generated once, beside the config, and private", "[httpserver][auth]") {
    const apogee::testing::TempDir home{"admin-token-" + std::to_string(std::random_device{}())};
    const std::filesystem::path config = home.path() / "config" / "config.yaml";
    CHECK(admin_token_path(config) == home.path() / "config" / "admin-token");

    const std::string first = load_or_create_admin_token(config);
    CHECK(first.size() == 64);
    for (const char c : first) {
        CHECK(std::isxdigit(static_cast<unsigned char>(c)) != 0);
    }
    // Stable across reads: the file is the token.
    CHECK(load_or_create_admin_token(config) == first);
    CHECK(std::filesystem::exists(admin_token_path(config)));

    if (apogee::harness::supports_private_modes()) {
        const std::filesystem::perms mode =
            std::filesystem::status(admin_token_path(config)).permissions() &
            std::filesystem::perms::mask;
        CHECK(mode == (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));
    }

    // Two fresh tokens never collide.
    CHECK(generate_admin_token() != generate_admin_token());

    // An empty file is regenerated rather than served as a plane nobody can
    // enter.
    std::ofstream{admin_token_path(config), std::ios::binary | std::ios::trunc} << "\n";
    const std::string regenerated = load_or_create_admin_token(config);
    CHECK(regenerated.size() == 64);
    CHECK(regenerated != first);
}

TEST_CASE("the token's temporary file is never readable beyond its owner, not even while written",
          "[httpserver][auth][57e]") {
    if (!apogee::harness::supports_private_modes()) {
        SKIP("no file modes on this platform");
    }
    // Regenerated -- an emptied file is written anew -- until a watch beside
    // it has caught three of its temporary files (57e).
    const apogee::testing::UmaskGuard umask;
    const apogee::testing::TempDir home{"admin-token-watch-" +
                                        std::to_string(std::random_device{}())};
    const std::filesystem::path config = home.path() / "config" / "config.yaml";
    (void)load_or_create_admin_token(config);
    apogee::testing::TempModeWatch watch{admin_token_path(config).parent_path()};
    for (int i = 0; i < 20000 && watch.seen() < 3; ++i) {
        std::ofstream{admin_token_path(config), std::ios::binary | std::ios::trunc} << "\n";
        (void)load_or_create_admin_token(config);
    }
    watch.stop();
    CHECK(watch.wider() == 0);
    REQUIRE(watch.seen() > 0);
    const std::filesystem::perms mode =
        std::filesystem::status(admin_token_path(config)).permissions() &
        std::filesystem::perms::mask;
    CHECK(mode == (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));
}

TEST_CASE("the read-only token load creates nothing, and reads what is there",
          "[httpserver][auth][62a]") {
    const apogee::testing::TempDir home{"admin-token-read-" +
                                        std::to_string(std::random_device{}())};
    const std::filesystem::path config = home.path() / "config" / "config.json";
    CHECK_FALSE(read_admin_token(config).has_value());
    CHECK_FALSE(std::filesystem::exists(admin_token_path(config)));
    CHECK_FALSE(std::filesystem::exists(config.parent_path()));
    const std::string token = load_or_create_admin_token(config);
    CHECK(read_admin_token(config) == token);
    // An empty file is no token, and is left as it is.
    std::ofstream{admin_token_path(config), std::ios::binary | std::ios::trunc} << "\n";
    CHECK_FALSE(read_admin_token(config).has_value());
    CHECK(std::filesystem::file_size(admin_token_path(config)) == 1);
}

namespace {

/// A full plane over a real config file, driven through `Mux::dispatch` with
/// no port: a remote peer is an address from TEST-NET-1 (62g).
struct Plane {
    apogee::testing::TempDir home{"admin-local-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::path config_path = home.path() / "config" / "config.json";
    apogee::harness::Config config;
    std::unique_ptr<apogee::harness::Harness> harness;
    std::unique_ptr<apogee::httpserver::Handler> handler;
    apogee::events::Bus bus;
    apogee::httpserver::JobRegistry jobs{bus};
    std::unique_ptr<apogee::httpserver::AdminHandler> admin;
    std::unique_ptr<apogee::httpserver::Mux> mux;

    static constexpr std::string_view kAdminToken =
        "62a7d0c5e1f24b3a9c8d7e6f5a4b3c2d1e0f9a8b7c6d5e4f3a2b1c0d9e8f7a6b";

    Plane() {
        std::filesystem::create_directories(config_path.parent_path());
        std::ofstream{config_path, std::ios::binary} << apogee::harness::config_template();
        config = apogee::harness::load_config(config_path);
        harness = std::make_unique<apogee::harness::Harness>(config);
        harness->register_provider("mock", std::make_shared<apogee::backends::MockProvider>(
                                               apogee::backends::MockProvider::Options{}));
        harness->use_default_router();
        apogee::httpserver::HandlerOptions served;
        served.served = {"mock"};
        served.default_backend = "mock";
        handler = std::make_unique<apogee::httpserver::Handler>(*harness, served, nullptr);
        apogee::httpserver::AdminOptions options;
        options.config_path = config_path;
        options.startup = config;
        admin = std::make_unique<apogee::httpserver::AdminHandler>(options, jobs, bus);
        mux = std::make_unique<apogee::httpserver::Mux>(*handler, *admin, std::string{kAdminToken});
    }

    [[nodiscard]] std::string config_bytes() const {
        std::ifstream in{config_path, std::ios::binary};
        std::ostringstream out;
        out << in.rdbuf();
        return out.str();
    }
};

HttpRequest admin_request(std::string method, std::string path, std::string peer,
                          std::string_view token = Plane::kAdminToken) {
    HttpRequest request;
    request.method = std::move(method);
    request.path = std::move(path);
    request.remote_address = std::move(peer);
    request.headers["host"] = "127.0.0.1:8080";
    request.headers["authorization"] = "Bearer " + std::string{token};
    request.headers["content-type"] = "application/json";
    return request;
}

}  // namespace

TEST_CASE("an IPv4-mapped loopback peer is loopback", "[httpserver][auth][62g]") {
    using apogee::httpserver::is_loopback_host;
    CHECK(is_loopback_host("::ffff:127.0.0.1"));
    CHECK(is_loopback_host("[::ffff:127.0.0.1]"));
    CHECK(is_loopback_host("::FFFF:127.1.2.3"));
    CHECK(is_loopback_host("0:0:0:0:0:ffff:127.0.0.1"));
    CHECK_FALSE(is_loopback_host("::ffff:10.0.0.1"));
    CHECK_FALSE(is_loopback_host("::ffff:192.0.2.10"));
    CHECK_FALSE(is_loopback_host("192.0.2.10"));
    CHECK_FALSE(is_loopback_host(""));
}

TEST_CASE("what counts as a local peer on the admin plane", "[httpserver][auth][62g]") {
    using apogee::httpserver::admin_peer_is_local;
    HttpRequest local = admin_request("GET", "/v1/admin/backends", "127.0.0.1");
    CHECK(admin_peer_is_local(local, false));
    CHECK(admin_peer_is_local(local, true));
    HttpRequest mapped = admin_request("GET", "/v1/admin/backends", "::ffff:127.0.0.1");
    CHECK(admin_peer_is_local(mapped, true));
    CHECK_FALSE(admin_peer_is_local(admin_request("GET", "/v1/admin", "192.0.2.10"), false));
    CHECK_FALSE(admin_peer_is_local(admin_request("GET", "/v1/admin", ""), false));

    // Under --allow-remote a same-host proxy brings every remote caller in as
    // loopback: the Host it forwards, or its forwarding header, gives it away.
    HttpRequest proxied = local;
    proxied.headers["host"] = "apogee.example.com";
    CHECK_FALSE(admin_peer_is_local(proxied, true));
    HttpRequest no_host = local;
    no_host.headers.erase("host");
    CHECK_FALSE(admin_peer_is_local(no_host, true));
    for (const char* header : {"x-forwarded-for", "forwarded"}) {
        HttpRequest forwarded = local;
        forwarded.headers[header] = "for=192.0.2.10";
        INFO(header);
        CHECK_FALSE(admin_peer_is_local(forwarded, true));
        CHECK_FALSE(admin_peer_is_local(forwarded, false));
    }
}

TEST_CASE("every admin route refuses a non-local peer before its token is read",
          "[httpserver][auth][62g]") {
    Plane plane;
    const std::string before = plane.config_bytes();
    std::size_t routes = 0;
    for (const apogee::httpserver::RouteSpec& route : apogee::httpserver::Mux::routes()) {
        if (!route.admin) {
            continue;
        }
        ++routes;
        std::string path = route.pattern;
        if (const std::size_t id = path.find("{id}"); id != std::string::npos) {
            path.replace(id, 4, "mock");
        }
        // The right token and a wrong one answer alike: the token is never
        // compared for a remote peer, so no guess can be tested against it.
        for (const std::string_view token :
             {Plane::kAdminToken, std::string_view{"not-the-admin-token"}}) {
            HttpRequest request = admin_request(route.method, path, "192.0.2.10", token);
            request.body = R"({"level":"allow","name":"mock2","type":"mock","api_key":"x"})";
            const auto response = plane.mux->dispatch(request);
            INFO(route.method << " " << route.pattern);
            CHECK(response.status == 403);
            const nlohmann::json body = nlohmann::json::parse(response.body);
            CHECK(body["error"]["type"] == "forbidden");
            CHECK(body["error"]["message"].get<std::string>().starts_with(
                "the admin plane answers this machine only -- administer on the server's Mac, "
                "or from a device its owner marked ("));
            CHECK(response.body.find(Plane::kAdminToken) == std::string::npos);
        }
    }
    CHECK(routes >= 89);
    CHECK(plane.config_bytes() == before);

    // A path no route names is refused alike: the plane's map is not probed.
    CHECK(plane.mux->dispatch(admin_request("GET", "/v1/admin/nothing", "192.0.2.10")).status ==
          403);
}

TEST_CASE("a local peer reaches the admin plane as before, a device token never",
          "[httpserver][auth][62g]") {
    Plane plane;
    CHECK(plane.mux->dispatch(admin_request("GET", "/v1/admin/backends", "127.0.0.1")).status ==
          200);
    CHECK(plane.mux->dispatch(admin_request("GET", "/v1/admin/backends", "::ffff:127.0.0.1"))
              .status == 200);
    HttpRequest write = admin_request("PUT", "/v1/admin/permissions/run_command", "127.0.0.1");
    write.body = R"({"level":"allow"})";
    CHECK(plane.mux->dispatch(write).status == 200);
    CHECK(plane.config_bytes().find("\"run_command\": \"allow\"") != std::string::npos);

    // A device's token opens the admin plane nowhere, marked or not (59a).
    CHECK(plane.mux
              ->dispatch(admin_request(
                  "GET", "/v1/admin/backends", "127.0.0.1",
                  "apd_0f1e2d3c4b5a69788796a5b4c3d2e1f00f1e2d3c4b5a69788796a5b4c3d2e1f0"))
              .status == 401);

    // Under --allow-remote: a loopback peer with a remote Host, or with a
    // forwarding header, is a proxy's caller -- refused as remote.
    plane.mux->set_host_check(false);
    CHECK(plane.mux->dispatch(admin_request("GET", "/v1/admin/backends", "127.0.0.1")).status ==
          200);
    HttpRequest proxied = admin_request("GET", "/v1/admin/backends", "127.0.0.1");
    proxied.headers["host"] = "apogee.example.com";
    CHECK(plane.mux->dispatch(proxied).status == 403);
    HttpRequest forwarded = admin_request("GET", "/v1/admin/backends", "127.0.0.1");
    forwarded.headers["x-forwarded-for"] = "192.0.2.10";
    CHECK(plane.mux->dispatch(forwarded).status == 403);
}
