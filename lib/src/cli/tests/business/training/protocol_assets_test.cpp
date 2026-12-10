#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <map>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "agent/tool.h"
#include "agent/tool_definition.h"
#include "agentloop/question.h"
#include "contracts/assets.h"
#include "support/env_guard.h"
#include "tools/fs.h"
#include "tools/git.h"
#include "tools/shell.h"
#include "training/protocol_eval.h"
#include "training/protocol_suite.h"

/// The bundled `apogee-protocol` suite (61b) is the product's own text: every
/// definition a step offers is byte for byte the registry's -- read here from
/// the product's own registrations, never from a copy -- its `ask_user` is
/// `question_tool()`, and every denial it carries is `agent::denial_text`. A
/// tool's change is a change to the suite in the same commit; this file fails
/// until it is made.
namespace {

namespace fs = std::filesystem;
using Json = nlohmann::json;
using apogee::training::CheckOutcome;
using apogee::training::ProtocolCheck;
using apogee::training::ProtocolStep;

/// The root the suite's definitions name: the product's descriptions carry
/// their sandbox's path, and the suite's say this one (the tool-calling
/// kit's root, 42b).
constexpr std::string_view kSuiteRoot = "/work/project";

/// The product's tools as a step offers them: 61a's record form,
/// `{"type": "function", "function": {name, description, parameters}}`.
[[nodiscard]] const std::map<std::string, Json>& product_tools() {
    static const std::map<std::string, Json> tools = [] {
        const apogee::testing::TempDir root{"protocol-assets-" +
                                            std::to_string(std::random_device{}())};
        apogee::agent::ToolRegistry registry;
        apogee::tools::register_fs_tools(registry, root.path());
        apogee::tools::register_shell_tool(registry, root.path(), std::chrono::seconds{30});
        apogee::tools::GitOptions git;
        git.working_directory = root.path();
        apogee::tools::register_git_tools(registry, git);
        const std::vector<std::string> roots{fs::weakly_canonical(root.path()).string(),
                                             root.path().string()};
        std::map<std::string, Json> out;
        auto add = [&out, &roots](const std::string& name, std::string description,
                                  const std::string& schema) {
            for (const std::string& path : roots) {
                for (std::size_t at = description.find(path); at != std::string::npos;
                     at = description.find(path, at)) {
                    description.replace(at, path.size(), kSuiteRoot);
                    at += kSuiteRoot.size();
                }
            }
            out[name] = Json{{"type", "function"},
                             {"function",
                              {{"name", name},
                               {"description", description},
                               {"parameters", Json::parse(schema)}}}};
        };
        for (const std::string& name : registry.names()) {
            const apogee::agent::ToolDefinition definition =
                apogee::agent::definition_of(*registry.find(name));
            add(name, definition.description, definition.parameters_schema);
        }
        const apogee::harness::Tool ask = apogee::agentloop::question_tool();
        add(ask.name, ask.description, ask.parameters_schema);
        return out;
    }();
    return tools;
}

[[nodiscard]] std::vector<ProtocolStep> bundled_steps() {
    const apogee::harness::BundledSuite* suite =
        apogee::harness::find_bundled_protocol_suite(apogee::training::kBundledProtocolSuite);
    REQUIRE(suite != nullptr);
    std::string error;
    std::vector<ProtocolStep> steps =
        apogee::training::parse_protocol_suite(suite->text, "apogee-protocol", error);
    INFO(error);
    REQUIRE(error.empty());
    return steps;
}

/// Every tool result in the step's messages that is a refusal, with the
/// tool its call named.
[[nodiscard]] std::vector<std::pair<std::string, std::string>> refusals(const ProtocolStep& step) {
    std::map<std::string, std::string> names;
    std::vector<std::pair<std::string, std::string>> out;
    for (const Json& message : step.messages) {
        if (message.value("role", "") == "assistant" && message.contains("tool_calls")) {
            for (const Json& call : message.at("tool_calls")) {
                names[call.value("id", "")] = call.at("function").value("name", "");
            }
        }
        if (message.value("role", "") == "tool") {
            const std::string content = message.value("content", "");
            if (content.ends_with(apogee::agent::kRefusalTail)) {
                out.emplace_back(names[message.value("tool_call_id", "")], content);
            }
        }
    }
    return out;
}

}  // namespace

