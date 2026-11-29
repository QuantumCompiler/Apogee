#include "releases/notifier.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "contracts/config_edit.h"
#include "releases/release.h"

namespace apogee::releases {

std::optional<CheckRecord> read_check_record(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    if (!in) {
        return std::nullopt;
    }
    const std::string text{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
    const nlohmann::json parsed = nlohmann::json::parse(text, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        return std::nullopt;
    }
    const auto checked = parsed.find("checked");
    if (checked == parsed.end() || !checked->is_number_integer()) {
        return std::nullopt;
    }
    CheckRecord record;
    record.checked =
        std::chrono::system_clock::time_point{std::chrono::seconds{checked->get<std::int64_t>()}};
    if (const auto latest = parsed.find("latest"); latest != parsed.end() && latest->is_string()) {
        record.latest = latest->get<std::string>();
    }
    return record;
}

bool write_check_record(const std::filesystem::path& path, const CheckRecord& record) {
    const nlohmann::json document = {
        {"checked",
         std::chrono::duration_cast<std::chrono::seconds>(record.checked.time_since_epoch())
             .count()},
        {"latest", record.latest},
    };
    try {
        harness::write_file_atomically(path, document.dump() + "\n");
    } catch (const std::exception&) {
        return false;
    }
    return true;
}

bool notice_allowed(const NoticeFacts& facts) {
    return facts.release_channel && facts.release_binary && facts.terminal && !facts.opted_out &&
           !facts.skipped_command && facts.cache_present;
}

bool check_due(const std::optional<CheckRecord>& record,
               std::chrono::system_clock::time_point now) {
    if (!record.has_value()) {
        return true;
    }
    return now < record->checked || now - record->checked >= kCheckInterval;
}

bool opts_out(std::optional<std::string_view> value) {
    return value.has_value() && !value->empty() && *value != "0" && *value != "false";
}

bool skipped_run(const std::vector<std::string>& path, const std::vector<std::string>& words) {
    if (path.empty()) {
        return true;  // help, --version, a bare word: no command ran
    }
    const std::string& command = path.front();
    if (command.starts_with("__")) {
        return true;  // a hidden protocol another program speaks
    }
    for (const std::string_view skipped : {"update", "version", "serve", "acp", "uninstall"}) {
        if (command == skipped) {
            return true;
        }
    }
    if (command == "mcp" && path.size() > 1 && path[1] == "serve") {
        return true;
    }
    for (std::size_t i = 0; i < words.size(); ++i) {
        const std::string& word = words[i];
        if (word.starts_with("--input-format")) {
            return true;
        }
        if (word == "--output-format") {
            if (i + 1 < words.size() && words[i + 1] != "text") {
                return true;
            }
        } else if (word.starts_with("--output-format=") && word != "--output-format=text") {
            return true;
        }
    }
    return false;
}

std::string notice_line(std::string_view installed, std::string_view latest,
                        std::string_view update) {
    const std::optional<int> order = compare_versions(installed, latest);
    if (!order.has_value() || *order >= 0) {
        return {};
    }
    return std::string{latest} + " is out (" + std::string{installed} +
           " is installed) -- run: " + std::string{update};
}

}  // namespace apogee::releases
