#include <CLI/CLI.hpp>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "backends/mock.h"
#include "cli/registry.h"
#include "cli/root.h"
#include "contracts/config.h"
#include "events/bus.h"
#include "harness/harness.h"
#include "httpserver/admin.h"
#include "httpserver/handler.h"
#include "httpserver/jobs.h"
#include "httpserver/mux.h"
#include "support/env_guard.h"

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
namespace {

using apogee::httpserver::HttpRequest;
using apogee::httpserver::HttpResponse;
using apogee::httpserver::Mux;
using apogee::httpserver::RouteSpec;

enum class Kind { Twin, Backfill, CarveOut, Served, HarnessServed, ReadOnly };

struct Classification {
    Kind kind;
    /// Twin and served: the admin route. Backfill: the owning area. Carve-out:
    /// the reason.
    std::string method;
    std::string path;
    std::string note;
};

Classification twin(std::string method, std::string path) {
    return Classification{Kind::Twin, std::move(method), std::move(path), {}};
}

Classification backfill(std::string area) {
    return Classification{Kind::Backfill, {}, {}, std::move(area)};
}

Classification carve_out(std::string reason) {
    return Classification{Kind::CarveOut, {}, {}, std::move(reason)};
}

/// A read the admin plane serves (27j): the route a remote client reads the
/// same facts from -- a GET, checked as a twin's route is.
Classification served(std::string path) {
    return Classification{Kind::Served, "GET", std::move(path), {}};
}

/// A read the harness plane serves to a paired caller (59g), behind the
/// device gate rather than the admin bearer -- a GET, checked as registered
/// on that plane.
Classification harness_served(std::string path) {
    return Classification{Kind::HarnessServed, "GET", std::move(path), {}};
}

Classification read_only() {
    return Classification{Kind::ReadOnly, {}, {}, {}};
}

/// THE table. Every leaf subcommand of `apogee`, by its full name.
const std::map<std::string, Classification>& table() {
    static const std::map<std::string, Classification> rows{
        // --- twins: the first CRUD slices -----------------------------------
        {"config add-backend", twin("POST", "/v1/admin/backends")},
        {"config scan",
         carve_out("reads the host's own model store; host-local by nature, and what --register "
                   "writes a remote client writes through the add-backend twin (M12, the "
                   "providers-scan precedent)")},
        {"config delete-backend", twin("DELETE", "/v1/admin/backends/{id}")},
        {"config rename-backend", twin("POST", "/v1/admin/backends/{id}/rename")},
        {"config set-backend", twin("PATCH", "/v1/admin/backends/{id}")},
        {"config set-default", twin("POST", "/v1/admin/backends/default")},
        {"config set-default-embedding", twin("POST", "/v1/admin/backends/default-embedding")},
        {"config set-default-extraction", twin("POST", "/v1/admin/backends/default-extraction")},
        {"config set-default-vision", twin("POST", "/v1/admin/backends/default-vision")},
        {"config set-default-transcription",
         twin("POST", "/v1/admin/backends/default-transcription")},
        {"config set-default-utility", twin("POST", "/v1/admin/backends/default-utility")},
        {"config format", twin("POST", "/v1/admin/config/format")},
        {"config set-permission", twin("PUT", "/v1/admin/permissions/{id}")},
        {"config set", twin("PUT", "/v1/admin/config/{id}")},
        {"config add-allowed-host", twin("PUT", "/v1/admin/allowed-hosts/{id}")},
        {"config delete-allowed-host", twin("DELETE", "/v1/admin/allowed-hosts/{id}")},
        {"config delete-mcp-server", twin("DELETE", "/v1/admin/mcp-servers/{id}")},
        {"mcp create", twin("POST", "/v1/admin/mcp-servers")},
        {"mcp enable", twin("PUT", "/v1/admin/mcp-servers/{id}")},
        {"mcp disable", twin("PUT", "/v1/admin/mcp-servers/{id}")},
        {"auth add", twin("PUT", "/v1/admin/auth/{id}")},
        {"auth clear", twin("DELETE", "/v1/admin/auth/{id}")},
        {"agents create", twin("POST", "/v1/admin/agents")},
        {"agents edit", twin("PUT", "/v1/admin/agents/{id}")},
        {"agents delete", twin("DELETE", "/v1/admin/agents/{id}")},
        {"symphonies create", twin("POST", "/v1/admin/symphonies")},
        {"symphonies edit", twin("PUT", "/v1/admin/symphonies/{id}")},
        {"symphonies delete", twin("DELETE", "/v1/admin/symphonies/{id}")},
        {"knowledge capture", twin("POST", "/v1/admin/knowledge/capture")},
        {"knowledge link", twin("PATCH", "/v1/admin/knowledge/{id}")},
        {"knowledge status", twin("PATCH", "/v1/admin/knowledge/{id}")},
        {"knowledge delete", twin("DELETE", "/v1/admin/knowledge/{id}")},
        {"knowledge reindex", twin("POST", "/v1/admin/knowledge/reindex")},
        {"knowledge share",
         carve_out("a person's own act (63f): a member runs it in their own process through 59d's "
                   "command door, and the admin token never shares a member's record for them")},
        {"graph build", twin("POST", "/v1/admin/graph/{id}/build")},
        {"graph update", twin("POST", "/v1/admin/graph/{id}/build")},
        {"graph delete", twin("DELETE", "/v1/admin/graph/{id}")},
        {"graph communities", twin("POST", "/v1/admin/graph/{id}/communities")},
        {"graph dedupe", twin("POST", "/v1/admin/graph/{id}/dedupe")},
        {"config add-graph", twin("POST", "/v1/admin/graphs")},
        {"config add-suite", twin("POST", "/v1/admin/suites")},
        {"config set-suite", twin("PUT", "/v1/admin/suites/{id}/members")},
        {"config delete-suite", twin("DELETE", "/v1/admin/suites/{id}")},
        {"config set-default-suite", twin("POST", "/v1/admin/suites/default")},
        {"config delete-graph", twin("DELETE", "/v1/admin/graphs/{id}")},
        {"datasets create", twin("POST", "/v1/admin/datasets")},
        {"datasets consent",
         carve_out("a member's own say over their chats (63g): they run it in their own process "
                   "through 59d's command door, and the admin token never consents for them")},
        {"datasets synth", twin("POST", "/v1/admin/datasets/synth")},
        {"datasets delete", twin("DELETE", "/v1/admin/datasets/{id}")},
        // --- backfills: owned by the area that owns the CLI action ----------
        {"embed ingest", backfill("embedstore: the embeddings data plane, an async job")},
        {"embed delete", backfill("embedstore: the embeddings data plane")},
        {"models pull", backfill("models: the models plane, an async job")},
        {"models delete", backfill("models: the models plane")},
        {"models repair", backfill("models: the models plane")},
        {"models quantize", backfill("models: the models plane, an async job")},
        {"models convert", backfill("models: the models plane, an async job")},
        {"models migrate", backfill("models: the models plane")},
        {"models rename", backfill("models: the models plane")},
        {"datasets prepare",
         backfill("training: the datasets plane, a server-side conversion, an async job")},
        {"datasets pull", backfill("training: the datasets plane, an async job")},
        {"chats title", backfill("sessions: transcripts on disk")},
        {"chats delete", backfill("sessions: transcripts on disk")},
        // 52d: a served session's compaction is the recorded out the item
        // names -- the sessions plane, a model call.
        {"chats compact", backfill("sessions: transcripts on disk, a model call")},
        {"chats recall",
         carve_out("recall is CLI-only (26l): nothing of it is reachable from the server, "
                   "forgetting it included (52e)")},
        // --- carve-outs: host-local by nature ---------------------------------
        {"config init", carve_out("the server cannot exist without a config to start from")},
        {"config migrate",
         carve_out("a file-lifecycle act on the config's format, not a value edit -- the "
                   "parity law governs edits through the shared editor (28i)")},
        {"config upgrade",
         carve_out("a file-lifecycle act -- the starter config's new options carried into the "
                   "file on the user's word, never a value a client sets (28i)")},
        {"check", carve_out("--fix repairs the local install; host-local by nature")},
        {"providers scan",
         carve_out("detects the vendor CLIs and keys of the host it runs on; host-local by nature, "
                   "and what --register writes a remote client writes through the add-backend "
                   "twin")},
        // M33: scan --register for one provider, over the host's last scan.
        {"providers register",
         carve_out("registers one provider the last scan of the host it runs on found; "
                   "host-local by nature, as providers scan is, and what it writes a remote "
                   "client writes through the add-backend twin")},
        {"uninstall", carve_out("removes the binary and the data directory; host-local")},
        {"update",
         carve_out("replaces the host's own binary from a release, then repairs the host's "
                   "install (64a); host-local, like uninstall")},
        {"reset",
         carve_out("resets the data directory to a fresh install; host-local, like uninstall -- "
                   "served, it would delete the server's own state under it")},
        // `serve` itself, the parent of this leaf and no leaf of its own, is
        // the server (carved out: it is what every route is served by). Its
        // status (62a) is a read the admin plane serves live; the record half
        // -- the pid and the paths -- is host-local by nature, read on the
        // server's own machine.
        {"serve status", Classification{Kind::Served, "GET", "/v1/admin/status",
                                        "the record half (pid, paths) is host-local by nature"}},
        // Who is connected to it (62e): the document `GET /v1/admin/activity`
        // returns, printed unchanged by --output-format json.
        {"serve activity", twin("GET", "/v1/admin/activity")},
        // The audit log (62f): the document `GET /v1/admin/audit` returns
        // for the same filters as query parameters.
        {"audit list", twin("GET", "/v1/admin/audit")},
        // What each person used (63c).
        {"usage", twin("GET", "/v1/admin/usage")},
        // Its reload (62b) is the same document `POST /v1/admin/reload` returns.
        {"serve reload", twin("POST", "/v1/admin/reload")},
        // The background service (62d): this Mac's launchd, the server's own
        // lifecycle -- host-local by nature. 62g may serve restart alone.
        {"serve service install",
         carve_out("writes a LaunchAgents plist and runs launchctl on the host; the server's "
                   "own lifecycle, host-local")},
        {"serve service start", carve_out("the server's own lifecycle on the host's launchd")},
        {"serve service stop", carve_out("the server's own lifecycle on the host's launchd")},
        {"serve service restart", carve_out("the server's own lifecycle on the host's launchd")},
        {"serve service status",
         carve_out("reads the host's launchd and plist; the server's own lifecycle, host-local")},
        {"serve service uninstall",
         carve_out("removes the host's LaunchAgents plist; the server's own lifecycle, "
                   "host-local")},
        {"train setup",
         carve_out("creates the Python environment on the host; training control is CLI-only")},
        {"bootstrap",
         carve_out("installs runtime sets into the host's Python environment and registers the "
                   "host's providers and models, on the install's own act; CLI-only, the "
                   "training precedent")},
        {"train run",
         carve_out("an expensive GPU job with live progress; training control is CLI-only over "
                   "HTTP, forever -- the reads are served under /v1/admin/training/*")},
        {"train eval", carve_out("adapter inference on the host; training control is CLI-only")},
        {"train promote",
         carve_out("changes what a served backend runs; training control is CLI-only")},
        {"train rollback",
         carve_out("changes what a served backend runs; training control is CLI-only")},
        {"train pipeline run",
         carve_out("a chain of GPU jobs with live progress; training control is CLI-only")},
        {"train pipeline resume",
         carve_out("a chain of GPU jobs with live progress; training control is CLI-only")},
        {"train regime run",
         carve_out("teacher calls, a chain of GPU jobs and a promotion; training control is "
                   "CLI-only")},
        {"train cycle run",
         carve_out("the scheduler-invoked pass; a promotion changes what a served backend "
                   "runs; training control is CLI-only")},
        {"train cycle halt",
         carve_out("edits the cycle's state on the host; training control is CLI-only -- "
                   "there is deliberately no POST .../cycle/halt")},
        {"train cycle resume",
         carve_out("edits the cycle's state on the host; training control is CLI-only")},
        {"mcp serve",
         carve_out("the MCP server mode (54a): this process's own stdio, spawned by another MCP "
                   "host -- pipes, never a port")},
        {"__mcp-tools",
         carve_out("the hidden alias of mcp serve, kept for hosts registered with it: this "
                   "process's own stdio, spawned by another MCP host")},
        {"task run",
         carve_out("an unattended run of the host's own session and tools, under its lock; the "
                   "admin plane stays read-only for tasks (/v1/admin/tasks*) -- a paired device "
                   "starts one as the served task, through the command door (59e)")},
        {"task resume",
         carve_out("continues a task on the host, in the folder it was started in; the admin "
                   "plane stays read-only for tasks -- a paired device resumes one through the "
                   "command door (59e)")},
        {"task halt",
         carve_out("steers the task running on the host; the admin plane stays read-only for "
                   "tasks -- a paired device halts one through the command door (59e)")},
        {"task cancel",
         carve_out("ends the turn of the task running on the host; the admin plane stays "
                   "read-only for tasks -- a paired device cancels one through the command door "
                   "(59e)")},
        {"task attach",
         carve_out("follows a task's event log; a paired device follows it with net_attach on "
                   "/v1/harness/machine (59e), and the admin plane serves the reads")},
        {"review sweep",
         carve_out("the scheduler-invoked pass over the host's own watermarks and lock, posting "
                   "through the host's own gh or glab login; review control is CLI-only, the "
                   "cycle's precedent")},
        {"review targets add",
         carve_out("the sweep's own config unit, read by review control on the host alone; review "
                   "control is CLI-only")},
        {"review targets delete",
         carve_out("the sweep's own config unit, read by review control on the host alone; review "
                   "control is CLI-only")},
        {"review mr",
         carve_out("reviews with the host's own models and posts through the host's own gh or "
                   "glab login, on a user's act; review control is CLI-only, the training "
                   "precedent")},
        {"video generate",
         carve_out("runs a diffusion pipeline on the host's own GPU for minutes, on a user's act, "
                   "writing the clip on the host; generating is CLI-only, the training "
                   "precedent")},
        {"voice say",
         carve_out("speaks with a voice model on the host, writing the WAV on the host, on a "
                   "user's act; generating is CLI-only, the training precedent")},
        {"video compose",
         carve_out("plans, speaks and renders scene after scene on the host's own GPU for a long "
                   "while, on a user's act, writing the video and its project on the host; "
                   "generating is CLI-only, the training precedent")},
        {"config set-default-video",
         carve_out("the pointer only video generate reads, which is CLI-only; set on the host "
                   "alone")},
        {"symphonies play",
         carve_out("runs the host's own models, stage by stage, on a user's act; playing is "
                   "CLI-only, the training precedent -- the definitions are served under "
                   "/v1/admin/symphonies*")},
        // --- reads served: the same view, over the admin plane ------------------
        {"task status", served("/v1/admin/tasks/{id}")},
        {"task list", served("/v1/admin/tasks")},
        {"symphonies list", served("/v1/admin/symphonies")},
        {"symphonies show", served("/v1/admin/symphonies/{id}")},
        {"graph path", served("/v1/admin/graph/{id}/path")},
        {"graph explain", served("/v1/admin/graph/{id}/explain")},
        {"graph neighbors", served("/v1/admin/graph/{id}/neighbors")},
        {"graph query", served("/v1/admin/graph/{id}/query")},
        // `--output-format json` prints the route's body byte for byte (55h);
        // without an id, `GET /v1/admin/training/runs?kind=pipeline`'s.
        {"train pipeline status", served("/v1/admin/training/runs/{id}")},
        {"train cycle status", served("/v1/admin/training/cycle")},
        // The replay alone, the very lines attach sends after its first
        // (65c); the live follow is the network door's streamed job.
        {"train pipeline attach", served("/v1/admin/training/pipelines/{id}/events")},
        // --- read-only / interactive ------------------------------------------
        {"chat", read_only()},
        // chat's session opened with a suite (27s); a session surface, as chat
        // is -- the GUI drives it over machine mode, never HTTP.
        {"execute", read_only()},
        {"complete", read_only()},
        {"analyze", read_only()},
        {"agents list", read_only()},
        // Every graph a name reaches (58b), as graph stats is read-only beside
        // its route: GET /v1/admin/graphs serves the entries and
        // /v1/admin/graph/{id}/stats each graph's counts.
        {"graph list", read_only()},
        {"graph stats", read_only()},
        {"graph show", read_only()},
        {"graph report", read_only()},
        {"graph export html", read_only()},
        {"graph export graphml", read_only()},
        {"graph export mermaid", read_only()},
        {"version", read_only()},
        // The machine as this process reads it (32a): one-shot, and the host's own.
        {"system", read_only()},
        // The full-screen shell (32b): an interactive surface, as chat is.
        {"tui", read_only()},
        {"__complete", read_only()},
        {"__machine-schema", read_only()},
        // What may I use (59g): one core, the caller's scope applied on the
        // harness plane; the local verb is unscoped.
        {"__capabilities", harness_served("/v1/harness/capabilities")},
        {"__device-tools",
         carve_out("a device's own tools offered over its driver's pipes (60b): the session "
                   "connection carries them as a tools line, never a REST route")},
        {"__quantize",
         carve_out("a quantization run as a child of models quantize (57i), its progress a "
                   "protocol on this process's own stdout for the apogee that started it")},
        {"config get", read_only()},
        {"config path", read_only()},
        {"mcp list", read_only()},
        {"mcp test", read_only()},
        // The shipped presets (47c): a read of compiled-in data resolved on
        // this machine; `create --from` is `mcp create`'s twin's `from`.
        {"mcp presets", read_only()},
        // The fields an ACP host's Add an Agent takes (56d): a read of this
        // binary's own path and the root it runs under. `acp` itself, its
        // parent and no leaf, is carved out: an ACP agent on this process's
        // own stdio, spawned by an agent host such as Xcode (56a) -- pipes,
        // never a port.
        {"acp registration", read_only()},
        // The review skills (48b): reads of the shipped lenses and the
        // user's own files, beside `task recipes`.
        {"review skills list", read_only()},
        {"review skills show", read_only()},
        {"auth list", read_only()},
        // The paired devices (59a): list and revoke have their twins on the
        // control plane, views only; a pairing code is never minted over
        // HTTP, so pair is carved out.
        {"devices list", served("/v1/admin/devices")},
        {"devices revoke", twin("POST", "/v1/admin/devices/revoke")},
        // What a local admin screen reads (62h): `devices pending`, the
        // parent of this leaf, is served as `GET /v1/admin/pairings`; the
        // cancel's twins are `DELETE /v1/admin/pairings/{id}` and, for
        // `--all`, `DELETE /v1/admin/pairings`. The renames carry both names
        // in the body, as every name on this slice travels.
        {"devices pending cancel", twin("DELETE", "/v1/admin/pairings/{id}")},
        {"devices rename", twin("POST", "/v1/admin/devices/rename")},
        {"devices pair",
         carve_out("a pairing code is a live credential, said only on the server's own terminal "
                   "or to a local front end over pipes")},
        // The owner's mark (62g): made at the server's Mac, never over HTTP --
        // a device administering the server could otherwise mark itself.
        {"devices admin",
         carve_out("the mark is made at the server's Mac, over pipes or at its terminal: the "
                   "admin plane answers this machine only, and a device never marks itself or "
                   "another")},
        // The paired apps (59f): list, scope and revoke have their twins,
        // shaped as the devices' -- a name in the body; pair is carved out
        // as the devices' is, its scope approved on the server's terminal.
        {"apps list", served("/v1/admin/apps")},
        {"apps scope", twin("POST", "/v1/admin/apps/scope")},
        {"apps revoke", twin("POST", "/v1/admin/apps/revoke")},
        {"apps rename", twin("POST", "/v1/admin/apps/rename")},
        // The people (63a): views, add, rename and access, remove -- a
        // person's name in the path, as the ticket's routes take it.
        {"people list", served("/v1/admin/people")},
        {"people add", twin("POST", "/v1/admin/people")},
        {"people rename", twin("PATCH", "/v1/admin/people/{id}")},
        {"people access", twin("PATCH", "/v1/admin/people/{id}")},
        {"people remove", twin("DELETE", "/v1/admin/people/{id}")},
        {"people grants",
         carve_out("a person's own standing answers (63d): a device reads and forgets its own "
                   "person's in their own process through 59d's command door, and the owner "
                   "reads a member's as tools and a count of websites at the server's prompt -- "
                   "the admin token never reads a website of theirs")},
        {"apps pair",
         carve_out("a pairing code or an app's token is a live credential, and its scope is "
                   "approved on the server's own terminal")},
        {"embed query", read_only()},
        {"embed list", read_only()},
        {"embed info", read_only()},
        {"models list", read_only()},
        {"models info", read_only()},
        {"models status", read_only()},
        {"chats list", read_only()},
        {"chats info", read_only()},
        // A saved chat's turns (M27), beside `chats info`; a live served
        // session's messages are `GET /v1/sessions/{id}`'s.
        {"chats show", read_only()},
        {"knowledge query", read_only()},
        {"knowledge list", read_only()},
        {"knowledge info", read_only()},
        {"knowledge export", read_only()},
        {"datasets kits", read_only()},
        // `task recipes` lists them too, the parent of this leaf (40c).
        {"task recipes show", read_only()},
        {"datasets list", read_only()},
        {"datasets info", read_only()},
        {"train versions", read_only()},
        {"train status", read_only()},
        // The shipped and the user's regime specs (42a): reads of the host's
        // own files, beside `datasets kits`.
        {"train regime list", read_only()},
        {"train regime show", read_only()},
        // The named pipeline specs (M30): the config's own entries, read as
        // the regimes are.
        {"train pipeline list", read_only()},
        {"train pipeline show", read_only()},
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
