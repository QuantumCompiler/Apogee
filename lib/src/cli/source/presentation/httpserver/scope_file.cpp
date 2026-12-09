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

/// A member's allowance (63c); none for the owner's caller.
std::optional<secrets::Allowance> member_allowance(const secrets::DeviceView& caller) {
    if (caller.person.empty()) {
        return std::nullopt;
    }
    return caller.allowance;
}

nlohmann::json allowance_to_json(const secrets::Allowance& allowance) {
    nlohmann::json out{{"cloud", allowance.cloud}, {"files_root", allowance.files_root}};
    if (allowance.limit.has_value()) {
        out["limit"] = {{"unit", allowance.limit->unit},
                        {"amount", allowance.limit->amount},
                        {"period", allowance.limit->period}};
    }
    return out;
}

/// Read leniently, as the scope beside it: a part not of its shape is empty.
secrets::Allowance allowance_from_json(const nlohmann::json& in) {
    secrets::Allowance out;
    if (!in.is_object()) {
        return out;
    }
    if (const auto cloud = in.find("cloud"); cloud != in.end() && cloud->is_array()) {
        for (const nlohmann::json& name : *cloud) {
            if (name.is_string()) {
                out.cloud.push_back(name.get<std::string>());
            }
        }
    }
    if (const auto root = in.find("files_root"); root != in.end() && root->is_string()) {
        out.files_root = root->get<std::string>();
    }
    if (const auto limit = in.find("limit"); limit != in.end() && limit->is_object()) {
        const auto amount = limit->find("amount");
        if (amount != limit->end() && amount->is_number()) {
            out.limit = secrets::AllowanceLimit{.unit = limit->value("unit", std::string{}),
                                                .amount = amount->get<double>(),
                                                .period = limit->value("period", std::string{})};
        }
    }
    return out;
}

void read_member(const nlohmann::json& document, ScopeGrant& grant) {
    grant.person_name = document.value("person_name", std::string{});
    if (const auto allowance = document.find("allowance"); allowance != document.end()) {
        grant.allowance = allowance_from_json(*allowance);
    }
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
                          .keeps = caller.keeps,
                          .person_name = caller.person_name,
                          .allowance = member_allowance(caller)};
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
                      .keeps = caller.keeps,
                      .person_name = caller.person_name,
                      .allowance = member_allowance(caller)};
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
        if (!grant.person_name.empty()) {
            document["person_name"] = grant.person_name;
        }
        if (grant.allowance.has_value()) {
            document["allowance"] = allowance_to_json(*grant.allowance);
        }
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
        read_member(document, grant);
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
    read_member(document, grant);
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
