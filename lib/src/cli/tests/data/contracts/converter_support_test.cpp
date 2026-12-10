#include "contracts/converter_support.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>
#include <set>
#include <string>
#include <vector>

/// APG-26: the one converter-support table `models pull`, `models info` and
/// `models convert` read is the bundled converter's own `TEXT_MODEL_MAP`,
/// pinned here to the vendored tree on disk -- its map, the classes its
/// modules register, and the llama.cpp release it was vendored from.
namespace {

[[nodiscard]] std::string read_file(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

[[nodiscard]] std::filesystem::path vendored() {
    return std::filesystem::path{APOGEE_THIRD_PARTY_DIR} / "llama.cpp-convert";
}

/// Every name a `@ModelBase.register(...)` in the vendored modules names.
[[nodiscard]] std::set<std::string> registered_classes() {
    std::set<std::string> out;
    const std::regex decorator{R"(@ModelBase\.register\(([^)]*)\))"};
    const std::regex quoted{R"re("([^"]+)")re"};
    for (const auto& entry : std::filesystem::directory_iterator{vendored() / "conversion"}) {
        if (entry.path().extension() != ".py") {
            continue;
        }
        const std::string text = read_file(entry.path());
        for (auto it = std::sregex_iterator{text.begin(), text.end(), decorator};
             it != std::sregex_iterator{}; ++it) {
            const std::string arguments = (*it)[1].str();
            for (auto name = std::sregex_iterator{arguments.begin(), arguments.end(), quoted};
                 name != std::sregex_iterator{}; ++name) {
                out.insert((*name)[1].str());
            }
        }
    }
    return out;
}

}  // namespace

TEST_CASE("the converter table is the vendored converter's own TEXT_MODEL_MAP",
          "[contracts][converter][APG-26]") {
    using apogee::harness::bundled_converter_architectures;
    const std::string init = read_file(vendored() / "conversion" / "__init__.py");
    REQUIRE_FALSE(init.empty());

    // Read independently of the parser: the map's block, one quoted key a line.
    const std::size_t open = init.find("TEXT_MODEL_MAP: dict[str, str] = {");
    REQUIRE(open != std::string::npos);
    const std::size_t close = init.find("\n}", open);
    const std::string block = init.substr(open, close - open);
    std::set<std::string> keys;
    const std::regex entry{R"re(\n\s*"([^"]+)"\s*:)re"};
    for (auto it = std::sregex_iterator{block.begin(), block.end(), entry};
         it != std::sregex_iterator{}; ++it) {
        keys.insert((*it)[1].str());
    }
    REQUIRE(keys.size() > 200);

    const std::vector<std::string>& table = bundled_converter_architectures();
    CHECK(std::set<std::string>{table.begin(), table.end()} == keys);
    CHECK(std::ranges::is_sorted(table));
    // The on-disk text and the compiled-in one read the same.
    CHECK(apogee::harness::converter_text_architectures(init) == table);

    // Every architecture the map routes is a class some module registers.
    const std::set<std::string> registered = registered_classes();
    for (const std::string& architecture : table) {
        INFO(architecture);
        CHECK(registered.contains(architecture));
    }
}

TEST_CASE("the table answers the ticket's two models", "[contracts][converter][APG-26]") {
    using apogee::harness::bundled_converter_supports;
    CHECK(bundled_converter_supports("Gemma3TextModel"));  // embeddinggemma-300m
    CHECK(bundled_converter_supports("LlamaForCausalLM"));
    CHECK_FALSE(bundled_converter_supports("EmbeddingGemma2Model"));
    CHECK_FALSE(bundled_converter_supports(""));
}

TEST_CASE("the converter's release is the pin llama.cpp is fetched at",
          "[contracts][converter][APG-26]") {
    const std::string cmake =
        read_file(std::filesystem::path{APOGEE_THIRD_PARTY_DIR} / "CMakeLists.txt");
    std::smatch match;
    REQUIRE(std::regex_search(cmake, match, std::regex{R"(GIT_TAG\s+[0-9a-f]+\s+#\s*(b\d+))"}));
    CHECK(match[1].str() == apogee::harness::bundled_converter_release());
    CHECK(read_file(vendored() / "README.md")
              .find("release `" + std::string{apogee::harness::bundled_converter_release()} +
                    "`") != std::string::npos);
}

TEST_CASE("a config's architecture is read as the converter routes a text model",
          "[contracts][converter][APG-26]") {
    using apogee::harness::gguf_unsupported_architecture;
    // google/embeddinggemma-2's config, as Hugging Face serves it.
    CHECK(gguf_unsupported_architecture(nlohmann::json::parse(
              R"({"architectures": ["EmbeddingGemma2Model"], "model_type": "embedding_gemma2",
                  "text_config": {"model_type": "embedding_gemma2_text"}})")) ==
          "EmbeddingGemma2Model");
    CHECK(gguf_unsupported_architecture(
              nlohmann::json::parse(
                  R"({"architectures": ["Gemma3TextModel"], "model_type": "gemma3_text"})"))
              .empty());
    // A text_config's architecture the converter routes by is enough.
    CHECK(gguf_unsupported_architecture(nlohmann::json::parse(
                                            R"({"architectures": ["SomeWrapper"],
                  "text_config": {"architectures": ["LlamaForCausalLM"]}})"))
              .empty());
    CHECK(gguf_unsupported_architecture(nlohmann::json::parse(
              R"({"text_config": {"architectures": ["NoSuchModel"]}})")) == "NoSuchModel");
    // An unknown is never a refusal.
    CHECK(
        gguf_unsupported_architecture(nlohmann::json::parse(R"({"model_type": "llama"})")).empty());
    CHECK(gguf_unsupported_architecture(nlohmann::json::parse(R"({"architectures": []})")).empty());
    CHECK(gguf_unsupported_architecture(nlohmann::json{}).empty());
    CHECK(gguf_unsupported_architecture(nlohmann::json::array()).empty());
}

TEST_CASE("the refusal names the architecture and the converter's release",
          "[contracts][converter][APG-26]") {
    CHECK(apogee::harness::gguf_unsupported_words("EmbeddingGemma2Model") ==
          "no bundled converter supports EmbeddingGemma2Model -- llama.cpp b11151's "
          "convert_hf_to_gguf.py has no class for it, so it cannot be converted to a GGUF yet");
}
