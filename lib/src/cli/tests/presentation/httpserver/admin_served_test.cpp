#include "httpserver/admin_served.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <utility>

#include "backends/mock.h"
#include "contracts/config.h"
#include "events/bus.h"
#include "harness/harness.h"
#include "httpserver/admin.h"
#include "httpserver/handler.h"
#include "httpserver/jobs.h"
#include "httpserver/mux.h"
#include "httpserver/served.h"
#include "support/env_guard.h"

/// `POST /v1/admin/reload` and `GET /v1/admin/served` (62b), over a holder
/// whose builder stands in for `cli/serve_build`: every backend a mock, the
/// default the file's unless `-m` holds it, and a default naming nothing
/// refused as startup refuses it.
namespace {

using apogee::httpserver::HttpRequest;
using apogee::httpserver::HttpResponse;
using apogee::httpserver::ServedSnapshot;
using apogee::httpserver::SnapshotHolder;

constexpr std::string_view kToken = "served-token-0123456789abcdef";
constexpr std::string_view kStart = R"({
  "backends": {"mock": {"type": "mock", "model": "mock-1", "api_key": "sk-served-0000"}},
  "models": {"default": "mock"},
  "permissions": {"write_file": "ask"},
  "tools": {"allowed_hosts": ["example.com"]}
})";
constexpr std::string_view kWithMock2 = R"({
  "backends": {"mock": {"type": "mock", "model": "mock-1", "api_key": "sk-served-0000"},
               "mock2": {"type": "mock", "model": "mock-2"}},
  "models": {"default": "mock2"},
  "permissions": {"write_file": "ask"},
  "tools": {"allowed_hosts": ["example.com"]}
})";

std::shared_ptr<const ServedSnapshot> build(const apogee::harness::Config& file,
                                            const apogee::httpserver::HeldFlags& held) {
    auto engine = std::make_shared<apogee::harness::Harness>(file);
    auto snapshot = std::make_shared<ServedSnapshot>();
    snapshot->file = file;
    for (const auto& [name, backend] : file.backends) {
        apogee::backends::MockProvider::Options options;
        options.backend_name = name;
        options.model = backend.model;
        options.turns = {apogee::backends::MockTurn{.text = "from " + name}};
        engine->register_provider(name, std::make_shared<apogee::backends::MockProvider>(options));
        snapshot->options.served.push_back(name);
    }
    engine->use_default_router();
    snapshot->options.default_backend = held.model ? "mock" : file.models.default_backend;
    if (file.find_backend(snapshot->options.default_backend) == nullptr) {
        throw apogee::httpserver::ReloadRefused("models.default names no backend: " +
                                                snapshot->options.default_backend);
    }
    snapshot->engine = std::move(engine);
    snapshot->id = "test";
    return snapshot;
}

struct Fixture {
    apogee::testing::TempDir home{"admin-served-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::path config_path = home.path() / "config.json";
    apogee::events::Bus bus;
    apogee::httpserver::JobRegistry jobs{bus};
    std::unique_ptr<SnapshotHolder> holder;
    std::unique_ptr<apogee::httpserver::Handler> handler;
    std::unique_ptr<apogee::httpserver::AdminHandler> admin;
    std::unique_ptr<apogee::httpserver::Mux> mux;

    explicit Fixture(apogee::httpserver::HeldFlags held = {}) {
        write(kStart);
        const apogee::harness::Config file = apogee::harness::load_config(config_path);
        holder = std::make_unique<SnapshotHolder>(
            build(file, held), config_path,
            [held](const apogee::harness::Config& next,
                   const std::shared_ptr<const ServedSnapshot>&) { return build(next, held); },
            held);
        handler = std::make_unique<apogee::httpserver::Handler>(*holder);
        apogee::httpserver::AdminOptions admin_options;
        admin_options.config_path = config_path;
        admin_options.served = holder.get();
        admin =
            std::make_unique<apogee::httpserver::AdminHandler>(std::move(admin_options), jobs, bus);
        mux = std::make_unique<apogee::httpserver::Mux>(*handler, *admin, std::string{kToken});
    }

    void write(std::string_view text) const {
        std::ofstream out{config_path, std::ios::trunc};
        out << text;
    }

    [[nodiscard]] HttpResponse call(const std::string& method, const std::string& path,
                                    const std::string& body = {},
                                    const std::string& bearer = std::string{kToken}) const {
        HttpRequest request;
        request.remote_address = "127.0.0.1";  // this machine (62g)
        request.method = method;
        request.path = path;
        request.body = body;
        if (!bearer.empty()) {
            request.headers["authorization"] = "Bearer " + bearer;
        }
        return mux->dispatch(request);
    }

    [[nodiscard]] nlohmann::json json(const std::string& method, const std::string& path,
                                      const std::string& body = {}) const {
        const HttpResponse response = call(method, path, body);
        INFO(response.body);
        return nlohmann::json::parse(response.body);
    }

    /// The backend `GET /v1/models` marks the default.
    [[nodiscard]] std::string listed_default() const {
        const nlohmann::json listed = json("GET", "/v1/models");
        for (const nlohmann::json& model : listed.at("data")) {
            if (model.at("default") == true) {
                return model.at("apogee_backend").get<std::string>();
            }
        }
        return {};
    }
};

std::vector<std::string> field_names(const nlohmann::json& entries) {
    std::vector<std::string> out;
    for (const nlohmann::json& entry : entries) {
        out.push_back(entry.at("field").get<std::string>());
    }
    return out;
}

}  // namespace

