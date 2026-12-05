#pragma once

#include <string_view>

#include "cli/command.h"

/// `apogee __capabilities` (59g) -- the capability document for a local
/// caller: what this install has that an app driving it over stdio may use,
/// printed from the one core (`operations/capabilities`) that `GET
/// /v1/harness/capabilities` answers from, so the two cannot drift.
///
/// A protocol, not a feature: hidden from `--help` as `__machine-schema` is,
/// and stdout carries the document and nothing else. Unscoped -- a local
/// caller has no scope -- so it reads the config and the stores, and never
/// the device registry, a scope or the TLS identity: standalone Apogee needs
/// no server, pairing or account to answer it. It opens no socket, loads no
/// weights and starts no child (no MCP server is dialled; an enabled one is
/// named, its tools not enumerated).
namespace apogee::commands {

class CapabilitiesCommand final : public Command {
public:
    [[nodiscard]] std::string_view name() const noexcept override;
    [[nodiscard]] std::string_view summary() const noexcept override;
    void bind(CLI::App& root, const RootContext& context) override;
};

}  // namespace apogee::commands
