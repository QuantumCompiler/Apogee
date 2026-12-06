#pragma once

#include <CLI/CLI.hpp>

#include <memory>
#include <ostream>

#include "cli/command.h"
#include "machine/json_reporter.h"
#include "operations/serve_service.h"
#include "platform/launchd.h"

/// `apogee serve service install|start|stop|restart|status|uninstall` (62d):
/// the server as a launchd user agent on the Mac that serves, so it keeps
/// running when the window quits and after a restart, and logs to
/// `<root>/logs/serve.log`.
///
/// The verbs write a file and run `launchctl`; they open no socket, and the
/// service runs a bare `serve` and nothing else -- `httpserver/serve.cpp`
/// stays the only listener. The Mac app's server window runs these verbs over
/// pipes and reads `serve service status --output-format json`.
///
/// Declared on every platform, so help, completion and the parity tables
/// match; off macOS each refuses with exit 1, naming macOS and the person's
/// own service manager.
namespace apogee::commands {

/// The real context for this run: this binary's channel and path, the
/// config this run resolved, `PATH` and `APOGEE_HOME`, `<HOME>/Library/
/// LaunchAgents`, serve's own bind and served-set checks, and `control`.
[[nodiscard]] operations::ServiceContext service_context(const RootContext& context,
                                                         platform::LaunchControl& control);

/// Runs one verb over `service` and says it: text, one line on stdout (a
/// refusal on stderr in the house voice), the key warnings on stderr; JSON,
/// the `serve.service` document after the act, with `act`. Returns the exit
/// status.
[[nodiscard]] int run_service_command(operations::ServiceVerb verb,
                                      operations::ServiceContext& service, bool replace,
                                      ReadFormat format, std::ostream& out, std::ostream& err);

/// Adds `service` and its six verbs under `serve`.
void add_serve_service(CLI::App& serve, const RootContext& context);

}  // namespace apogee::commands
