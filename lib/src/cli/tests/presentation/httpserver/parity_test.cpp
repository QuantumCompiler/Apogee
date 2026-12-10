#include <CLI/CLI.hpp>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "backends/mock.h"
#include "cli/registry.h"
#include "cli/remote_parity.h"
#include "cli/root.h"
#include "contracts/config.h"
#include "events/bus.h"
#include "harness/harness.h"
#include "httpserver/admin.h"
#include "httpserver/capabilities_route.h"
#include "httpserver/command_door.h"
#include "httpserver/handler.h"
#include "httpserver/jobs.h"
#include "httpserver/mux.h"
#include "httpserver/served_tasks.h"
#include "scope/scope.h"
#include "secrets/devices.h"
#include "support/env_guard.h"
#include "support/fake_command.h"

/// The CLI↔HTTP parity table -- and its completeness.
///
/// "Parity is the product" means every mutating CLI action reaches a remote
/// client through the control plane. A hand-maintained list of such
/// actions is correct only on the day each row is written. This test
/// walks the CLI's whole subcommand tree and requires EVERY subcommand to be
/// classified below -- as a twin (with its admin route), a backfill (with the
/// area that owns it), a carve-out (with the reason), a read served (with the
/// admin route that serves it), or read-only. Adding a subcommand without
/// placing it here fails the build, which is the only way a parity table stays
/// true.
///
/// **The apps census** (60e, ADR 0013): each row also states how a paired
/// app reaches the command -- its scope class and its doors (`by_command`,
/// `by_session`, `by_task`) or why it is withheld (`never_an_apps`,
/// `administers`, `door_refused`) -- and the census holds that statement to
/// what the command door, the scope and discovery do today. `apps_routes()`
/// does the same for every served route outside the admin plane.
namespace {

using apogee::httpserver::HttpRequest;
using apogee::httpserver::HttpResponse;
using apogee::httpserver::Mux;
using apogee::httpserver::RouteSpec;

enum class Kind { Twin, Backfill, CarveOut, Served, HarnessServed, ReadOnly };

/// The apps census (60e, ADR 0013): how a paired app reaches a command --
/// its scope class and its doors -- or why it is withheld. Each row states
/// it; `apps_census_violations` holds the statement to what the command
/// door, the scope and discovery do today.
enum class Reach {
    /// Not yet stated: the census fails, naming the command.
    Unclassified,
    /// `command:WORDS`. Apogee's protocol: the command door
    /// (`POST /v1/harness/run`, or a job on `/v1/harness/jobs`), listed in
    /// discovery once granted. The OpenAI plane: none -- it carries model
    /// calls alone.
    Command,
    /// `backend:NAME`, with `tools:CLASS` and `collection:NAME` narrowing
    /// what it offers. The OpenAI plane: `POST /v1/chat/completions`.
    /// Apogee's protocol: a session on `/v1/harness/machine`.
    Session,
    /// `task:goal|recipe:NAME|agent:NAME`. Apogee's protocol: a served task
    /// started through the command door, followed with `net_attach` on
    /// `/v1/harness/machine`. The OpenAI plane: none -- a task outlives the
    /// request that starts it.
    Task,
    /// Withheld: the family decides who may do what on the server, or runs
    /// or spends on the server itself (`scope::never_an_apps_families`).
    NeverAnApps,
    /// Withheld: administering, run only for a device its owner marked at
    /// the server's Mac (62g), never an app.
    Administers,
    /// Withheld: refused at the network door, for the reason
    /// `cli/remote_parity.cpp` records there and nowhere else.
    DoorRefused,
};

[[nodiscard]] std::string_view reach_name(Reach reach) {
    switch (reach) {
        case Reach::Unclassified:
            return "unclassified";
        case Reach::Command:
            return "by_command";
        case Reach::Session:
            return "by_session";
        case Reach::Task:
            return "by_task";
        case Reach::NeverAnApps:
            return "never_an_apps";
        case Reach::Administers:
            return "administers";
        case Reach::DoorRefused:
            return "door_refused";
    }
    return "unclassified";
}

constexpr Reach by_command = Reach::Command;
constexpr Reach by_session = Reach::Session;
constexpr Reach by_task = Reach::Task;
constexpr Reach never_an_apps = Reach::NeverAnApps;
constexpr Reach administers = Reach::Administers;
constexpr Reach door_refused = Reach::DoorRefused;

struct Classification {
    Kind kind;
    /// Twin and served: the admin route. Backfill: the owning area. Carve-out:
    /// the reason.
    std::string method;
    std::string path;
    std::string note;
    /// How an app reaches it (60e).
    Reach reach = Reach::Unclassified;

