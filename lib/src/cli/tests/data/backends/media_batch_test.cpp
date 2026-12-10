#include "backends/media_batch.h"

#include <catch2/catch_test_macros.hpp>

#include <string>

using apogee::backends::kDefaultLogicalBatch;
using apogee::backends::kDefaultMicroBatch;
using apogee::backends::vision_logical_batch;
using apogee::backends::vision_micro_batch;
using apogee::backends::whole_chunk_refusal;

TEST_CASE("a projector whose images split like text keeps llama.cpp's micro-batch",
          "[backends][media_batch]") {
    CHECK(vision_micro_batch(0) == kDefaultMicroBatch);
    // Gemma 3's fixed 256-token image fits the default as it is.
    CHECK(vision_micro_batch(256) == kDefaultMicroBatch);
    CHECK(vision_micro_batch(512) == kDefaultMicroBatch);
}

TEST_CASE("a projector's largest whole chunk sizes the micro-batch, rounded up to a step of 64",
          "[backends][media_batch]") {
    // Gemma 4: 1089 tokens on the square probe, 1120 at most on any aspect --
    // the rounded size holds both.
    const std::int64_t gemma4 = vision_micro_batch(1089);
    CHECK(gemma4 == 1152);
    CHECK(gemma4 >= 1120);
    CHECK(vision_micro_batch(513) == 576);
    CHECK(vision_micro_batch(1152) == 1152);
}

TEST_CASE("the logical batch never falls below the micro-batch it carries",
          "[backends][media_batch]") {
    CHECK(vision_logical_batch(kDefaultMicroBatch) == kDefaultLogicalBatch);
    CHECK(vision_logical_batch(1152) == kDefaultLogicalBatch);
    CHECK(vision_logical_batch(4096) == 4096);
}

TEST_CASE("an image chunk larger than the micro-batch is refused by name, not decoded",
          "[backends][media_batch]") {
    // APG-23's reproduction: a 1179x2556 screenshot on Gemma 4 is a chunk of
    // over a thousand tokens, against llama.cpp's 512 -- the GGML_ASSERT that
    // aborted the process.
    const std::string refusal = whole_chunk_refusal(1120, 512);
    REQUIRE_FALSE(refusal.empty());
    CHECK(refusal.find("1120") != std::string::npos);
    CHECK(refusal.find("512") != std::string::npos);
    CHECK(refusal.find("smaller copy") != std::string::npos);

    // Exactly the micro-batch fits; under it fits.
    CHECK(whole_chunk_refusal(512, 512).empty());
    CHECK(whole_chunk_refusal(1120, vision_micro_batch(1089)).empty());
}
