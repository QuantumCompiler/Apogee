#pragma once

#include <CLI/CLI.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "cli/command.h"
#include "cli/helpers.h"
#include "runtime/serve_record.h"
#include "transport/http_client.h"

/// `apogee serve activity [NAME]` (62e): who is connected to this install's
/// running server, from where, doing what, and how much each device, app
/// and caller has used since it started -- readable over pipes.
///
/// The twin of `GET /v1/admin/activity`: it finds the server through 62a's
/// runtime records and reads the route over loopback with the admin token
/// (read without creating one, sent as the bearer and nowhere else, through
/// no proxy, pinned on TLS), and `--output-format json` prints the route's
/// body unchanged. It listens on nothing. With no server running it says so
/// in 62a's words and exits 1.
///
/// What it shows is metadata, never contents: credentials, addresses,
/// times, routes, backends, session ids, counts and tool names. Whoever
/// controls the server's Mac can still read its disk, where served
/// transcripts are saved as `chat` saves them.
namespace apogee::commands {

/// What the document is read through; injected so a test scripts the server.
struct ServeActivityProbe {
    std::filesystem::path config_path{};
    /// Non-owning; null asks the real server through curl.
    backends::HttpTransport* transport = nullptr;
    /// Whether a pid runs; null is `platform::process_running`.
    runtime::ProcessProbe running{};
};

/// One live server's answer: the route's body as it came, or why none did.
struct ServerActivity {
    runtime::ServeRecord record{};
    std::string body{};
    std::string problem{};
};

/// Asks each live server for this config. Empty when none runs. Throws
/// std::runtime_error naming the directory when the records directory cannot
/// be read.
[[nodiscard]] std::vector<ServerActivity> read_activity(const ServeActivityProbe& probe);

/// `document` narrowed to the rows `name` names -- a device's or app's
/// registry name (case ignored), or a row's key (`admin`,
/// `anonymous:<address>`) -- or nullopt when none does.
[[nodiscard]] std::optional<nlohmann::json> narrow_activity(const nlohmann::json& document,
                                                            std::string_view name);

/// The text form: a line per row, connected rows first, and beneath each a
/// line per request in flight.
[[nodiscard]] std::string render_activity(const nlohmann::json& document);

/// The verb's body over `probe`: what it prints to `out`, its notes on
/// stderr, and its exit code -- 0, or 1 with no server running (62a's
/// words), a server that did not answer, or a `name` no row has.
[[nodiscard]] int run_serve_activity(const ServeActivityProbe& probe, const std::string& name,
                                     ReadFormat format, std::ostream& out);

/// Adds `activity` under `serve`.
void add_serve_activity(CLI::App& serve, const RootContext& context);

}  // namespace apogee::commands
