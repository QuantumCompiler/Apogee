#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "backends/sampling.h"
#include "contracts/types.h"

/// The JSONL the `mlx` backend and its driver speak (27a): one object per
/// line in each direction, over the child's own stdin and stdout.
///
/// Pure, and apart from the provider, for the reason the vendor-CLI event
/// parsers are: the protocol is a contract on BOTH sides, and a contract is
/// pinned by golden lines -- what this side writes for a known request, and
/// what it makes of a known stream at every chunk size -- with no process in
/// the test. The driver's half of the same contract is
/// `assets/mlx/mlx_generate.py`, held to it by its stub-module suite.
///
/// **The driver renders, this side never does.** A request carries the
/// conversation in the shapes a Hugging Face chat template takes -- roles,
/// content, OpenAI-style tool calls and tool specs -- and the driver hands
/// them to the model's own template. Nothing here formats a prompt.
///
/// **Images are an addition, not a new version** (27c): a message with an
/// image carries its content as parts -- `{"type": "image", "image": <data
/// URI>}` and `{"type": "text", "text": ...}`, the content-part shape a
/// vision model's template places images by -- and only to a driver whose
/// `ready` said `vision`. A driver from before 27c never says it, so it is
/// never sent one.
///
/// **So is audio** (53g): a recording crosses as `{"type": "audio", "audio":
/// <path>}` where its part sits -- the WAV the provider wrote for the turn,
/// decoded by Apogee's one ffmpeg before it ever reached the provider -- and
/// only to a driver whose `ready` said `audio`. The driver hands the paths
/// to mlx-vlm as they are; it decodes nothing.
///
/// **So is a drafter** (53i): a driver started with `--draft` loads it beside
/// the model through mlx-vlm's `load_drafter` and says so in its `ready`
/// (`draft`, `draft_kind`, `draft_block_size`); every turn then runs through
/// mlx-vlm's speculative path. Nothing a request carries changes.
///
/// **So are vectors** (53h), spoken by a second driver over the same framing:
/// `mlx_embed.py`, one process per embedding provider holding a model
/// mlx-embeddings built. In, `{"type": "embed", "id": N, "texts": [...]}`;
/// out, its `ready` saying `embedding` and then one `{"type": "vectors",
/// "id": N, "vectors": [[...], ...]}` per request, a vector per text in the
/// order sent -- the pooled, normalized `text_embeds` -- or the request's
/// `error`. Neither driver is ever sent the other's request.
namespace apogee::backends::mlx {

/// The protocol version this build speaks; the driver's `ready` names its.
inline constexpr int kProtocolVersion = 1;

/// The driver's `error` text, kind `request`, for a picture or a recording
/// sent to a model that ships no chat template (its vision engine's,
/// `generate_in`): a base model's text turn is a plain transcript it
/// continues (APG-42), and there is no place in one for either. Exactly as
/// the seeded driver writes it, so the provider can say it as a base model's
/// words (APG-28). `mlx_local_test` holds the two together.
inline constexpr std::string_view kNoTemplateRefusal =
    "the model ships no chat template to place an image or recording in";

/// One `generate` request.
struct GenerateRequest {
    /// Increasing per provider, so a late event from a cancelled request is
    /// told from the current one's.
    std::int64_t id = 0;
    std::vector<harness::ChatMessage> messages;
    std::vector<harness::Tool> tools;
    /// The values the sampling ladder resolved (26h); the driver guesses none.
    ResolvedSampling sampling;
    std::int64_t max_tokens = 8192;
    /// Where the reply ends if the model writes one of these.
    std::vector<std::string> stop;
    /// The template's own thinking switch (26i).
    bool thinking = true;
    /// False for a side request: answered on a cache of its own, so the
    /// conversation's is left exactly as it was.
    bool session = true;
    /// The turn's recordings (53g): one WAV file per audio part, in the order
    /// the parts appear in the messages, the n-th part crossing as the n-th
    /// path. A part with no path left for it is not sent.
    std::vector<std::string> audio_files{};
};

/// The request as one line, without its newline.
[[nodiscard]] std::string generate_line(const GenerateRequest& request);

/// Asks the driver to end request `id`'s generation.
[[nodiscard]] std::string cancel_line(std::int64_t id);

/// One `embed` request (53h): a batch of texts, each to become one vector.
struct EmbedRequest {
    /// Increasing per provider, as a `generate`'s is.
    std::int64_t id = 0;
    std::vector<std::string> texts{};
};

/// The request as one line, without its newline.
[[nodiscard]] std::string embed_line(const EmbedRequest& request);

/// One line from the driver.
struct Event {
    enum class Kind : std::uint8_t {
        /// The model is loaded: the fields below `model_type` are set.
        Ready,
        /// Answer text, as generated.
        Text,
        /// The model's reasoning, split out by its own format's markers.
        Reasoning,
        /// A call, parsed in the model's own format.
        ToolCall,
        /// The request is over: `finish` and the counts are set.
        Done,
        /// `error_kind` and `text` are set; `id` when a request caused it.
        Error,
        /// An `embed` request's answer (53h): `vectors` is set.
        Vectors,
    };

