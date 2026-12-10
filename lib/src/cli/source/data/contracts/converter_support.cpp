#include "contracts/converter_support.h"

#include <algorithm>
#include <ranges>

#include "contracts/assets.h"

namespace apogee::harness {
namespace {

/// The compiled-in converter's `conversion/__init__.py`, by its seeded name.
constexpr std::string_view kInitName = "convert/conversion/__init__.py";

/// `config[key][0]` where it is a non-empty list of strings; empty otherwise.
[[nodiscard]] std::string first_architecture(const nlohmann::json& config) {
    if (!config.is_object()) {
        return {};
    }
    const auto found = config.find("architectures");
    if (found == config.end() || !found->is_array() || found->empty() ||
        !found->front().is_string()) {
        return {};
    }
    return found->front().get<std::string>();
}

}  // namespace

std::string_view bundled_converter_release() noexcept {
    return "b11151";
}

std::vector<std::string> converter_text_architectures(std::string_view init_py) {
    std::vector<std::string> out;
    constexpr std::string_view kOpen = "TEXT_MODEL_MAP: dict[str, str] = {";
    const std::size_t open = init_py.find(kOpen);
    if (open == std::string_view::npos) {
        return out;
    }
    std::size_t at = init_py.find('\n', open);
    // One `"Architecture": "module",` entry a line, to the map's closing `}`.
    while (at != std::string_view::npos && at + 1 < init_py.size()) {
        const std::size_t begin = at + 1;
        const std::size_t end = init_py.find('\n', begin);
        std::string_view line = init_py.substr(
            begin, end == std::string_view::npos ? std::string_view::npos : end - begin);
        at = end;
        const std::size_t first = line.find_first_not_of(" \t");
        if (first == std::string_view::npos) {
            continue;
        }
        line.remove_prefix(first);
        if (line.starts_with('}')) {
            break;
        }
        if (!line.starts_with('"')) {
            continue;  // a comment between entries
        }
        const std::size_t close = line.find('"', 1);
        if (close == std::string_view::npos || line.substr(close + 1).find(':') != 0) {
            continue;
        }
        out.emplace_back(line.substr(1, close - 1));
    }
    std::ranges::sort(out);
    const auto [first, last] = std::ranges::unique(out);
    out.erase(first, last);
    return out;
}

const std::vector<std::string>& bundled_converter_architectures() {
    static const std::vector<std::string> architectures = [] {
        for (const BundledScript& file : bundled_converter_files()) {
            if (file.name == kInitName) {
                return converter_text_architectures(file.text);
            }
        }
        return std::vector<std::string>{};
    }();
    return architectures;
}

bool bundled_converter_supports(std::string_view architecture) {
    return std::ranges::binary_search(bundled_converter_architectures(), architecture);
}

std::string gguf_unsupported_architecture(const nlohmann::json& config) {
    const std::string top = first_architecture(config);
    const std::string text = config.is_object() && config.contains("text_config")
                                 ? first_architecture(config["text_config"])
                                 : std::string{};
    if (top.empty() && text.empty()) {
        return {};
    }
    // Lenient by construction: either name the converter could route by
    // having a class is enough, so nothing the converter takes is refused.
    if ((!top.empty() && bundled_converter_supports(top)) ||
        (!text.empty() && bundled_converter_supports(text))) {
        return {};
    }
    return top.empty() ? text : top;
}

std::string gguf_unsupported_words(std::string_view architecture) {
    return "no bundled converter supports " + std::string{architecture} + " -- llama.cpp " +
           std::string{bundled_converter_release()} +
           "'s convert_hf_to_gguf.py has no class for it, so it cannot be converted to a GGUF yet";
}

}  // namespace apogee::harness
