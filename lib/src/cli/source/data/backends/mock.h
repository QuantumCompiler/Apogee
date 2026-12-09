#pragma once

#include <nlohmann/json_fwd.hpp>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "contracts/provider.h"

/// A provider that answers from a script, with no network and no model.
///
/// This is what makes every downstream item testable. Without it, testing the
/// agent loop, `apogee complete`, the chat REPL, or the HTTP layer would mean
/// either a live API key in CI or a bespoke fake per test — and a bespoke fake
/// per test is how the fakes drift from the interface they are supposed to
/// stand in for. MockProvider implements the real LLMProvider, so it breaks the
/// day the interface changes, which is exactly when it should.
///
/// It is also a real backend type (`type: mock` in config), so a user can point
/// a config at it and exercise the CLI end to end with nothing installed.
namespace apogee::backends {

/// One scripted turn.
struct MockTurn {
    /// Text the model "produces". Streamed in chunks; returned whole by chat().
    ///
    /// Two placeholders are expanded against the request the turn answers,
    /// so a script can prove what reached the model without a real one:
    /// `{{last_tool_result}}` is the content of the most recent tool result
    /// in the request, `{{last_user}}` the last user message as it was sent
    /// (an inlined attachment and all), `{{system}}` the concatenated system
    /// messages; the
    /// `{{last_tool_result:json}}` / `{{system:json}}` / `{{last_user:json}}`
    /// forms expand to a JSON string literal, quotes included, for use inside
    /// a JSON answer (the last, 27r: a schema stage's answer that carries the
    /// brief it was sent).
    /// `{{thinking}}` is the thinking the request asked for -- `on`, `off`
    /// or `auto`, with `:N` for a budget (26i). `{{tool_count}}` is how many
    /// tool definitions the request carried (26r), `{{tool_names}}` their
    /// names, comma-separated in the request's order (27o). `{{model}}` is
    /// the model the provider was built to run -- its entry's `model:`, or a
    /// roster model pinned on it (33). `{{max_tokens}}` is the bound the
    /// request carried, or `none` (54b). `{{first_user}}` is the first user
    /// message as it was sent, and `{{tool_call_ids}}` the ids of every tool
    /// call the request's messages carry, comma-separated (57q).
    /// `{{tools:json}}` is every tool definition the request carried, in
    /// its order, as a JSON array of `name`, `description` and
    /// `parameters_schema` strings exactly as sent (60a): so a check on the
    /// real binary can hold what a model is shown byte for byte.
    std::string text{};

    /// Tool calls to attach to the response.
    std::vector<harness::ToolCall> tool_calls{};

    harness::FinishReason finish_reason = harness::FinishReason::Stop;
    harness::Usage usage{};

    /// A pause before each streamed chunk (`"delay_ms"` in a script): a turn
    /// slow enough for a terminal test to type into while it streams.
    std::chrono::milliseconds delay{0};

    /// Reasoning streamed before the text (`"reasoning"` in a script, 43):
    /// on the thinking channel, in the same chunks and with the same pause,
    /// never in the answer.
    std::string reasoning{};

