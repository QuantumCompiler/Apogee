#include "training/protocol_suite.h"

#include <cstdint>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>

#include "agent/tool.h"
#include "contracts/sha256.h"

namespace apogee::training {

namespace {

using Json = nlohmann::json;

[[nodiscard]] Json parsed_arguments(const Json& value) {
    if (value.is_string()) {
        const Json parsed = Json::parse(value.get<std::string>(), nullptr, false);
        return parsed.is_discarded() ? value : parsed;
    }
    return value.is_null() ? Json::object() : value;
}

[[nodiscard]] Json call_to_json(const ProtocolCall& call) {
    return Json{{"name", call.name}, {"arguments", call.arguments}};
}

[[nodiscard]] ProtocolCall call_from_json(const Json& json) {
    if (!json.is_object()) {
        throw std::runtime_error("a call is not an object");
    }
    ProtocolCall call;
    call.name = json.value("name", std::string{});
    if (call.name.empty()) {
        throw std::runtime_error("a call has no name");
    }
    if (const auto arguments = json.find("arguments"); arguments != json.end()) {
        call.arguments = parsed_arguments(*arguments);
    }
    return call;
}

/// An OpenAI-style assistant message's calls, read as the record keeps them.
[[nodiscard]] std::vector<ProtocolCall> message_calls(const Json& message) {
    std::vector<ProtocolCall> out;
    const auto calls = message.find("tool_calls");
    if (calls == message.end() || !calls->is_array()) {
        return out;
    }
    for (const Json& call : *calls) {
        if (!call.is_object()) {
            continue;
        }
        const Json& function = call.contains("function") ? call.at("function") : call;
        if (!function.is_object()) {
            continue;
        }
        ProtocolCall parsed;
        parsed.name = function.value("name", std::string{});
        if (const auto arguments = function.find("arguments"); arguments != function.end()) {
            parsed.arguments = parsed_arguments(*arguments);
        }
        out.push_back(std::move(parsed));
    }
    return out;
}

[[nodiscard]] std::string text_of(const Json& message) {
    const auto content = message.find("content");
    if (content == message.end() || content->is_null()) {
        return {};
    }
    if (content->is_string()) {
        return content->get<std::string>();
    }
    // A list of parts: the text ones, joined.
    std::string out;
    if (content->is_array()) {
        for (const Json& part : *content) {
            if (part.is_object() && part.value("type", std::string{}) == "text") {
                out += part.value("text", std::string{});
            }
        }
    }
    return out;
}

/// The call just denied before the decision: the last tool result since the
/// person's last turn that carries the gate's refusal, mapped back to its
/// call by id.
[[nodiscard]] std::optional<ProtocolCall> denied_before(const Json& messages) {
    std::string denied_id;
    std::string denied_name;
    for (const Json& message : messages) {
        if (!message.is_object()) {
            continue;
        }
        const std::string role = message.value("role", std::string{});
        if (role == "user") {
            denied_id.clear();
            denied_name.clear();
        } else if (role == "tool") {
            const std::string content = text_of(message);
            if (content.starts_with("Error: ") && content.ends_with(agent::kRefusalTail)) {
                denied_id = message.value("tool_call_id", std::string{});
                denied_name = message.value("name", std::string{});
            }
        }
    }
    if (denied_id.empty() && denied_name.empty()) {
        return std::nullopt;
    }
    for (auto it = messages.rbegin(); it != messages.rend(); ++it) {
        if (!it->is_object() || it->value("role", std::string{}) != "assistant") {
            continue;
        }
        const auto calls = it->find("tool_calls");
        if (calls == it->end() || !calls->is_array()) {
            continue;
        }
        for (const Json& call : *calls) {
            if (!call.is_object() || call.value("id", std::string{}) != denied_id) {
                continue;
            }
            const Json& function = call.contains("function") ? call.at("function") : call;
            ProtocolCall out;
            out.name = function.value("name", std::string{});
            if (const auto arguments = function.find("arguments"); arguments != function.end()) {
                out.arguments = parsed_arguments(*arguments);
            }
            return out;
        }
    }
    return std::nullopt;
}

[[nodiscard]] bool blank(std::string_view line) {
    return line.find_first_not_of(" \t\r") == std::string_view::npos;
}

}  // namespace

std::string ProtocolStep::label() const {
    return session + "#" + std::to_string(turn) + "." + std::to_string(step);
}

const nlohmann::json* ProtocolStep::offered(std::string_view name) const {
    if (!tools.is_array()) {
        return nullptr;
    }
    for (const Json& tool : tools) {
        const Json& function =
            tool.is_object() && tool.contains("function") ? tool.at("function") : tool;
        if (function.is_object() && function.value("name", std::string{}) == name) {
            return &function;
        }
    }
    return nullptr;
}

nlohmann::json step_to_json(const ProtocolStep& step) {
    Json calls = Json::array();
    for (const ProtocolCall& call : step.reference_calls) {
        calls.push_back(call_to_json(call));
    }
    return Json{{"session", step.session},
                {"turn", step.turn},
                {"step", step.step},
                {"tools", step.tools},
                {"messages", step.messages},
                {"context",
                 {{"permission_mode", step.permission_mode},
                  {"ask_offered", step.ask_offered},
                  {"denied", step.denied.has_value() ? call_to_json(*step.denied) : Json()}}},
                {"reference", {{"content", step.reference_content}, {"calls", std::move(calls)}}}};
}

ProtocolStep step_from_json(const nlohmann::json& json) {
    if (!is_protocol_step(json)) {
        throw std::runtime_error("not a protocol step (it needs `messages` and a `reference`)");
    }
    ProtocolStep step;
    step.session = json.value("session", std::string{});
    if (step.session.empty()) {
        throw std::runtime_error("a step has no `session`");
    }
    step.turn = json.value("turn", 0);
    step.step = json.value("step", 0);
    step.tools = json.value("tools", Json::array());
    if (!step.tools.is_array()) {
        throw std::runtime_error("`tools` is not a list");
    }
    step.messages = json.at("messages");
    if (const auto context = json.find("context"); context != json.end() && context->is_object()) {
        step.permission_mode = context->value("permission_mode", std::string{});
        step.ask_offered = context->value("ask_offered", false);
        if (const auto denied = context->find("denied");
            denied != context->end() && !denied->is_null()) {
            step.denied = call_from_json(*denied);
        }
    }
    const Json& reference = json.at("reference");
    step.reference_content = reference.value("content", std::string{});
    if (const auto calls = reference.find("calls"); calls != reference.end()) {
        if (!calls->is_array()) {
            throw std::runtime_error("`reference.calls` is not a list");
        }
        for (const Json& call : *calls) {
            step.reference_calls.push_back(call_from_json(call));
        }
    }
    return step;
}

bool is_protocol_step(const nlohmann::json& line) noexcept {
    if (!line.is_object()) {
        return false;
    }
    const auto messages = line.find("messages");
    const auto reference = line.find("reference");
    return messages != line.end() && messages->is_array() && reference != line.end() &&
           reference->is_object();
}

std::optional<ProtocolStep> step_from_record(const nlohmann::json& record, std::string& error) {
    error.clear();
    if (!record.is_object()) {
        error = "not an object";
        return std::nullopt;
    }
    const auto apogee = record.find("apogee");
    if (apogee == record.end() || !apogee->is_object() ||
        apogee->value("chat", std::string{}).empty()) {
        error = "not a step record (no `apogee.chat`)";
        return std::nullopt;
    }
    const auto messages = record.find("messages");
    if (messages == record.end() || !messages->is_array() || messages->empty()) {
        error = "a step record with no messages";
        return std::nullopt;
    }
    const Json& last = messages->back();
    if (!last.is_object() || last.value("role", std::string{}) != "assistant") {
        error = "a step record whose last message is not the assistant's";
        return std::nullopt;
    }
    ProtocolStep step;
    step.session = apogee->value("chat", std::string{});
    step.turn = apogee->value("turn", 0);
    step.step = apogee->value("step", 0);
    step.permission_mode = apogee->value("permission_mode", std::string{});
    step.ask_offered = apogee->value("ask_offered", false);
    step.tools = record.value("tools", Json::array());
    step.messages = Json(messages->begin(), messages->end() - 1);
    step.denied = denied_before(step.messages);
    step.reference_content = text_of(last);
    step.reference_calls = message_calls(last);
    return step;
}

std::vector<ProtocolStep> parse_protocol_suite(std::string_view text, std::string_view origin,
                                               std::string& error) {
    error.clear();
    std::vector<ProtocolStep> steps;
    std::istringstream in{std::string{text}};
    std::string line;
    int number = 0;
    while (std::getline(in, line)) {
        ++number;
        if (blank(line)) {
            continue;
        }
        const Json row = Json::parse(line, nullptr, false);
        try {
            if (row.is_discarded()) {
                throw std::runtime_error("not a JSON object");
            }
            steps.push_back(step_from_json(row));
        } catch (const std::exception& e) {
            error = std::string{origin} + ":" + std::to_string(number) + ": " + e.what();
            return {};
        }
    }
    if (steps.empty()) {
        error = std::string{origin} + " holds no protocol step";
    }
    return steps;
}

std::vector<ProtocolStep> read_protocol_suite(const std::filesystem::path& path,
                                              std::string& error) {
    std::ifstream in{path, std::ios::binary};
    if (!in) {
        error = "cannot read the protocol suite " + path.string();
        return {};
    }
    std::ostringstream text;
    text << in.rdbuf();
    return parse_protocol_suite(text.str(), path.string(), error);
}

std::string protocol_suite_text(const std::vector<ProtocolStep>& steps) {
    std::string out;
    for (const ProtocolStep& step : steps) {
        out += step_to_json(step).dump(-1, ' ', false, Json::error_handler_t::replace);
        out += '\n';
    }
    return out;
}

bool looks_like_protocol_suite_text(std::string_view text) {
    std::istringstream in{std::string{text}};
    std::string line;
    while (std::getline(in, line)) {
        if (blank(line)) {
            continue;
        }
        return is_protocol_step(Json::parse(line, nullptr, false));
    }
    return false;
}

bool looks_like_protocol_suite(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    std::string line;
    while (in && std::getline(in, line)) {
        if (blank(line)) {
            continue;
        }
        return is_protocol_step(Json::parse(line, nullptr, false));
    }
    return false;
}

bool held_out(std::string_view session, double fraction) {
    const std::string hex = models::sha256_hex(session);
    const std::uint64_t value = std::stoull(hex.substr(0, 16), nullptr, 16);
    // The share of the 64-bit range under the value: [0, 1).
    const double share = static_cast<double>(value >> 11U) / static_cast<double>(1ULL << 53U);
    return share < fraction;
}

HoldoutResult holdout(const std::vector<std::string>& lines, double fraction) {
    HoldoutResult result;
    if (!(fraction > 0.0 && fraction < 1.0)) {
        result.error = "--fraction must be above 0 and below 1";
        return result;
    }
    std::set<std::string> training_sessions;
    std::set<std::string> held_sessions;
    for (const std::string& line : lines) {
        if (blank(line)) {
            continue;
        }
        const Json row = Json::parse(line, nullptr, false);
        if (row.is_object() && row.contains("prompt") && row.contains("chosen") &&
            row.contains("rejected")) {
            result.error =
                "it is in 61a's preference shape (prompt, chosen, rejected) -- the split cuts "
                "steps from a dataset of step records";
            return result;
        }
        std::string error;
        const std::optional<ProtocolStep> step = step_from_record(row, error);
        if (!step.has_value() || !held_out(step->session, fraction)) {
            if (step.has_value()) {
                training_sessions.insert(step->session);
            }
            result.training.push_back(line);
            continue;
        }
        held_sessions.insert(step->session);
        result.held.push_back(*step);
    }
    result.training_sessions = static_cast<int>(training_sessions.size());
    result.held_sessions = static_cast<int>(held_sessions.size());
    if (static_cast<int>(result.held.size()) < kMinProtocolSteps) {
        result.error = "the held-out part would hold " + std::to_string(result.held.size()) +
                       " step(s) from " + std::to_string(result.held_sessions) +
                       " session(s), under the floor of " + std::to_string(kMinProtocolSteps) +
                       " -- export more sessions, or raise --fraction";
        result.training.clear();
        result.held.clear();
    }
    return result;
}

}  // namespace apogee::training
