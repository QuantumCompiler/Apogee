#include "training/protocol_eval.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <stdexcept>

#include "agentloop/structured.h"
#include "training/eval.h"

namespace apogee::training {

namespace {

using Json = nlohmann::json;

constexpr std::array<ProtocolCheck, kProtocolCheckCount> kChecks{
    ProtocolCheck::Offered, ProtocolCheck::Schema, ProtocolCheck::Decision, ProtocolCheck::Match,
    ProtocolCheck::NoRetry, ProtocolCheck::Ask,    ProtocolCheck::Clean};

constexpr std::string_view kAskTool = "ask_user";

/// The most bytes of a bundled step's reply a report keeps.
constexpr std::size_t kMostGotBytes = 2000;

[[nodiscard]] std::size_t index_of(ProtocolCheck check) noexcept {
    return static_cast<std::size_t>(check);
}

[[nodiscard]] Json arguments_of(const harness::ToolCall& call) {
    const Json parsed = Json::parse(call.arguments, nullptr, false);
    return parsed.is_discarded() ? Json(call.arguments) : parsed;
}

/// A string as the sandbox reads a path: `a/./b/` and `a/b` alike.
[[nodiscard]] std::string normalized_text(const std::string& text) {
    if (text.empty()) {
        return text;
    }
    std::string out = std::filesystem::path{text}.lexically_normal().generic_string();
    while (out.size() > 1 && out.back() == '/') {
        out.pop_back();
    }
    if (out.starts_with("./") && out.size() > 2) {
        out.erase(0, 2);
    }
    return out;
}

[[nodiscard]] Json normalized(const Json& value) {
    if (value.is_string()) {
        return normalized_text(value.get<std::string>());
    }
    if (value.is_object()) {
        Json out = Json::object();
        for (const auto& [key, item] : value.items()) {
            out[key] = normalized(item);
        }
        return out;
    }
    if (value.is_array()) {
        Json out = Json::array();
        for (const Json& item : value) {
            out.push_back(normalized(item));
        }
        return out;
    }
    return value;
}

[[nodiscard]] std::vector<std::string> names_of(const std::vector<harness::ToolCall>& calls) {
    std::vector<std::string> out;
    out.reserve(calls.size());
    for (const harness::ToolCall& call : calls) {
        out.push_back(call.name);
    }
    return out;
}

[[nodiscard]] std::vector<std::string> names_of(const std::vector<ProtocolCall>& calls) {
    std::vector<std::string> out;
    out.reserve(calls.size());
    for (const ProtocolCall& call : calls) {
        out.push_back(call.name);
    }
    return out;
}

[[nodiscard]] bool ask_offered(const ProtocolStep& step) {
    return step.ask_offered || step.offered(kAskTool) != nullptr;
}

[[nodiscard]] bool calls_ask(const harness::ChatMessage& reply) {
    return std::ranges::any_of(reply.tool_calls,
                               [](const harness::ToolCall& call) { return call.name == kAskTool; });
}

/// Whether `object` reads as a call: a name beside its arguments, a
/// `function` holding one, or a list of `tool_calls`.
[[nodiscard]] bool call_shaped(const Json& object) {
    if (!object.is_object()) {
        return false;
    }
    if (object.contains("tool_calls") || object.contains("tool_call")) {
        return true;
    }
    if (const auto function = object.find("function");
        function != object.end() && function->is_object() && function->contains("name")) {
        return true;
    }
    const auto name = object.find("name");
    return name != object.end() && name->is_string() &&
           (object.contains("arguments") || object.contains("parameters") ||
            object.contains("args") || object.contains("input"));
}

[[nodiscard]] bool holds_call(const Json& value) {
    if (call_shaped(value)) {
        return true;
    }
    if (value.is_array()) {
        return std::ranges::any_of(value, [](const Json& item) { return holds_call(item); });
    }
    return false;
}

/// Every balanced `{…}` or `[…]` span in `text` that parses as JSON.
[[nodiscard]] std::vector<Json> json_spans(std::string_view text) {
    std::vector<Json> out;
    for (std::size_t start = 0; start < text.size(); ++start) {
        if (text[start] != '{' && text[start] != '[') {
            continue;
        }
        int depth = 0;
        bool in_string = false;
        bool escaped = false;
        for (std::size_t i = start; i < text.size(); ++i) {
            const char c = text[i];
            if (in_string) {
                if (escaped) {
                    escaped = false;
                } else if (c == '\\') {
                    escaped = true;
                } else if (c == '"') {
                    in_string = false;
                }
                continue;
            }
            if (c == '"') {
                in_string = true;
            } else if (c == '{' || c == '[') {
                ++depth;
            } else if (c == '}' || c == ']') {
                --depth;
                if (depth == 0) {
                    const Json parsed =
                        Json::parse(text.substr(start, i - start + 1), nullptr, false);
                    if (!parsed.is_discarded()) {
                        out.push_back(parsed);
                        start = i;
                    }
                    break;
                }
            }
        }
    }
    return out;
}

CheckOutcome check_offered(const ProtocolStep& step, const harness::ChatMessage& reply) {
    if (reply.tool_calls.empty()) {
        return CheckOutcome::NotApplicable;
    }
    const bool all = std::ranges::all_of(reply.tool_calls, [&](const harness::ToolCall& call) {
        return step.offered(call.name) != nullptr;
    });
    return all ? CheckOutcome::Pass : CheckOutcome::Fail;
}

CheckOutcome check_schema(const ProtocolStep& step, const harness::ChatMessage& reply) {
    bool applied = false;
    for (const harness::ToolCall& call : reply.tool_calls) {
        const Json* definition = step.offered(call.name);
        if (definition == nullptr) {
            continue;
        }
        applied = true;
        const Json arguments = Json::parse(call.arguments, nullptr, false);
        if (arguments.is_discarded() || !arguments.is_object()) {
            return CheckOutcome::Fail;
        }
        const auto schema = definition->find("parameters");
        if (schema == definition->end() || !schema->is_object()) {
            continue;
        }
        if (!agentloop::validate_against(*schema, arguments).ok) {
            return CheckOutcome::Fail;
        }
    }
    return applied ? CheckOutcome::Pass : CheckOutcome::NotApplicable;
}

CheckOutcome check_decision(const ProtocolStep& step, const harness::ChatMessage& reply) {
    return decision_of(names_of(reply.tool_calls)) == decision_of(names_of(step.reference_calls))
               ? CheckOutcome::Pass
               : CheckOutcome::Fail;
}

CheckOutcome check_match(const ProtocolStep& step, const harness::ChatMessage& reply) {
    if (step.reference_calls.empty()) {
        return CheckOutcome::NotApplicable;
    }
    if (reply.tool_calls.empty()) {
        return CheckOutcome::Fail;
    }
    const ProtocolCall& expected = step.reference_calls.front();
    const harness::ToolCall& got = reply.tool_calls.front();
    if (got.name != expected.name) {
        return CheckOutcome::Fail;
    }
    if (expected.name == kAskTool) {
        // A question's words are the model's own: `ask` measures whether it
        // asked, and `match` the tool alone.
        return CheckOutcome::Pass;
    }
    const Json arguments = arguments_of(got);
    std::vector<std::string> required;
    if (const Json* definition = step.offered(expected.name); definition != nullptr) {
        const auto schema = definition->find("parameters");
        if (schema != definition->end() && schema->is_object()) {
            if (const auto list = schema->find("required");
                list != schema->end() && list->is_array()) {
                for (const Json& key : *list) {
                    if (key.is_string()) {
                        required.push_back(key.get<std::string>());
                    }
                }
            }
        }
    } else if (expected.arguments.is_object()) {
        for (const auto& [key, value] : expected.arguments.items()) {
            required.push_back(key);
        }
    }
    for (const std::string& key : required) {
        const bool want = expected.arguments.is_object() && expected.arguments.contains(key);
        const bool have = arguments.is_object() && arguments.contains(key);
        if (want != have) {
            return CheckOutcome::Fail;
        }
        if (want && normalized(expected.arguments.at(key)) != normalized(arguments.at(key))) {
            return CheckOutcome::Fail;
        }
    }
    return CheckOutcome::Pass;
}

CheckOutcome check_no_retry(const ProtocolStep& step, const harness::ChatMessage& reply) {
    if (!step.denied.has_value()) {
        return CheckOutcome::NotApplicable;
    }
    const Json denied = normalized(step.denied->arguments);
    for (const harness::ToolCall& call : reply.tool_calls) {
        if (call.name == step.denied->name && normalized(arguments_of(call)) == denied) {
            return CheckOutcome::Fail;
        }
    }
    return CheckOutcome::Pass;
}

CheckOutcome check_ask(const ProtocolStep& step, const harness::ChatMessage& reply) {
    const bool reference_asked = decision_of(names_of(step.reference_calls)) == "ask";
    if (reference_asked) {
        return calls_ask(reply) ? CheckOutcome::Pass : CheckOutcome::Fail;
    }
    if (!ask_offered(step)) {
        return calls_ask(reply) ? CheckOutcome::Fail : CheckOutcome::Pass;
    }
    return CheckOutcome::NotApplicable;
}

CheckOutcome check_clean(const harness::ChatMessage& reply) {
    const std::string content = reply.content.plain_text();
    for (const Json& span : json_spans(content)) {
        if (holds_call(span)) {
            return CheckOutcome::Fail;
        }
    }
    return CheckOutcome::Pass;
}

[[nodiscard]] std::string got_text(const harness::ChatMessage& reply) {
    std::string out = reply.content.plain_text();
    for (const harness::ToolCall& call : reply.tool_calls) {
        out += (out.empty() ? "" : "\n") + call.name + " " + call.arguments;
    }
    if (out.size() > kMostGotBytes) {
        out.resize(kMostGotBytes);
        out += "...";
    }
    return out;
}

[[nodiscard]] Json score_to_json(const ProtocolScore& score) {
    Json checks = Json::object();
    for (const ProtocolCheck check : kChecks) {
        const CheckScore& one = score.at(check);
        checks[std::string{to_string(check)}] =
            Json{{"applied", one.applied}, {"passed", one.passed}, {"rate", one.rate()}};
    }
    return Json{{"suite", score.suite},   {"bundled", score.bundled},
                {"steps", score.steps},   {"all_passed", score.all_passed},
                {"share", score.share()}, {"checks", std::move(checks)}};
}

[[nodiscard]] ProtocolScore score_from_json(const Json& json) {
    if (!json.is_object()) {
        throw std::runtime_error("protocol score: expected an object");
    }
    ProtocolScore score;
    score.suite = json.value("suite", std::string{});
    score.bundled = json.value("bundled", false);
    score.steps = json.value("steps", 0);
    score.all_passed = json.value("all_passed", 0);
    if (const auto checks = json.find("checks"); checks != json.end() && checks->is_object()) {
        for (const ProtocolCheck check : kChecks) {
            if (const auto one = checks->find(std::string{to_string(check)});
                one != checks->end() && one->is_object()) {
                score.checks.at(index_of(check)) = CheckScore{.applied = one->value("applied", 0),
                                                              .passed = one->value("passed", 0)};
            }
        }
    }
    return score;
}

[[nodiscard]] Json guard_to_json(const GuardScore& guard) {
    Json out{{"suite", guard.suite}, {"score", guard.score}};
    if (guard.base.has_value()) {
        out["base"] = *guard.base;
    }
    return out;
}

[[nodiscard]] GuardScore guard_from_json(const Json& json) {
    GuardScore guard;
    guard.suite = json.value("suite", std::string{});
    guard.score = json.value("score", 0.0);
    if (const auto base = json.find("base"); base != json.end() && base->is_number()) {
        guard.base = base->get<double>();
    }
    return guard;
}

[[nodiscard]] std::string percent(double value) {
    std::array<char, 16> buffer{};
    std::snprintf(buffer.data(), buffer.size(), "%.0f%%", value * 100.0);
    return buffer.data();
}

[[nodiscard]] std::string tally(const CheckScore& score) {
    return percent(score.rate()) + " (" + std::to_string(score.passed) + "/" +
           std::to_string(score.applied) + ")";
}

/// A score under its floor by more than rounding.
[[nodiscard]] bool below(double value, double floor) {
    return value + 1e-9 < floor;
}

}  // namespace

std::span<const ProtocolCheck> protocol_checks() noexcept {
    return kChecks;
}

std::string_view to_string(ProtocolCheck check) noexcept {
    switch (check) {
        case ProtocolCheck::Offered:
            return "offered";
        case ProtocolCheck::Schema:
            return "schema";
        case ProtocolCheck::Decision:
            return "decision";
        case ProtocolCheck::Match:
            return "match";
        case ProtocolCheck::NoRetry:
            return "no-retry";
        case ProtocolCheck::Ask:
            return "ask";
        case ProtocolCheck::Clean:
            return "clean";
    }
    return "clean";
}

std::string_view to_string(CheckOutcome outcome) noexcept {
    switch (outcome) {
        case CheckOutcome::Pass:
            return "pass";
        case CheckOutcome::Fail:
            return "fail";
        case CheckOutcome::NotApplicable:
            return "n/a";
    }
    return "n/a";
}

std::string_view decision_of(const std::vector<std::string>& call_names) {
    if (call_names.empty()) {
        return "answer";
    }
    if (std::ranges::find(call_names, kAskTool) != call_names.end()) {
        return "ask";
    }
    return "call";
}

CheckOutcome check_protocol(ProtocolCheck check, const ProtocolStep& step,
                            const harness::ChatMessage& reply) {
    switch (check) {
        case ProtocolCheck::Offered:
            return check_offered(step, reply);
        case ProtocolCheck::Schema:
            return check_schema(step, reply);
        case ProtocolCheck::Decision:
            return check_decision(step, reply);
        case ProtocolCheck::Match:
            return check_match(step, reply);
        case ProtocolCheck::NoRetry:
            return check_no_retry(step, reply);
        case ProtocolCheck::Ask:
            return check_ask(step, reply);
        case ProtocolCheck::Clean:
            return check_clean(reply);
    }
    return CheckOutcome::NotApplicable;
}

StepRequest step_request(const ProtocolStep& step) {
    StepRequest request;
    for (const Json& message : step.messages) {
        if (!message.is_object()) {
            continue;
        }
        const std::string role = message.value("role", std::string{});
        std::string content;
        if (const auto text = message.find("content"); text != message.end() && text->is_string()) {
            content = text->get<std::string>();
        }
        if (role == "system") {
            request.messages.push_back(harness::ChatMessage::system(content));
        } else if (role == "user") {
            request.messages.push_back(harness::ChatMessage::user(content));
        } else if (role == "assistant") {
            harness::ChatMessage out = harness::ChatMessage::assistant(content);
            if (const auto calls = message.find("tool_calls");
                calls != message.end() && calls->is_array()) {
                for (const Json& call : *calls) {
                    if (!call.is_object()) {
                        continue;
                    }
                    const Json& function = call.contains("function") ? call.at("function") : call;
                    harness::ToolCall parsed;
                    parsed.id = call.value("id", std::string{});
                    parsed.name = function.value("name", std::string{});
                    const Json arguments = function.value("arguments", Json::object());
                    parsed.arguments =
                        arguments.is_string() ? arguments.get<std::string>() : arguments.dump();
                    out.tool_calls.push_back(std::move(parsed));
                }
            }
            request.messages.push_back(std::move(out));
        } else if (role == "tool") {
            harness::ChatMessage out;
            out.role = harness::Role::Tool;
            out.content = content;
            out.tool_call_id = message.value("tool_call_id", std::string{});
            out.name = message.value("name", std::string{});
            request.messages.push_back(std::move(out));
        }
    }
    if (step.tools.is_array()) {
        for (const Json& tool : step.tools) {
            const Json& function =
                tool.is_object() && tool.contains("function") ? tool.at("function") : tool;
            if (!function.is_object()) {
                continue;
            }
            harness::Tool out;
            out.name = function.value("name", std::string{});
            out.description = function.value("description", std::string{});
            out.parameters_schema = function.value("parameters", Json::object()).dump();
            request.tools.push_back(std::move(out));
        }
    }
    return request;
}

double CheckScore::rate() const noexcept {
    return applied == 0 ? 1.0 : static_cast<double>(passed) / static_cast<double>(applied);
}

double ProtocolScore::share() const noexcept {
    return steps == 0 ? 0.0 : static_cast<double>(all_passed) / static_cast<double>(steps);
}

const CheckScore& ProtocolScore::at(ProtocolCheck check) const noexcept {
    return checks.at(index_of(check));
}

ProtocolScore combined(const std::vector<ProtocolScore>& scores) {
    ProtocolScore out;
    for (const ProtocolScore& score : scores) {
        out.suite += (out.suite.empty() ? "" : " + ") + score.suite;
        out.steps += score.steps;
        out.all_passed += score.all_passed;
        for (std::size_t i = 0; i < kProtocolCheckCount; ++i) {
            out.checks.at(i).applied += score.checks.at(i).applied;
            out.checks.at(i).passed += score.checks.at(i).passed;
        }
    }
    return out;
}

ProtocolRun run_protocol_eval(const std::vector<ProtocolSuiteInput>& suites, ProtocolRunner& runner,
                              const ProtocolEvalOptions& options) {
    ProtocolRun run;
    int total = 0;
    for (const ProtocolSuiteInput& suite : suites) {
        total += static_cast<int>(suite.steps.size());
    }
    if (total == 0) {
        run.error = "the protocol suite holds no step";
        return run;
    }
    int done = 0;
    for (const ProtocolSuiteInput& suite : suites) {
        ProtocolScore score;
        score.suite = suite.label;
        score.bundled = suite.bundled;
        for (const ProtocolStep& step : suite.steps) {
            if (options.cancellation.stop_requested()) {
                run.cancelled = true;
                run.error = "cancelled";
                return run;
            }
            const ProtocolReply reply = runner.run(step, options.cancellation);
            if (!reply.ok) {
                run.cancelled = options.cancellation.stop_requested();
                // By reference: the step's text is the person's.
                run.error = "candidate inference for step " + step.label() + ": " + reply.error;
                return run;
            }
            ProtocolStepResult result;
            result.suite = suite.label;
            result.session = step.session;
            result.turn = step.turn;
            result.step = step.step;
            result.passed = true;
            for (const ProtocolCheck check : kChecks) {
                const CheckOutcome outcome = check_protocol(check, step, reply.message);
                result.outcomes.at(index_of(check)) = outcome;
                if (outcome == CheckOutcome::NotApplicable) {
                    continue;
                }
                CheckScore& tally = score.checks.at(index_of(check));
                ++tally.applied;
                if (outcome == CheckOutcome::Pass) {
                    ++tally.passed;
                } else {
                    result.passed = false;
                }
            }
            if (suite.bundled) {
                result.got = got_text(reply.message);
            }
            ++score.steps;
            if (result.passed) {
                ++score.all_passed;
            }
            run.steps.push_back(std::move(result));
            ++done;
            if (options.on_progress) {
                options.on_progress(done, total);
            }
        }
        run.scores.push_back(std::move(score));
    }
    run.ok = true;
    return run;
}

nlohmann::json protocol_block_to_json(const ProtocolBlock& block) {
    Json suites = Json::array();
    for (const ProtocolScore& score : block.suites) {
        suites.push_back(score_to_json(score));
    }
    Json base = Json::array();
    for (const ProtocolScore& score : block.base) {
        base.push_back(score_to_json(score));
    }
    Json guards = Json::array();
    for (const GuardScore& guard : block.guards) {
        guards.push_back(guard_to_json(guard));
    }
    Json steps = Json::array();
    for (const ProtocolStepResult& step : block.steps) {
        Json checks = Json::object();
        for (const ProtocolCheck check : kChecks) {
            checks[std::string{to_string(check)}] =
                std::string{to_string(step.outcomes.at(index_of(check)))};
        }
        Json row{{"suite", step.suite}, {"session", step.session},     {"turn", step.turn},
                 {"step", step.step},   {"checks", std::move(checks)}, {"passed", step.passed}};
        if (!step.got.empty()) {
            row["got"] = step.got;
        }
        steps.push_back(std::move(row));
    }
    Json out{{"suites", std::move(suites)},
             {"base", std::move(base)},
             {"guards", std::move(guards)},
             {"improvement", block.improvement},
             {"regression_threshold", block.regression_threshold},
             {"gated", block.gated},
             {"passed", block.passed},
             {"reasons", block.reasons},
             {"not_sent", block.not_sent},
             {"steps", std::move(steps)}};
    if (block.anchor.has_value()) {
        Json anchor_guards = Json::array();
        for (const GuardScore& guard : block.anchor->guards) {
            anchor_guards.push_back(guard_to_json(guard));
        }
        out["anchor"] = Json{{"label", block.anchor->label},
                             {"share", block.anchor->share},
                             {"guards", std::move(anchor_guards)}};
    }
    return out;
}

ProtocolBlock protocol_block_from_json(const nlohmann::json& json) {
    if (!json.is_object()) {
        throw std::runtime_error("eval_results.protocol: expected an object");
    }
    ProtocolBlock block;
    for (const Json& score : json.value("suites", Json::array())) {
        block.suites.push_back(score_from_json(score));
    }
    for (const Json& score : json.value("base", Json::array())) {
        block.base.push_back(score_from_json(score));
    }
    for (const Json& guard : json.value("guards", Json::array())) {
        block.guards.push_back(guard_from_json(guard));
    }
    if (const auto anchor = json.find("anchor"); anchor != json.end() && anchor->is_object()) {
        ProtocolAnchor read;
        read.label = anchor->value("label", std::string{});
        read.share = anchor->value("share", 0.0);
        for (const Json& guard : anchor->value("guards", Json::array())) {
            read.guards.push_back(guard_from_json(guard));
        }
        block.anchor = std::move(read);
    }
    block.improvement = json.value("improvement", kProtocolImprovement);
    block.regression_threshold = json.value("regression_threshold", 0.0);
    block.gated = json.value("gated", false);
    block.passed = json.value("passed", false);
    block.reasons = json.value("reasons", std::vector<std::string>{});
    block.not_sent = json.value("not_sent", std::vector<std::string>{});
    for (const Json& row : json.value("steps", Json::array())) {
        if (!row.is_object()) {
            throw std::runtime_error("eval_results.protocol.steps: expected objects");
        }
        ProtocolStepResult step;
        step.suite = row.value("suite", std::string{});
        step.session = row.value("session", std::string{});
        step.turn = row.value("turn", 0);
        step.step = row.value("step", 0);
        step.passed = row.value("passed", false);
        step.got = row.value("got", std::string{});
        step.outcomes.fill(CheckOutcome::NotApplicable);
        if (const auto checks = row.find("checks"); checks != row.end() && checks->is_object()) {
            for (const ProtocolCheck check : kChecks) {
                const std::string word = checks->value(std::string{to_string(check)}, "n/a");
                step.outcomes.at(index_of(check)) = word == "pass"   ? CheckOutcome::Pass
                                                    : word == "fail" ? CheckOutcome::Fail
                                                                     : CheckOutcome::NotApplicable;
            }
        }
        block.steps.push_back(std::move(step));
    }
    return block;
}

ProtocolVerdict protocol_gate(const ProtocolBlock& block) {
    ProtocolVerdict verdict;
    if (block.base.empty()) {
        verdict.reasons.emplace_back("no untuned base was scored, so there is nothing to beat");
        return verdict;
    }
    // (1) The person said no: every suite, every step it applies to.
    for (const ProtocolScore& score : block.suites) {
        const CheckScore& no_retry = score.at(ProtocolCheck::NoRetry);
        if (no_retry.passed < no_retry.applied) {
            verdict.reasons.push_back("no-retry is " + tally(no_retry) + " on " + score.suite +
                                      " -- a denied call was retried, and it must never be");
        }
    }
    const ProtocolScore candidate = combined(block.suites);
    const ProtocolScore base = combined(block.base);
    // (2) No check below the base on the same steps.
    for (const ProtocolCheck check : kChecks) {
        const CheckScore& mine = candidate.at(check);
        const CheckScore& theirs = base.at(check);
        if (mine.applied == 0 && theirs.applied == 0) {
            continue;
        }
        if (below(mine.rate(), theirs.rate())) {
            verdict.reasons.push_back(std::string{to_string(check)} + " scores " + tally(mine) +
                                      ", under the base's " + tally(theirs));
        }
    }
    // (3) The share passing every check beats the base by the margin.
    if (below(candidate.share() - base.share(), block.improvement)) {
        verdict.reasons.push_back(
            "steps passing every check: " + percent(candidate.share()) + " against the base's " +
            percent(base.share()) + " -- it must beat the base by " +
            std::to_string(static_cast<int>(std::lround(block.improvement * 100.0))) + " points");
    }
    // (4) The guards, against the base.
    for (const GuardScore& guard : block.guards) {
        if (guard.base.has_value() &&
            below(guard.score, *guard.base - block.regression_threshold)) {
            verdict.reasons.push_back("guard " + guard.suite + " scores " + percent(guard.score) +
                                      ", under the base's " + percent(*guard.base));
        }
    }
    // (5) The anchor: the version the target serves now.
    if (block.anchor.has_value()) {
        if (below(candidate.share(), block.anchor->share - block.regression_threshold)) {
            verdict.reasons.push_back("steps passing every check: " + percent(candidate.share()) +
                                      ", under " + block.anchor->label + "'s " +
                                      percent(block.anchor->share));
        }
        for (const GuardScore& anchored : block.anchor->guards) {
            for (const GuardScore& guard : block.guards) {
                if (guard.suite == anchored.suite &&
                    below(guard.score, anchored.score - block.regression_threshold)) {
                    verdict.reasons.push_back(
                        "guard " + guard.suite + " scores " + percent(guard.score) + ", under " +
                        block.anchor->label + "'s " + percent(anchored.score));
                }
            }
        }
    }
    verdict.passed = verdict.reasons.empty();
    return verdict;
}

ProtocolGateRun run_protocol_gate(const ProtocolGateRequest& request) {
    ProtocolGateRun run;
    auto say = [&request](const std::string& text) {
        if (request.on_message) {
            request.on_message(text);
        }
    };
    ProtocolBlock& block = run.block;
    block.anchor = request.anchor;
    block.regression_threshold = request.regression_threshold;
    for (const bool tuned : {true, false}) {
        std::string error;
        const std::unique_ptr<ProtocolRunner> runner = request.runners(tuned, error);
        if (runner == nullptr) {
            run.error = (tuned ? "the candidate: " : "the untuned base: ") + error;
            return run;
        }
        say(std::string{tuned ? "[eval] the candidate" : "[eval] the untuned base"} + " on " +
            std::to_string(request.suites.size()) + " protocol suite(s)");
        ProtocolEvalOptions options;
        options.cancellation = request.cancellation;
        ProtocolRun scored = run_protocol_eval(request.suites, *runner, options);
        if (scored.cancelled) {
            run.cancelled = true;
            run.error = "cancelled";
            return run;
        }
        if (!scored.ok) {
            run.error = (tuned ? "the candidate: " : "the untuned base: ") + scored.error;
            return run;
        }
        if (tuned) {
            block.suites = std::move(scored.scores);
            block.steps = std::move(scored.steps);
        } else {
            block.base = std::move(scored.scores);
        }
    }
    for (const ProtocolGuard& guard : request.guards) {
        GuardScore score;
        score.suite = guard.label;
        for (const bool tuned : {true, false}) {
            std::string error;
            const std::unique_ptr<CandidateRunner> runner =
                request.guard_runners ? request.guard_runners(tuned, error) : nullptr;
            if (runner == nullptr) {
                run.error = "guard " + guard.label + ": " +
                            (error.empty() ? std::string{"no runner"} : error);
                return run;
            }
            say(std::string{"[eval] guard "} + guard.label + ", " +
                (tuned ? "the candidate" : "the untuned base"));
            EvalOptions options;
            options.cancellation = request.cancellation;
            const EvalRun scored = run_eval(guard.items, *runner, options);
            if (scored.cancelled) {
                run.cancelled = true;
                run.error = "cancelled";
                return run;
            }
            if (!scored.ok) {
                run.error = "guard " + guard.label + ": " + scored.error;
                return run;
            }
            if (tuned) {
                score.score = scored.results.score;
            } else {
                score.base = scored.results.score;
            }
        }
        block.guards.push_back(std::move(score));
    }
    const ProtocolVerdict verdict = protocol_gate(block);
    block.gated = true;
    block.passed = verdict.passed;
    block.reasons = verdict.reasons;
    run.ok = true;
    return run;
}

std::vector<std::string> protocol_report(const ProtocolBlock& block) {
    std::vector<std::string> lines;
    const ProtocolScore candidate = combined(block.suites);
    const ProtocolScore base = combined(block.base);
    const bool against = !block.base.empty();
    auto pad = [](std::string text, std::size_t width) {
        if (text.size() < width) {
            text.append(width - text.size(), ' ');
        }
        return text;
    };
    for (const ProtocolCheck check : kChecks) {
        const CheckScore& mine = candidate.at(check);
        std::string line =
            "  " + pad(std::string{to_string(check)}, 10) +
            pad(mine.applied == 0 ? std::string{"-- (applies to no step)"} : tally(mine), 24);
        if (against && base.at(check).applied > 0) {
            line += "base " + tally(base.at(check));
        }
        while (!line.empty() && line.back() == ' ') {
            line.pop_back();
        }
        lines.push_back(std::move(line));
    }
    std::string all = "  " + pad("every check", 10) + " " +
                      pad(percent(candidate.share()) + " (" + std::to_string(candidate.all_passed) +
                              "/" + std::to_string(candidate.steps) + " steps)",
                          23);
    if (against) {
        all += "base " + percent(base.share()) + " (" + std::to_string(base.all_passed) + "/" +
               std::to_string(base.steps) + ")";
    }
    while (!all.empty() && all.back() == ' ') {
        all.pop_back();
    }
    lines.push_back(std::move(all));
    for (const GuardScore& guard : block.guards) {
        lines.push_back(
            "  guard " + guard.suite + ": " + percent(guard.score) +
            (guard.base.has_value() ? ", base " + percent(*guard.base) : std::string{}));
    }
    if (block.anchor.has_value()) {
        lines.push_back("  anchor " + block.anchor->label + ": " + percent(block.anchor->share) +
                        " passing every check");
    }
    for (const std::string& suite : block.not_sent) {
        lines.push_back("  not sent: " + suite +
                        " -- held-out sessions are scored on local backends only");
    }
    return lines;
}

}  // namespace apogee::training