    /// This row, with how an app reaches it stated.
    [[nodiscard]] Classification apps(Reach how) const {
        Classification out = *this;
        out.reach = how;
        return out;
    }
};

Classification twin(std::string method, std::string path) {
    return Classification{Kind::Twin, std::move(method), std::move(path), {}, {}};
}

Classification backfill(std::string area) {
    return Classification{Kind::Backfill, {}, {}, std::move(area), {}};
}

Classification carve_out(std::string reason) {
    return Classification{Kind::CarveOut, {}, {}, std::move(reason), {}};
}

/// A read the admin plane serves (27j): the route a remote client reads the
/// same facts from -- a GET, checked as a twin's route is.
Classification served(std::string path) {
    return Classification{Kind::Served, "GET", std::move(path), {}, {}};
}

/// A read the harness plane serves to a paired caller (59g), behind the
/// device gate rather than the admin bearer -- a GET, checked as registered
/// on that plane.
Classification harness_served(std::string path) {
    return Classification{Kind::HarnessServed, "GET", std::move(path), {}, {}};
}

Classification read_only() {
    return Classification{Kind::ReadOnly, {}, {}, {}, {}};
}

/// THE table. Every leaf subcommand of `apogee`, by its full name.
const std::map<std::string, Classification>& table() {
    static const std::map<std::string, Classification> rows{
        // --- twins: the first CRUD slices -----------------------------------
        {"config add-backend", twin("POST", "/v1/admin/backends").apps(administers)},
        {"config scan",
         carve_out("reads the host's own model store; host-local by nature, and what --register "
                   "writes a remote client writes through the add-backend twin (M12, the "
                   "providers-scan precedent)")
             .apps(never_an_apps)},
        {"config delete-backend", twin("DELETE", "/v1/admin/backends/{id}").apps(administers)},
        {"config rename-backend", twin("POST", "/v1/admin/backends/{id}/rename").apps(administers)},
        {"config set-backend", twin("PATCH", "/v1/admin/backends/{id}").apps(administers)},
        {"config set-default", twin("POST", "/v1/admin/backends/default").apps(administers)},
        {"config set-default-embedding",
         twin("POST", "/v1/admin/backends/default-embedding").apps(administers)},
        {"config set-default-extraction",
         twin("POST", "/v1/admin/backends/default-extraction").apps(administers)},
        {"config set-default-vision",
         twin("POST", "/v1/admin/backends/default-vision").apps(administers)},
        {"config set-default-transcription",
         twin("POST", "/v1/admin/backends/default-transcription").apps(administers)},
        {"config set-default-utility",
         twin("POST", "/v1/admin/backends/default-utility").apps(administers)},
        {"config format", twin("POST", "/v1/admin/config/format").apps(administers)},
        {"config set-permission", twin("PUT", "/v1/admin/permissions/{id}").apps(administers)},
        {"config set", twin("PUT", "/v1/admin/config/{id}").apps(administers)},
        {"config add-allowed-host", twin("PUT", "/v1/admin/allowed-hosts/{id}").apps(administers)},
        {"config delete-allowed-host",
         twin("DELETE", "/v1/admin/allowed-hosts/{id}").apps(administers)},
        {"config delete-mcp-server",
         twin("DELETE", "/v1/admin/mcp-servers/{id}").apps(administers)},
        {"mcp create", twin("POST", "/v1/admin/mcp-servers").apps(administers)},
        {"mcp enable", twin("PUT", "/v1/admin/mcp-servers/{id}").apps(administers)},
        {"mcp disable", twin("PUT", "/v1/admin/mcp-servers/{id}").apps(administers)},
        {"auth add", twin("PUT", "/v1/admin/auth/{id}").apps(door_refused)},
        {"auth clear", twin("DELETE", "/v1/admin/auth/{id}").apps(administers)},
        {"agents create", twin("POST", "/v1/admin/agents").apps(by_command)},
        {"agents edit", twin("PUT", "/v1/admin/agents/{id}").apps(door_refused)},
        {"agents delete", twin("DELETE", "/v1/admin/agents/{id}").apps(by_command)},
        {"symphonies create", twin("POST", "/v1/admin/symphonies").apps(by_command)},
        {"symphonies edit", twin("PUT", "/v1/admin/symphonies/{id}").apps(door_refused)},
        {"symphonies delete", twin("DELETE", "/v1/admin/symphonies/{id}").apps(by_command)},
        {"knowledge capture", twin("POST", "/v1/admin/knowledge/capture").apps(by_command)},
        {"knowledge link", twin("PATCH", "/v1/admin/knowledge/{id}").apps(by_command)},
        {"knowledge status", twin("PATCH", "/v1/admin/knowledge/{id}").apps(by_command)},
        {"knowledge delete", twin("DELETE", "/v1/admin/knowledge/{id}").apps(by_command)},
        {"knowledge reindex", twin("POST", "/v1/admin/knowledge/reindex").apps(by_command)},
        {"knowledge share",
         carve_out("a person's own act (63f): a member runs it in their own process through 59d's "
                   "command door, and the admin token never shares a member's record for them")
             .apps(by_command)},
        {"graph build", twin("POST", "/v1/admin/graph/{id}/build").apps(by_command)},
        {"graph update", twin("POST", "/v1/admin/graph/{id}/build").apps(by_command)},
        {"graph delete", twin("DELETE", "/v1/admin/graph/{id}").apps(by_command)},
        {"graph communities", twin("POST", "/v1/admin/graph/{id}/communities").apps(by_command)},
        {"graph dedupe", twin("POST", "/v1/admin/graph/{id}/dedupe").apps(by_command)},
        {"config add-graph", twin("POST", "/v1/admin/graphs").apps(administers)},
        {"config add-suite", twin("POST", "/v1/admin/suites").apps(administers)},
        {"config set-suite", twin("PUT", "/v1/admin/suites/{id}/members").apps(administers)},
        {"config delete-suite", twin("DELETE", "/v1/admin/suites/{id}").apps(administers)},
        {"config set-default-suite", twin("POST", "/v1/admin/suites/default").apps(administers)},
        {"config delete-graph", twin("DELETE", "/v1/admin/graphs/{id}").apps(administers)},
        {"datasets create", twin("POST", "/v1/admin/datasets").apps(by_command)},
        {"datasets consent",
         carve_out("a member's own say over their chats (63g): they run it in their own process "
                   "through 59d's command door, and the admin token never consents for them")
             .apps(by_command)},
        {"datasets synth", twin("POST", "/v1/admin/datasets/synth").apps(by_command)},
        {"datasets export",
         carve_out("training control is CLI-only (61a): the owner's own chats, staged for their "
                   "own review at their own machine")
             .apps(door_refused)},
        {"datasets review",
         carve_out("training control is CLI-only (61a): the owner reads their staged chats and "
                   "decides at their own machine")
             .apps(door_refused)},
        {"datasets holdout",
         carve_out("training control is CLI-only (61b): the owner's own sessions split into a "
                   "training part and a held-out suite at their own machine")
             .apps(door_refused)},
        {"datasets delete", twin("DELETE", "/v1/admin/datasets/{id}").apps(by_command)},
        // --- backfills: owned by the area that owns the CLI action ----------
        {"embed ingest",
         backfill("embedstore: the embeddings data plane, an async job").apps(by_command)},
        {"embed delete", backfill("embedstore: the embeddings data plane").apps(by_command)},
        {"models pull", backfill("models: the models plane, an async job").apps(by_command)},
        {"models delete", backfill("models: the models plane").apps(by_command)},
        {"models repair", backfill("models: the models plane").apps(by_command)},
        {"models quantize", backfill("models: the models plane, an async job").apps(by_command)},
        {"models convert", backfill("models: the models plane, an async job").apps(by_command)},
        {"models migrate", backfill("models: the models plane").apps(by_command)},
        {"models rename", backfill("models: the models plane").apps(by_command)},
        {"datasets prepare",
         backfill("training: the datasets plane, a server-side conversion, an async job")
             .apps(by_command)},
        {"datasets pull", backfill("training: the datasets plane, an async job").apps(by_command)},
        {"chats title", backfill("sessions: transcripts on disk").apps(by_command)},
        {"chats delete", backfill("sessions: transcripts on disk").apps(by_command)},
        // 52d: a served session's compaction is the recorded out the item
        // names -- the sessions plane, a model call.
        {"chats compact", backfill("sessions: transcripts on disk, a model call").apps(by_command)},
        {"chats recall",
         carve_out("recall is CLI-only (26l): nothing of it is reachable from the server, "
                   "forgetting it included (52e)")
             .apps(door_refused)},
        // --- carve-outs: host-local by nature ---------------------------------
        {"config init",
         carve_out("the server cannot exist without a config to start from").apps(door_refused)},
        {"config migrate",
         carve_out("a file-lifecycle act on the config's format, not a value edit -- the "
                   "parity law governs edits through the shared editor (28i)")
             .apps(administers)},
        {"config upgrade",
         carve_out("a file-lifecycle act -- the starter config's new options carried into the "
                   "file on the user's word, never a value a client sets (28i)")
             .apps(administers)},
        {"check",
         carve_out("--fix repairs the local install; host-local by nature").apps(by_command)},
        {"providers scan",
         carve_out("detects the vendor CLIs and keys of the host it runs on; host-local by nature, "
                   "and what --register writes a remote client writes through the add-backend "
                   "twin")
             .apps(by_command)},
        // M33: scan --register for one provider, over the host's last scan.
        {"providers register",
         carve_out("registers one provider the last scan of the host it runs on found; "
                   "host-local by nature, as providers scan is, and what it writes a remote "
                   "client writes through the add-backend twin")
             .apps(administers)},
        {"uninstall",
         carve_out("removes the binary and the data directory; host-local").apps(door_refused)},
        {"update",
         carve_out("replaces the host's own binary from a release, then repairs the host's "
                   "install (64a); host-local, like uninstall")
             .apps(door_refused)},
        {"reset",
         carve_out("resets the data directory to a fresh install; host-local, like uninstall -- "
                   "served, it would delete the server's own state under it")
             .apps(door_refused)},
        // `serve` itself, the parent of this leaf and no leaf of its own, is
        // the server (carved out: it is what every route is served by). Its
        // status (62a) is a read the admin plane serves live; the record half
        // -- the pid and the paths -- is host-local by nature, read on the
        // server's own machine.
        {"serve status", Classification{Kind::Served,
                                        "GET",
                                        "/v1/admin/status",
                                        "the record half (pid, paths) is host-local by nature",
                                        {}}
                             .apps(administers)},
        // Who is connected to it (62e): the document `GET /v1/admin/activity`
        // returns, printed unchanged by --output-format json.
        {"serve activity", twin("GET", "/v1/admin/activity").apps(administers)},
        // The audit log (62f): the document `GET /v1/admin/audit` returns
        // for the same filters as query parameters.
        {"audit list", twin("GET", "/v1/admin/audit").apps(administers)},
        // What each person used (63c).
        {"usage", twin("GET", "/v1/admin/usage").apps(by_command)},
        // Its reload (62b) is the same document `POST /v1/admin/reload` returns.
        {"serve reload", twin("POST", "/v1/admin/reload").apps(administers)},
        // The background service (62d): this Mac's launchd, the server's own
        // lifecycle -- host-local by nature. 62g may serve restart alone.
        {"serve service install",
         carve_out("writes a LaunchAgents plist and runs launchctl on the host; the server's "
                   "own lifecycle, host-local")
             .apps(door_refused)},
        {"serve service start",
         carve_out("the server's own lifecycle on the host's launchd").apps(door_refused)},
        {"serve service stop",
         carve_out("the server's own lifecycle on the host's launchd").apps(door_refused)},
        {"serve service restart",
         carve_out("the server's own lifecycle on the host's launchd").apps(door_refused)},
        {"serve service status",
         carve_out("reads the host's launchd and plist; the server's own lifecycle, host-local")
             .apps(administers)},
        {"serve service uninstall",
         carve_out("removes the host's LaunchAgents plist; the server's own lifecycle, "
                   "host-local")
             .apps(door_refused)},
        {"train setup",
         carve_out("creates the Python environment on the host; training control is CLI-only")
             .apps(never_an_apps)},
        {"bootstrap",
         carve_out("installs runtime sets into the host's Python environment and registers the "
                   "host's providers and models, on the install's own act; CLI-only, the "
                   "training precedent")
             .apps(by_command)},
        {"train run",
         carve_out("an expensive GPU job with live progress; training control is CLI-only over "
                   "HTTP, forever -- the reads are served under /v1/admin/training/*")
             .apps(never_an_apps)},
        {"train eval", carve_out("adapter inference on the host; training control is CLI-only")
                           .apps(never_an_apps)},
        {"train promote",
         carve_out("changes what a served backend runs; training control is CLI-only")
             .apps(never_an_apps)},
        {"train rollback",
         carve_out("changes what a served backend runs; training control is CLI-only")
             .apps(never_an_apps)},
        {"train pipeline run",
         carve_out("a chain of GPU jobs with live progress; training control is CLI-only")
             .apps(never_an_apps)},
        {"train pipeline resume",
         carve_out("a chain of GPU jobs with live progress; training control is CLI-only")
             .apps(never_an_apps)},
        {"train regime run",
         carve_out("teacher calls, a chain of GPU jobs and a promotion; training control is "
                   "CLI-only")
             .apps(never_an_apps)},
        {"train cycle run",
         carve_out("the scheduler-invoked pass; a promotion changes what a served backend "
                   "runs; training control is CLI-only")
             .apps(never_an_apps)},
        {"train cycle halt",
         carve_out("edits the cycle's state on the host; training control is CLI-only -- "
                   "there is deliberately no POST .../cycle/halt")
             .apps(never_an_apps)},
        {"train cycle resume",
         carve_out("edits the cycle's state on the host; training control is CLI-only")
             .apps(never_an_apps)},
        {"mcp serve",
         carve_out("the MCP server mode (54a): this process's own stdio, spawned by another MCP "
                   "host -- pipes, never a port")
             .apps(door_refused)},
        {"__mcp-tools",
         carve_out("the hidden alias of mcp serve, kept for hosts registered with it: this "
                   "process's own stdio, spawned by another MCP host")
             .apps(door_refused)},
        {"task run",
         carve_out("an unattended run of the host's own session and tools, under its lock; the "
                   "admin plane stays read-only for tasks (/v1/admin/tasks*) -- a paired device "
                   "starts one as the served task, through the command door (59e)")
             .apps(by_task)},
        {"task resume",
         carve_out("continues a task on the host, in the folder it was started in; the admin "
                   "plane stays read-only for tasks -- a paired device resumes one through the "
                   "command door (59e)")
             .apps(by_task)},
        {"task halt",
         carve_out("steers the task running on the host; the admin plane stays read-only for "
                   "tasks -- a paired device halts one through the command door (59e)")
             .apps(by_command)},
        {"task cancel",
         carve_out("ends the turn of the task running on the host; the admin plane stays "
                   "read-only for tasks -- a paired device cancels one through the command door "
                   "(59e)")
             .apps(by_command)},
        {"task attach",
         carve_out("follows a task's event log; a paired device follows it with net_attach on "
                   "/v1/harness/machine (59e), and the admin plane serves the reads")
             .apps(by_task)},
        {"review sweep",
         carve_out("the scheduler-invoked pass over the host's own watermarks and lock, posting "
                   "through the host's own gh or glab login; review control is CLI-only, the "
                   "cycle's precedent")
             .apps(by_command)},
        {"review targets add",
         carve_out("the sweep's own config unit, read by review control on the host alone; review "
                   "control is CLI-only")
             .apps(by_command)},
        {"review targets delete",
         carve_out("the sweep's own config unit, read by review control on the host alone; review "
                   "control is CLI-only")
             .apps(by_command)},
        {"review mr",
         carve_out("reviews with the host's own models and posts through the host's own gh or "
                   "glab login, on a user's act; review control is CLI-only, the training "
                   "precedent")
             .apps(by_command)},
        {"video generate",
         carve_out("runs a diffusion pipeline on the host's own GPU for minutes, on a user's act, "
                   "writing the clip on the host; generating is CLI-only, the training "
                   "precedent")
             .apps(by_command)},
        {"voice say",
         carve_out("speaks with a voice model on the host, writing the WAV on the host, on a "
                   "user's act; generating is CLI-only, the training precedent")
             .apps(by_command)},
        {"video compose",
         carve_out("plans, speaks and renders scene after scene on the host's own GPU for a long "
                   "while, on a user's act, writing the video and its project on the host; "
                   "generating is CLI-only, the training precedent")
             .apps(by_command)},
        {"config set-default-video",
         carve_out("the pointer only video generate reads, which is CLI-only; set on the host "
                   "alone")
             .apps(administers)},
        {"symphonies play",
         carve_out("runs the host's own models, stage by stage, on a user's act; playing is "
                   "CLI-only, the training precedent -- the definitions are served under "
                   "/v1/admin/symphonies*")
             .apps(by_command)},
        // --- reads served: the same view, over the admin plane ------------------
        {"task status", served("/v1/admin/tasks/{id}").apps(by_command)},
        {"task list", served("/v1/admin/tasks").apps(by_command)},
        {"symphonies list", served("/v1/admin/symphonies").apps(by_command)},
        {"symphonies show", served("/v1/admin/symphonies/{id}").apps(by_command)},
        {"graph path", served("/v1/admin/graph/{id}/path").apps(by_command)},
        {"graph explain", served("/v1/admin/graph/{id}/explain").apps(by_command)},
        {"graph neighbors", served("/v1/admin/graph/{id}/neighbors").apps(by_command)},
        {"graph query", served("/v1/admin/graph/{id}/query").apps(by_command)},
        // `--output-format json` prints the route's body byte for byte (55h);
        // without an id, `GET /v1/admin/training/runs?kind=pipeline`'s.
        {"train pipeline status", served("/v1/admin/training/runs/{id}").apps(never_an_apps)},
        {"train cycle status", served("/v1/admin/training/cycle").apps(never_an_apps)},
        // The replay alone, the very lines attach sends after its first
        // (65c); the live follow is the network door's streamed job.
        {"train pipeline attach",
         served("/v1/admin/training/pipelines/{id}/events").apps(never_an_apps)},
        // --- read-only / interactive ------------------------------------------
        {"chat", read_only().apps(by_session)},
        // chat's session opened with a suite (27s); a session surface, as chat
        // is -- the GUI drives it over machine mode, never HTTP.
        {"execute", read_only().apps(by_session)},
        {"complete", read_only().apps(by_session)},
        {"analyze", read_only().apps(by_command)},
        {"agents list", read_only().apps(by_command)},
        // Every graph a name reaches (58b), as graph stats is read-only beside
        // its route: GET /v1/admin/graphs serves the entries and
        // /v1/admin/graph/{id}/stats each graph's counts.
        {"graph list", read_only().apps(by_command)},
        {"graph stats", read_only().apps(by_command)},
        {"graph show", read_only().apps(by_command)},
        {"graph report", read_only().apps(by_command)},
        {"graph export html", read_only().apps(by_command)},
        {"graph export graphml", read_only().apps(by_command)},
        {"graph export mermaid", read_only().apps(by_command)},
        {"version", read_only().apps(by_command)},
        // The machine as this process reads it (32a): one-shot, and the host's own.
        {"system", read_only().apps(by_command)},
        // The full-screen shell (32b): an interactive surface, as chat is.
        {"tui", read_only().apps(door_refused)},
        {"__complete", read_only().apps(by_command)},
        {"__machine-schema", read_only().apps(by_command)},
        // What may I use (59g): one core, the caller's scope applied on the
        // harness plane; the local verb is unscoped.
        {"__capabilities", harness_served("/v1/harness/capabilities").apps(door_refused)},
        {"__device-tools",
         carve_out("a device's own tools offered over its driver's pipes (60b): the session "
                   "connection carries them as a tools line, never a REST route")
             .apps(door_refused)},
        {"__quantize",
         carve_out("a quantization run as a child of models quantize (57i), its progress a "
                   "protocol on this process's own stdout for the apogee that started it")
             .apps(door_refused)},
        {"config get", read_only().apps(never_an_apps)},
        {"config path", read_only().apps(never_an_apps)},
        {"mcp list", read_only().apps(by_command)},
        {"mcp test", read_only().apps(by_command)},
        // The shipped presets (47c): a read of compiled-in data resolved on
        // this machine; `create --from` is `mcp create`'s twin's `from`.
        {"mcp presets", read_only().apps(by_command)},
        // The fields an ACP host's Add an Agent takes (56d): a read of this
        // binary's own path and the root it runs under. `acp` itself, its
        // parent and no leaf, is carved out: an ACP agent on this process's
        // own stdio, spawned by an agent host such as Xcode (56a) -- pipes,
        // never a port.
        {"acp registration", read_only().apps(door_refused)},
        // The review skills (48b): reads of the shipped lenses and the
        // user's own files, beside `task recipes`.
        {"review skills list", read_only().apps(by_command)},
        {"review skills show", read_only().apps(by_command)},
        {"auth list", read_only().apps(never_an_apps)},
        // The paired devices (59a): list and revoke have their twins on the
        // control plane, views only; a pairing code is never minted over
        // HTTP, so pair is carved out.
        {"devices list", served("/v1/admin/devices").apps(administers)},
        {"devices revoke", twin("POST", "/v1/admin/devices/revoke").apps(administers)},
        // What a local admin screen reads (62h): `devices pending`, the
        // parent of this leaf, is served as `GET /v1/admin/pairings`; the
        // cancel's twins are `DELETE /v1/admin/pairings/{id}` and, for
        // `--all`, `DELETE /v1/admin/pairings`. The renames carry both names
        // in the body, as every name on this slice travels.
        {"devices pending cancel", twin("DELETE", "/v1/admin/pairings/{id}").apps(administers)},
        {"devices rename", twin("POST", "/v1/admin/devices/rename").apps(administers)},
        {"devices pair",
         carve_out("a pairing code is a live credential, said only on the server's own terminal "
                   "or to a local front end over pipes")
             .apps(door_refused)},
        // The owner's mark (62g): made at the server's Mac, never over HTTP --
        // a device administering the server could otherwise mark itself.
        {"devices admin",
         carve_out("the mark is made at the server's Mac, over pipes or at its terminal: the "
                   "admin plane answers this machine only, and a device never marks itself or "
                   "another")
             .apps(door_refused)},
        // The paired apps (59f): list, scope and revoke have their twins,
        // shaped as the devices' -- a name in the body; pair is carved out
        // as the devices' is, its scope approved on the server's terminal.
        {"apps list", served("/v1/admin/apps").apps(administers)},
        {"apps scope", twin("POST", "/v1/admin/apps/scope").apps(administers)},
        {"apps revoke", twin("POST", "/v1/admin/apps/revoke").apps(administers)},
        {"apps rename", twin("POST", "/v1/admin/apps/rename").apps(administers)},
        // The people (63a): views, add, rename and access, remove -- a
        // person's name in the path, as the ticket's routes take it.
        {"people list", served("/v1/admin/people").apps(administers)},
        {"people add", twin("POST", "/v1/admin/people").apps(administers)},
        {"people rename", twin("PATCH", "/v1/admin/people/{id}").apps(administers)},
        {"people access", twin("PATCH", "/v1/admin/people/{id}").apps(administers)},
        {"people remove", twin("DELETE", "/v1/admin/people/{id}").apps(administers)},
        {"people grants",
         carve_out("a person's own standing answers (63d): a device reads and forgets its own "
                   "person's in their own process through 59d's command door, and the owner "
                   "reads a member's as tools and a count of websites at the server's prompt -- "
                   "the admin token never reads a website of theirs")
             .apps(never_an_apps)},
        {"apps pair",
         carve_out("a pairing code or an app's token is a live credential, and its scope is "
                   "approved on the server's own terminal")
             .apps(door_refused)},
        {"embed query", read_only().apps(by_command)},
        {"embed list", read_only().apps(by_command)},
        {"embed info", read_only().apps(by_command)},
        {"models list", read_only().apps(by_command)},
        {"models info", read_only().apps(by_command)},
        {"models status", read_only().apps(by_command)},
        {"chats list", read_only().apps(by_command)},
        {"chats info", read_only().apps(by_command)},
        // A saved chat's turns (M27), beside `chats info`; a live served
        // session's messages are `GET /v1/sessions/{id}`'s.
        {"chats show", read_only().apps(by_command)},
        {"knowledge query", read_only().apps(by_command)},
        {"knowledge list", read_only().apps(by_command)},
        {"knowledge info", read_only().apps(by_command)},
        {"knowledge export", read_only().apps(by_command)},
        {"datasets kits", read_only().apps(by_command)},
        // `task recipes` lists them too, the parent of this leaf (40c).
        {"task recipes show", read_only().apps(by_command)},
        {"datasets list", read_only().apps(by_command)},
        {"datasets info", read_only().apps(by_command)},
        {"train versions", read_only().apps(never_an_apps)},
        {"train status", read_only().apps(never_an_apps)},
        // The shipped and the user's regime specs (42a): reads of the host's
        // own files, beside `datasets kits`.
        {"train regime list", read_only().apps(never_an_apps)},
        {"train regime show", read_only().apps(never_an_apps)},
        // The named pipeline specs (M30): the config's own entries, read as
        // the regimes are.
        {"train pipeline list", read_only().apps(never_an_apps)},
        {"train pipeline show", read_only().apps(never_an_apps)},
    };
    return rows;
}

/// Every leaf subcommand under `app`, as "parent child" names.
void collect_leaves(const CLI::App& app, const std::string& prefix, std::vector<std::string>& out) {
    const std::vector<const CLI::App*> children = app.get_subcommands({});
    if (children.empty()) {
        out.push_back(prefix);
        return;
    }
    for (const CLI::App* child : children) {
        collect_leaves(*child,
                       prefix.empty() ? child->get_name() : prefix + " " + child->get_name(), out);
    }
}

/// The command door's rows as `caller` reads them (`GET /v1/harness/commands`,
/// what discovery lists), keyed by their words.
[[nodiscard]] std::map<std::string, nlohmann::json> rows_for(
    const apogee::httpserver::CommandDoor& door, const apogee::secrets::DeviceView& caller) {
    std::map<std::string, nlohmann::json> out;
    for (const nlohmann::json& row : door.commands_for(caller)) {
        out.emplace(row.value("words", std::string{}), row);
    }
    return out;
}

[[nodiscard]] apogee::secrets::DeviceView app_with(apogee::secrets::AppScope scope) {
    apogee::secrets::DeviceView app;
    app.name = "census";
    app.kind = std::string{apogee::secrets::kAppKind};
    app.scope = std::move(scope);
    return app;
}

[[nodiscard]] bool listed(const std::vector<std::string>& leaves, const std::string& leaf) {
    return std::find(leaves.begin(), leaves.end(), leaf) != leaves.end();
}

/// How the doors reach `leaf` for an app today: the command door's row for
/// an app granted everything that could name it (`command:<leaf>`,
/// `task:goal`), read beside the unscoped row.
[[nodiscard]] Reach reach_today(const std::string& leaf, const nlohmann::json& granted,
                                const nlohmann::json& unscoped) {
    const std::string door = granted.value("door", std::string{});
    const std::string listed_door = unscoped.value("door", std::string{});
    if (door == "administer") {
        return Reach::Administers;
    }
    if (door == "refused") {
        if (listed_door == "refused") {
            return Reach::DoorRefused;
        }
        const std::string family = leaf.substr(0, leaf.find(' '));
        const std::vector<std::string>& never = apogee::scope::never_an_apps_families();
        if ((listed_door == "command" || listed_door == "job") &&
            std::find(never.begin(), never.end(), family) != never.end()) {
            return Reach::NeverAnApps;
        }
        return Reach::Unclassified;
    }
    if ((door == "command" || door == "job") && granted.value("runs", false)) {
        return Reach::Command;
    }
    if (door == "task" && granted.value("runs", false)) {
        return Reach::Task;
    }
    if (door == "session") {
        return leaf.starts_with("task ") ? Reach::Task : Reach::Session;
    }
    return Reach::Unclassified;
}

/// What breaks the apps census over `root`'s live tree, one line each,
/// naming the command: a leaf with no row or no statement for apps, a
/// statement the doors contradict, and a discovery listing that disagrees
/// with it. Empty when the census holds; nothing registered is itself a
/// violation.
[[nodiscard]] std::vector<std::string> apps_census_violations(
    const CLI::App& root, const std::map<std::string, Classification>& rows) {
    std::vector<std::string> out;
    std::vector<std::string> leaves;
    for (const CLI::App* command : root.get_subcommands({})) {
        collect_leaves(*command, command->get_name(), leaves);
    }
    if (leaves.empty()) {
        out.emplace_back("no subcommands registered -- the census would pass vacuously");
        return out;
    }
    apogee::httpserver::CommandDoorOptions options;
    options.commands = apogee::commands::remote_commands_json();
    // Served tasks mounted, so a task row runs for a scope that grants it.
    options.task = [](const apogee::httpserver::ServedTaskRequest&) {
        return apogee::httpserver::ServedTaskStart{};
    };
    const apogee::httpserver::CommandDoor door{std::move(options)};
    apogee::secrets::DeviceView device;
    device.name = "census-device";
    const std::map<std::string, nlohmann::json> unscoped = rows_for(door, device);
    const nlohmann::json bare_rows = door.commands_for(app_with({}));
    const std::vector<std::string> bare_listing = apogee::httpserver::capability_leaves(bare_rows);
    std::map<std::string, nlohmann::json> bare;
    for (const nlohmann::json& row : bare_rows) {
        bare.emplace(row.value("words", std::string{}), row);
    }

    for (const std::string& leaf : leaves) {
        const auto row = rows.find(leaf);
        const auto listed_row = unscoped.find(leaf);
        if (row == rows.end() || listed_row == unscoped.end()) {
            out.push_back("'" + leaf +
                          "' has no apps classification -- state its scope class and doors, or "
                          "why it is withheld (ADR 0013)");
            continue;
        }
        apogee::secrets::AppScope everything;
        everything.commands = {leaf};
        everything.tasks = {"goal"};
        const nlohmann::json granted_rows = door.commands_for(app_with(everything));
        nlohmann::json granted = nlohmann::json::object();
        for (const nlohmann::json& candidate : granted_rows) {
            if (candidate.value("words", std::string{}) == leaf) {
                granted = candidate;
            }
        }
        const Reach today = reach_today(leaf, granted, listed_row->second);
        if (row->second.reach == Reach::Unclassified) {
            out.push_back("'" + leaf +
                          "' has no apps classification -- state its scope class and doors, or "
                          "why it is withheld (ADR 0013); the doors reach it today as " +
                          std::string{reach_name(today)});
            continue;
        }
        if (row->second.reach != today) {
            out.push_back("'" + leaf + "' is classified for apps as " +
                          std::string{reach_name(row->second.reach)} +
                          ", but the doors reach it as " + std::string{reach_name(today)});
            continue;
        }
        // Discovery (59g) agrees: an app finds what it may run, and only that.
        const std::vector<std::string> granted_listing =
            apogee::httpserver::capability_leaves(granted_rows);
        const bool plumbing = leaf.starts_with("__");
        const nlohmann::json bare_row = bare.contains(leaf) ? bare.at(leaf) : nlohmann::json{};
        switch (today) {
            case Reach::Command:
                if (!plumbing && !listed(granted_listing, leaf)) {
                    out.push_back("'" + leaf + "' runs for an app granted command:" + leaf +
                                  ", but discovery does not list it");
                }
                if (listed(bare_listing, leaf) || bare_row.value("runs", false)) {
                    out.push_back("'" + leaf + "' reaches an app whose scope does not name it");
                }
                break;
            case Reach::Session:
                if (!listed(bare_listing, leaf)) {
                    out.push_back("'" + leaf + "' is a session, but discovery does not list it");
                }
                break;
            case Reach::Task:
                if (listed_row->second.value("door", std::string{}) == "task" &&
                    (listed(bare_listing, leaf) || bare_row.value("runs", false))) {
                    out.push_back("'" + leaf +
                                  "' starts a task for an app with no task: in its "
                                  "scope");
                }
                break;
            case Reach::NeverAnApps:
            case Reach::Administers:
            case Reach::DoorRefused:
                if (listed(granted_listing, leaf) || granted.value("runs", false)) {
                    out.push_back("'" + leaf +
                                  "' is withheld from apps, but discovery offers it to one");
                }
                break;
            case Reach::Unclassified:
                break;
        }
    }
    for (const auto& [name, classification] : rows) {
        if (!listed(leaves, name)) {
            out.push_back("the apps census names '" + name + "', which no longer exists");
        }
    }
    return out;
}

[[nodiscard]] std::string joined_lines(const std::vector<std::string>& lines) {
    std::string out;
    for (const std::string& line : lines) {
        out += line + "\n";
    }
    return out;
}

/// The served reads and doors outside the admin plane, by `METHOD pattern`,
/// each with what holds a paired app there (60e): its scope class, its own
/// records alone, or why none applies. The admin plane is never an app's:
/// it answers the owner's bearer on this machine (62g).
const std::map<std::string, std::string>& apps_routes() {
    static const std::map<std::string, std::string> rows{
        {"POST /v1/chat/completions",
         "backend:NAME, with tools:CLASS (tools:client for its own) and collection:NAME -- the "
         "OpenAI plane's session door"},
        {"POST /v1/completions", "backend:NAME"},
        {"GET /v1/models", "backend:NAME -- its scope's backends alone"},
        {"GET /v1/model/status", "backend:NAME -- another is 403 scope_refused"},
        {"GET /health", "none: it says the server is up, and nothing of anyone's"},
        {"GET /v1/sessions", "its own sessions alone"},
        {"GET /v1/sessions/{id}", "its own sessions alone"},
        {"DELETE /v1/sessions/{id}", "its own sessions alone"},
        {"POST /v1/pair",
         "before any scope: the pairing exchange, its scope approved on the server's terminal"},
        {"GET /v1/harness/device", "its own row alone"},
        {"GET /v1/harness/machine",
         "backend:NAME, with tools:CLASS and collection:NAME -- a session on Apogee's protocol; "
         "tools:client declares its own tools"},
        {"GET /v1/harness/machine/sessions", "its own sessions alone"},
        {"POST /v1/harness/run", "command:WORDS; task:goal|recipe:NAME|agent:NAME for a task"},
        {"POST /v1/harness/jobs", "command:WORDS"},
        {"GET /v1/harness/jobs", "the jobs it started alone"},
        {"GET /v1/harness/jobs/{id}", "the jobs it started alone"},
        {"GET /v1/harness/jobs/{id}/events", "the jobs it started alone"},
        {"DELETE /v1/harness/jobs/{id}", "the jobs it started alone"},
        {"GET /v1/harness/commands", "its scope: what it keeps from the app said refused"},
        {"GET /v1/harness/capabilities", "its scope: what it does not name is absent"},
        {"GET /v1/harness/usage", "its own person's row alone"},
    };
    return rows;
}

}  // namespace

