#include "httpserver/scope_file.h"

#include <nlohmann/json.hpp>

#include <fstream>
#include <iomanip>
#include <random>
#include <sstream>

#include "platform/platform.h"

namespace apogee::httpserver {
namespace {

constexpr std::string_view kFolderPrefix = "apogee-scope-";
constexpr std::string_view kFileName = "scope.json";

std::string random_hex(std::size_t digits) {
    static thread_local std::mt19937_64 engine{std::random_device{}()};
    std::ostringstream out;
    out << std::hex << std::setfill('0');
    while (out.str().size() < digits) {
        out << std::setw(16) << engine();
    }
    return out.str().substr(0, digits);
}

}  // namespace

ScopeGrant grant_of(const secrets::DeviceView& app) {
    return ScopeGrant{
        .app = app.name, .device = app.device, .scope = app.scope.value_or(secrets::AppScope{})};
}

std::unique_ptr<ScopeFile> ScopeFile::write(const ScopeGrant& grant,
                                            const std::filesystem::path& parent,
                                            std::string& error) {
    std::error_code code;
    const std::filesystem::path root =
        parent.empty() ? std::filesystem::temp_directory_path(code) : parent;
    if (code) {
        error = "no temporary folder: " + code.message();
        return nullptr;
    }
    // A fresh folder, owner-only from its first instant; a name taken is
    // tried again, never reused.
    std::filesystem::path folder;
    for (int attempt = 0; attempt < 8 && folder.empty(); ++attempt) {
        const std::filesystem::path candidate =
            root / (std::string{kFolderPrefix} + random_hex(16));
        bool exists = false;
        if (platform::create_private_directory(candidate, exists)) {
            folder = candidate;
        }
    }
    if (folder.empty()) {
        error = "no private folder could be made under " + root.string();
        return nullptr;
    }
    const nlohmann::json document{{"app", grant.app},
                                  {"device", grant.device},
                                  {"scope", secrets::app_scope_to_json(grant.scope)}};
    const std::filesystem::path file = folder / std::string{kFileName};
    if (!platform::write_new_file(
            file, document.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace),
            std::filesystem::perms::owner_read | std::filesystem::perms::owner_write, error)) {
        std::filesystem::remove_all(folder, code);
        return nullptr;
    }
    return std::make_unique<ScopeFile>(file);
}

ScopeFile::~ScopeFile() {
    std::error_code ignored;
    std::filesystem::remove(path_, ignored);
    std::filesystem::remove(path_.parent_path(), ignored);
}

std::optional<ScopeGrant> read_scope_file(const std::filesystem::path& path, std::string& error) {
    std::ifstream in{path, std::ios::binary};
    if (!in) {
        error = "cannot read the scope file " + path.string();
        return std::nullopt;
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    const nlohmann::json document = nlohmann::json::parse(buffer.str(), nullptr, false);
    if (document.is_discarded() || !document.is_object() || !document.contains("app") ||
        !document["app"].is_string() || document["app"].get<std::string>().empty()) {
        error = path.string() + " is not a scope file";
        return std::nullopt;
    }
    return ScopeGrant{
        .app = document["app"].get<std::string>(),
        .device = document.value("device", std::string{}),
        .scope = secrets::app_scope_from_json(document.value("scope", nlohmann::json::object()))};
}

}  // namespace apogee::httpserver
