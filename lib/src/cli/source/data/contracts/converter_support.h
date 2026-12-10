#pragma once

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>
#include <vector>

/// What the bundled GGUF converter supports (APG-26, 2026-12-10).
///
/// llama.cpp's `convert_hf_to_gguf.py` finds the class that converts a model
/// by the architecture its `config.json` names, looked up in
/// `conversion/__init__.py`'s `TEXT_MODEL_MAP`; an architecture missing there
/// is refused with "Model ... is not supported" after Python has started.
/// This reads that map from the converter Apogee compiles in
/// (`bundled_converter_files`) -- never a hand list -- so `models pull`,
/// `models info` and `models convert` ask one table, and a re-vendored
/// converter that learns an architecture updates all three together.
/// `converter_support_test` pins the reading to the vendored tree on disk.
namespace apogee::harness {

/// The llama.cpp release the bundled converter was vendored from -- the pin
/// `third_party/CMakeLists.txt` names beside its `GIT_TAG`, which the test
/// holds this to.
[[nodiscard]] std::string_view bundled_converter_release() noexcept;

/// The architectures a `conversion/__init__.py` text's `TEXT_MODEL_MAP`
/// names, sorted and unique; empty when it holds no such map.
[[nodiscard]] std::vector<std::string> converter_text_architectures(std::string_view init_py);

/// `converter_text_architectures` of the compiled-in converter, read once.
[[nodiscard]] const std::vector<std::string>& bundled_converter_architectures();

/// Whether the bundled converter has a class for `architecture`.
[[nodiscard]] bool bundled_converter_supports(std::string_view architecture);

/// The architecture a model's `config` (its parsed `config.json`) names that
/// the bundled converter has no class for -- or empty when it has one, or
/// when the config names none, which is left to the converter: an unknown
/// is never a refusal. Read as the converter routes a text model: its
/// `architectures[0]`, and `text_config.architectures[0]` where that is
/// declared; either one the map names is enough.
[[nodiscard]] std::string gguf_unsupported_architecture(const nlohmann::json& config);

/// The one sentence every surface says of one: "no bundled converter supports
/// <architecture> -- llama.cpp <release>'s convert_hf_to_gguf.py has no class
/// for it, so it cannot be converted to a GGUF yet".
[[nodiscard]] std::string gguf_unsupported_words(std::string_view architecture);

}  // namespace apogee::harness
