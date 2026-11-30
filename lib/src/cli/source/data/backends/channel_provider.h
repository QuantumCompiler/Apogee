#pragma once

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "backends/model_channel_protocol.h"
#include "contracts/provider.h"

/// The model channel's child side (59c): a session child `serve` started
/// with `--model-channel` answers every model call through the server's own
/// providers and lanes, so it loads no model of its own and holds no key.
///
/// One `ChannelClient` per process holds the pipe: a reader thread hands
/// each frame to the call its `id` names, and the call's own thread runs its
/// sinks, so a stream's pieces reach the loop on the loop's thread, as a
/// provider's always do. A `ChannelProvider` per described backend answers
/// as that backend: its window, behavior and media are the parent's.
namespace apogee::backends {

class ChannelClient {
public:
    explicit ChannelClient(channel::Pipe pipe);
    ~ChannelClient();

    ChannelClient(const ChannelClient&) = delete;
    ChannelClient& operator=(const ChannelClient&) = delete;
    ChannelClient(ChannelClient&&) = delete;
    ChannelClient& operator=(ChannelClient&&) = delete;

    /// Waits for the parent's `describe`. False with `error` when it does not
    /// come in `timeout`, is not one, or the parent is gone.
    [[nodiscard]] bool wait_described(std::chrono::milliseconds timeout, std::string& error);

    /// The backends the parent serves, once described.
    [[nodiscard]] std::vector<channel::Described> described() const;

    /// One call, answered by the parent: its terminal frame's JSON. Streams
    /// to `options`' sinks as it goes. Throws CancelledError when
    /// `options.cancellation` fires, ServerBusyError when the parent's lane
    /// turned it away, ProviderError naming `backend` otherwise -- the parent
    /// gone among them.
    [[nodiscard]] nlohmann::json call(const std::string& backend, nlohmann::json request,
                                      const harness::StreamOptions& options);

private:
    struct Call {
        std::mutex mutex;
        std::condition_variable changed;
        std::deque<nlohmann::json> frames;
    };

    void read_frames();
    void fail_all(const std::string& why);
    [[nodiscard]] bool send(const nlohmann::json& line);

    channel::Pipe pipe_;
    channel::LineReader reader_;
    std::mutex write_mutex_;
    mutable std::mutex mutex_;
    std::condition_variable described_changed_;
    bool described_ = false;
    std::string describe_error_;
    std::vector<channel::Described> backends_;
    std::map<std::int64_t, std::shared_ptr<Call>> calls_;
    std::int64_t next_id_ = 1;
    bool gone_ = false;
    std::atomic<bool> stopping_{false};
    std::thread thread_;
};

/// A backend the parent serves, answered over the channel.
class ChannelProvider : public harness::LLMProvider,
                        public harness::ModelBehaviorReporting,
                        public harness::InTextToolCalling,
                        public harness::VisionCapable,
                        public harness::AudioCapable,
                        public harness::VideoCapable,
                        public harness::TokenCounting,
                        public harness::ContextWindowReporting {
public:
    ChannelProvider(std::shared_ptr<ChannelClient> client, channel::Described described);

    [[nodiscard]] std::string_view backend_name() const noexcept override;
    [[nodiscard]] bool generation_is_metered() const noexcept override;
    [[nodiscard]] harness::ChatResponse chat(
        const harness::ChatRequest& request,
        const harness::CancellationToken& cancellation) override;
    [[nodiscard]] harness::ChatResponse stream_chat(const harness::ChatRequest& request,
                                                    const harness::StreamOptions& options) override;
    [[nodiscard]] std::vector<harness::ModelInfo> list_models(
        const harness::CancellationToken& cancellation) override;
    [[nodiscard]] harness::ModelBehavior model_behavior() const override;
    [[nodiscard]] bool uses_in_text_tool_calls() const noexcept override;
    [[nodiscard]] bool accepts_images() const noexcept override;
    [[nodiscard]] bool accepts_audio() const noexcept override;
    [[nodiscard]] int audio_sample_rate() const noexcept override;
    [[nodiscard]] bool accepts_video() const noexcept override;
    /// The parent's exact count, or -1 (estimate) when it has none.
    [[nodiscard]] std::int64_t count_prompt_tokens(const harness::ChatRequest& request) override;
    [[nodiscard]] std::int64_t context_window() const override;

protected:
    [[nodiscard]] ChannelClient& client() const noexcept {
        return *client_;
    }

    [[nodiscard]] const channel::Described& described() const noexcept {
        return described_;
    }

private:
    [[nodiscard]] harness::ChatResponse ask(const harness::ChatRequest& request, bool stream,
                                            const harness::StreamOptions& options);

    std::shared_ptr<ChannelClient> client_;
    channel::Described described_;
};

/// One that embeds too, when the parent's backend does.
class ChannelEmbeddingProvider final : public ChannelProvider, public harness::EmbeddingCapable {
public:
    using ChannelProvider::ChannelProvider;

    [[nodiscard]] std::vector<std::vector<float>> embed(
        const std::vector<std::string>& inputs,
        const harness::CancellationToken& cancellation) override;
    [[nodiscard]] std::size_t embedding_dimensions() const noexcept override;
    [[nodiscard]] std::string embedding_model_name() const override;
    [[nodiscard]] bool embedding_is_metered() const noexcept override;
};

/// The provider for `described`: one that embeds when the parent's does.
[[nodiscard]] std::shared_ptr<harness::LLMProvider> make_channel_provider(
    std::shared_ptr<ChannelClient> client, const channel::Described& described);

}  // namespace apogee::backends
