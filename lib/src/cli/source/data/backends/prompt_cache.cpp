#include "backends/prompt_cache.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <sstream>
#include <system_error>
#include <utility>

#include "contracts/config_edit.h"
#include "contracts/layout.h"
#include "contracts/sha256.h"

namespace apogee::backends {
namespace {

namespace fs = std::filesystem;

constexpr std::string_view kStateExtension = ".state";
constexpr std::string_view kModelRecord = "model.json";

[[nodiscard]] nlohmann::json to_json(const ModelFingerprint& model) {
    nlohmann::json json{{"path", model.path}, {"size", model.size}, {"modified", model.modified}};
    // The bare base's record is written exactly as it was before adapters.
    if (!model.adapters.empty()) {
        nlohmann::json adapters = nlohmann::json::array();
        for (const AdapterFingerprint& adapter : model.adapters) {
            adapters.push_back({{"path", adapter.path},
                                {"size", adapter.size},
                                {"modified", adapter.modified},
                                {"base_sha256", adapter.base_sha256},
                                {"scale", adapter.scale}});
        }
        json["adapters"] = std::move(adapters);
    }
    return json;
}

[[nodiscard]] std::optional<ModelFingerprint> fingerprint_from(const nlohmann::json& json) {
    if (!json.is_object() || !json.contains("path") || !json.contains("size") ||
        !json.contains("modified")) {
        return std::nullopt;
    }
    try {
        ModelFingerprint model{.path = json.at("path").get<std::string>(),
                               .size = json.at("size").get<std::uintmax_t>(),
                               .modified = json.at("modified").get<std::int64_t>()};
        // A record from before adapters names none: the bare base's.
        for (const nlohmann::json& adapter : json.value("adapters", nlohmann::json::array())) {
            model.adapters.push_back(
                AdapterFingerprint{.path = adapter.at("path").get<std::string>(),
                                   .size = adapter.at("size").get<std::uintmax_t>(),
                                   .modified = adapter.at("modified").get<std::int64_t>(),
                                   .base_sha256 = adapter.at("base_sha256").get<std::string>(),
                                   .scale = adapter.at("scale").get<double>()});
        }
        return model;
    } catch (const nlohmann::json::exception&) {
        return std::nullopt;
    }
}

/// A file's size and modification time, the identity a fingerprint keeps.
[[nodiscard]] bool identity_of(const fs::path& path, std::uintmax_t& size, std::int64_t& modified) {
    std::error_code code;
    size = fs::file_size(path, code);
    if (code) {
        return false;
    }
    const fs::file_time_type written = fs::last_write_time(path, code);
    if (code) {
        return false;
    }
    modified = static_cast<std::int64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(written.time_since_epoch()).count());
    return true;
}

[[nodiscard]] std::optional<nlohmann::json> read_json(const fs::path& path) {
    const std::ifstream in{path, std::ios::binary};
    if (!in) {
        return std::nullopt;
    }
    std::ostringstream text;
    text << in.rdbuf();
    nlohmann::json parsed = nlohmann::json::parse(text.str(), nullptr, false);
    if (parsed.is_discarded()) {
        return std::nullopt;
    }
    return parsed;
}

[[nodiscard]] bool write_private(const fs::path& path, const std::string& content) {
    try {
        harness::write_file_atomically(path, content, true);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

/// A directory only its owner can enter: a chat's state is its conversation.
void make_private_dir(const fs::path& path) {
    std::error_code code;
    fs::create_directories(path, code);
    fs::permissions(path, fs::perms::owner_all, fs::perm_options::replace, code);
}

[[nodiscard]] std::string hash_of(std::string_view bytes) {
    return models::sha256_hex(bytes).substr(0, 16);
}

}  // namespace

std::vector<fs::path> PromptCache::roots() const {
    std::vector<fs::path> tops{root_};
    for (fs::path& dir : harness::member_prompt_chat_dirs()) {
        tops.push_back(std::move(dir));
    }
    return tops;
}

std::optional<ModelFingerprint> fingerprint_of(
    const fs::path& path, const std::vector<harness::AdapterConfig>& adapters) {
    std::error_code code;
    const fs::path absolute = fs::absolute(path, code);
    if (code) {
        return std::nullopt;
    }
    ModelFingerprint model{.path = absolute.lexically_normal().string()};
    if (!identity_of(absolute, model.size, model.modified)) {
        return std::nullopt;
    }
    for (const harness::AdapterConfig& adapter : adapters) {
        AdapterFingerprint applied{
            .path = fs::absolute(adapter.path, code).lexically_normal().string(),
            .base_sha256 = adapter.base_sha256,
            .scale = adapter.scale};
        if (code || !identity_of(applied.path, applied.size, applied.modified)) {
            return std::nullopt;
        }
        model.adapters.push_back(std::move(applied));
    }
    return model;
}

PromptCache::PromptCache(fs::path root, std::uint64_t cap_bytes)
    : root_{std::move(root)}, cap_bytes_{cap_bytes} {}

fs::path PromptCache::model_dir(const ModelFingerprint& fingerprint) const {
    // A set of adapters is a model of its own (53a): its directory is named
    // by the set's files and scales too, so two sets over one base never
    // clear each other's. The bare base's name is the one it always had.
    std::string named = fingerprint.path;
    for (const AdapterFingerprint& adapter : fingerprint.adapters) {
        named += "\n" + adapter.path + "\t" + nlohmann::json(adapter.scale).dump();
    }
    return root_ / "models" / hash_of(named);
}

std::optional<std::string> PromptCache::claim_model(const ModelFingerprint& fingerprint,
                                                    std::string_view name) {
    const fs::path dir = model_dir(fingerprint);
    const fs::path record = dir / kModelRecord;
    std::optional<std::string> said;
    if (const std::optional<nlohmann::json> json = read_json(record); json.has_value()) {
        if (fingerprint_from(*json) == fingerprint) {
            return std::nullopt;
        }
        std::error_code code;
        fs::remove_all(dir, code);
        const std::optional<ModelFingerprint> made = fingerprint_from(*json);
        said = "the prompt cache for " + std::string{name} + " was made with a different " +
               (made.has_value() && made->same_file(fingerprint) ? "adapter file" : "model file") +
               "; cleared";
    }
    make_private_dir(root_);
    make_private_dir(root_ / "models");
    make_private_dir(dir);
    (void)write_private(record, to_json(fingerprint).dump());
    return said;
}

fs::path PromptCache::prefix_path(const ModelFingerprint& fingerprint,
                                  harness::KvCacheType cache_type, std::int64_t window,
                                  const std::vector<std::int32_t>& tokens) const {
    // The tokens as text: a name that changes with any of them.
    std::string bytes;
    for (const std::int32_t token : tokens) {
        bytes += std::to_string(token);
        bytes += ',';
    }
    return model_dir(fingerprint) /
           ("prefix-" + std::string{harness::to_string(cache_type)} + "-" + std::to_string(window) +
            "-" + hash_of(bytes) + std::string{kStateExtension});
}

fs::path PromptCache::chat_path(std::string_view chat_id) const {
    const bool plain =
        !chat_id.empty() && chat_id != "." && chat_id != ".." &&
        std::ranges::all_of(chat_id, [](char c) {
            return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '-' || c == '_';
        });
    if (!plain) {
        return {};
    }
    // A member's chat is theirs (63g): its state under their own root.
    const std::string person = harness::person_in_force();
    const fs::path dir = person.empty() ? root_ / "chats" : harness::prompt_chats_dir_of(person);
    return dir / (std::string{chat_id} + std::string{kStateExtension});
}

std::optional<ChatCacheRecord> PromptCache::read_chat_record(std::string_view chat_id) const {
    const fs::path state = chat_path(chat_id);
    if (state.empty()) {
        return std::nullopt;
    }
    const std::optional<nlohmann::json> json =
        read_json(fs::path{state}.replace_extension(".json"));
    if (!json.has_value()) {
        return std::nullopt;
    }
    const std::optional<ModelFingerprint> model =
        fingerprint_from(json->value("model", nlohmann::json{}));
    const std::optional<harness::KvCacheType> cache_type =
        harness::cache_type_from_string(json->value("cache_type", std::string{}));
    if (!model.has_value() || !cache_type.has_value()) {
        return std::nullopt;
    }
    return ChatCacheRecord{.model = *model,
                           .cache_type = *cache_type,
                           .window = json->value("window", std::int64_t{0}),
                           .tokens = json->value("tokens", std::int64_t{0})};
}

bool PromptCache::write_chat_record(std::string_view chat_id, const ChatCacheRecord& record) const {
    const fs::path state = chat_path(chat_id);
    if (state.empty()) {
        return false;
    }
    const nlohmann::json json{{"model", to_json(record.model)},
                              {"cache_type", harness::to_string(record.cache_type)},
                              {"window", record.window},
                              {"tokens", record.tokens}};
    return write_private(fs::path{state}.replace_extension(".json"), json.dump());
}

void PromptCache::remove_chat(std::string_view chat_id) const {
    const fs::path state = chat_path(chat_id);
    if (state.empty()) {
        return;
    }
    std::error_code code;
    fs::remove(state, code);
    fs::remove(fs::path{state}.replace_extension(".json"), code);
}

bool PromptCache::settle(const fs::path& written, const fs::path& path) {
    std::error_code code;
    fs::permissions(written, fs::perms::owner_read | fs::perms::owner_write,
                    fs::perm_options::replace, code);
    if (code) {
        fs::remove(written, code);
        return false;
    }
    if (written != path) {
        fs::rename(written, path, code);
        if (code) {
            fs::remove(written, code);
            return false;
        }
    }
    return true;
}

void PromptCache::touch(const fs::path& path) {
    std::error_code code;
    fs::last_write_time(path, fs::file_time_type::clock::now(), code);
}

std::size_t PromptCache::evict(const fs::path& keep) const {
    struct Held {
        fs::path path;
        fs::file_time_type used;
        std::uint64_t bytes = 0;
    };

    std::vector<Held> held;
    std::uint64_t total = 0;
    std::error_code code;
    // One cap for the install (63g): the members' chat states count too.
    for (const fs::path& top : roots()) {
        for (fs::recursive_directory_iterator it{top, code}, end; !code && it != end;
             it.increment(code)) {
            if (!it->is_regular_file(code) || it->path().extension() != kStateExtension) {
                continue;
            }
            const std::uint64_t bytes = it->file_size(code);
            total += bytes;
            held.push_back({.path = it->path(), .used = it->last_write_time(code), .bytes = bytes});
        }
        code.clear();
    }
    std::ranges::sort(held, [](const Held& a, const Held& b) { return a.used < b.used; });
    std::size_t removed = 0;
    for (const Held& file : held) {
        if (total <= cap_bytes_) {
            break;
        }
        if (!keep.empty() && file.path == keep) {
            continue;
        }
        if (fs::remove(file.path, code)) {
            total -= file.bytes;
            ++removed;
            // A chat's record goes with its state.
            if (file.path.parent_path().filename() == "chats") {
                fs::remove(fs::path{file.path}.replace_extension(".json"), code);
            }
        }
    }
    return removed;
}

PromptCacheUsage PromptCache::usage() const {
    PromptCacheUsage usage;
    std::error_code code;
    for (const fs::path& top : roots()) {
        for (fs::recursive_directory_iterator it{top, code}, end; !code && it != end;
             it.increment(code)) {
            if (it->is_regular_file(code) && it->path().extension() == kStateExtension) {
                ++usage.files;
                usage.bytes += it->file_size(code);
            }
        }
        code.clear();
    }
    return usage;
}

}  // namespace apogee::backends
