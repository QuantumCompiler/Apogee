#include "releases/release.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

namespace apogee::releases {
namespace {

[[nodiscard]] std::string text_field(const nlohmann::json& object, const char* key) {
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string{};
}

}  // namespace

ParsedRelease parse_release(std::string_view document) {
    ParsedRelease out;
    const nlohmann::json parsed = nlohmann::json::parse(document, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        out.error = "the release document is not JSON";
        return out;
    }
    if (const auto draft = parsed.find("draft");
        draft != parsed.end() && draft->is_boolean() && draft->get<bool>()) {
        out.error = "the release is a draft";
        return out;
    }
    Release release;
    release.tag = text_field(parsed, "tag_name");
    if (release.tag.empty()) {
        out.error = "the release document names no tag";
        return out;
    }
    if (parse_version(release.tag).has_value()) {
        release.version = release.tag.starts_with('v') ? release.tag.substr(1) : release.tag;
    }
    if (const auto assets = parsed.find("assets"); assets != parsed.end() && assets->is_array()) {
        for (const nlohmann::json& item : *assets) {
            if (!item.is_object()) {
                continue;
            }
            ReleaseAsset asset;
            asset.name = text_field(item, "name");
            asset.url = text_field(item, "browser_download_url");
            if (const auto size = item.find("size");
                size != item.end() && size->is_number_integer()) {
                asset.size = size->get<std::int64_t>();
            }
            asset.sha256 = published_sha256(text_field(item, "digest"));
            if (!asset.name.empty()) {
                release.assets.push_back(std::move(asset));
            }
        }
    }
    out.release = std::move(release);
    return out;
}

std::string release_tag(std::string_view asked) {
    if (asked.empty() || asked == "latest") {
        return {};
    }
    if (asked.starts_with('v')) {
        return std::string{asked};
    }
    return "v" + std::string{asked};
}

std::optional<Version> parse_version(std::string_view text) {
    if (text.starts_with('v')) {
        text.remove_prefix(1);
    }
    std::array<int, 3> parts{};
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const std::size_t dot = text.find('.');
        const std::string_view part = i + 1 < parts.size() ? text.substr(0, dot) : text;
        if (part.empty() || (i + 1 < parts.size() && dot == std::string_view::npos) ||
            !std::ranges::all_of(
                part, [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; })) {
            return std::nullopt;
        }
        const auto [end, error] =
            std::from_chars(part.data(), part.data() + part.size(), parts.at(i));
        if (error != std::errc{} || end != part.data() + part.size()) {
            return std::nullopt;
        }
        if (i + 1 < parts.size()) {
            text.remove_prefix(dot + 1);
        }
    }
    return Version{.major = parts[0], .minor = parts[1], .patch = parts[2]};
}

std::optional<int> compare_versions(std::string_view a, std::string_view b) {
    const std::optional<Version> left = parse_version(a);
    const std::optional<Version> right = parse_version(b);
    if (!left.has_value() || !right.has_value()) {
        return std::nullopt;
    }
    const std::array<int, 3> l{left->major, left->minor, left->patch};
    const std::array<int, 3> r{right->major, right->minor, right->patch};
    if (l == r) {
        return 0;
    }
    return l < r ? -1 : 1;
}

std::string archive_name(platform::OperatingSystem os, platform::Architecture arch) {
    if (os == platform::OperatingSystem::MacOS && arch == platform::Architecture::X64) {
        return {};  // no Intel Mac target (2026-09-19)
    }
    const std::string target =
        std::string{platform::to_string(os)} + "-" + std::string{platform::to_string(arch)};
    return "apogee-" + target + (os == platform::OperatingSystem::Windows ? ".zip" : ".tar.gz");
}

std::string archive_name() {
    return archive_name(platform::host_os(), platform::host_architecture());
}

std::string binary_name(platform::OperatingSystem os) {
    return os == platform::OperatingSystem::Windows ? "apogee.exe" : "apogee";
}

const ReleaseAsset* find_asset(const Release& release, std::string_view name) {
    const auto found = std::ranges::find(release.assets, name, &ReleaseAsset::name);
    return found == release.assets.end() ? nullptr : &*found;
}

std::string published_sha256(std::string_view digest) {
    constexpr std::string_view prefix = "sha256:";
    if (!digest.starts_with(prefix) || digest.size() != prefix.size() + 64) {
        return {};
    }
    std::string hex{digest.substr(prefix.size())};
    for (char& c : hex) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (std::isxdigit(static_cast<unsigned char>(c)) == 0) {
            return {};
        }
    }
    return hex;
}

}  // namespace apogee::releases
