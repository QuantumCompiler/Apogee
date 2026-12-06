#pragma once

#include <nlohmann/json.hpp>

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "agent/tool.h"
#include "backends/factory.h"
#include "contracts/config.h"
#include "harness/admission.h"
#include "harness/harness.h"
#include "harness/lanes.h"
#include "httpserver/served.h"
#include "mcp/registry.h"
#include "mcp/types.h"
#include "operations/retrieval.h"

/// The one builder of what `serve` serves (62b): startup and every reload
/// call it, so a reload serves exactly what a restart would.
///
/// Given the file's config and the snapshot it replaces, it validates the
/// file as startup does -- `-m` naming a backend, `--rerank`, the
/// retrieval, the active suite, something servable -- throwing
/// `httpserver::ReloadRefused` with startup's words when it would not start;
/// builds the Harness with its providers, the served set, the handler's
/// options, the tool registry and the permission checker; and carries over
/// what did not change: a provider whose backend entry is equal in every
/// field (its loaded model stays loaded), and an MCP server's connection
/// whose entry is equal (its child stays up). Everything else is built
/// afresh -- the tool rankers included, since one may hold the Harness it was
/// built over.
namespace apogee::commands {

/// The flags a build reads: `serve`'s, fixed for the server's life.
struct ServeBuildInput {
    std::filesystem::path config_path{};
    /// `-m`: the default backend, against the file's.
    std::string model{};
    bool all_backends = false;
    bool search = false;
    bool tools = false;
    bool ignore_timeout = false;
    /// `--rag` was given (an explicit `""` switches `auto_rag` off).
    bool rag_given = false;
    std::string rag{};
    int rag_limit = 4;
    std::string retriever{};
    std::string rerank{};
    int session_ttl = 60;
    /// The process's lanes and memory check, set on each Harness built.
    harness::Lanes* lanes = nullptr;
    const harness::Admission* admission = nullptr;
    /// Where a build's diagnostics go (`[mcp]` and `[tools]` lines).
    std::function<void(std::string_view)> say{};
    /// Where an MCP server's raw stderr goes.
    std::function<void(std::string_view)> mcp_server_log{};
    /// How an MCP server's transport is made; null, a real child (a test's
    /// seam).
    std::function<std::unique_ptr<mcp::Transport>(const mcp::ServerSpec&, mcp::StderrTail::Sink,
                                                  std::string&)>
        mcp_spawn{};
    /// The effective flags as the runtime record and the served view state
    /// them, given the retrieval, the served set and the default.
    std::function<nlohmann::json(const RagChoice&, const std::vector<std::string>&,
                                 const std::string&)>
        describe_flags{};
};

/// A snapshot as `serve` builds it: the served set, plus what the rest of
/// the server reads from it -- the effective config (the file with
/// `--ignore-timeout` applied), the mutable Harness, the providers' build
/// result, the MCP registry and the retrieval.
struct ServedBuild final : httpserver::ServedSnapshot {
    harness::Config config{};
    std::shared_ptr<harness::Harness> harness{};
    backends::BuildResult built{};
    /// Owns the MCP connections this set dialled or adopted; its
    /// destruction closes those no later set adopted.
    std::shared_ptr<mcp::Registry> mcp_registry{};
    std::shared_ptr<agent::ToolRegistry> registry{};
    RagChoice rag{};
    /// Vendor-CLI backends a request may not name, skipped.
    std::vector<std::string> skipped_cli{};
    /// Every backend that started, vendor CLIs aside: what a machine
    /// session's model channel serves.
    std::vector<std::string> channel_backends{};
    /// How the tools are ranked, when they are (`--verbose`'s words).
    std::string ranked_by{};
};

/// Builds a set from `file`, carrying over from `previous` (null at
/// startup). Throws `httpserver::ReloadRefused` when the file would not start
/// the server.
[[nodiscard]] std::shared_ptr<const ServedBuild> build_served(
    const ServeBuildInput& input, const harness::Config& file,
    const std::shared_ptr<const httpserver::ServedSnapshot>& previous);

/// The one stderr line `serve` says after a reload, field names alone --
/// never a value, since stderr is a log: `reloaded (<trigger>): applied a,
/// b; needs a restart: c (why); held by flags: d (-m)` (or `nothing
/// changed`), or `reload (<trigger>) refused, still serving the old set:
/// <why>`.
[[nodiscard]] std::string reload_line(const httpserver::ReloadReport& report);

/// The startup flags that hold a field against the file, from the input.
/// `serve_flags` (62c): the `serve.*` keys a flag holds, each with its flag.
[[nodiscard]] httpserver::HeldFlags held_flags(const ServeBuildInput& input, bool tls_files_given,
                                               std::map<std::string, std::string> serve_flags = {});

}  // namespace apogee::commands
