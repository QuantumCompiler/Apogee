#pragma once

#include <CLI/CLI.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "cli/command.h"
#include "runtime/serve_record.h"
#include "transport/http_client.h"

/// `apogee serve reload` (62b), and the client every reload from outside
/// the server takes: the verb, and the notice a config verb gives
/// (`cli/served_notice.h`).
///
/// It finds the running servers through 62a's runtime records beside the
/// config, and asks each live one `POST <admin url>/reload` over loopback
/// with the admin token -- read without creating one, sent as the bearer
/// and nowhere else, through no proxy -- as `serve status` asks its status.
/// A record whose pid is not running is passed over. Nothing here signals a
/// process: a record's pid may name another program once the OS reuses it.
namespace apogee::commands {

/// What a reload is asked through; injected so a test scripts the server.
struct ServeReloadProbe {
    std::filesystem::path config_path{};
    /// Non-owning; null asks the real server through curl.
    backends::HttpTransport* transport = nullptr;
    /// Whether a pid runs; null is `platform::process_running`.
    runtime::ProcessProbe running{};
    /// Who asks: `verb` (`serve reload`) or `cli` (a config verb's notice).
    std::string trigger = "verb";
    /// How long a server has to reload: a provider or an MCP server dialled
    /// afresh takes its time.
    std::chrono::seconds timeout{30};
};

/// One live server's answer.
struct ServerReload {
    runtime::ServeRecord record{};
    /// The reload document as the route returned it -- applied or refused
    /// -- or null when no document came.
    std::optional<nlohmann::json> report{};
    /// Set when the file was refused: why, in the server's words.
    std::string refused{};
    /// Set when no document came: why (no answer, no token, refused token).
    std::string problem{};
};

/// Asks each live server for this config to reload. Empty when none runs.
/// Throws std::runtime_error naming the directory when the records directory
/// cannot be read.
[[nodiscard]] std::vector<ServerReload> reload_servers(const ServeReloadProbe& probe);

/// The text form of one reload document: a line per field -- `applied
/// <field>: <from> -> <to>` (a secret's values never: `(a secret; not
/// shown)`), `held by <flag>: <field>`, `needs a restart: <field> -- <why>`
/// -- then `nothing else differs`, or `nothing changed`; a refusal is
/// `refused: <why> -- still serving the old set`.
[[nodiscard]] std::string render_reload(const nlohmann::json& report);

/// Adds `reload` under `serve`.
void add_serve_reload(CLI::App& serve, const RootContext& context);

}  // namespace apogee::commands
