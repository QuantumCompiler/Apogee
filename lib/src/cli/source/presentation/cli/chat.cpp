#include "cli/chat.h"

#include <CLI/CLI.hpp>

#include <memory>
#include <string>
#include <utility>

#include "cli/chat_session.h"

namespace apogee::commands {

ChatCommand::ChatCommand(MachineBudgetSource machine) : machine_{std::move(machine)} {}

std::string_view ChatCommand::name() const noexcept {
    return "chat";
}

std::string_view ChatCommand::summary() const noexcept {
    return "Start or resume an interactive conversation";
}

void open_chat_session(const RootContext& context, const SessionFlags& flags,
                       const MachineBudgetSource& machine, SessionOutput* front) {
    run_session(context, flags, machine, SessionMode::Chat, front);
}

void ChatCommand::bind(CLI::App& root, const RootContext& context) {
    // The session core, as chat: the first consumer of its own
    // generalization (27s).
    auto flags = std::make_shared<SessionFlags>();
    CLI::App* cmd = root.add_subcommand(std::string{name()}, std::string{summary()});
    // Made before the help flag, which is made again after it, as execute's
    // hidden options are: chat's help stays as it was.
    cmd->set_help_flag();
    // serve's plumbing (59c): a network session's child answers every model
    // call through the server's providers. Hidden -- no help, no completion
    // -- and bound by chat and execute alone, so neither the shell's door nor
    // `acp`'s line takes it.
    cmd->add_flag("--model-channel", flags->model_channel,
                  "Answer every model call through the channel serve started this session with "
                  "(serve's own)")
        ->group("");
    // serve's plumbing (60b): a network session's child, whose devices may
    // offer their own tools -- announced as `capabilities.device_tools`.
    // Hidden as --model-channel is.
    cmd->add_flag("--device-tools", flags->device_tools,
                  "Announce that this session's devices may offer their own tools (serve's own)")
        ->group("");
    cmd->set_help_flag("-h,--help", "Print this help message and exit");
    bind_session_flags(*cmd, flags, SessionMode::Chat);
    cmd->callback(
        [&context, flags, machine = machine_]() { open_chat_session(context, *flags, machine); });
}

}  // namespace apogee::commands