    /// Held until its call is cancelled (`"until_cancelled": true` in a
    /// script, 57r): the call -- `chat` or `stream_chat` -- waits for its
    /// token and then throws `CancelledError`, as a long compaction or a hung
    /// judge does once Stop reaches it. Bounded (`kMockHoldBound`): a call
    /// whose token never comes answers after it, so a test whose cancel does
    /// not arrive fails rather than hangs.
    bool until_cancelled = false;
};

/// How long a turn held `until_cancelled` waits for its cancel before it
/// answers anyway.
inline constexpr std::chrono::seconds kMockHoldBound{10};

/// Turns from a JSON script: `{"turns": [{"text": "...", "tool_calls":
/// [{"name": "git_diff", "arguments": "{}"}]}, ...]}`. A call's `id` is
/// generated when absent; `arguments` may be a JSON object or a string.
/// Throws std::runtime_error naming what is wrong.
[[nodiscard]] std::vector<MockTurn> parse_mock_script(const nlohmann::json& script);

/// `parse_mock_script` over a file. A `type: mock` entry whose `model_path`
/// names one answers from it -- which is what lets the CLI be driven end to
/// end, tool calls and all, with nothing installed.
[[nodiscard]] std::vector<MockTurn> load_mock_script(const std::filesystem::path& path);

/// Whether a script file carries a top-level `"metered": true`. False for a
/// bare list of turns or an absent key.
[[nodiscard]] bool load_mock_script_metered(const std::filesystem::path& path);

/// Whether a script file says its model is a base model (`"base_model":
/// true`, 26r): one with no chat template, so the surfaces offer it no tools.
[[nodiscard]] bool load_mock_script_base_model(const std::filesystem::path& path);

/// How many calls a script file's mock runs at once (`"parallel": N` at the
/// top level, 59c): the lane width a server gives it. 1 for a bare list of
/// turns, an absent key or anything below 1, so every existing script runs
/// one call at a time.
[[nodiscard]] std::size_t load_mock_script_parallel(const std::filesystem::path& path);

/// `text` with its placeholders expanded against `request`.
[[nodiscard]] std::string expand_mock_text(std::string_view text,
                                           const harness::ChatRequest& request);

class MockProvider final : public harness::LLMProvider,
                           public harness::ModelBehaviorReporting,
                           public harness::ConversationCaching,
                           public harness::ConcurrentCalls {
public:
    struct Options {
        std::string backend_name = "mock";
        std::string model = "mock-1";

        /// Turns answered in order. After the last one, the provider keeps
        /// replaying it rather than failing — a test that runs one extra turn
        /// should not get a confusing "script exhausted" error.
        std::vector<MockTurn> turns;

        /// How many characters to emit per streamed chunk. Small values are
        /// how framing bugs get caught: a sink that mishandles a token split
        /// across chunks fails here rather than in production.
        std::size_t chunk_size = 8;

        /// Behavior profile to report. The default is the zero value, i.e.
        /// "unknown", which consumers must treat as permissive.
        harness::ModelBehavior behavior;

        /// Called before each turn, so a test can observe exactly what the
        /// harness handed the provider — the assertion point for transient
        /// regions, tool definitions, and routing.
        std::function<void(const harness::ChatRequest&)> on_request;

        /// Whether the mock claims each generation call costs money. Off by
        /// default; a script file sets it with a top-level `"metered": true`,
        /// so the spend policies are testable end to end with nothing
        /// installed and no network.
        bool metered = false;
        /// How many calls a server runs on it at once (59c): a stand-in for
        /// a cloud API, so its lane is a cloud lane this wide, capped by
        /// `serve --cloud-parallel`. Thread-safe at any width.
        std::size_t parallel = 1;
    };

    explicit MockProvider(Options options);

    [[nodiscard]] std::string_view backend_name() const noexcept override;

    /// Costs nothing per call unless the script says otherwise.
    [[nodiscard]] bool generation_is_metered() const noexcept override {
        return options_.metered;
    }

    [[nodiscard]] harness::ChatResponse chat(
        const harness::ChatRequest& request,
        const harness::CancellationToken& cancellation) override;

    [[nodiscard]] harness::ChatResponse stream_chat(const harness::ChatRequest& request,
                                                    const harness::StreamOptions& options) override;

    [[nodiscard]] std::vector<harness::ModelInfo> list_models(
        const harness::CancellationToken& cancellation) override;

    [[nodiscard]] harness::ModelBehavior model_behavior() const override;

    /// Its own entry's lane, a cloud lane `parallel` wide (59c).
    [[nodiscard]] harness::Lane lane() const override;

    /// Requests seen so far, in order. The other assertion point.
    [[nodiscard]] const std::vector<harness::ChatRequest>& requests() const noexcept {
        return requests_;
    }

    /// Keeps no state, but remembers the conversation it was named for:
    /// `{{conversation}}` in a turn's text expands to it, so a script can
    /// prove which chat a surface named (26j).
    void resume_conversation(std::string_view conversation_id) override;

    /// Saves nothing, and says so as a `PromptCache` status naming the
    /// conversation -- what lets a surface's save be seen end to end.
    void save_conversation(std::string_view conversation_id,
                           const harness::StatusSink& on_status) override;

    /// How many times any mock in this process was asked to save a
    /// conversation's state: how a surface that shows nothing of the save --
    /// machine mode's -- is seen to save none (57a: a chat deleted while its
    /// session ran).
    [[nodiscard]] static std::size_t conversations_saved() noexcept;

    /// How many calls any mock in this process holds `until_cancelled` right
    /// now (57r): how a test knows a side call is under way before it sends
    /// the cancel -- through the real binary's own provider, which it cannot
    /// reach otherwise.
    [[nodiscard]] static std::size_t calls_held() noexcept;

    /// How many held calls, in this process, ended because their token was
    /// cancelled -- never by the bound: the proof the call saw the cancel.
    [[nodiscard]] static std::size_t holds_cancelled() noexcept;

    /// How many turns have been served.
    [[nodiscard]] std::size_t turn_count() const noexcept {
        return turn_index_;
    }

private:
    [[nodiscard]] const MockTurn& next_turn();
    [[nodiscard]] harness::ChatResponse build_response(const MockTurn& turn,
                                                       const std::string& text) const;

    /// What a call takes of the script, under the lock: its request recorded
    /// and its turn copied, so calls on a wide lane never race (59c).
    [[nodiscard]] MockTurn take_turn(const harness::ChatRequest& request);

    Options options_;
    std::mutex mutex_;
    std::vector<harness::ChatRequest> requests_;
    std::size_t turn_index_ = 0;
    std::string conversation_id_;
};

/// A mock that can also embed, for the RAG items and the capability probe.
///
/// Vectors are derived deterministically from the input text, so a test can
/// assert that the same text embeds the same way and different text does not,
/// without pinning magic numbers.
class MockEmbeddingProvider final : public harness::LLMProvider, public harness::EmbeddingCapable {
public:
    explicit MockEmbeddingProvider(std::string backend_name, std::size_t dimensions = 8);

