#include "backends/media_batch.h"

#include <algorithm>

namespace apogee::backends {

std::int64_t vision_micro_batch(std::int64_t largest_chunk) noexcept {
    if (largest_chunk <= kDefaultMicroBatch) {
        return kDefaultMicroBatch;
    }
    return (largest_chunk + kMicroBatchStep - 1) / kMicroBatchStep * kMicroBatchStep;
}

std::int64_t vision_logical_batch(std::int64_t micro_batch) noexcept {
    return std::max(kDefaultLogicalBatch, micro_batch);
}

std::string whole_chunk_refusal(std::int64_t chunk_tokens, std::int64_t micro_batch) {
    if (chunk_tokens <= micro_batch) {
        return {};
    }
    return "an attached image needs " + std::to_string(chunk_tokens) +
           " tokens read in one piece, and this model's context reads at most " +
           std::to_string(micro_batch) +
           " at once -- attach a smaller copy of it (about 1000 pixels on its longest side)";
}

}  // namespace apogee::backends