TEST_CASE("every CLI subcommand is classified, and every twin's route is registered and gated",
          "[httpserver][parity]") {
    apogee::commands::RootCommand root{apogee::commands::default_registry()};
    std::vector<std::string> leaves;
    for (const CLI::App* command : root.app().get_subcommands({})) {
        collect_leaves(*command, command->get_name(), leaves);
    }
    REQUIRE_FALSE(leaves.empty());

    // Completeness in both directions: an unclassified subcommand, or a row
    // naming a subcommand that no longer exists, is a stale table.
    for (const std::string& leaf : leaves) {
        INFO("unclassified subcommand: " << leaf);
        CHECK(table().contains(leaf));
    }
    for (const auto& [name, classification] : table()) {
        INFO("the table names a subcommand that does not exist: " << name);
        CHECK(std::find(leaves.begin(), leaves.end(), name) != leaves.end());
    }

    // Every twin's route exists in the table AND sits behind the gate: an
    // unauthenticated request gets 401, never the 404 a missing route gives.
    const apogee::testing::TempDir home{"parity-" + std::to_string(std::random_device{}())};
    const apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    const apogee::harness::Config config =
        apogee::harness::parse_config("backends:\n  mock:\n    type: mock\n", "<parity>");
    apogee::harness::Harness harness{config};
    harness.register_provider("mock", std::make_shared<apogee::backends::MockProvider>(
                                          apogee::backends::MockProvider::Options{}));
    harness.use_default_router();
    apogee::httpserver::HandlerOptions options;
    options.served = {"mock"};
    options.default_backend = "mock";
    apogee::httpserver::Handler handler{harness, options, nullptr};
    apogee::events::Bus bus;
    apogee::httpserver::JobRegistry jobs{bus};
    apogee::httpserver::AdminOptions admin_options;
    admin_options.config_path = home.path() / "config.yaml";
    admin_options.startup = config;
    apogee::httpserver::AdminHandler admin{admin_options, jobs, bus};
    const Mux mux{handler, admin, "parity-token"};
    const std::vector<RouteSpec> routes = Mux::routes();

    for (const auto& [name, classification] : table()) {
        if (classification.kind == Kind::HarnessServed) {
            // On the harness plane, behind the device gate (59a).
            INFO("read served on the harness plane for " << name << ": " << classification.path);
            CHECK(std::any_of(routes.begin(), routes.end(), [&](const RouteSpec& route) {
                return route.method == classification.method &&
                       route.pattern == classification.path && route.harness;
            }));
            continue;
        }
        if (classification.kind != Kind::Twin && classification.kind != Kind::Served) {
            continue;
        }
        INFO((classification.kind == Kind::Twin ? "twin of " : "read served for ")
             << name << ": " << classification.method << " " << classification.path);
        bool registered = false;
        for (const RouteSpec& route : routes) {
            if (route.method == classification.method && route.pattern == classification.path) {
                registered = true;
                CHECK(route.admin);
            }
        }
        CHECK(registered);

        HttpRequest probe;
        probe.remote_address = "127.0.0.1";  // this machine (62g)
        probe.method = classification.method;
        std::string path = classification.path;
        if (const std::size_t id = path.find("{id}"); id != std::string::npos) {
            path.replace(id, 4, "probe");
        }
        probe.path = path;
        CHECK(mux.dispatch(probe).status == 401);
    }
}

