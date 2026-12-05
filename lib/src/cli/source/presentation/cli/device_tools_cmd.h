#pragma once

#include <string_view>

#include "cli/command.h"

/// `apogee __device-tools --grant <folder>` (60b) -- the device core's local
/// door: this machine's own files, shell and git under the folder its person
/// granted, offered to a server session the device drives.
///
/// A protocol, not a feature: hidden from `--help` as `__machine-schema` is.
/// It speaks machine-mode lines on its own stdio -- a `tools` declaration
/// first, then a `tool_result` (with `tool_progress` beside it) for each
/// `tool_request` read -- and asks its own driver through the existing
/// `question` kind `permission`, answered by `answer` lines, so this
/// device's `permissions:` and its person decide every call and `always`
/// lands in this device's config. Its driver (the Mac app, GUI 7b) carries
/// the lines to and from its connection to the server.
///
/// It listens on nothing and dials nothing: a child of its driver over
/// pipes, as `apogee acp`'s sessions are. A grant of the file system's root,
/// the home folder or a folder holding this device's Apogee root is refused
/// before anything is offered.
namespace apogee::commands {

class DeviceToolsCommand final : public Command {
public:
    [[nodiscard]] std::string_view name() const noexcept override;
    [[nodiscard]] std::string_view summary() const noexcept override;
    void bind(CLI::App& root, const RootContext& context) override;
};

}  // namespace apogee::commands