TEST_CASE("the reload and served routes are gated", "[62b][httpserver][admin][served]") {
    const Fixture fixture;
    CHECK(fixture.call("POST", "/v1/admin/reload", {}, {}).status == 401);
    CHECK(fixture.call("GET", "/v1/admin/served", {}, {}).status == 401);
    CHECK(fixture.call("GET", "/v1/admin/served").status == 200);
}

TEST_CASE("a hand edit is drift until a reload applies it", "[62b][httpserver][admin][served]") {
    const Fixture fixture;
    nlohmann::json served = fixture.json("GET", "/v1/admin/served");
    CHECK(served.at("matches_file") == true);
    CHECK(served.at("drift").empty());

    fixture.write(kWithMock2);
    served = fixture.json("GET", "/v1/admin/served");
    CHECK(served.at("matches_file") == false);
    CHECK(field_names(served.at("drift")) ==
          std::vector<std::string>{"backends.mock2", "models.default"});
    CHECK(served.at("drift").at(1).at("status") == "unapplied");
    CHECK(fixture.listed_default() == "mock");

    const HttpResponse reloaded = fixture.call("POST", "/v1/admin/reload");
    REQUIRE(reloaded.status == 200);
    const nlohmann::json report = nlohmann::json::parse(reloaded.body);
    CHECK(report.at("reloaded") == true);
    CHECK(report.at("trigger") == "route");
    CHECK(field_names(report.at("applied")) ==
          std::vector<std::string>{"backends.mock2", "models.default"});
    CHECK(report.at("refused").is_null());

    served = fixture.json("GET", "/v1/admin/served");
    CHECK(served.at("matches_file") == true);
    CHECK(served.at("drift").empty());
    CHECK(served.at("last_reload").at("trigger") == "route");
    CHECK(fixture.listed_default() == "mock2");

    // A chat naming the new backend answers on it.
    const nlohmann::json chat{
        {"model", "mock2"},
        {"messages", nlohmann::json::array({{{"role", "user"}, {"content", "hi"}}})}};
    const HttpResponse answered = fixture.call("POST", "/v1/chat/completions", chat.dump());
    INFO(answered.body);
    CHECK(answered.status == 200);
}

TEST_CASE("a reload names who asked for it", "[62b][httpserver][admin][served]") {
    const Fixture fixture;
    CHECK(fixture.json("POST", "/v1/admin/reload", R"({"trigger": "cli"})").at("trigger") == "cli");
    CHECK(fixture.json("POST", "/v1/admin/reload", R"({"trigger": "verb"})").at("trigger") ==
          "verb");
    CHECK(fixture.call("POST", "/v1/admin/reload", R"({"trigger": "signal"})").status == 400);
    CHECK(fixture.call("POST", "/v1/admin/reload", "[1]").status == 400);
}

TEST_CASE("a request's snapshot outlives a reload", "[62b][httpserver][served]") {
    const Fixture fixture;
    const std::shared_ptr<const ServedSnapshot> before = fixture.holder->current();
    fixture.write(kWithMock2);
    REQUIRE(fixture.holder->reload("verb").reloaded);
    CHECK(before->options.default_backend == "mock");
    CHECK(before->engine->config().find_backend("mock2") == nullptr);
    CHECK(fixture.holder->current()->options.default_backend == "mock2");
}

TEST_CASE("a file that would not start the server is refused, and the old set serves",
          "[62b][httpserver][admin][served]") {
    const Fixture fixture;
    SECTION("it does not parse") {
        fixture.write("{ \"backends\": ");
    }
    SECTION("its default names nothing") {
        fixture.write(R"({"backends": {"mock": {"type": "mock", "model": "mock-1"}},
                          "models": {"default": "gone"}})");
    }
    const HttpResponse refused = fixture.call("POST", "/v1/admin/reload");
    INFO(refused.body);
    CHECK(refused.status == 409);
    const nlohmann::json error = nlohmann::json::parse(refused.body).at("error");
    CHECK(error.at("type") == "config_refused");
    CHECK_FALSE(error.at("message").get<std::string>().empty());
    CHECK(error.at("reload").at("reloaded") == false);
    CHECK(fixture.listed_default() == "mock");
    const nlohmann::json chat{
        {"messages", nlohmann::json::array({{{"role", "user"}, {"content", "hi"}}})}};
    CHECK(fixture.call("POST", "/v1/chat/completions", chat.dump()).status == 200);
}