TEST_CASE("every command is classified for apps, as the doors and discovery reach it",
          "[httpserver][parity][apps]") {
    const apogee::commands::RootCommand root{apogee::commands::default_registry()};
    const std::vector<std::string> violations = apps_census_violations(root.app(), table());
    INFO(joined_lines(violations));
    CHECK(violations.empty());

    // A session reaches an app through both doors: the OpenAI plane's and
    // Apogee's protocol on the harness plane.
    const std::vector<RouteSpec> routes = Mux::routes();
    const auto has = [&](std::string_view method, std::string_view pattern, bool harness) {
        return std::any_of(routes.begin(), routes.end(), [&](const RouteSpec& route) {
            return route.method == method && route.pattern == pattern && route.harness == harness &&
                   !route.admin;
        });
    };
    CHECK(has("POST", "/v1/chat/completions", false));
    CHECK(has("GET", "/v1/harness/machine", true));
    CHECK(has("POST", "/v1/harness/run", true));
    CHECK(has("POST", "/v1/harness/jobs", true));
}

TEST_CASE("a planted command with no apps classification fails the census, named",
          "[httpserver][parity][apps]") {
    // A verb added with no row anywhere.
    apogee::commands::CommandRegistry registry = apogee::commands::default_registry();
    registry.add(std::make_unique<apogee::testing::FakeCommand>("frobnicate", "A planted one"));
    const apogee::commands::RootCommand planted{std::move(registry)};
    const std::vector<std::string> found = apps_census_violations(planted.app(), table());
    REQUIRE(found.size() == 1);
    CHECK(found.front() ==
          "'frobnicate' has no apps classification -- state its scope class and doors, or why "
          "it is withheld (ADR 0013)");

    // A row whose apps statement was left out, one the doors contradict, and
    // one naming a command that is gone.
    const apogee::commands::RootCommand root{apogee::commands::default_registry()};
    std::map<std::string, Classification> rows = table();
    rows.at("models list").reach = Reach::Unclassified;
    rows.at("config get").reach = Reach::Command;
    rows.at("chat").reach = Reach::Task;
    rows.emplace("models teleport", read_only().apps(by_command));
    const std::vector<std::string> stale = apps_census_violations(root.app(), rows);
    INFO(joined_lines(stale));
    CHECK(stale.size() == 4);
    CHECK(
        std::ranges::count(stale,
                           "'models list' has no apps classification -- state its scope class and "
                           "doors, or why it is withheld (ADR 0013); the doors reach it today as "
                           "by_command") == 1);
    CHECK(std::ranges::count(stale,
                             "'config get' is classified for apps as by_command, but the "
                             "doors reach it as never_an_apps") == 1);
    CHECK(std::ranges::count(stale,
                             "'chat' is classified for apps as by_task, but the doors "
                             "reach it as by_session") == 1);
    CHECK(std::ranges::count(
              stale, "the apps census names 'models teleport', which no longer exists") == 1);

    // Nothing registered: never a vacuous pass.
    const apogee::commands::RootCommand empty{apogee::commands::CommandRegistry{}};
    const std::vector<std::string> none = apps_census_violations(empty.app(), table());
    REQUIRE_FALSE(none.empty());
    CHECK(none.front() == "no subcommands registered -- the census would pass vacuously");
}