    Kind kind = Kind::Text;
    std::optional<std::int64_t> id;
    /// Text, Reasoning: the text. Error: the message.
    std::string text;
    /// ToolCall: the tool, and its arguments as JSON text.
    std::string name;
    std::string arguments;
    /// Done: "stop", "length", "tool_calls" or "cancelled".
    std::string finish;
    std::int64_t prompt_tokens = 0;
    /// Done: the prompt's leading tokens the session's cache already held.
    std::int64_t cached_tokens = 0;
    std::int64_t completion_tokens = 0;
    /// Error: "missing_dependency", "load", "request" or "protocol".
    std::string error_kind;
    /// Ready: what the driver found.
    int protocol = 0;
    std::string model_type;
    bool chat_template = false;
    /// mlx_lm's parser for the model's call format, empty when it has none.
    std::string tool_parser;
    bool thinking = false;
    std::string mlx_lm_version;
    /// Ready: the model was loaded through mlx-vlm and reads images (27c),
    /// and that package's version.
    bool vision = false;
    std::string mlx_vlm_version;
    /// Ready: the driver hands a turn's recordings to the model (53g) --
    /// mlx-vlm's own audio input, under `--vision`. A driver from before 53g
    /// never says it, so it is never sent one.
    bool audio = false;
    /// Ready: the adapter applied over the model (53a), empty for none. A
    /// driver from before 53a never names one, so a start that asked for one
    /// and hears none is refused rather than answered from the bare base.
    std::string adapter{};
    /// Ready: the drafter loaded beside the model (53i), the kind mlx-vlm
    /// resolved it as (`mtp`) and the block size it drafts with -- 0 for the
    /// drafter's own. A driver from before 53i never names one, so a start
    /// that asked for one and hears none is refused rather than answered
    /// from the base alone as if drafting.
    std::string draft{};
    std::string draft_kind{};
    std::int64_t draft_block_size = 0;
    /// Ready: the embedding driver loaded its model through mlx-embeddings
    /// (53h), and that package's version. The generation driver never says
    /// it, so a provider that started the wrong one is told so.
    bool embedding = false;
    std::string mlx_embeddings_version{};
    /// Vectors: one per text of the request, in its order. A line whose
    /// `vectors` is not a list of number lists parses as a `protocol` error,
    /// never as fewer vectors.
    std::vector<std::vector<float>> vectors{};
};

/// Parses one line, or nullopt for one that is not a protocol object -- a
/// stray line is dropped, never fatal, as on every child stream.
[[nodiscard]] std::optional<Event> parse_event(std::string_view line);

/// A short label for an event, so a test asserts on a sequence readably.
[[nodiscard]] std::string describe(const Event& event);

/// The finish reason a `done` line names; Stop for anything unknown.
[[nodiscard]] harness::FinishReason finish_reason(std::string_view finish) noexcept;

}  // namespace apogee::backends::mlx
