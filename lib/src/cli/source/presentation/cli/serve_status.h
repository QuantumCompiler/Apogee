#pragma once

#include <CLI/CLI.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <string>

#include "cli/command.h"
#include "runtime/serve_record.h"
#include "transport/http_client.h"

/// `apogee serve status` (62a): whether this install serves, where, how, and
/// what each running server is doing now -- readable over pipes.
///
/// It reads the runtime records beside the config (`runtime/serve_record.h`)
/// and asks each live one, over loopback, `GET <admin url>/status` with the
/// admin token: an HTTP **client** of its own install's server, as curl is,
/// listening on nothing. The token is read without creating one
/// (`read_admin_token`), sent as `Authorization: Bearer` and nowhere else --
/// never printed, logged or returned -- through no proxy, so `http_proxy`
/// never carries it off the machine. A home that never served answers "not
/// running" and is left byte-identical.
///
/// Each record is said in one state: `running` (it answered as itself),
/// `stale` (its pid is not running), or `unresponsive` (its pid runs but no
/// answer came within the timeouts, or another instance answered, or the
/// token was refused) -- with no record at all, nothing is running. A
/// running server is also asked `GET <admin url>/served` (62b): what it
/// serves, and each field of the file it has not applied (`served`,
/// `drift`; null from a server older than the route). Exit 0
/// whenever it answers; a records directory it cannot read is a user error
/// naming the path.
namespace apogee::commands {

/// What the document is read from; injected so a test scripts the server.
struct ServeStatusProbe {
    std::filesystem::path config_path;
    /// Non-owning; null asks the real server through curl.
    backends::HttpTransport* transport = nullptr;
    /// Whether a pid runs; null is `platform::process_running`.
    runtime::ProcessProbe running{};
};

/// The `serve status` document: `{"schema": 1, "running": <any live>,
/// "servers": [{"state", "record", "live" | null, "problem" | null, "served"
/// | null, "drift" | null}],
/// "unreadable": [{"file", "reason"}]}`. Throws std::runtime_error naming
/// the directory when the records directory cannot be read.
[[nodiscard]] nlohmann::json serve_status_document(const ServeStatusProbe& probe);

/// The text form: one block per server, or "no server is running for this
/// install (<config dir>)".
[[nodiscard]] std::string render_serve_status(const nlohmann::json& document,
                                              const std::filesystem::path& config_path);

/// Adds `status` under `serve`.
void add_serve_status(CLI::App& serve, const RootContext& context);

}  // namespace apogee::commands
