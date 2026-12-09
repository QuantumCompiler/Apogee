#include "backends/channel_provider.h"

#include <utility>

#include "contracts/errors.h"

namespace apogee::backends {
namespace {

/// How often a waiting call looks at its cancellation, and how long a cancel
/// waits for the parent to say the call ended.
constexpr std::chrono::milliseconds kSlice{50};
constexpr std::chrono::seconds kCancelBound{5};

/// The words of the parent's error, without the `<backend>: ` its own
/// ProviderError opened with: the child's says the backend once.
[[nodiscard]] std::string without_backend(const std::string& message, const std::string& backend) {
    const std::string prefix = backend + ": ";
    return message.starts_with(prefix) ? message.substr(prefix.size()) : message;
}

}  // namespace

ChannelClient::ChannelClient(channel::Pipe pipe) : pipe_{pipe}, reader_{std::move(pipe)} {
    thread_ = std::thread{[this] { read_frames(); }};
}

ChannelClient::~ChannelClient() {
    stopping_ = true;
    if (thread_.joinable()) {
        thread_.join();
    }
}

bool ChannelClient::send(const nlohmann::json& line) {
    const std::string text = line.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    const std::lock_guard lock{write_mutex_};
    return pipe_.write && pipe_.write(text + "\n");
}

void ChannelClient::fail_all(const std::string& why) {
    std::map<std::int64_t, std::shared_ptr<Call>> calls;
    {
        const std::lock_guard lock{mutex_};
        gone_ = true;
        calls.swap(calls_);
        if (!described_) {
            describe_error_ = why;
        }
    }
    described_changed_.notify_all();
    for (auto& [id, call] : calls) {
        const std::lock_guard lock{call->mutex};
        call->frames.push_back(
            nlohmann::json{{"type", "error"}, {"id", id}, {"kind", "gone"}, {"message", why}});
        call->changed.notify_all();
    }
}

void ChannelClient::read_frames() {
    std::string line;
    while (!stopping_.load()) {
        const platform::ReadStatus status = reader_.next(line, kSlice);
        if (status == platform::ReadStatus::Timeout) {
            continue;
        }
        if (status != platform::ReadStatus::Data) {
            fail_all("the server's model channel closed");
            return;
        }
        const nlohmann::json frame = nlohmann::json::parse(line, nullptr, false);
        if (frame.is_discarded() || !frame.is_object()) {
            continue;  // a line that is not JSON is no frame of any call's
        }
        if (frame.value("type", std::string{}) == "describe") {
            const std::lock_guard lock{mutex_};
            try {
                backends_ = channel::read_describe(frame);
                described_ = true;
            } catch (const std::exception& e) {
                describe_error_ = e.what();
            }
            described_changed_.notify_all();
            continue;
        }
        const auto id = frame.find("id");
        if (id == frame.end() || !id->is_number_integer()) {
            continue;
        }
        std::shared_ptr<Call> call;
        {
            const std::lock_guard lock{mutex_};
            const auto found = calls_.find(id->get<std::int64_t>());
            if (found == calls_.end()) {
                continue;
            }
            call = found->second;
        }
        const std::lock_guard lock{call->mutex};
        call->frames.push_back(frame);
        call->changed.notify_all();
    }
}

bool ChannelClient::wait_described(std::chrono::milliseconds timeout, std::string& error) {
    std::unique_lock lock{mutex_};
    const bool answered = described_changed_.wait_for(
        lock, timeout, [this] { return described_ || !describe_error_.empty() || gone_; });
    if (described_) {
        return true;
    }
    error = !describe_error_.empty() ? describe_error_
            : answered               ? std::string{"the server's model channel closed"}
                                     : std::string{"the server described no backend in time"};
    return false;
}

std::vector<channel::Described> ChannelClient::described() const {
    const std::lock_guard lock{mutex_};
    return backends_;
}

nlohmann::json ChannelClient::call(const std::string& backend, nlohmann::json request,
                                   const harness::StreamOptions& options) {
    options.cancellation.throw_if_cancelled();
    auto call = std::make_shared<Call>();
    std::int64_t id = 0;
    {
        const std::lock_guard lock{mutex_};
        if (gone_) {
            throw harness::ProviderError(backend, "the server's model channel closed");
        }
        id = next_id_++;
        calls_[id] = call;
    }
    const auto forget = [this, id] {
        const std::lock_guard lock{mutex_};
        calls_.erase(id);
    };
    request["id"] = id;
    if (!send(request)) {
        forget();
        throw harness::ProviderError(backend, "the server's model channel closed");
    }

    bool cancel_sent = false;
    std::chrono::steady_clock::time_point cancel_deadline{};
    for (;;) {
        std::deque<nlohmann::json> frames;
        {
            std::unique_lock lock{call->mutex};
            call->changed.wait_for(lock, kSlice, [&call] { return !call->frames.empty(); });
            frames.swap(call->frames);
        }
        for (nlohmann::json& frame : frames) {
            const std::string type = frame.value("type", std::string{});
            if (type == "token") {
                if (options.on_token) {
                    options.on_token(frame.value("text", std::string{}));
                }
            } else if (type == "thinking") {
                if (options.on_thinking) {
                    options.on_thinking(frame.value("text", std::string{}));
                }
            } else if (type == "status") {
                if (options.on_status && frame.contains("event")) {
                    options.on_status(channel::status_from(frame["event"]));
                }
            } else {
                forget();
                if (type != "error") {
                    return std::move(frame);
                }
                const std::string kind = frame.value("kind", std::string{});
                const std::string message = frame.value("message", std::string{});
                if (kind == "cancelled") {
                    throw harness::CancelledError();
                }
                if (kind == "busy") {
                    // Its words are whole: the backend is in them already.
                    throw harness::ServerBusyError(backend, message);
                }
                if (kind == "allowance") {
                    // The person's allowance, held at the server's meter (63c).
                    throw harness::AllowanceExhaustedError(backend, message,
                                                           frame.value("retry_after", 1LL),
                                                           frame.value("resets_on", std::string{}));
                }
                throw harness::ProviderError(backend, without_backend(message, backend));
            }
        }
        if (options.cancellation.stop_requested()) {
            if (!cancel_sent) {
                cancel_sent = true;
                cancel_deadline = std::chrono::steady_clock::now() + kCancelBound;
                (void)send(nlohmann::json{{"type", "cancel"}, {"id", id}});
            } else if (std::chrono::steady_clock::now() >= cancel_deadline) {
                forget();
                throw harness::CancelledError();
            }
        }
    }
}

// ---------------------------------------------------------------------------
// ChannelProvider
// ---------------------------------------------------------------------------

ChannelProvider::ChannelProvider(std::shared_ptr<ChannelClient> client,
                                 channel::Described described)
    : client_{std::move(client)}, described_{std::move(described)} {}

std::string_view ChannelProvider::backend_name() const noexcept {
    return described_.name;
}

bool ChannelProvider::generation_is_metered() const noexcept {
    return described_.metered;
}

harness::ChatResponse ChannelProvider::ask(const harness::ChatRequest& request, bool stream,
                                           const harness::StreamOptions& options) {
    harness::ChatRequest named = request;
    // The parent routes by the backend this provider stands for.
    named.model = described_.name;
    nlohmann::json line{
        {"type", "chat"}, {"stream", stream}, {"request", channel::request_json(named)}};
    const nlohmann::json done = client_->call(described_.name, std::move(line), options);
    try {
        return done.at("response").get<harness::ChatResponse>();
    } catch (const nlohmann::json::exception& e) {
        throw harness::ProviderError(
            described_.name, std::string{"the server's answer could not be read: "} + e.what());
    }
}

harness::ChatResponse ChannelProvider::chat(const harness::ChatRequest& request,
                                            const harness::CancellationToken& cancellation) {
    harness::StreamOptions options;
    options.cancellation = cancellation;
    return ask(request, false, options);
}

harness::ChatResponse ChannelProvider::stream_chat(const harness::ChatRequest& request,
                                                   const harness::StreamOptions& options) {
    return ask(request, true, options);
}

std::vector<harness::ModelInfo> ChannelProvider::list_models(
    const harness::CancellationToken& /*cancellation*/) {
    harness::ModelInfo info;
    info.id = described_.name;
    info.name = described_.name;
    info.provider = "serve";
    info.backend = described_.name;
    return {info};
}

harness::ModelBehavior ChannelProvider::model_behavior() const {
    return described_.behavior;
}

bool ChannelProvider::uses_in_text_tool_calls() const noexcept {
    return described_.in_text_tools;
}

bool ChannelProvider::accepts_images() const noexcept {
    return described_.images;
}

bool ChannelProvider::accepts_audio() const noexcept {
    return described_.audio;
}

int ChannelProvider::audio_sample_rate() const noexcept {
    return described_.audio_rate;
}

bool ChannelProvider::accepts_video() const noexcept {
    return described_.video;
}

std::int64_t ChannelProvider::count_prompt_tokens(const harness::ChatRequest& request) {
    harness::ChatRequest named = request;
    named.model = described_.name;
    try {
        const nlohmann::json counted = client_->call(
            described_.name,
            nlohmann::json{{"type", "count"}, {"request", channel::request_json(named)}}, {});
        return counted.value("tokens", std::int64_t{-1});
    } catch (const harness::HarnessError&) {
        return -1;
    }
}

std::int64_t ChannelProvider::context_window() const {
    return described_.window;
}

std::vector<std::vector<float>> ChannelEmbeddingProvider::embed(
    const std::vector<std::string>& inputs, const harness::CancellationToken& cancellation) {
    harness::StreamOptions options;
    options.cancellation = cancellation;
    const nlohmann::json vectors = client().call(
        described().name,
        nlohmann::json{{"type", "embed"}, {"backend", described().name}, {"inputs", inputs}},
        options);
    try {
        return vectors.at("vectors").get<std::vector<std::vector<float>>>();
    } catch (const nlohmann::json::exception& e) {
        throw harness::ProviderError(
            described().name, std::string{"the server's vectors could not be read: "} + e.what());
    }
}

std::size_t ChannelEmbeddingProvider::embedding_dimensions() const noexcept {
    return described().embedding_dimensions;
}

std::string ChannelEmbeddingProvider::embedding_model_name() const {
    return described().embedding_model;
}

bool ChannelEmbeddingProvider::embedding_is_metered() const noexcept {
    return described().embedding_metered;
}

std::shared_ptr<harness::LLMProvider> make_channel_provider(std::shared_ptr<ChannelClient> client,
                                                            const channel::Described& described) {
    if (described.embeds) {
        return std::make_shared<ChannelEmbeddingProvider>(std::move(client), described);
    }
    return std::make_shared<ChannelProvider>(std::move(client), described);
}

}  // namespace apogee::backends