    [[nodiscard]] std::string_view backend_name() const noexcept override;

    /// Costs nothing per call.
    [[nodiscard]] bool generation_is_metered() const noexcept override {
        return false;
    }

    [[nodiscard]] harness::ChatResponse chat(
        const harness::ChatRequest& request,
        const harness::CancellationToken& cancellation) override;

    [[nodiscard]] harness::ChatResponse stream_chat(const harness::ChatRequest& request,
                                                    const harness::StreamOptions& options) override;

    [[nodiscard]] std::vector<harness::ModelInfo> list_models(
        const harness::CancellationToken& cancellation) override;

    [[nodiscard]] std::vector<std::vector<float>> embed(
        const std::vector<std::string>& inputs,
        const harness::CancellationToken& cancellation) override;

    [[nodiscard]] std::size_t embedding_dimensions() const noexcept override;

    /// Its own name, so a store built with one mock embedder is distinct from
    /// one built with another -- which is what a mismatch test needs.
    [[nodiscard]] std::string embedding_model_name() const override {
        return model_name_;
    }

    /// Free unless a test says otherwise -- the spend rules are testable
    /// against a paid embedder with nothing installed.
    [[nodiscard]] bool embedding_is_metered() const noexcept override {
        return metered_;
    }

    void set_model_name(std::string name) {
        model_name_ = std::move(name);
    }

    void set_metered(bool metered) noexcept {
        metered_ = metered;
    }

private:
    std::string backend_name_;
    std::size_t dimensions_;
    std::string model_name_ = "mock-embed";
    bool metered_ = false;
};

}  // namespace apogee::backends
