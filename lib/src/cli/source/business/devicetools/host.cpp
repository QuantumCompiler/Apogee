#include "devicetools/host.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <system_error>
#include <utility>

#include "contracts/types.h"
#include "contracts/utf8.h"
#include "tools/toolsets.h"

namespace apogee::devicetools {

namespace {

/// Whether `inner` is `outer` or under it, by path components.
[[nodiscard]] bool within(const std::filesystem::path& inner, const std::filesystem::path& outer) {
    auto inner_it = inner.begin();
    for (const std::filesystem::path& part : outer) {
        if (part.empty()) {
            continue;  // a trailing separator's empty component
        }
        if (inner_it == inner.end() || *inner_it != part) {
            return false;
        }
        ++inner_it;
    }
    return true;
}

[[nodiscard]] std::filesystem::path canonical_or_weak(const std::filesystem::path& path) {
    std::error_code error;
    std::filesystem::path out = std::filesystem::weakly_canonical(path, error);
    return error ? path.lexically_normal() : out;
}

[[nodiscard]] std::string string_field(const nlohmann::json& object, const char* key) {
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string{};
}

}  // namespace

std::string grant_refusal(const std::filesystem::path& grant,
                          const std::filesystem::path& apogee_root,
                          const std::filesystem::path& home, std::filesystem::path& canonical) {
    const std::string named = grant.string();
    if (grant.empty()) {
        return "no folder was granted: name one with --grant";
    }
    std::error_code error;
    if (!std::filesystem::is_directory(grant, error)) {
        return named + " is not a folder";
    }
    canonical = std::filesystem::canonical(grant, error);
    if (error) {
        return named + " cannot be read: " + error.message();
    }
    if (canonical == canonical.root_path()) {
        return named + " is the file system's root: grant a project folder";
    }
    if (!home.empty() && canonical == canonical_or_weak(home)) {
        return named + " is the home folder: grant a project folder";
    }
    if (!apogee_root.empty()) {
        const std::filesystem::path root = canonical_or_weak(apogee_root);
        if (within(root, canonical)) {
            return named + " holds this device's Apogee root (" + root.string() +
                   "), where its secrets are: grant a project folder";
        }
        if (within(canonical, root)) {
            return named + " is inside this device's Apogee root (" + root.string() +
                   "): grant a project folder";
        }
    }
    return {};
}

Host::Host(HostOptions options) : options_{std::move(options)} {
    tools::ToolsetOptions toolsets;
    toolsets.fs_root = options_.grant;
    toolsets.working_directory = options_.grant;
    toolsets.shell_timeout = options_.shell_timeout;
    toolsets.read_limit = options_.read_limit;
    toolsets.disabled = options_.disabled;
    // The device offers its files, shell and git alone (the ticket's
    // default): notes, retrieval and the graph stay the server's.
    for (const std::string_view kept :
         {tools::kNotesToolset, tools::kRagToolset, tools::kGraphToolset}) {
        toolsets.disabled.emplace_back(kept);
    }
    tools::register_native_toolsets(registry_, toolsets);
}

nlohmann::json Host::declaration(std::string_view device) const {
    nlohmann::json line = nlohmann::json::object();
    line["type"] = "tools";
    if (!device.empty()) {
        line["device"] = harness::valid_utf8(device);
    }
    line["grant"] = harness::valid_utf8(options_.grant.string());
    nlohmann::json tools = nlohmann::json::array();
    for (const std::string& name : registry_.names_as_added()) {
        if (const agent::Tool* tool = registry_.find(name); tool != nullptr) {
            tools.push_back(agent::to_json(agent::definition_of(*tool)));
        }
    }
    line["tools"] = std::move(tools);
    return line;
}

nlohmann::json Host::run(const nlohmann::json& request,
                         const agent::DispatchContext& context) const {
    harness::ToolCall call;
    call.id = string_field(request, "call_id");
    call.name = string_field(request, "name");
    if (const auto arguments = request.find("arguments"); arguments != request.end()) {
        call.arguments =
            arguments->is_string()
                ? arguments->get<std::string>()
                : arguments->dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    }
    const agent::ToolOutcome outcome = agent::dispatch(registry_, call, context);
    std::string content = outcome.content;
    if (content.size() > options_.read_limit) {
        const std::size_t total = content.size();
        content.resize(options_.read_limit);
        content = harness::valid_utf8(content) + "\n[cut at " +
                  std::to_string(options_.read_limit) + " of " + std::to_string(total) + " bytes]";
    }
    nlohmann::json line = nlohmann::json::object();
    line["type"] = "tool_result";
    line["call_id"] = call.id;
    line["content"] = std::move(content);
    line["is_error"] = outcome.is_error;
    return line;
}

}  // namespace apogee::devicetools
