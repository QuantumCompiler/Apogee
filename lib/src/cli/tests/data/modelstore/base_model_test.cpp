#include "modelstore/base_model.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "contracts/behavior.h"
#include "modelstore/gguf_inspect.h"
#include "modelstore/hf_ref.h"
#include "support/env_guard.h"
#include "support/gguf_builder.h"

/// APG-28: a base (pretrained) model is a fact read from its files -- no chat
/// template in them -- never a guess from its name: the store's one
/// predicate, over GGUF headers and model directories built here, and the
/// repository a stored model's layout names for its release's candidates.
namespace {

using apogee::models::directory_has_chat_template;
using apogee::models::is_base_model;
using apogee::models::stored_repo;

struct Dir {
    apogee::testing::TempDir root{"base-model-" + std::to_string(std::random_device{}())};
};

void write(const std::filesystem::path& path, std::string_view bytes) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream{path, std::ios::binary} << bytes;
}

/// A text model's GGUF header, its template and pooling as asked.
[[nodiscard]] std::string gguf(bool chat_template, bool pools = false) {
    apogee::testing::GgufBuilder builder;
    builder.magic().u32(3).u64(1).u64(1U + (chat_template ? 1U : 0U) + (pools ? 1U : 0U));
    builder.string_kv("general.architecture", "gemma4");
    if (chat_template) {
        builder.string_kv("tokenizer.chat_template", "{{ messages }}");
    }
    if (pools) {
        builder.u32_kv("gemma-embedding.pooling_type", 1);
    }
    builder.tensor("token_embd.weight");
    return builder.bytes();
}

}  // namespace

TEST_CASE("a directory's chat template is any of its three homes", "[models][base][APG-28]") {
    const Dir dir;
    const std::filesystem::path model = dir.root.path() / "m";
    write(model / "config.json", R"({"architectures": ["Gemma4ForCausalLM"]})");
    CHECK_FALSE(directory_has_chat_template(model));
    write(model / "tokenizer_config.json", "{}");
    CHECK_FALSE(directory_has_chat_template(model));
    write(model / "tokenizer_config.json", R"({"chat_template": ""})");
    CHECK_FALSE(directory_has_chat_template(model));
    write(model / "tokenizer_config.json", R"({"chat_template": null})");
    CHECK_FALSE(directory_has_chat_template(model));
    write(model / "tokenizer_config.json", R"({"chat_template": "{{ messages }}"})");
    CHECK(directory_has_chat_template(model));
    std::filesystem::remove(model / "tokenizer_config.json");
    write(model / "chat_template.jinja", "{{ messages }}");
    CHECK(directory_has_chat_template(model));
    std::filesystem::remove(model / "chat_template.jinja");
    write(model / "chat_template.json", R"({"chat_template": "{{ messages }}"})");
    CHECK(directory_has_chat_template(model));
}

TEST_CASE("a directory that chats with no chat template is a base model; no other is",
          "[models][base][APG-28]") {
    const Dir dir;
    // google/gemma-4-12B as the ticket found it: no template anywhere.
    const std::filesystem::path base = dir.root.path() / "base";
    write(base / "config.json", R"({"architectures": ["Gemma4ForCausalLM"]})");
    write(base / "tokenizer_config.json", R"({"bos_token": "<bos>"})");
    CHECK(is_base_model(base));

    const std::filesystem::path tuned = dir.root.path() / "tuned";
    write(tuned / "config.json", R"({"architectures": ["Gemma4ForCausalLM"]})");
    write(tuned / "chat_template.jinja", "{{ messages }}");
    CHECK_FALSE(is_base_model(tuned));

    // An embedding model has no template and is no base model: it embeds.
    const std::filesystem::path embeds = dir.root.path() / "embeds";
    write(embeds / "config.json", R"({"architectures": ["Gemma3TextModel"]})");
    write(
        embeds / "modules.json",
        R"([{"idx": 0, "name": "0", "path": "", "type": "sentence_transformers.models.Transformer"},
              {"idx": 1, "name": "1", "path": "1_Pooling",
               "type": "sentence_transformers.models.Pooling"}])");
    CHECK_FALSE(is_base_model(embeds));

    // Nothing readable says nothing: the permissive unknown.
    CHECK_FALSE(is_base_model(dir.root.path() / "absent"));
    const std::filesystem::path bare = dir.root.path() / "bare";
    std::filesystem::create_directories(bare);
    CHECK_FALSE(is_base_model(bare));
}