TEST_CASE("every served route outside the admin plane says what holds an app there",
          "[httpserver][parity][apps]") {
    std::vector<std::string> outside;
    for (const RouteSpec& route : Mux::routes()) {
        const std::string key = route.method + " " + route.pattern;
        // The admin plane is the owner's, behind the bearer: never an app's.
        INFO(key);
        CHECK(route.admin == route.pattern.starts_with("/v1/admin"));
        if (!route.admin) {
            outside.push_back(key);
            INFO("a route with no apps classification: " << key);
            CHECK(apps_routes().contains(key));
        }
    }
    REQUIRE_FALSE(outside.empty());
    for (const auto& [key, held] : apps_routes()) {
        INFO("the apps census names a route that does not exist: " << key);
        CHECK(listed(outside, key));
        CHECK_FALSE(held.empty());
    }
}

TEST_CASE(
    "no training control action has a route: a mutating request to any training path is "
    "not 200",
    "[httpserver][parity][training]") {
    const apogee::harness::Config config;
    apogee::harness::Harness harness{config};
    apogee::httpserver::Handler handler{harness, {}, nullptr};
    apogee::events::Bus bus;
    apogee::httpserver::JobRegistry jobs{bus};
    apogee::httpserver::AdminHandler admin{{}, jobs, bus};
    const Mux mux{handler, admin, "secret"};
    for (const char* method : {"POST", "PUT", "PATCH", "DELETE"}) {
        for (const char* path :
             {"/v1/admin/training/run", "/v1/admin/training/runs", "/v1/admin/training/runs/x",
              "/v1/admin/training/eval", "/v1/admin/training/promote",
              "/v1/admin/training/rollback", "/v1/admin/training/versions",
              "/v1/admin/training/status", "/v1/admin/training/setup", "/v1/admin/training/cycle",
              "/v1/admin/training/cycle/halt", "/v1/admin/training/cycle/resume",
              "/v1/admin/training/cycle/run", "/v1/admin/training/pipelines",
              "/v1/admin/training/pipelines/x/resume", "/v1/admin/training/regime",
              "/v1/admin/training/regime/run"}) {
            HttpRequest request;
            request.remote_address = "127.0.0.1";  // this machine (62g)
            request.method = method;
            request.path = path;
            request.headers["authorization"] = "Bearer secret";
            INFO(method << " " << path);
            const int status = mux.dispatch(request).status;
            CHECK(status != 200);
            CHECK(status != 202);
        }
    }
    // The route table itself: nothing under training/ that is not a GET.
    for (const RouteSpec& route : Mux::routes()) {
        if (route.pattern.find("/v1/admin/training/") != std::string::npos) {
            INFO(route.method << " " << route.pattern);
            CHECK(route.method == "GET");
        }
    }
}

