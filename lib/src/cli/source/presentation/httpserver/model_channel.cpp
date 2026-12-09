#include "httpserver/model_channel.h"

#include <algorithm>
#include <optional>
#include <utility>

#include "contracts/errors.h"
#include "harness/lanes.h"

namespace apogee::httpserver {
namespace {

constexpr std::chrono::milliseconds kSlice{50};

[[nodiscard]] nlohmann::json frame(std::string_view type, std::int64_t id) {
    return nlohmann::json{{"type", std::string{type}}, {"id", id}};
}

}  // namespace

ModelChannelHost::ModelChannelHost(const harness::Harness& harness, backends::channel::Pipe pipe,
                                   std::string caller, std::vector<std::string> backends,
                                   std::shared_ptr<harness::CallGate> gate)
    : harness_{harness},
      pipe_{std::move(pipe)},
      caller_{std::move(caller)},
      backends_{std::move(backends)},
      gate_{std::move(gate)} {
    (void)send(backends::channel::describe_line(describe(harness_, backends_)));
    reader_ = std::thread{[this] { read_lines(); }};
}

ModelChannelHost::~ModelChannelHost() {
    stop();
}

void ModelChannelHost::stop() {
    stopping_ = true;
    {
        const std::lock_guard lock{calls_mutex_};
        for (const auto& [id, token] : calls_) {
            token.cancel();
        }
    }
    if (reader_.joinable()) {
        reader_.join();
    }
    std::list<Worker> workers;
    {
        const std::lock_guard lock{calls_mutex_};
        workers.swap(workers_);
    }
    for (Worker& worker : workers) {
        if (worker.thread.joinable()) {
            worker.thread.join();
        }
    }
}

std::vector<backends::channel::Described> ModelChannelHost::describe(
    const harness::Harness& harness, const std::vector<std::string>& backends) {
    std::vector<backends::channel::Described> out;
    for (const std::string& name : backends) {
        backends::channel::Described described;
        described.name = name;
        described.window = harness.context_window_for_model(name);
        described.behavior = harness.model_behavior_for(name);
        described.images = harness.accepts_images(name);
        described.audio = harness.accepts_audio(name);
        described.video = harness.accepts_video(name);
        described.audio_rate = harness.audio_sample_rate(name);
        described.in_text_tools = harness.uses_in_text_tool_calls(name);
        described.metered = harness.generation_is_metered(name);
        if (harness::EmbeddingCapable* embedder = harness.embedder_for(name); embedder != nullptr) {
            described.embeds = true;
            described.embedding_dimensions = embedder->embedding_dimensions();
            described.embedding_model = embedder->embedding_model_name();
            described.embedding_metered = embedder->embedding_is_metered();
        }
        out.push_back(std::move(described));
    }
    return out;
}

bool ModelChannelHost::send(const nlohmann::json& line) {
    const std::string text = line.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    const std::lock_guard lock{write_mutex_};
    return pipe_.write && pipe_.write(text + "\n");
}

void ModelChannelHost::read_lines() {
    backends::channel::LineReader reader{pipe_};
    std::string text;
    while (!stopping_.load()) {
        const platform::ReadStatus status = reader.next(text, kSlice);
        if (status == platform::ReadStatus::Timeout) {
            continue;
        }
        if (status != platform::ReadStatus::Data) {
            break;  // the child is gone: what it asked is cancelled below
        }
        nlohmann::json line = nlohmann::json::parse(text, nullptr, false);
        if (line.is_discarded() || !line.is_object() || !line.contains("id") ||
            !line["id"].is_number_integer()) {
            continue;
        }
        const std::int64_t id = line["id"].get<std::int64_t>();
        const std::string type = line.value("type", std::string{});
        const std::lock_guard lock{calls_mutex_};
        if (type == "cancel") {
            if (const auto found = calls_.find(id); found != calls_.end()) {
                found->second.cancel();
            }
            continue;
        }
        for (auto worker = workers_.begin(); worker != workers_.end();) {
            if (worker->done->load()) {
                worker->thread.join();
                worker = workers_.erase(worker);
            } else {
                ++worker;
            }
        }
        const harness::CancellationToken token = harness::CancellationToken::create();
        calls_[id] = token;
        auto done = std::make_shared<std::atomic<bool>>(false);
        workers_.push_back(
            Worker{.thread = std::thread{[this, line = std::move(line), token, done]() mutable {
                       answer(std::move(line), token);
                       done->store(true);
                   }},
                   .done = done});
    }
    const std::lock_guard lock{calls_mutex_};
    for (const auto& [id, token] : calls_) {
        token.cancel();
    }
}

void ModelChannelHost::answer(nlohmann::json line, harness::CancellationToken cancellation) {
    const std::int64_t id = line["id"].get<std::int64_t>();
    const std::string type = line.value("type", std::string{});
    // Every call of this child is this child's, on every lane (59c).
    const harness::CallerScope scope{caller_};
    // The session's meter (63c), when it has one: every call of this child
    // is its person's.
    std::optional<harness::CallGateScope> gated;
    if (gate_ != nullptr) {
        gated.emplace(gate_);
    }
    std::string backend;
    try {
        if (type == "chat" || type == "count") {
            const harness::ChatRequest request =
                backends::channel::request_from(line.value("request", nlohmann::json::object()));
            backend = request.model;
            if (std::ranges::find(backends_, backend) == backends_.end()) {
                throw harness::ProviderError(backend, "not served by this server");
            }
            if (type == "count") {
                nlohmann::json out = frame("counted", id);
                out["tokens"] = harness_.count_prompt_tokens(backend, request).value_or(-1);
                (void)send(out);
            } else {
                harness::StreamOptions options;
                options.cancellation = cancellation;
                options.on_status = [this, id](const harness::StatusEvent& event) {
                    nlohmann::json out = frame("status", id);
                    out["event"] = backends::channel::status_json(event);
                    (void)send(out);
                };
                harness::ChatResponse response;
                if (line.value("stream", false)) {
                    options.on_token = [this, id](std::string_view piece) {
                        nlohmann::json out = frame("token", id);
                        out["text"] = std::string{piece};
                        (void)send(out);
                    };
                    options.on_thinking = [this, id](std::string_view piece) {
                        nlohmann::json out = frame("thinking", id);
                        out["text"] = std::string{piece};
                        (void)send(out);
                    };
                    response = harness_.stream_chat(request, options);
                } else {
                    const harness::CallerScope said{caller_, options.on_status};
                    response = harness_.chat(request, cancellation);
                }
                nlohmann::json out = frame("done", id);
                out["response"] = response;
                (void)send(out);
            }
        } else if (type == "embed") {
            backend = line.value("backend", std::string{});
            harness::EmbeddingCapable* embedder =
                std::ranges::find(backends_, backend) == backends_.end()
                    ? nullptr
                    : harness_.embedder_for(backend);
            if (embedder == nullptr) {
                throw harness::ProviderError(backend, "does not embed on this server");
            }
            const std::vector<std::vector<float>> vectors =
                embedder->embed(line.value("inputs", std::vector<std::string>{}), cancellation);
            nlohmann::json out = frame("vectors", id);
            out["vectors"] = vectors;
            (void)send(out);
        } else {
            throw harness::ProviderError(backend, "the server does not answer '" + type + "'");
        }
    } catch (const harness::CancelledError&) {
        nlohmann::json out = frame("error", id);
        out["kind"] = "cancelled";
        (void)send(out);
    } catch (const harness::ServerBusyError& e) {
        nlohmann::json out = frame("error", id);
        out["kind"] = "busy";
        out["message"] = e.what();
        (void)send(out);
    } catch (const harness::AllowanceExhaustedError& e) {
        // A member's allowance used up (63c): the child's turn ends with it.
        nlohmann::json out = frame("error", id);
        out["kind"] = "allowance";
        out["message"] = e.what();
        out["retry_after"] = e.retry_after_seconds();
        out["resets_on"] = e.resets_on();
        (void)send(out);
    } catch (const std::exception& e) {
        nlohmann::json out = frame("error", id);
        out["kind"] = "backend";
        out["message"] = e.what();
        (void)send(out);
    }
    const std::lock_guard lock{calls_mutex_};
    calls_.erase(id);
}

}  // namespace apogee::httpserver
