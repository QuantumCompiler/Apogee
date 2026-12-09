#include "cli/served_notice.h"

#include <nlohmann/json.hpp>

#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <utility>

#include "contracts/sha256.h"
#include "contracts/suggested_command.h"

namespace apogee::commands {
namespace {

struct Baseline {
    std::filesystem::path config_path{};
    /// The content's hash; nullopt when the file could not be read then.
    std::optional<std::string> hash{};
};

std::mutex& baseline_mutex() {
    static std::mutex mutex;
    return mutex;
}

std::optional<Baseline>& baseline() {
    static std::optional<Baseline> held;
    return held;
}

std::optional<std::string> content_hash(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    if (!in) {
        return std::nullopt;
    }
    const std::string text{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
    return models::sha256_hex(text);
}

std::string names(const nlohmann::json& fields, const char* suffix_key) {
    std::string out;
    for (const nlohmann::json& field : fields) {
        out += out.empty() ? "" : ", ";
        out += field.value("field", std::string{});
        const std::string suffix = field.value(suffix_key, std::string{});
        if (!suffix.empty()) {
            out += " (" + suffix + ")";
        }
    }
    return out;
}

}  // namespace

void notice_baseline(const std::filesystem::path& config_path) {
    std::optional<std::string> hash = content_hash(config_path);
    const std::lock_guard lock{baseline_mutex()};
    baseline() = Baseline{.config_path = config_path, .hash = std::move(hash)};
}

void clear_notice_baseline() {
    const std::lock_guard lock{baseline_mutex()};
    baseline().reset();
}

std::string notice_line(const std::vector<ServerReload>& answers) {
    const std::string fix = " -- " + harness::printed_program() + " serve reload";
    for (const ServerReload& answer : answers) {
        if (!answer.problem.empty()) {
            return "the running server has not applied this: " + answer.problem + fix;
        }
        if (!answer.refused.empty()) {
            return "the running server has not applied this: " + answer.refused + fix;
        }
    }
    if (answers.empty() || !answers.front().report.has_value()) {
        return {};
    }
    const nlohmann::json& report = *answers.front().report;
    const nlohmann::json applied = report.value("applied", nlohmann::json::array());
    const nlohmann::json restart = report.value("needs_restart", nlohmann::json::array());
    const nlohmann::json held = report.value("held_by_flag", nlohmann::json::array());
    std::string line = applied.empty() && !(restart.empty() && held.empty())
                           ? "the running server reloaded"
                           : "the running server applied this";
    if (!restart.empty()) {
        line += " -- needs a restart: " + names(restart, "why");
    }
    if (!held.empty()) {
        line += " -- held_by_flag: " + names(held, "flag");
    }
    return line;
}

std::string served_notice(ServeReloadProbe probe) {
    std::filesystem::path config_path;
    {
        const std::lock_guard lock{baseline_mutex()};
        if (!baseline().has_value()) {
            return {};
        }
        config_path = baseline()->config_path;
        const std::optional<std::string> now = content_hash(config_path);
        if (now == baseline()->hash) {
            return {};
        }
        // Moved first: one change is asked about once.
        baseline()->hash = now;
    }
    if (probe.config_path.empty()) {
        probe.config_path = config_path;
    }
    probe.trigger = "cli";
    std::vector<ServerReload> answers;
    try {
        answers = reload_servers(probe);
    } catch (const std::exception&) {
        // A records directory that cannot be read: nothing runs that can be
        // told -- `serve status` says why.
        return {};
    }
    return notice_line(answers);
}

}  // namespace apogee::commands