TEST_CASE(
    "no task control action has a route: a mutating request to any task path is not 200, and "
    "every task route is a GET",
    "[httpserver][parity][tasks]") {
    const apogee::harness::Config config;
    apogee::harness::Harness harness{config};
    apogee::httpserver::Handler handler{harness, {}, nullptr};
    apogee::events::Bus bus;
    apogee::httpserver::JobRegistry jobs{bus};
    apogee::httpserver::AdminHandler admin{{}, jobs, bus};
    const Mux mux{handler, admin, "secret"};
    // Every task verb the table carves out, at every path a client might try.
    std::vector<std::string> verbs;
    for (const auto& [name, classification] : table()) {
        if (name.starts_with("task ") && classification.kind == Kind::CarveOut) {
            verbs.push_back(name.substr(5));
        }
    }
    CHECK(verbs == std::vector<std::string>{"attach", "cancel", "halt", "resume", "run"});
    for (const char* method : {"POST", "PUT", "PATCH", "DELETE"}) {
        std::vector<std::string> paths{"/v1/admin/tasks", "/v1/admin/tasks/task-1"};
        for (const std::string& verb : verbs) {
            paths.push_back("/v1/admin/tasks/" + verb);
            paths.push_back("/v1/admin/tasks/task-1/" + verb);
        }
        for (const std::string& path : paths) {
            HttpRequest request;
            request.remote_address = "127.0.0.1";  // this machine (62g)
            request.method = method;
            request.path = path;
            request.headers["authorization"] = "Bearer secret";
            INFO(method << " " << path);
            const int status = mux.dispatch(request).status;
            CHECK(status != 200);
            CHECK(status != 202);
        }
    }
    std::size_t task_routes = 0;
    for (const RouteSpec& route : Mux::routes()) {
        if (route.pattern.starts_with("/v1/admin/tasks")) {
            INFO(route.method << " " << route.pattern);
            CHECK(route.method == "GET");
            CHECK(route.admin);
            ++task_routes;
        }
    }
    CHECK(task_routes == 2);
}

