#include "cli/device_tools_cmd.h"

#include <CLI/CLI.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

#include "cli/helpers.h"
#include "cli/permissions.h"
#include "contracts/config.h"
#include "contracts/errors.h"
#include "contracts/paths.h"
#include "devicetools/host.h"
#include "machine/driver_input.h"
#include "machine/json_reporter.h"
#include "platform/platform.h"

namespace apogee::commands {

namespace {

struct DeviceToolsFlags {
    std::string grant;
    std::string device;
};

void run_device_tools(const RootContext& context, const DeviceToolsFlags& flags) {
    const std::filesystem::path config_path = harness::resolve_config_path(context.config_path);
    harness::Config config;
    try {
        config = harness::load_config(config_path);
    } catch (const harness::ConfigError& e) {
        std::cerr << "apogee __device-tools: " << e.what() << "\n";
        throw CLI::RuntimeError(kUserError);
    }
    std::filesystem::path grant;
    const std::optional<std::string> home = platform::home_directory();
    if (const std::string refused = devicetools::grant_refusal(
            flags.grant, harness::apogee_home(),
            home.has_value() ? std::filesystem::path{*home} : std::filesystem::path{}, grant);
        !refused.empty()) {
        std::cerr << "apogee __device-tools: " << refused << " -- nothing was offered\n";
        throw CLI::RuntimeError(kUserError);
    }
    const devicetools::Host host{
        devicetools::HostOptions{.grant = grant, .disabled = config.tools.disabled}};

    // This device's own gate: its `permissions:`, its session's answers and
    // mode, and its person, asked through its driver.
    JsonReporter reporter{std::cout};
    DriverInput input{std::cin, DriverInputOptions{.device_host = true}};
    const auto approvals = std::make_shared<SessionApprovals>();
    const agent::PermissionChecker permission = make_permission_checker(config, approvals);
    const agent::ConfirmFn confirm =
        make_driver_confirm_fn(reporter, input, config_path, approvals);

    reporter.emit_device_line(host.declaration(flags.device));
    while (const std::optional<DriverLine> got = input.next_line()) {
        if (parse_driver_line(got->text).kind != DriverMessage::Kind::ToolRequest) {
            input.end_turn(got->sequence);
            continue;  // an answer outside a question, an unknown line
        }
        const nlohmann::json request = nlohmann::json::parse(got->text, nullptr, false);
        const std::string call_id =
            request.is_object() ? request.value("call_id", std::string{}) : std::string{};
        agent::DispatchContext dispatch{
            .permission = permission,
            .confirm = confirm,
            .refusal = mode_refusal(approvals),
            .on_status = [&reporter, &call_id](std::string_view line) {
                if (!line.empty()) {
                    reporter.emit_device_line(nlohmann::json{
                        {"type", "tool_progress"}, {"call_id", call_id}, {"text", line}});
                }
            }};
        nlohmann::json result;
        try {
            result = host.run(request, dispatch);
        } catch (const harness::CancelledError&) {
            // The server cancelled the turn while this device's person was
            // asked: the call never ran.
            result = nlohmann::json{{"type", "tool_result"},
                                    {"call_id", call_id},
                                    {"content", "Error: cancelled on the device before it ran."},
                                    {"is_error", true}};
        } catch (const std::runtime_error&) {
            // The driver closed its end with a question open: nothing more
            // will be asked or answered.
            break;
        }
        reporter.emit_device_line(std::move(result));
        input.end_turn(got->sequence);
    }
}

}  // namespace

std::string_view DeviceToolsCommand::name() const noexcept {
    return "__device-tools";
}

std::string_view DeviceToolsCommand::summary() const noexcept {
    return "Offer this device's files, shell and git under a granted folder, as JSONL on stdio";
}

void DeviceToolsCommand::bind(CLI::App& root, const RootContext& context) {
    CLI::App* cmd = root.add_subcommand(std::string{name()}, std::string{summary()});
    cmd->group("");  // hidden from --help: a protocol its driver speaks
    auto flags = std::make_shared<DeviceToolsFlags>();
    cmd->add_option("--grant", flags->grant,
                    "The folder offered: its files, and the shell and git run in it")
        ->required()
        ->type_name(kPathValue);
    cmd->add_option("--device", flags->device,
                    "The name the tools line gives this device (over the network the server "
                    "names it)");
    cmd->callback([&context, flags]() { run_device_tools(context, *flags); });
}

}  // namespace apogee::commands
