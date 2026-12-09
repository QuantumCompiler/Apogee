#include "contracts/config_diff.h"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

#include "contracts/config.h"

using apogee::harness::Config;
using apogee::harness::diff_configs;
using apogee::harness::FieldChange;
using apogee::harness::parse_config;

namespace {

constexpr const char* kBase = R"({
  "backends": {
    "mock": {"type": "mock", "model": "mock-1", "api_key": "sk-served-0000"}
  },
  "models": {"default": "mock"},
  "permissions": {"write_file": "ask"},
  "tools": {"allowed_hosts": ["example.com"]},
  "mcp_servers": {"files": {"command": "srv", "env": ["TOKEN=one"]}}
})";

Config base() {
    return parse_config(kBase, "<served>");
}

std::vector<std::string> fields(const std::vector<FieldChange>& changes) {
    std::vector<std::string> out;
    for (const FieldChange& change : changes) {
        out.push_back(change.field);
    }
    return out;
}

const FieldChange* find(const std::vector<FieldChange>& changes, const std::string& field) {
    for (const FieldChange& change : changes) {
        if (change.field == field) {
            return &change;
        }
    }
    return nullptr;
}

}  // namespace

TEST_CASE("equal configs differ in nothing", "[62b][config_diff]") {
    CHECK(diff_configs(base(), base()).empty());
}

TEST_CASE("each field family is named by its dotted path", "[62b][config_diff]") {
    Config file = base();
    file.backends["mock2"].model = "mock-2";
    file.backends["mock"].model = "mock-1b";
    file.models.default_backend = "mock2";
    file.permissions.levels["run_command"] = apogee::harness::PermissionLevel::Allow;
    file.tools.allowed_hosts.push_back("docs.python.org");
    file.mcp_servers["files"].args = {"--root", "/tmp"};
    file.mcp_servers["web"].command = "web";
    file.auto_rag = "notes";
    file.serve.tls_cert = "/certs/server.pem";

    const std::vector<FieldChange> changes = diff_configs(base(), file);
    CHECK(fields(changes) == std::vector<std::string>{"backends.mock.model", "backends.mock2",
                                                      "models.default", "permissions.run_command",
                                                      "tools.allowed_hosts", "mcp_servers.files",
                                                      "mcp_servers.web", "auto_rag",
                                                      "serve.tls_cert"});

    const FieldChange* added = find(changes, "backends.mock2");
    REQUIRE(added != nullptr);
    CHECK(added->from.is_null());
    CHECK(added->to.at("model") == "mock-2");
    const FieldChange* level = find(changes, "permissions.run_command");
    REQUIRE(level != nullptr);
    CHECK(level->from.is_null());
    CHECK(level->to == "allow");
    const FieldChange* pointer = find(changes, "models.default");
    REQUIRE(pointer != nullptr);
    CHECK(pointer->from == "mock");
    CHECK(pointer->to == "mock2");
}

TEST_CASE("a removed entry is named with nothing on disk", "[62b][config_diff]") {
    Config file = base();
    file.mcp_servers.clear();
    const std::vector<FieldChange> changes = diff_configs(base(), file);
    const FieldChange* removed = find(changes, "mcp_servers.files");
    REQUIRE(removed != nullptr);
    CHECK(removed->to.is_null());
    CHECK(removed->from.at("command") == "srv");
}

TEST_CASE("a secret is named as changed and never carried", "[62b][config_diff][secrets]") {
    Config file = base();
    file.backends["mock"].api_key = "sk-on-disk-9999";
    file.mcp_servers["files"].env = {"TOKEN=two"};
    const std::vector<FieldChange> changes = diff_configs(base(), file);
    CHECK(fields(changes) ==
          std::vector<std::string>{"backends.mock.api_key", "mcp_servers.files"});
    for (const FieldChange& change : changes) {
        CHECK(change.redacted);
        const std::string dumped = apogee::harness::to_json(change).dump();
        CHECK(dumped.find("sk-") == std::string::npos);
        CHECK(dumped.find("TOKEN") == std::string::npos);
        CHECK(dumped.find("one") == std::string::npos);
        CHECK(dumped.find("two") == std::string::npos);
    }
}

TEST_CASE("a backend equal in every field is the same backend", "[62b][config_diff]") {
    const Config served = base();
    Config file = base();
    CHECK(apogee::harness::same_backend(served.backends.at("mock"), file.backends.at("mock")));
    file.backends["mock"].written_keys.emplace_back("model");  // how it was spelled
    CHECK(apogee::harness::same_backend(served.backends.at("mock"), file.backends.at("mock")));
    file.backends["mock"].api_key = "sk-other";
    CHECK_FALSE(
        apogee::harness::same_backend(served.backends.at("mock"), file.backends.at("mock")));
}

TEST_CASE("every serve key is named as it takes effect, a written default no change",
          "[config_diff][serve][62c]") {
    Config file = base();
    // The default written where nothing was: no change.
    file.serve.port = 8080;
    file.serve.openai_door = true;
    CHECK(diff_configs(base(), file).empty());

    file.serve.bind = "0.0.0.0";
    file.serve.port = 0;
    file.serve.allow_remote = true;
    file.serve.tls = "on";
    file.serve.tls_key = "/k.pem";
    file.serve.devices_only = true;
    file.serve.openai_door = false;
    file.serve.tools = true;
    file.serve.session_ttl = 5;
    const std::vector<FieldChange> changes = diff_configs(base(), file);
    CHECK(fields(changes) ==
          std::vector<std::string>{"serve.bind", "serve.port", "serve.allow_remote", "serve.tls",
                                   "serve.tls_key", "serve.devices_only", "serve.openai_door",
                                   "serve.tools", "serve.session_ttl"});
    const FieldChange* port = find(changes, "serve.port");
    REQUIRE(port != nullptr);
    CHECK(port->from == 8080);
    CHECK(port->to == 0);
}
