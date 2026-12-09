#include "devicetools/host.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "agent/tool.h"
#include "agent/tool_definition.h"
#include "platform/child_process.h"
#include "support/env_guard.h"
#include "tools/toolsets.h"

/// Device tools, the device's side (60b): the native file, shell and git
/// toolsets under the grant, every call through this device's own gate.
namespace {

using apogee::agent::DispatchContext;
using apogee::agent::GateRequest;
using apogee::agent::Permission;
using apogee::devicetools::grant_refusal;
using apogee::devicetools::Host;
using apogee::devicetools::HostOptions;
using nlohmann::json;

constexpr const char* kPlantedKey = "sk-ant-device-tools-planted-60b";

struct Device {
    apogee::testing::TempDir temp{"devicetools-" + std::to_string(std::random_device{}())};
    std::filesystem::path home = temp.path() / "home";
    std::filesystem::path root = home / ".apogee";
    std::filesystem::path project = home / "project";

    Device() {
        std::filesystem::create_directories(root / "secrets");
        std::filesystem::create_directories(project);
        std::ofstream{root / "secrets" / "credentials.json"} << kPlantedKey;
        std::ofstream{project / "notes.txt"} << "hello\n";
        std::ofstream{home / "outside.txt"} << "not granted\n";
    }

    [[nodiscard]] std::filesystem::path grant() const {
        return std::filesystem::canonical(project);
    }
};

[[nodiscard]] json request(const std::string& name, const json& arguments) {
    return json{{"type", "tool_request"},
                {"call_id", "dt-1"},
                {"device", "mac"},
                {"name", name},
                {"arguments", arguments}};
}

[[nodiscard]] std::string contents_of(const std::filesystem::path& path) {
    std::ifstream in{path};
    return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

}  // namespace

TEST_CASE("a grant of the root, the home folder or one holding the Apogee root is refused",
          "[devicetools][60b]") {
    Device device;
    std::filesystem::path canonical;
    CHECK(grant_refusal(device.project, device.root, device.home, canonical).empty());
    CHECK(canonical == device.grant());
    CHECK(grant_refusal("/", device.root, device.home, canonical).find("root") !=
          std::string::npos);
    CHECK(grant_refusal(device.home, device.root, device.home, canonical).find("home folder") !=
          std::string::npos);
    // A folder that holds the Apogee root, where its secrets are.
    CHECK(
        grant_refusal(device.temp.path(), device.root, device.temp.path() / "elsewhere", canonical)
            .find("holds this device's Apogee root") != std::string::npos);
    CHECK(grant_refusal(device.root / "secrets", device.root, device.home, canonical)
              .find("inside this device's Apogee root") != std::string::npos);
    CHECK(grant_refusal(device.home / "missing", device.root, device.home, canonical)
              .find("is not a folder") != std::string::npos);
    CHECK(grant_refusal("", device.root, device.home, canonical).find("--grant") !=
          std::string::npos);
}

TEST_CASE("the host offers only the file, shell and git toolsets under the grant, less disabled",
          "[devicetools][60b]") {
    Device device;
    const Host host{HostOptions{.grant = device.grant()}};
    std::set<std::string> names;
    for (const std::string& name : host.registry().names()) {
        names.insert(name);
    }
    CHECK(names.contains("read_file"));
    CHECK(names.contains("write_file"));
    // Every tool is the file, shell or git toolset's: notes, retrieval, the
    // graph and the web stay the server's.
    for (const std::string& name : names) {
        INFO(name);
        const std::string toolset = apogee::tools::toolset_of(name);
        CHECK((toolset == "fs" || toolset == "shell" || toolset == "git"));
    }
    if (apogee::platform::supports_child_processes()) {
        CHECK(names.contains("run_command"));
        CHECK(names.contains("git_status"));
    }
    const Host quiet{HostOptions{.grant = device.grant(), .disabled = {"shell", "git"}}};
    CHECK(quiet.registry().find("run_command") == nullptr);
    CHECK(quiet.registry().find("git_status") == nullptr);
    CHECK(quiet.registry().find("read_file") != nullptr);
}

TEST_CASE("the declaration is the definitions and the grant, and never a credential",
          "[devicetools][60b]") {
    Device device;
    const Host host{HostOptions{.grant = device.grant()}};
    const json line = host.declaration("mac");
    CHECK(line.at("type") == "tools");
    CHECK(line.at("device") == "mac");
    CHECK(line.at("grant") == device.grant().string());
    REQUIRE(line.at("tools").size() == host.registry().size());
    for (const json& entry : line.at("tools")) {
        std::string error;
        const auto definition = apogee::agent::from_json(entry, error);
        REQUIRE(definition.has_value());
        CHECK(apogee::agent::validate(*definition).empty());
    }
    CHECK(line.dump().find(kPlantedKey) == std::string::npos);
    CHECK_FALSE(host.declaration().contains("device"));
}

TEST_CASE("a path outside the grant is refused, and the Apogee root's secrets with it",
          "[devicetools][60b]") {
    Device device;
    const Host host{HostOptions{.grant = device.grant()}};
    DispatchContext context;
    context.permission = [](const GateRequest&) { return Permission::Allow; };
    for (const std::string& path :
         {std::string{"../outside.txt"}, (device.root / "secrets" / "credentials.json").string()}) {
        INFO(path);
        const json result = host.run(request("read_file", {{"path", path}}), context);
        CHECK(result.at("is_error") == true);
        CHECK(result.dump().find(kPlantedKey) == std::string::npos);
        CHECK(result.dump().find("not granted") == std::string::npos);
    }
    const json inside = host.run(request("read_file", {{"path", "notes.txt"}}), context);
    CHECK(inside.at("type") == "tool_result");
    CHECK(inside.at("call_id") == "dt-1");
    CHECK(inside.at("is_error") == false);
    CHECK(inside.at("content").get<std::string>().find("hello") != std::string::npos);
}

TEST_CASE("the device's ask asks the device's own confirm, and its answer decides",
          "[devicetools][60b]") {
    Device device;
    const Host host{HostOptions{.grant = device.grant()}};
    std::vector<std::string> asked;
    bool yes = false;
    DispatchContext context;
    context.permission = [](const GateRequest&) { return Permission::Ask; };
    context.confirm = [&asked, &yes](const GateRequest& request) {
        asked.push_back(std::string{request.tool} + " " + std::string{request.target});
        return yes;
    };
    const json arguments{{"path", "notes.txt"}, {"content", "changed\n"}};
    const json refused = host.run(request("write_file", arguments), context);
    CHECK(refused.at("is_error") == true);
    CHECK(contents_of(device.project / "notes.txt") == "hello\n");
    yes = true;
    const json allowed = host.run(request("write_file", arguments), context);
    CHECK(allowed.at("is_error") == false);
    CHECK(contents_of(device.project / "notes.txt") == "changed\n");
    REQUIRE(asked.size() == 2);
    CHECK(asked.front().starts_with("write_file "));
    // A deny decides without asking.
    context.permission = [](const GateRequest&) { return Permission::Deny; };
    const json denied = host.run(
        request("write_file", json{{"path", "notes.txt"}, {"content", "again\n"}}), context);
    CHECK(denied.at("is_error") == true);
    CHECK(asked.size() == 2);
    CHECK(contents_of(device.project / "notes.txt") == "changed\n");
}

TEST_CASE("a result is cut at the device's read limit before it is sent", "[devicetools][60b]") {
    Device device;
    std::ofstream{device.project / "big.txt"} << std::string(4096, 'y');
    const Host host{HostOptions{.grant = device.grant(), .read_limit = 100}};
    DispatchContext context;
    const json result = host.run(request("read_file", {{"path", "big.txt"}}), context);
    const std::string content = result.at("content").get<std::string>();
    CHECK(content.find("[cut at 100 of") != std::string::npos);
    CHECK(content.size() < 200);
}
