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

ScopeGrant grant_of(const secrets::DeviceView& caller, std::string_view door) {
    if (!caller.is_app()) {
        // A member's device carries their access (63a); the owner's, none.
        return ScopeGrant{.app = {},
                          .device = caller.name,
                          .scope = caller.scope.value_or(secrets::AppScope{}),
                          .kind = "device",
                          .door = std::string{door},
                          .id = caller.id,
                          .aliases = caller.aliases,
                          .person = caller.person,
                          .held = caller.scope.has_value(),
                          .keeps = caller.keeps};
    }
    return ScopeGrant{.app = caller.name,
                      .device = caller.device,
                      .scope = caller.scope.value_or(secrets::AppScope{}),
                      .kind = "app",
                      .door = std::string{door},
                      .id = caller.id,
                      .aliases = caller.aliases,
                      .person = caller.person,
                      .held = true,
                      .keeps = caller.keeps};
}

secrets::DeviceView grant_row(const ScopeGrant& grant) {
    return secrets::DeviceView{
        .name = grant.is_app() ? grant.app : grant.device,
        .kind = grant.is_app() ? std::string{secrets::kAppKind} : std::string{"device"},
        .id = grant.id,
        .aliases = grant.aliases};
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
    nlohmann::json document{{"device", grant.device},
                            {"caller", {{"kind", grant.kind}, {"door", grant.door}}}};
    if (!grant.person.empty()) {
        document["person"] = grant.person;
        document["keeps"] = grant.keeps;
    }
    if (grant.held && !grant.is_app()) {
        document["scope"] = secrets::app_scope_to_json(grant.scope);
        if (!grant.id.empty()) {
            document["id"] = grant.id;
        }
    }
    if (grant.is_app()) {
        document["app"] = grant.app;
        document["scope"] = secrets::app_scope_to_json(grant.scope);
        if (!grant.id.empty()) {
            document["id"] = grant.id;
        }
        if (!grant.aliases.empty()) {
            document["aliases"] = grant.aliases;
        }
    }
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
    if (document.is_discarded() || !document.is_object()) {
        error = path.string() + " is not a scope file";
        return std::nullopt;
    }
    const nlohmann::json caller = document.value("caller", nlohmann::json::object());
    const std::string kind =
        caller.is_object() ? caller.value("kind", std::string{"app"}) : std::string{"app"};
    const std::string door =
        caller.is_object() ? caller.value("door", std::string{"command"}) : std::string{"command"};
    if (kind == "device") {
        const std::string device = document.value("device", std::string{});
        if (device.empty()) {
            error = path.string() + " is not a scope file";
            return std::nullopt;
        }
        ScopeGrant grant{.app = {}, .device = device, .scope = {}, .kind = kind, .door = door};
        grant.person = document.value("person", std::string{});
        grant.keeps = document.value("keeps", true);
        if (const auto scope = document.find("scope"); scope != document.end()) {
            // A member's device (63a): held to the access it carries.
            grant.held = true;
            grant.scope = secrets::app_scope_from_json(*scope);
            grant.id = document.value("id", std::string{});
        }
        return grant;
    }
    if (!document.contains("app") || !document["app"].is_string() ||
        document["app"].get<std::string>().empty()) {
        error = path.string() + " is not a scope file";
        return std::nullopt;
    }
    ScopeGrant grant{
        .app = document["app"].get<std::string>(),
        .device = document.value("device", std::string{}),
        .scope = secrets::app_scope_from_json(document.value("scope", nlohmann::json::object())),
        .kind = "app",
        .door = door,
        .id = document.value("id", std::string{}),
        .aliases = {},
        .person = document.value("person", std::string{}),
        .held = true,
        .keeps = document.value("keeps", true)};
    if (const auto aliases = document.find("aliases");
        aliases != document.end() && aliases->is_array()) {
        for (const nlohmann::json& alias : *aliases) {
            if (alias.is_string()) {
                grant.aliases.push_back(alias.get<std::string>());
            }
        }
    }
    return grant;
}

}  // namespace apogee::httpserver
