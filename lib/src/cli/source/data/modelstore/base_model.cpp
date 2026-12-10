#include "modelstore/base_model.h"

#include <nlohmann/json.hpp>

#include <fstream>
#include <system_error>

#include "modelstore/hf_ref.h"
#include "modelstore/mlx_info.h"
#include "modelstore/store.h"

namespace apogee::models {

bool directory_has_chat_template(const std::filesystem::path& dir) {
    std::error_code code;
    if (std::filesystem::is_regular_file(dir / "chat_template.jinja", code) ||
        std::filesystem::is_regular_file(dir / "chat_template.json", code)) {
        return true;
    }
    std::ifstream in{dir / "tokenizer_config.json", std::ios::binary};
    if (!in) {
        return false;
    }
    const nlohmann::json config = nlohmann::json::parse(in, nullptr, false);
    if (!config.is_object()) {
        return false;
    }
    const auto found = config.find("chat_template");
    // An empty string is no template (the MLX backend's reading; the
    // converter's counted it as one).
    return found != config.end() && !found->is_null() &&
           !(found->is_string() && found->get<std::string>().empty()) && !found->empty();
}

bool is_base_model(const GgufInfo& info) noexcept {
    return info.parsed && !info.has_chat_template && !info.is_projector() && !info.pools;
}

bool is_base_model(const std::filesystem::path& path) {
    std::error_code code;
    if (std::filesystem::is_regular_file(path, code)) {
        return is_base_model(inspect_gguf(path));
    }
    if (!std::filesystem::is_regular_file(path / "config.json", code)) {
        return false;
    }
    return read_mlx_kind(path).backend() && !directory_has_chat_template(path);
}

std::string stored_repo(const std::filesystem::path& path) {
    std::filesystem::path id = path.lexically_normal();
    if (!id.has_filename()) {
        id = id.parent_path();
    }
    if (id.extension() == ".gguf") {
        id = id.parent_path();
    }
    const std::filesystem::path format = id.parent_path();
    const std::string word = format.filename().string();
    if (word != kGgufFormat && word != kMlxFormat && word != kSafetensorsFormat) {
        return {};
    }
    return repo_from_directory_name(format.parent_path().filename().string());
}

}  // namespace apogee::models