TEST_CASE("the admin prefix is gated before routing, and mounted only when given",
          "[httpserver][parity][auth]") {
    const apogee::harness::Config config;
    apogee::harness::Harness harness{config};
    apogee::httpserver::Handler handler{harness, {}, nullptr};

    // No plane: the prefix is a plain 404, so a public-only server does not
    // pretend to have a control plane.
    const Mux bare{handler};
    CHECK_FALSE(bare.admin_mounted());
    HttpRequest request;
    request.remote_address = "127.0.0.1";  // this machine (62g)
    request.method = "GET";
    request.path = "/v1/admin/backends";
    CHECK(bare.dispatch(request).status == 404);

    apogee::events::Bus bus;
    apogee::httpserver::JobRegistry jobs{bus};
    apogee::httpserver::AdminHandler admin{{}, jobs, bus};
    const Mux mux{handler, admin, "secret"};
    CHECK(mux.admin_mounted());

    // Unauthenticated: 401 for a real route AND for one that does not exist.
    CHECK(mux.dispatch(request).status == 401);
    HttpRequest unknown = request;
    unknown.path = "/v1/admin/does-not-exist";
    CHECK(mux.dispatch(unknown).status == 401);
    HttpRequest bare_prefix = request;
    bare_prefix.path = "/v1/admin";
    CHECK(mux.dispatch(bare_prefix).status == 401);

    // Authenticated: the unknown path is now an honest 404, and a known one
    // reaches its handler.
    unknown.headers["authorization"] = "Bearer secret";
    CHECK(mux.dispatch(unknown).status == 404);
    HttpRequest jobs_list = request;
    jobs_list.path = "/v1/admin/jobs";
    jobs_list.headers["authorization"] = "Bearer secret";
    const HttpResponse listed = mux.dispatch(jobs_list);
    CHECK(listed.status == 200);
    CHECK(nlohmann::json::parse(listed.body)["object"] == "list");

    // The public plane is untouched by the gate.
    HttpRequest health;
    health.remote_address = "127.0.0.1";  // this machine (62g)
    health.method = "GET";
    health.path = "/health";
    CHECK(mux.dispatch(health).status == 200);
}