TEST_CASE("a GGUF is a base model by its header: no template, no pooling, no projector",
          "[models][base][APG-28]") {
    const Dir dir;
    const std::filesystem::path base = dir.root.path() / "base.gguf";
    write(base, gguf(false));
    CHECK(is_base_model(base));
    CHECK(is_base_model(apogee::models::inspect_gguf(base)));

    const std::filesystem::path tuned = dir.root.path() / "tuned.gguf";
    write(tuned, gguf(true));
    CHECK_FALSE(is_base_model(tuned));

    const std::filesystem::path embeds = dir.root.path() / "embeds.gguf";
    write(embeds, gguf(false, /*pools=*/true));
    CHECK(apogee::models::inspect_gguf(embeds).pools);
    CHECK_FALSE(is_base_model(embeds));

    apogee::testing::GgufBuilder projector;
    projector.magic().u32(3).u64(1).u64(1);
    projector.string_kv("general.architecture", "clip");
    projector.tensor("v.blk.0.attn_q.weight");
    write(dir.root.path() / "mmproj.gguf", projector.bytes());
    CHECK_FALSE(is_base_model(dir.root.path() / "mmproj.gguf"));

    write(dir.root.path() / "broken.gguf", "not a gguf");
    CHECK_FALSE(is_base_model(dir.root.path() / "broken.gguf"));
}

TEST_CASE("a stored model's repository is read off the store's layout", "[models][base][APG-28]") {
    const std::filesystem::path root{"/store"};
    CHECK(stored_repo(root / "google--gemma-4-12B" / "gguf" / "abc" / "gemma-4-12B-F16.gguf") ==
          "google/gemma-4-12B");
    CHECK(stored_repo(root / "google--gemma-4-12B" / "mlx" / "abc") == "google/gemma-4-12B");
    CHECK(stored_repo(root / "google--gemma-4-12B" / "safetensors" / "abc" / "") ==
          "google/gemma-4-12B");
    // Outside the layout -- a hand-placed file, an Ollama copy -- none.
    CHECK(stored_repo("/tmp/model.gguf").empty());
    CHECK(stored_repo(root / "qwen3" / "gguf" / "abc" / "qwen3.gguf").empty());

    CHECK(apogee::models::repo_from_directory_name("google--gemma-4-12B") == "google/gemma-4-12B");
    CHECK(apogee::models::repo_from_directory_name("plain").empty());
    CHECK(apogee::models::repo_from_directory_name("--x").empty());
    CHECK(apogee::models::repo_from_directory_name("x--").empty());
}

TEST_CASE("a base model's words say what it is and name its instruction-tuned release",
          "[contracts][base][APG-28]") {
    using apogee::harness::base_model_words;
    const std::string general = base_model_words();
    CHECK(
        general.starts_with("a base (pretrained) model: it continues text and has no chat "
                            "format"));
    CHECK(general.find("use tools") != std::string::npos);
    CHECK(
        general.ends_with("for chat, use its instruction-tuned release (usually named '-it' "
                          "or '-Instruct')"));
    // A repository's candidates, as a guess.
    CHECK(base_model_words("google/gemma-4-12B")
              .ends_with("release, perhaps google/gemma-4-12B-it or google/gemma-4-12B-Instruct"));
    // The release the hub said exists, named.
    CHECK(base_model_words("google/gemma-4-12B", "google/gemma-4-12B-it")
              .ends_with("release, google/gemma-4-12B-it"));
    CHECK(apogee::harness::instruct_release_candidates("gemma-4-12B") ==
          std::vector<std::string>{"gemma-4-12B-it", "gemma-4-12B-Instruct"});
    CHECK(apogee::harness::instruct_release_candidates("").empty());
}
