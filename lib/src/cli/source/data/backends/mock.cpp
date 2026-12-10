#include "backends/mock.h"

#include <nlohmann/json.hpp>

#include <atomic>
#include <fstream>
#include <functional>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <utility>

#include "contracts/errors.h"

namespace apogee::backends {
namespace {

/// Every mock's conversation saves in this process (`conversations_saved`).
std::atomic<std::size_t> g_conversations_saved{0};

/// Calls held `until_cancelled` now, and holds a cancel ended (57r).
std::atomic<std::size_t> g_calls_held{0};
std::atomic<std::size_t> g_holds_cancelled{0};

/// A turn held `until_cancelled` waits here for its token, at most
/// `kMockHoldBound`; cancelled, the call throws as any provider's does.
void hold(const MockTurn& turn, const harness::CancellationToken& cancellation) {
    if (!turn.until_cancelled) {
        return;
    }
    g_calls_held.fetch_add(1);
    const auto deadline = std::chrono::steady_clock::now() + kMockHoldBound;
    while (!cancellation.stop_requested() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    const bool cancelled = cancellation.stop_requested();
    if (cancelled) {
        g_holds_cancelled.fetch_add(1);
    }
    g_calls_held.fetch_sub(1);
    if (cancelled) {
        throw harness::CancelledError();
    }
}

const MockTurn& default_turn() {
    static const MockTurn turn{"mock response", {}, harness::FinishReason::Stop, {}};
    return turn;
}

void replace_all(std::string& text, std::string_view needle, const std::string& value) {
    std::size_t at = text.find(needle);
    while (at != std::string::npos) {
        text.replace(at, needle.size(), value);
        at = text.find(needle, at + value.size());
    }
}

}  // namespace

std::string expand_mock_text(std::string_view text, const harness::ChatRequest& request) {
    std::string out{text};
    if (out.find("{{") == std::string::npos) {
        return out;
    }
    std::string last_tool_result;
    std::string last_user;
    std::optional<std::string> first_user;
    std::string system;
    std::string call_ids;
    for (const harness::ChatMessage& message : request.messages) {
        if (message.role == harness::Role::Tool) {
            last_tool_result = message.content.plain_text();
        } else if (message.role == harness::Role::User) {
            last_user = message.content.plain_text();
            if (!first_user.has_value()) {
                first_user = last_user;
            }
        } else if (message.role == harness::Role::System) {
            system += system.empty() ? "" : "\n\n";
            system += message.content.plain_text();
        }
        for (const harness::ToolCall& call : message.tool_calls) {
            call_ids += (call_ids.empty() ? "" : ",") + call.id;
        }
    }
    replace_all(out, "{{last_user}}", last_user);
    // The first user message as it was sent, and every tool call's id in
    // the request (57q): so a check on the real binary can see an attachment
    // still ride an earlier message, and no call sent without its result.
    replace_all(out, "{{first_user}}", first_user.value_or(std::string{}));
    replace_all(out, "{{tool_call_ids}}", call_ids);
    // How many tool definitions the request carried (26r), and which (27o).
    replace_all(out, "{{tool_count}}", std::to_string(request.tools.size()));
    if (out.find("{{tool_names}}") != std::string::npos) {
        std::string names;
        for (const harness::Tool& tool : request.tools) {
            names += (names.empty() ? "" : ",") + tool.name;
        }
        replace_all(out, "{{tool_names}}", names);
    }
    // Every definition as sent (60a): what a model is shown, byte for byte.
    if (out.find("{{tools:json}}") != std::string::npos) {
        nlohmann::json tools = nlohmann::json::array();
        for (const harness::Tool& tool : request.tools) {
            tools.push_back({{"name", tool.name},
                             {"description", tool.description},
                             {"parameters_schema", tool.parameters_schema}});
        }
        replace_all(out, "{{tools:json}}", tools.dump());
    }
    // The `:json` variants expand to a JSON string literal, quotes included,
    // so a scripted JSON answer can carry a tool result verbatim.
    replace_all(out, "{{last_tool_result:json}}", nlohmann::json(last_tool_result).dump());
    replace_all(out, "{{last_user:json}}", nlohmann::json(last_user).dump());
    replace_all(out, "{{system:json}}", nlohmann::json(system).dump());
    // The schema the request carried, as it carried it -- so a check on the
    // real binary can see a caller kept its author's order (26f).
    replace_all(out, "{{response_schema:json}}",
                nlohmann::json(request.transient.response_schema).dump());
    replace_all(out, "{{last_tool_result}}", last_tool_result);
    replace_all(out, "{{system}}", system);
    // The bound the request carried (54b), or `none`: so a check on the real
    // binary can see a surface's bound reach the backend.
    replace_all(out, "{{max_tokens}}",
                request.max_tokens.has_value() ? std::to_string(*request.max_tokens) : "none");
    // Whether the model was asked to think, and for how long (26i):
    // `on`, `off` or `auto`, with `:N` for a budget and `@level` for a
    // level (39a).
    replace_all(
        out, "{{thinking}}",
        std::string{harness::to_string(request.thinking.mode)} +
            (request.thinking.budget.has_value() ? ":" + std::to_string(*request.thinking.budget)
                                                 : std::string{}) +
            (request.thinking.effort.has_value()
                 ? "@" + std::string{harness::to_string(*request.thinking.effort)}
                 : std::string{}));
    return out;
}

std::vector<MockTurn> parse_mock_script(const nlohmann::json& script) {
    const nlohmann::json* turns = &script;
    if (script.is_object()) {
        const auto it = script.find("turns");
        if (it == script.end()) {
            throw std::runtime_error("mock script: expected {\"turns\": [...]}");
        }
        turns = &*it;
    }
    if (!turns->is_array()) {
        throw std::runtime_error("mock script: turns must be a list");
    }
    std::vector<MockTurn> out;
    std::size_t next_id = 1;
    for (const nlohmann::json& entry : *turns) {
        if (!entry.is_object()) {
            throw std::runtime_error("mock script: each turn must be an object");
        }
        MockTurn turn;
        turn.text = entry.value("text", std::string{});
        turn.delay = std::chrono::milliseconds{entry.value("delay_ms", 0)};
        turn.reasoning = entry.value("reasoning", std::string{});
        turn.until_cancelled = entry.value("until_cancelled", false);
        // What the turn reports it used (63c): with a script's `"metered":
        // true`, a stand-in cloud backend whose spend a test can count.
        if (const auto usage = entry.find("usage"); usage != entry.end()) {
            if (!usage->is_object()) {
                throw std::runtime_error(
                    "mock script: usage must be {\"prompt_tokens\": N, \"completion_tokens\": M}");
            }
            const auto count = [&](const char* key) -> std::int64_t {
                const auto field = usage->find(key);
                if (field == usage->end()) {
                    return 0;
                }
                if (!field->is_number_integer() || field->get<std::int64_t>() < 0) {
                    throw std::runtime_error(std::string{"mock script: usage."} + key +
                                             " must be a whole number, 0 or more");
                }
                return field->get<std::int64_t>();
            };
            turn.usage.prompt_tokens = count("prompt_tokens");
            turn.usage.completion_tokens = count("completion_tokens");
        }
        if (const auto calls = entry.find("tool_calls"); calls != entry.end()) {
            if (!calls->is_array()) {
                throw std::runtime_error("mock script: tool_calls must be a list");
            }
            for (const nlohmann::json& call : *calls) {
                harness::ToolCall parsed;
                parsed.name = call.value("name", std::string{});
                if (parsed.name.empty()) {
                    throw std::runtime_error("mock script: a tool call needs a name");
                }
                parsed.id = call.value("id", std::string{});
                if (parsed.id.empty()) {
                    parsed.id = "call-" + std::to_string(next_id);
                }
                ++next_id;
                if (const auto arguments = call.find("arguments"); arguments != call.end()) {
                    parsed.arguments =
                        arguments->is_string() ? arguments->get<std::string>() : arguments->dump();
                }
                turn.tool_calls.push_back(std::move(parsed));
            }
        }
        if (!turn.tool_calls.empty()) {
            turn.finish_reason = harness::FinishReason::ToolCalls;
        }
        // Why the turn says it stopped (APG-25): `"length"` stands in for an
        // answer cut off at its output cap, which a real model needs a long
        // answer to reach.
        if (const auto finish = entry.find("finish_reason"); finish != entry.end()) {
            const std::optional<harness::FinishReason> reason =
                finish->is_string() ? harness::finish_reason_from_string(finish->get<std::string>())
                                    : std::nullopt;
            if (!reason.has_value()) {
                throw std::runtime_error(
                    "mock script: finish_reason must be one of stop, length, tool_calls, "
                    "content_filter, cancelled or other");
            }
            turn.finish_reason = *reason;
        }
        out.push_back(std::move(turn));
    }
    return out;
}

std::vector<MockTurn> load_mock_script(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw std::runtime_error("mock script " + path.string() + ": cannot open");
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    const nlohmann::json parsed = nlohmann::json::parse(buffer.str(), nullptr, false);
    if (parsed.is_discarded()) {
        throw std::runtime_error("mock script " + path.string() + ": not valid JSON");
    }
    return parse_mock_script(parsed);
}

bool load_mock_script_metered(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    if (!in) {
        return false;
    }
    const nlohmann::json script = nlohmann::json::parse(in, nullptr, false);
    return script.is_object() && script.value("metered", false);
}

bool load_mock_script_base_model(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    if (!in) {
        return false;
    }
    const nlohmann::json script = nlohmann::json::parse(in, nullptr, false);
    return script.is_object() && script.value("base_model", false);
}

std::size_t load_mock_script_parallel(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    if (!in) {
        return 1;
    }
    const nlohmann::json script = nlohmann::json::parse(in, nullptr, false);
    if (!script.is_object()) {
        return 1;
    }
    const auto parallel = script.find("parallel");
    if (parallel == script.end() || !parallel->is_number_integer() ||
        parallel->get<std::int64_t>() < 1) {
        return 1;
    }
    return static_cast<std::size_t>(parallel->get<std::int64_t>());
}

// ---------------------------------------------------------------------------
// MockProvider
// ---------------------------------------------------------------------------

MockProvider::MockProvider(Options options) : options_{std::move(options)} {
    if (options_.chunk_size == 0) {
        options_.chunk_size = 1;
    }
}

std::string_view MockProvider::backend_name() const noexcept {
    return options_.backend_name;
}

MockTurn MockProvider::take_turn(const harness::ChatRequest& request) {
    {
        const std::lock_guard lock{mutex_};
        requests_.push_back(request);
    }
    // The test's hook runs outside the lock, so one that holds a call never
    // holds another's.
    if (options_.on_request) {
        options_.on_request(request);
    }
    const std::lock_guard lock{mutex_};
    return next_turn();
}

harness::Lane MockProvider::lane() const {
    return harness::Lane{
        .key = "mock:" + options_.backend_name, .width = options_.parallel, .cloud = true};
}

const MockTurn& MockProvider::next_turn() {
    if (options_.turns.empty()) {
        ++turn_index_;
        return default_turn();
    }
    // Clamp rather than wrap or throw: a test running one turn past its script
    // is nearly always testing something else, and "script exhausted" would
    // send the reader hunting in the wrong place.
    const std::size_t index = std::min(turn_index_, options_.turns.size() - 1);
    ++turn_index_;
    return options_.turns[index];
}

harness::ChatResponse MockProvider::build_response(const MockTurn& turn,
                                                   const std::string& text) const {
    harness::ChatResponse response;
    response.message = harness::ChatMessage::assistant(text);
    response.message.tool_calls = turn.tool_calls;
    response.finish_reason = turn.finish_reason;
    response.usage = turn.usage;
    response.model = options_.model;
    return response;
}

harness::ChatResponse MockProvider::chat(const harness::ChatRequest& request,
                                         const harness::CancellationToken& cancellation) {
    cancellation.throw_if_cancelled();
    const MockTurn turn = take_turn(request);
    hold(turn, cancellation);
    std::string text = expand_mock_text(turn.text, request);
    replace_all(text, "{{conversation}}", conversation_id_);
    replace_all(text, "{{model}}", options_.model);
    return build_response(turn, text);
}

harness::ChatResponse MockProvider::stream_chat(const harness::ChatRequest& request,
                                                const harness::StreamOptions& options) {
    options.cancellation.throw_if_cancelled();
    const MockTurn turn = take_turn(request);
    hold(turn, options.cancellation);

    if (options.on_status) {
        harness::StatusEvent event;
        event.type = harness::StatusEvent::Type::Thinking;
        event.phase = harness::StatusEvent::Phase::Start;
        event.name = options_.model;
        options.on_status(event);
    }

    // Chunked deliberately, and checked for cancellation between chunks: this
    // is the contract every real provider must honour, so the mock has to hold
    // itself to it or tests of cancellation prove nothing.
    // The reasoning first, on its own channel (43).
    for (std::size_t offset = 0; offset < turn.reasoning.size(); offset += options_.chunk_size) {
        options.cancellation.throw_if_cancelled();
        if (turn.delay.count() > 0) {
            std::this_thread::sleep_for(turn.delay);
            options.cancellation.throw_if_cancelled();
        }
        if (options.on_thinking) {
            options.on_thinking(std::string_view{turn.reasoning}.substr(
                offset, std::min(options_.chunk_size, turn.reasoning.size() - offset)));
        }
    }
    std::string text = expand_mock_text(turn.text, request);
    replace_all(text, "{{conversation}}", conversation_id_);
    replace_all(text, "{{model}}", options_.model);
    for (std::size_t offset = 0; offset < text.size(); offset += options_.chunk_size) {
        options.cancellation.throw_if_cancelled();
        if (turn.delay.count() > 0) {
            std::this_thread::sleep_for(turn.delay);
            options.cancellation.throw_if_cancelled();
        }
        if (options.on_token) {
            options.on_token(std::string_view{text}.substr(
                offset, std::min(options_.chunk_size, text.size() - offset)));
        }
    }
    options.cancellation.throw_if_cancelled();

    if (options.on_status) {
        harness::StatusEvent event;
        event.type = harness::StatusEvent::Type::Thinking;
        event.phase = harness::StatusEvent::Phase::Done;
        event.name = options_.model;
        options.on_status(event);
    }

    return build_response(turn, text);
}

std::vector<harness::ModelInfo> MockProvider::list_models(
    const harness::CancellationToken& cancellation) {
    cancellation.throw_if_cancelled();
    return {harness::ModelInfo{options_.model, options_.model, "mock", options_.backend_name}};
}

harness::ModelBehavior MockProvider::model_behavior() const {
    return options_.behavior;
}

// ---------------------------------------------------------------------------
// MockEmbeddingProvider
// ---------------------------------------------------------------------------

MockEmbeddingProvider::MockEmbeddingProvider(std::string backend_name, std::size_t dimensions)
    : backend_name_{std::move(backend_name)}, dimensions_{dimensions == 0 ? 1 : dimensions} {}

std::string_view MockEmbeddingProvider::backend_name() const noexcept {
    return backend_name_;
}

harness::ChatResponse MockEmbeddingProvider::chat(const harness::ChatRequest& request,
                                                  const harness::CancellationToken& cancellation) {
    cancellation.throw_if_cancelled();
    (void)request;
    harness::ChatResponse response;
    response.message = harness::ChatMessage::assistant("mock embedding backend");
    response.model = backend_name_;
    return response;
}

harness::ChatResponse MockEmbeddingProvider::stream_chat(const harness::ChatRequest& request,
                                                         const harness::StreamOptions& options) {
    options.cancellation.throw_if_cancelled();
    harness::ChatResponse response = chat(request, options.cancellation);
    if (options.on_token) {
        options.on_token(response.message.content.plain_text());
    }
    return response;
}

std::vector<harness::ModelInfo> MockEmbeddingProvider::list_models(
    const harness::CancellationToken& cancellation) {
    cancellation.throw_if_cancelled();
    return {harness::ModelInfo{backend_name_, backend_name_, "mock", backend_name_}};
}

std::vector<std::vector<float>> MockEmbeddingProvider::embed(
    const std::vector<std::string>& inputs, const harness::CancellationToken& cancellation) {
    std::vector<std::vector<float>> vectors;
    vectors.reserve(inputs.size());
    for (const std::string& input : inputs) {
        cancellation.throw_if_cancelled();
        // Deterministic from the text: identical inputs embed identically and
        // different inputs almost certainly do not, which is all a test needs
        // to assert without pinning magic numbers.
        const std::size_t seed = std::hash<std::string>{}(input);
        std::vector<float> vector(dimensions_);
        for (std::size_t i = 0; i < dimensions_; ++i) {
            const auto component = static_cast<float>((seed >> (i % 32U)) & 0xFFU);
            vector[i] = component / 255.0F;
        }
        vectors.push_back(std::move(vector));
    }
    return vectors;
}

std::size_t MockEmbeddingProvider::embedding_dimensions() const noexcept {
    return dimensions_;
}

void MockProvider::resume_conversation(std::string_view conversation_id) {
    conversation_id_ = std::string{conversation_id};
}

void MockProvider::save_conversation(std::string_view conversation_id,
                                     const harness::StatusSink& on_status) {
    g_conversations_saved.fetch_add(1);
    if (!on_status) {
        return;
    }
    harness::StatusEvent event;
    event.type = harness::StatusEvent::Type::PromptCache;
    event.phase = harness::StatusEvent::Phase::Done;
    event.name = options_.model;
    event.detail =
        "nothing saved for " + std::string{conversation_id} + ": the mock keeps no state";
    on_status(event);
}

std::size_t MockProvider::conversations_saved() noexcept {
    return g_conversations_saved.load();
}

std::size_t MockProvider::calls_held() noexcept {
    return g_calls_held.load();
}

std::size_t MockProvider::holds_cancelled() noexcept {
    return g_holds_cancelled.load();
}

}  // namespace apogee::backends
