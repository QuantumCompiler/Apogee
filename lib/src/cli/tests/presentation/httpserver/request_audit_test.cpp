#include "httpserver/request_audit.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "agent/tool.h"
#include "audit/audit.h"
#include "backends/mock.h"
#include "contracts/config.h"
#include "events/bus.h"
#include "harness/harness.h"
#include "httpserver/activity.h"
#include "httpserver/admin.h"
#include "httpserver/device_auth.h"
#include "httpserver/handler.h"
#include "httpserver/jobs.h"
#include "httpserver/mux.h"
#include "httpserver/scope_file.h"
#include "platform/platform.h"
#include "secrets/devices.h"
#include "support/env_guard.h"

/// One request's audit entry (62f): the outcome decided at its end, a
/// sink that records only when something lands in it, each served permission
/// decision by tool and authority alone, a device's child handed its caller,
/// and a server that serves on when its audit cannot be written.
namespace {

using apogee::agent::GateRequest;
using apogee::agent::Permission;
using apogee::httpserver::RequestAudit;

struct Home {
    apogee::testing::TempDir home{"request-audit-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::path dir = home.path() / "audit";

    Home() {
        apogee::audit::open(apogee::audit::RecorderOptions{.dir = dir});
    }

    ~Home() {
        apogee::audit::close();
    }

    Home(const Home&) = delete;
    Home& operator=(const Home&) = delete;
    Home(Home&&) = delete;
    Home& operator=(Home&&) = delete;

    [[nodiscard]] std::vector<nlohmann::json> entries() const {
        std::vector<nlohmann::json> out;
        std::error_code code;
        for (const auto& item : std::filesystem::directory_iterator(dir, code)) {
            std::ifstream in{item.path(), std::ios::binary};
            for (std::string line; std::getline(in, line);) {
                if (!line.empty()) {
                    out.push_back(nlohmann::json::parse(line));
                }
            }
        }
        return out;
    }
};

apogee::audit::AuditEntry base(std::string action) {
    apogee::audit::AuditEntry entry;
    entry.actor = apogee::audit::Actor{.kind = "device", .name = "phone", .peer = "10.0.0.2"};
    entry.door = "inference";
    entry.action = std::move(action);
    return entry;
}

}  // namespace

TEST_CASE("a request's outcome is decided at its end: ok, error, refused, failed, cancelled",
          "[httpserver][audit][62f]") {
    const Home home;
    {
        RequestAudit ok{base("POST /v1/chat/completions"), true};
        ok.status(200);
        ok.backend("mock");
        ok.session("s-1");
        ok.tokens(12, 34, false);
    }
    {
        RequestAudit bad{base("POST /v1/chat/completions"), true};
        bad.status(400);
        bad.reason("invalid_request_error");
    }
    {
        RequestAudit failed{base("POST /v1/chat/completions"), true};
        failed.status(200);
        failed.failed();
    }
    {
        RequestAudit cancelled{base("POST /v1/chat/completions"), true};
        cancelled.status(200);
        cancelled.cancelled();
    }
    {
        // A 403 keeps the caller the gate knew; a 401 names nobody.
        RequestAudit forbidden{base("POST /v1/harness/run"), true};
        forbidden.status(403);
        forbidden.refused_by_gate({});
    }
    {
        RequestAudit unknown{base("POST /v1/chat/completions"), true};
        unknown.status(401);
        unknown.refused_by_gate("10.0.0.9");
    }
    const std::vector<nlohmann::json> entries = home.entries();
    REQUIRE(entries.size() == 6);
    CHECK(entries.at(0).at("outcome") == "ok");
    CHECK(entries.at(0).at("backend") == "mock");
    CHECK(entries.at(0).at("session") == "s-1");
    CHECK(entries.at(0).at("tokens").at("prompt") == 12);
    CHECK(entries.at(0).at("tokens").at("completion") == 34);
    CHECK(entries.at(1).at("outcome") == "error");
    CHECK(entries.at(1).at("reason") == "invalid_request_error");
    CHECK(entries.at(2).at("outcome") == "error");
    CHECK(entries.at(3).at("outcome") == "error");
    CHECK(entries.at(4).at("outcome") == "refused");
    CHECK(entries.at(4).at("actor").at("name") == "phone");
    CHECK(entries.at(5).at("outcome") == "refused");
    CHECK(entries.at(5).at("actor") == nlohmann::json{{"kind", "unknown"}, {"peer", "10.0.0.9"}});
}

TEST_CASE("a read's entry records nothing unless a change lands in it",
          "[httpserver][audit][62f]") {
    const Home home;
    {
        RequestAudit read{base("GET /v1/admin/config"), false};
    }
    CHECK(home.entries().empty());
    {
        const auto read =
            std::make_shared<RequestAudit>(base("POST /v1/admin/config/format"), false);
        const apogee::audit::ScopedActor scope{read->scope(read)};
        apogee::audit::AuditEntry change;
        change.target = {"models.default"};
        change.detail["default"] = "mock";
        apogee::audit::record(apogee::audit::in_scope(change));
        read->status(200);
    }
    const std::vector<nlohmann::json> entries = home.entries();
    REQUIRE(entries.size() == 1);
    CHECK(entries.at(0).at("action") == "POST /v1/admin/config/format");
    CHECK(entries.at(0).at("target") == nlohmann::json::array({"models.default"}));
    CHECK(entries.at(0).at("detail").at("default") == "mock");
}

TEST_CASE("a served permission decision names the tool and its authority, never its target",
          "[httpserver][audit][62f]") {
    const Home home;
    const auto request = std::make_shared<RequestAudit>(base("POST /v1/chat/completions"), true);
    const auto decide = [](Permission answer) {
        return apogee::agent::PermissionChecker{[answer](const GateRequest&) { return answer; }};
    };
    const GateRequest gate{.tool = "write_file",
                           .target = "/Users/someone/secret-plans-ostrich.txt",
                           .detail = "+ the diff body-narwhal"};
    CHECK(apogee::httpserver::audited_permission(decide(Permission::Allow), request)(gate) ==
          Permission::Allow);
    CHECK(apogee::httpserver::audited_permission(decide(Permission::Deny), request)(gate) ==
          Permission::Deny);
    CHECK(apogee::httpserver::audited_permission(decide(Permission::Ask), request)(gate) ==
          Permission::Ask);
    // A null request is the checker unchanged.
    CHECK(apogee::httpserver::audited_permission(decide(Permission::Allow), nullptr)(gate) ==
          Permission::Allow);
    const std::vector<nlohmann::json> entries = home.entries();
    REQUIRE(entries.size() == 3);
    for (const nlohmann::json& entry : entries) {
        CHECK(entry.at("action") == "permission");
        CHECK(entry.at("target") == nlohmann::json::array({"write_file"}));
        CHECK(entry.at("actor").at("name") == "phone");
        CHECK(entry.at("door") == "inference");
    }
    CHECK(entries.at(0).at("detail") ==
          nlohmann::json{{"decision", "allow"}, {"authority", "config"}});
    CHECK(entries.at(0).at("outcome") == "ok");
    CHECK(entries.at(1).at("detail") ==
          nlohmann::json{{"decision", "deny"}, {"authority", "config"}});
    CHECK(entries.at(1).at("reason") == "permission_denied");
    CHECK(entries.at(2).at("detail") ==
          nlohmann::json{{"decision", "deny"}, {"authority", "nobody"}});
    std::ostringstream all;
    for (const nlohmann::json& entry : entries) {
        all << entry.dump();
    }
    CHECK(all.str().find("ostrich") == std::string::npos);
    CHECK(all.str().find("narwhal") == std::string::npos);
}

TEST_CASE("a device's child is handed its caller by a scope file with no scope",
          "[httpserver][audit][scope][62f]") {
    apogee::secrets::DeviceView phone;
    phone.name = "phone";
    phone.kind = "phone";
    const apogee::httpserver::ScopeGrant grant = apogee::httpserver::grant_of(phone, "harness");
    CHECK_FALSE(grant.is_app());
    std::string error;
    const std::unique_ptr<apogee::httpserver::ScopeFile> file =
        apogee::httpserver::ScopeFile::write(grant, {}, error);
    REQUIRE(file != nullptr);
    std::ifstream in{file->path(), std::ios::binary};
    const nlohmann::json written = nlohmann::json::parse(in);
    CHECK(written.at("caller") == nlohmann::json{{"kind", "device"}, {"door", "harness"}});
    CHECK_FALSE(written.contains("scope"));
    const std::optional<apogee::httpserver::ScopeGrant> read =
        apogee::httpserver::read_scope_file(file->path(), error);
    REQUIRE(read.has_value());
    CHECK(read->kind == "device");
    CHECK(read->door == "harness");
    CHECK(read->device == "phone");
    CHECK_FALSE(read->is_app());
}

TEST_CASE("a server whose audit cannot be written serves on, and says so once",
          "[httpserver][audit][anti-goal][62f]") {
    const apogee::testing::TempDir home{"audit-down-" + std::to_string(std::random_device{}())};
    const apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    // The audit directory's place is a file: nothing can be written there.
    const std::filesystem::path blocked = home.path() / "audit";
    std::ofstream{blocked} << "not a directory\n";
    std::vector<std::string> reports;
    apogee::audit::open(apogee::audit::RecorderOptions{
        .dir = blocked, .report = [&reports](const std::string& why) { reports.push_back(why); }});

    apogee::harness::Harness harness{apogee::harness::parse_config(
        "models:\n  default: mock\nbackends:\n  mock:\n    type: mock\n    model: m\n", "<t>")};
    harness.register_provider("mock", std::make_shared<apogee::backends::MockProvider>(
                                          apogee::backends::MockProvider::Options{}));
    harness.use_default_router();
    apogee::httpserver::HandlerOptions served;
    served.served = {"mock"};
    served.default_backend = "mock";
    apogee::httpserver::Handler handler{harness, std::move(served), nullptr};
    apogee::httpserver::ActivityTable activity;
    apogee::events::Bus bus;
    apogee::httpserver::JobRegistry jobs{bus};
    apogee::httpserver::AdminOptions admin_options;
    admin_options.config_path = home.path() / "config" / "config.json";
    admin_options.activity = &activity;
    apogee::httpserver::AdminHandler admin{admin_options, jobs, bus};
    apogee::httpserver::Mux mux{handler, admin, "audit-down-admin-token-0123456789"};
    mux.mount_activity(activity);
    for (int turn = 0; turn < 3; ++turn) {
        apogee::httpserver::HttpRequest request;
        request.method = "POST";
        request.path = "/v1/chat/completions";
        request.remote_address = "127.0.0.1";
        request.body = R"({"messages":[{"role":"user","content":"hi"}]})";
        CHECK(mux.dispatch(request).status == 200);
    }
    CHECK(reports.size() == 1);
    CHECK_FALSE(apogee::audit::last_failure().empty());
    apogee::audit::close();
}
