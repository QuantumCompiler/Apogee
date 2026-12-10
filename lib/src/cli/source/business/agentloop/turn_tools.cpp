#include "agentloop/turn_tools.h"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace apogee::agentloop {

namespace {

/// The most names one list says before it counts the rest.
constexpr std::size_t kNamed = 3;

void add_file(std::vector<std::string>& files, std::string path) {
    if (std::find(files.begin(), files.end(), path) == files.end()) {
        files.push_back(std::move(path));
    }
}

/// `items` joined by ", ", the first `kNamed` named and the rest counted.
[[nodiscard]] std::string named(const std::vector<std::string>& items) {
    std::string out;
    for (std::size_t index = 0; index < items.size() && index < kNamed; ++index) {
        out += (index == 0 ? "" : ", ") + items[index];
    }
    if (items.size() > kNamed) {
        out += " and " + std::to_string(items.size() - kNamed) + " more";
    }
    return out;
}

}  // namespace

void TurnTools::merge(const TurnTools& other) {
    ran += other.ran;
    failed += other.failed;
    for (const std::string& file : other.files_changed) {
        add_file(files_changed, file);
    }
    commands.insert(commands.end(), other.commands.begin(), other.commands.end());
}

void count_call(TurnTools& tools, const agent::Tool* tool, std::string_view target, bool ran,
                bool error) {
    if (ran) {
        ++tools.ran;
    }
    if (error) {
        ++tools.failed;
    }
    if (tool == nullptr || !ran || target.empty()) {
        return;
    }
    if (tool->kind == "execute") {
        tools.commands.emplace_back(target);
    } else if (!error && tool->target_is_path &&
               agent::permission_class(*tool) == agent::ToolPermission::Edit) {
        add_file(tools.files_changed, std::string{target});
    }
}

bool offers_writers(const agent::ToolRegistry& registry) {
    const std::vector<std::string> names = registry.names();
    return std::any_of(names.begin(), names.end(), [&registry](const std::string& name) {
        const agent::Tool* tool = registry.find(name);
        return tool != nullptr && tool->writes;
    });
}

std::string turn_tools_clause(const TurnTools& tools) {
    std::string out;
    if (tools.ran == 0) {
        out = "no tools ran this turn";
        if (tools.failed > 0) {
            out += " (" + std::to_string(tools.failed) + (tools.failed == 1 ? " call" : " calls") +
                   " refused or failed)";
        }
    } else {
        out = std::to_string(tools.ran) + (tools.ran == 1 ? " tool ran" : " tools ran");
        if (tools.failed > 0) {
            out += " (" + std::to_string(tools.failed) + " failed)";
        }
    }
    out += tools.files_changed.empty() ? "; no files changed"
                                       : "; changed " + named(tools.files_changed);
    if (!tools.commands.empty()) {
        out += "; ran " + named(tools.commands);
    }
    return out;
}

}  // namespace apogee::agentloop
