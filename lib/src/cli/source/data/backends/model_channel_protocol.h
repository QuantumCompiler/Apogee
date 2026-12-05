#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "contracts/behavior.h"
#include "contracts/types.h"
#include "platform/child_process.h"
#include "transport/jsonl_framer.h"

/// The model channel (59c): how a session child `serve` starts uses the
/// server's resident models instead of loading its own -- JSONL over a pipe
/// pair of the child's own, framed as the MLX driver's protocol is (27a),
/// never a loopback port.
///
/// **Parent to child**, first: `describe`, one entry per backend the server
/// serves -- its window, behavior, media, in-text tool calls and metering, so
/// the child's loop decides exactly as it would over its own provider. Then,
/// per call `id`: `token`, `thinking` and `status` frames (`Queued`
/// included), and one terminal frame -- `done` (the response), `counted`,
/// `vectors`, or `error` (`kind` `cancelled`, `busy` or `backend`).
///
/// **Child to parent**: `chat` (streamed or not), `count`, `embed`, and
/// `cancel`. A request crosses whole -- its thinking and its process-local
/// part (`ChatRequest::Transient`), which crosses this pipe to the child's
/// own parent and nowhere else, never a wire or a file. No key ever crosses:
/// the providers are the parent's.
namespace apogee::backends::channel {

/// The variable that names the channel's descriptors to the child.
inline constexpr std::string_view kVariable = "APOGEE_MODEL_CHANNEL";

/// One side's ends: write a line, read what arrived.
struct Pipe {
    std::function<bool(std::string_view)> write{};
    std::function<platform::ReadStatus(std::string&, std::chrono::milliseconds)> read{};
};

/// A backend as the parent serves it.
struct Described {
    std::string name{};
    std::int64_t window = 0;
    harness::ModelBehavior behavior{};
    bool images = true;
    bool audio = false;
    bool video = false;
    int audio_rate = 0;
    bool in_text_tools = false;
    bool metered = true;
    bool embeds = false;
    std::size_t embedding_dimensions = 0;
    std::string embedding_model{};
    bool embedding_metered = true;
};

[[nodiscard]] nlohmann::json describe_line(const std::vector<Described>& backends);
/// Throws std::runtime_error naming what is wrong.
[[nodiscard]] std::vector<Described> read_describe(const nlohmann::json& line);

/// A request whole: its JSON, its thinking, its transient part.
[[nodiscard]] nlohmann::json request_json(const harness::ChatRequest& request);
[[nodiscard]] harness::ChatRequest request_from(const nlohmann::json& json);

[[nodiscard]] nlohmann::json status_json(const harness::StatusEvent& event);
[[nodiscard]] harness::StatusEvent status_from(const nlohmann::json& json);

/// Lines off a pipe, through the one JSONL framer.
class LineReader {
public:
    explicit LineReader(Pipe pipe);

    /// The next whole line: `Data` with `line`, `Timeout`, or `Eof` once the
    /// other side is gone and every line it sent is read.
    [[nodiscard]] platform::ReadStatus next(std::string& line, std::chrono::milliseconds timeout);

private:
    Pipe pipe_;
    JsonlFramer framer_;
    std::vector<std::string> ready_;
    bool ended_ = false;
};

}  // namespace apogee::backends::channel
