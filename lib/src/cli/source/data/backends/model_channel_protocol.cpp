#include "backends/model_channel_protocol.h"

#include <stdexcept>
#include <utility>

namespace apogee::backends::channel {
namespace {

[[nodiscard]] nlohmann::json behavior_json(const harness::ModelBehavior& behavior) {
    nlohmann::json tags = nlohmann::json::array();
    for (const auto& [open, close] : behavior.reasoning_tags) {
        tags.push_back(nlohmann::json::array({open, close}));
    }
    return nlohmann::json{{"profile", behavior.profile},
                          {"tool_call_openers", behavior.tool_call_openers},
                          {"native_tool_calls", behavior.native_tool_calls},
                          {"base_model", behavior.base_model},
                          {"reasoning_tags", std::move(tags)},
                          {"reasoning_summarized", behavior.reasoning_summarized}};
}

[[nodiscard]] harness::ModelBehavior behavior_from(const nlohmann::json& json) {
    harness::ModelBehavior behavior;
    behavior.profile = json.value("profile", std::string{});
    behavior.tool_call_openers = json.value("tool_call_openers", std::vector<std::string>{});
    behavior.native_tool_calls = json.value("native_tool_calls", false);
    behavior.base_model = json.value("base_model", false);
    if (const auto tags = json.find("reasoning_tags"); tags != json.end() && tags->is_array()) {
        for (const nlohmann::json& pair : *tags) {
            if (pair.is_array() && pair.size() == 2 && pair[0].is_string() && pair[1].is_string()) {
                behavior.reasoning_tags.emplace_back(pair[0].get<std::string>(),
                                                     pair[1].get<std::string>());
            }
        }
    }
    behavior.reasoning_summarized = json.value("reasoning_summarized", false);
    return behavior;
}

}  // namespace

nlohmann::json describe_line(const std::vector<Described>& backends) {
    nlohmann::json list = nlohmann::json::array();
    for (const Described& backend : backends) {
        list.push_back(nlohmann::json{{"name", backend.name},
                                      {"window", backend.window},
                                      {"behavior", behavior_json(backend.behavior)},
                                      {"images", backend.images},
                                      {"audio", backend.audio},
                                      {"video", backend.video},
                                      {"audio_rate", backend.audio_rate},
                                      {"in_text_tools", backend.in_text_tools},
                                      {"metered", backend.metered},
                                      {"embeds", backend.embeds},
                                      {"embedding_dimensions", backend.embedding_dimensions},
                                      {"embedding_model", backend.embedding_model},
                                      {"embedding_metered", backend.embedding_metered}});
    }
    return nlohmann::json{{"type", "describe"}, {"backends", std::move(list)}};
}

std::vector<Described> read_describe(const nlohmann::json& line) {
    if (!line.is_object() || line.value("type", std::string{}) != "describe") {
        throw std::runtime_error("the model channel's first line is not a describe");
    }
    const auto list = line.find("backends");
    if (list == line.end() || !list->is_array()) {
        throw std::runtime_error("the model channel's describe names no backends");
    }
    std::vector<Described> out;
    for (const nlohmann::json& entry : *list) {
        if (!entry.is_object() || !entry.contains("name") || !entry["name"].is_string()) {
            throw std::runtime_error("a described backend has no name");
        }
        Described backend;
        backend.name = entry["name"].get<std::string>();
        backend.window = entry.value("window", std::int64_t{0});
        if (const auto behavior = entry.find("behavior");
            behavior != entry.end() && behavior->is_object()) {
            backend.behavior = behavior_from(*behavior);
        }
        backend.images = entry.value("images", true);
        backend.audio = entry.value("audio", false);
        backend.video = entry.value("video", false);
        backend.audio_rate = entry.value("audio_rate", 0);
        backend.in_text_tools = entry.value("in_text_tools", false);
        backend.metered = entry.value("metered", true);
        backend.embeds = entry.value("embeds", false);
        backend.embedding_dimensions = entry.value("embedding_dimensions", std::size_t{0});
        backend.embedding_model = entry.value("embedding_model", std::string{});
        backend.embedding_metered = entry.value("embedding_metered", true);
        out.push_back(std::move(backend));
    }
    return out;
}

nlohmann::json request_json(const harness::ChatRequest& request) {
    nlohmann::json out = request;
    nlohmann::json thinking{{"mode", std::string{harness::to_string(request.thinking.mode)}}};
    if (request.thinking.budget.has_value()) {
        thinking["budget"] = *request.thinking.budget;
    }
    if (request.thinking.effort.has_value()) {
        thinking["effort"] = std::string{harness::to_string(*request.thinking.effort)};
    }
    out["thinking"] = std::move(thinking);
    // The process-local part, to this process's own parent and nowhere else.
    out["transient"] = nlohmann::json{{"start", request.transient.start},
                                      {"length", request.transient.length},
                                      {"side_request", request.transient.side_request},
                                      {"response_schema", request.transient.response_schema}};
    return out;
}

harness::ChatRequest request_from(const nlohmann::json& json) {
    harness::ChatRequest request = json.get<harness::ChatRequest>();
    if (const auto thinking = json.find("thinking");
        thinking != json.end() && thinking->is_object()) {
        if (const std::optional<harness::ThinkingMode> mode =
                harness::thinking_mode_from_string(thinking->value("mode", std::string{}))) {
            request.thinking.mode = *mode;
        }
        if (const auto budget = thinking->find("budget");
            budget != thinking->end() && budget->is_number_integer()) {
            request.thinking.budget = budget->get<std::int64_t>();
        }
        if (const auto effort = thinking->find("effort");
            effort != thinking->end() && effort->is_string()) {
            request.thinking.effort = harness::effort_from_string(effort->get<std::string>());
        }
    }
    if (const auto transient = json.find("transient");
        transient != json.end() && transient->is_object()) {
        request.transient.start = transient->value("start", std::size_t{0});
        request.transient.length = transient->value("length", std::size_t{0});
        request.transient.side_request = transient->value("side_request", false);
        request.transient.response_schema = transient->value("response_schema", std::string{});
    }
    return request;
}

nlohmann::json status_json(const harness::StatusEvent& event) {
    nlohmann::json out{{"type", std::string{harness::to_string(event.type)}},
                       {"phase", std::string{harness::to_string(event.phase)}},
                       {"name", event.name},
                       {"detail", event.detail}};
    if (event.tokens.has_value()) {
        out["tokens"] = *event.tokens;
    }
    if (event.used_tokens.has_value()) {
        out["used_tokens"] = *event.used_tokens;
    }
    if (event.context_size.has_value()) {
        out["context_size"] = *event.context_size;
    }
    if (event.position.has_value()) {
        out["position"] = *event.position;
    }
    return out;
}

harness::StatusEvent status_from(const nlohmann::json& json) {
    harness::StatusEvent event;
    const std::string type = json.value("type", std::string{});
    for (const harness::StatusEvent::Type candidate :
         {harness::StatusEvent::Type::ModelLoading, harness::StatusEvent::Type::ModelReady,
          harness::StatusEvent::Type::Thinking, harness::StatusEvent::Type::RagSearch,
          harness::StatusEvent::Type::RagResult, harness::StatusEvent::Type::ToolCall,
          harness::StatusEvent::Type::TokenCount, harness::StatusEvent::Type::ContextWarning,
          harness::StatusEvent::Type::Notice, harness::StatusEvent::Type::PromptCache,
          harness::StatusEvent::Type::ThinkingBudget, harness::StatusEvent::Type::Queued}) {
        if (harness::to_string(candidate) == type) {
            event.type = candidate;
        }
    }
    const std::string phase = json.value("phase", std::string{});
    event.phase = phase == "done"    ? harness::StatusEvent::Phase::Done
                  : phase == "error" ? harness::StatusEvent::Phase::Error
                                     : harness::StatusEvent::Phase::Start;
    event.name = json.value("name", std::string{});
    event.detail = json.value("detail", std::string{});
    if (json.contains("tokens")) {
        event.tokens = json.value("tokens", std::int64_t{0});
    }
    if (json.contains("used_tokens")) {
        event.used_tokens = json.value("used_tokens", std::int64_t{0});
    }
    if (json.contains("context_size")) {
        event.context_size = json.value("context_size", std::int64_t{0});
    }
    if (json.contains("position")) {
        event.position = json.value("position", std::int64_t{0});
    }
    return event;
}

LineReader::LineReader(Pipe pipe) : pipe_{std::move(pipe)} {}

platform::ReadStatus LineReader::next(std::string& line, std::chrono::milliseconds timeout) {
    for (;;) {
        if (!ready_.empty()) {
            line = std::move(ready_.front());
            ready_.erase(ready_.begin());
            return platform::ReadStatus::Data;
        }
        if (ended_) {
            return platform::ReadStatus::Eof;
        }
        std::string bytes;
        const platform::ReadStatus status = pipe_.read(bytes, timeout);
        if (status == platform::ReadStatus::Timeout) {
            return status;
        }
        const auto take = [this](std::string_view whole) {
            if (!whole.empty()) {
                ready_.emplace_back(whole);
            }
        };
        if (status == platform::ReadStatus::Data) {
            framer_.feed(bytes, take);
            continue;
        }
        framer_.flush(take);
        ended_ = true;
    }
}

}  // namespace apogee::backends::channel