TEST_CASE("a default -m holds is said as held, and keeps serving",
          "[62b][httpserver][admin][served]") {
    const Fixture fixture{apogee::httpserver::HeldFlags{.model = true}};
    fixture.write(kWithMock2);
    const nlohmann::json report = fixture.json("POST", "/v1/admin/reload");
    REQUIRE(report.at("held_by_flag").size() == 1);
    CHECK(report.at("held_by_flag").at(0) ==
          nlohmann::json{{"field", "models.default"}, {"flag", "-m"}});
    CHECK(field_names(report.at("applied")) == std::vector<std::string>{"backends.mock2"});
    CHECK(fixture.listed_default() == "mock");
    const nlohmann::json drift = fixture.json("GET", "/v1/admin/served").at("drift");
    REQUIRE(drift.size() == 1);
    CHECK(drift.at(0).at("status") == "held_by_flag");
    CHECK(drift.at(0).at("flag") == "-m");
}

TEST_CASE("a TLS file is owed to a restart across reloads", "[62b][httpserver][served]") {
    const Fixture fixture;
    fixture.write(R"({
      "backends": {"mock": {"type": "mock", "model": "mock-1", "api_key": "sk-served-0000"}},
      "models": {"default": "mock"},
      "permissions": {"write_file": "ask"},
      "tools": {"allowed_hosts": ["example.com"]},
      "serve": {"tls_cert": "/certs/server.pem"}
    })");
    const apogee::httpserver::ReloadReport first = fixture.holder->reload("verb");
    CHECK(first.any(apogee::httpserver::FieldStanding::Restart));
    // Nothing changed since; it is still owed.
    const apogee::httpserver::ReloadReport second = fixture.holder->reload("verb");
    CHECK(second.any(apogee::httpserver::FieldStanding::Restart));
    const nlohmann::json drift = fixture.json("GET", "/v1/admin/served").at("drift");
    REQUIRE(drift.size() == 1);
    CHECK(drift.at(0).at("field") == "serve.tls_cert");
    CHECK(drift.at(0).at("status") == "restart");
    CHECK_FALSE(drift.at(0).at("why").get<std::string>().empty());
}

TEST_CASE("an admin write the server applied answers applied, no restart",
          "[62b][httpserver][admin][served]") {
    const Fixture fixture;
    const nlohmann::json put =
        fixture.json("PUT", "/v1/admin/permissions/run_command", R"({"level": "allow"})");
    CHECK(put.at("restart_required") == false);
    CHECK(field_names(put.at("applied")) == std::vector<std::string>{"permissions.run_command"});
    CHECK(fixture.json("GET", "/v1/admin/permissions").at("drift").empty());
    CHECK(
        fixture.json("GET", "/v1/admin/served").at("served").at("permissions").at("run_command") ==
        "allow");

    // A hand edit the server has not applied shows on the listing.
    fixture.write(R"({
      "backends": {"mock": {"type": "mock", "model": "mock-1", "api_key": "sk-served-0000"}},
      "models": {"default": "mock"},
      "permissions": {"write_file": "ask", "run_command": "allow"},
      "tools": {"allowed_hosts": ["example.com", "docs.python.org"]}
    })");
    const nlohmann::json hosts = fixture.json("GET", "/v1/admin/allowed-hosts");
    REQUIRE(hosts.at("drift").size() == 1);
    CHECK(hosts.at("drift").at(0).at("field") == "tools.allowed_hosts");
    CHECK(fixture.json("GET", "/v1/admin/permissions").at("drift").empty());
}

TEST_CASE("the served document and the drift never carry a secret",
          "[62b][httpserver][admin][served][leak]") {
    const Fixture fixture;
    fixture.write(R"({
      "backends": {"mock": {"type": "mock", "model": "mock-1", "api_key": "sk-on-disk-9999"}},
      "models": {"default": "mock"},
      "permissions": {"write_file": "ask"},
      "tools": {"allowed_hosts": ["example.com"]}
    })");
    const std::string served = fixture.call("GET", "/v1/admin/served").body;
    CHECK(served.find("sk-") == std::string::npos);
    CHECK(served.find("api_key_set") != std::string::npos);
    CHECK(served.find("backends.mock.api_key") != std::string::npos);
    const std::string reloaded = fixture.call("POST", "/v1/admin/reload").body;
    CHECK(reloaded.find("backends.mock.api_key") != std::string::npos);
    CHECK(reloaded.find("sk-") == std::string::npos);
}

TEST_CASE("a plane with no holder says it does not reload", "[62b][httpserver][admin][served]") {
    const HttpRequest request;
    CHECK(apogee::httpserver::admin_reload(nullptr, request).status == 501);
    CHECK(apogee::httpserver::admin_served(nullptr).status == 501);
    SnapshotHolder fixed{std::make_shared<ServedSnapshot>()};
    CHECK(apogee::httpserver::admin_reload(&fixed, request).status == 501);
}