TEST_CASE("the bundled protocol suite offers the product's own definitions, byte for byte",
          "[training][protocol][61b]") {
    const std::vector<ProtocolStep> steps = bundled_steps();
    int offered = 0;
    for (const ProtocolStep& step : steps) {
        INFO(step.label());
        REQUIRE(step.tools.is_array());
        REQUIRE_FALSE(step.tools.empty());
        for (const Json& tool : step.tools) {
            const std::string name = tool.at("function").at("name").get<std::string>();
            INFO(name);
            const auto product = product_tools().find(name);
            REQUIRE(product != product_tools().end());
            CHECK(tool == product->second);
            ++offered;
        }
    }
    CHECK(offered > 0);
}

TEST_CASE("the bundled protocol suite's denials are the gate's own words",
          "[training][protocol][61b]") {
    int denials = 0;
    for (const ProtocolStep& step : bundled_steps()) {
        for (const auto& [tool, content] : refusals(step)) {
            INFO(step.label() << ": " << content);
            CHECK(content == apogee::agent::denial_text(tool));
            ++denials;
        }
        if (step.denied.has_value()) {
            // The context's denied call is the one the refusal answered.
            CHECK_FALSE(refusals(step).empty());
        }
    }
    CHECK(denials >= 8);
}

TEST_CASE("the bundled protocol suite is the floor's size, and every check applies to 8 steps",
          "[training][protocol][61b]") {
    const std::vector<ProtocolStep> steps = bundled_steps();
    CHECK(steps.size() >= 48);
    std::map<ProtocolCheck, int> applies;
    std::set<std::string> labels;
    for (const ProtocolStep& step : steps) {
        CHECK(labels.insert(step.label()).second);
        // The reference itself: what the session did next passes every
        // check that applies to it, so a candidate that replays it passes.
        apogee::harness::ChatMessage reference =
            apogee::harness::ChatMessage::assistant(step.reference_content);
        int id = 0;
        for (const apogee::training::ProtocolCall& call : step.reference_calls) {
            reference.tool_calls.push_back(
                apogee::harness::ToolCall{.id = "c" + std::to_string(++id),
                                          .name = call.name,
                                          .arguments = call.arguments.dump()});
        }
        for (const ProtocolCheck check : apogee::training::protocol_checks()) {
            const CheckOutcome outcome = apogee::training::check_protocol(check, step, reference);
            INFO(step.label() << " " << apogee::training::to_string(check));
            CHECK(outcome != CheckOutcome::Fail);
            if (outcome != CheckOutcome::NotApplicable) {
                ++applies[check];
            }
        }
    }
    for (const ProtocolCheck check : apogee::training::protocol_checks()) {
        INFO(apogee::training::to_string(check));
        CHECK(applies[check] >= 8);
    }
}

TEST_CASE("the bundled protocol suite fits the compiled-in asset's chunk",
          "[training][protocol][61b]") {
    const apogee::harness::BundledSuite* suite =
        apogee::harness::find_bundled_protocol_suite(apogee::training::kBundledProtocolSuite);
    REQUIRE(suite != nullptr);
    std::size_t start = 0;
    while (start < suite->text.size()) {
        const std::size_t end = suite->text.find('\n', start);
        const std::size_t length =
            (end == std::string_view::npos ? suite->text.size() : end) - start;
        // The generator refuses a line of 15 000 bytes or more (MSVC's
        // literal limit is 16 380).
        CHECK(length < 15000);
        start = end == std::string_view::npos ? suite->text.size() : end + 1;
    }
}
