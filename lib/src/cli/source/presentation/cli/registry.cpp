#include "cli/registry.h"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <utility>

#include "cli/acp_cmd.h"
#include "cli/agents_cmd.h"
#include "cli/analyze.h"
#include "cli/apps_cmd.h"
#include "cli/audit_cmd.h"
#include "cli/auth_cmd.h"
#include "cli/bootstrap_cmd.h"
#include "cli/capabilities_cmd.h"
#include "cli/chat.h"
#include "cli/chat_history.h"
#include "cli/check.h"
#include "cli/complete.h"
#include "cli/complete_protocol.h"
#include "cli/config_cmd.h"
#include "cli/datasets.h"
#include "cli/device_tools_cmd.h"
#include "cli/devices_cmd.h"
#include "cli/embed.h"
#include "cli/execute.h"
#include "cli/graph.h"
#include "cli/knowledge.h"
#include "cli/machine_schema_cmd.h"
#include "cli/mcp_cmd.h"
#include "cli/models.h"
#include "cli/people_cmd.h"
#include "cli/providers_cmd.h"
#include "cli/quantize_child_cmd.h"
#include "cli/reset.h"
#include "cli/review_cmd.h"
#include "cli/serve_cmd.h"
#include "cli/symphonies_cmd.h"
#include "cli/system_cmd.h"
#include "cli/task_cmd.h"
#include "cli/train.h"
#include "cli/tui_cmd.h"
#include "cli/uninstall.h"
#include "cli/update_cmd.h"
#include "cli/usage_cmd.h"
#include "cli/version_command.h"
#include "cli/video_cmd.h"
#include "cli/voice_cmd.h"

namespace apogee::commands {

void CommandRegistry::add(std::unique_ptr<Command> command) {
    if (command == nullptr) {
        throw std::invalid_argument("CommandRegistry::add: null command");
    }
    if (find(command->name()) != nullptr) {
        throw std::invalid_argument("CommandRegistry::add: duplicate command name '" +
                                    std::string{command->name()} + "'");
    }
    commands_.push_back(std::move(command));
}

const Command* CommandRegistry::find(std::string_view name) const noexcept {
    const auto match =
        std::ranges::find_if(commands_, [name](const auto& c) { return c->name() == name; });
    return match == commands_.end() ? nullptr : match->get();
}

std::vector<std::string_view> CommandRegistry::names() const {
    std::vector<std::string_view> out;
    out.reserve(commands_.size());
    for (const auto& command : commands_) {
        out.push_back(command->name());
    }
    return out;
}

std::size_t CommandRegistry::size() const noexcept {
    return commands_.size();
}

bool CommandRegistry::empty() const noexcept {
    return commands_.empty();
}

void CommandRegistry::bind_all(CLI::App& root, const RootContext& context) {
    for (const auto& command : commands_) {
        command->bind(root, context);
    }
}

CommandRegistry default_registry(ShellEntry shell) {
    CommandRegistry registry;
    registry.add(std::make_unique<AcpCommand>());
    registry.add(std::make_unique<AgentsCommand>());
    registry.add(std::make_unique<AnalyzeCommand>());
    registry.add(std::make_unique<AppsCommand>());
    registry.add(std::make_unique<PeopleCommand>());
    registry.add(std::make_unique<AuditCommand>());
    registry.add(std::make_unique<AuthCommand>());
    registry.add(std::make_unique<ChatCommand>());
    registry.add(std::make_unique<CheckCommand>());
    registry.add(std::make_unique<ChatsCommand>());
    registry.add(std::make_unique<CompleteCommand>());
    registry.add(std::make_unique<ConfigCommand>());
    registry.add(std::make_unique<DatasetsCommand>());
    registry.add(std::make_unique<DevicesCommand>());
    registry.add(std::make_unique<EmbedCommand>());
    registry.add(std::make_unique<ExecuteCommand>());
    registry.add(std::make_unique<GraphCommand>());
    registry.add(std::make_unique<KnowledgeCommand>());
    registry.add(std::make_unique<McpCommand>());
    registry.add(std::make_unique<ModelsCommand>());
    registry.add(std::make_unique<ProvidersCommand>());
    registry.add(std::make_unique<ResetCommand>());
    registry.add(std::make_unique<ReviewCommand>());
    registry.add(std::make_unique<VideoCommand>());
    registry.add(std::make_unique<VoiceCommand>());
    registry.add(std::make_unique<BootstrapCommand>());
    registry.add(std::make_unique<ServeCommand>());
    registry.add(std::make_unique<SymphoniesCommand>());
    registry.add(std::make_unique<SystemCommand>());
    registry.add(std::make_unique<TaskCommand>());
    registry.add(std::make_unique<TuiCommand>(std::move(shell)));
    registry.add(std::make_unique<UninstallCommand>());
    registry.add(std::make_unique<UpdateCommand>());
    registry.add(std::make_unique<UsageCommand>());
    registry.add(std::make_unique<VersionCommand>());
    // Hidden: the shell-completion protocol, not a user-facing command.
    registry.add(std::make_unique<CompleteProtocolCommand>());
    registry.add(std::make_unique<McpToolsServerCommand>());
    registry.add(std::make_unique<MachineSchemaCommand>());
    // Hidden too: what a local caller may use (59g).
    registry.add(std::make_unique<CapabilitiesCommand>());
    // Hidden too: a quantization run as a child of models quantize (57i).
    registry.add(std::make_unique<QuantizeChildCommand>());
    // Hidden too: a device's own tools, offered over its driver's pipes (60b).
    registry.add(std::make_unique<DeviceToolsCommand>());
    registry.add(std::make_unique<TrainCommand>());
    return registry;
}

}  // namespace apogee::commands
