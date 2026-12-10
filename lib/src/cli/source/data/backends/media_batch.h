#pragma once

#include <cstdint>
#include <string>

/// How big a local model's micro-batch is when its projector's images must be
/// decoded whole (APG-23).
///
/// llama.cpp decodes a batch in micro-batches of `n_ubatch` tokens, 512 by
/// default. Most projectors' image tokens attend causally and split across
/// micro-batches like text; Gemma 3's and Gemma 4's (and DeepSeek 4's) attend
/// both ways inside the image, so llama.cpp needs the whole image chunk in ONE
/// micro-batch -- and answers a bigger one with an assertion that aborts the
/// process, not an error. Gemma 4's chunk follows the picture's area, up to
/// 1120 tokens: any image over about a megapixel took Apogee down.
///
/// So a context whose model has such a projector is made with a micro-batch
/// that holds the projector's largest chunk, and any chunk still bigger than
/// the context's micro-batch is refused, by name, before llama.cpp sees it.
/// These are the two decisions, kept apart from llama.cpp so the suite holds
/// them without weights.
namespace apogee::backends {

/// llama.cpp's own micro-batch, the floor: a projector never makes it smaller.
inline constexpr std::int64_t kDefaultMicroBatch = 512;

/// llama.cpp's own logical batch -- the most one `llama_decode` carries.
inline constexpr std::int64_t kDefaultLogicalBatch = 2048;

/// What a projector-sized micro-batch is rounded up to a multiple of. The
/// largest chunk is measured on a few probe shapes, and a picture of another
/// aspect can land a few tokens past them (Gemma 4: 1089 on a square, 1120 at
/// most); a step of 64 covers that and keeps the size one the kernels tile.
inline constexpr std::int64_t kMicroBatchStep = 64;

/// The micro-batch for a context whose projector's largest whole-decoded
/// chunk is `largest_chunk` tokens (0: its images split like text):
/// llama.cpp's default when that holds it, else the chunk rounded up to a
/// multiple of `kMicroBatchStep`.
[[nodiscard]] std::int64_t vision_micro_batch(std::int64_t largest_chunk) noexcept;

/// The logical batch to pair with `micro_batch`: llama.cpp's default, or the
/// micro-batch itself when larger -- llama.cpp cuts a micro-batch down to the
/// logical batch, and the image is handed over in logical batches.
[[nodiscard]] std::int64_t vision_logical_batch(std::int64_t micro_batch) noexcept;

/// Why a chunk of `chunk_tokens` that must be decoded in one micro-batch
/// cannot be on a context whose micro-batch is `micro_batch` tokens; empty
/// when it fits. The words name both numbers and what to do.
[[nodiscard]] std::string whole_chunk_refusal(std::int64_t chunk_tokens, std::int64_t micro_batch);

}  // namespace apogee::backends
