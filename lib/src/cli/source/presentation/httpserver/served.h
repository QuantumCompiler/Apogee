#pragma once

#include <nlohmann/json.hpp>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "agent/tool.h"
#include "contracts/config.h"
#include "contracts/config_diff.h"
#include "harness/harness.h"
#include "httpserver/handler.h"

/// What a running server serves, and reloading it (62b).
///
/// **A snapshot is the immutable set a request runs under**: the Harness and
/// its providers, the handler's options (the served set, the default, the
/// retrieval, the checker, the rankers), the tool registry, and the config
/// the set was built from as the file held it. A request copies the holder's
/// current snapshot at its start and keeps it to its end, so a turn begun
/// before a reload finishes on what it began with; the next request runs on
/// the new set.
///
/// **A reload is all or nothing.** The holder reads the file, hands it to the
/// builder the composition root gave it (`cli/serve_build`, the one builder
/// startup uses -- `httpserver` builds no provider and dials no server), and
/// swaps the result in under a mutex. A file that would not start the server
/// -- it does not parse, a suite member names nothing, `-m` names a removed
/// backend, nothing is servable -- is refused: the old snapshot keeps
/// serving, and the report says why. Reloads are serialized and coalesced: one
/// asked while another runs waits, then reloads once from the file as it is
/// then -- or, when a reload that started after it was asked has finished,
/// takes that one's report.
///
/// **What a reload cannot apply is said** (`classify`): a field a startup flag
/// holds is `held_by_flag`, naming the flag; a field only a restart applies
/// (the TLS identity's files) is `restart`, with why; everything else is
/// `applied`.
namespace apogee::httpserver {

/// The startup flags that hold a field against the file (62b): where one
/// was given, the diff says so instead of claiming the file applies.
struct HeldFlags {
    /// `-m`: the default backend.
    bool model = false;
    /// `--rag` (or `--rag ""`): `auto_rag`.
    bool rag = false;
    /// `--ignore-timeout`: each backend's `idle_unload_seconds`.
    bool ignore_timeout = false;
    /// `--tls-cert`/`--tls-key`: `serve.tls_cert` and `serve.tls_key`.
    bool tls_files = false;
    /// Every other `serve.*` key a flag set for this run (62c), with the
    /// flag that holds it: `serve.port` -> `--port`.
    std::map<std::string, std::string> serve{};
};

/// How a changed field stands against the running server.
enum class FieldStanding : std::uint8_t {
    /// A reload applies it.
    Applied,
    /// Only a restart applies it.
    Restart,
    /// A startup flag holds it.
    HeldByFlag,
};

struct FieldState {
    harness::FieldChange change{};
    FieldStanding standing = FieldStanding::Applied;
    /// Why a restart is needed.
    std::string why{};
    /// The flag that holds it.
    std::string flag{};
};

/// Each change's standing under `held`.
[[nodiscard]] std::vector<FieldState> classify(const std::vector<harness::FieldChange>& changes,
                                               const HeldFlags& held);

/// What a reload did, field by field.
struct ReloadReport {
    bool reloaded = false;
    /// `cli` (a config verb), `verb` (`serve reload`), `admin` (an admin
    /// write), `route` (`POST /v1/admin/reload`), `signal` (SIGHUP).
    std::string trigger{};
    /// When, UTC (`%Y-%m-%dT%H:%M:%SZ`).
    std::string at{};
    std::vector<FieldState> fields{};
    /// Set when the file would not start the server: why. Nothing changed.
    std::optional<std::string> refused{};

    [[nodiscard]] bool any(FieldStanding standing) const noexcept;
};

/// `{reloaded, trigger, at, applied: [{field, from, to}], needs_restart:
/// [{field, served, on_disk, why}], held_by_flag: [{field, flag}], refused:
/// null | {why}}` -- a secret's values null and `redacted: true`. The one
/// document `serve reload --output-format json` prints and the route returns.
[[nodiscard]] nlohmann::json to_json(const ReloadReport& report);

/// The field names alone, by standing: what the `server.reloaded` event, the
/// operational log line and the stderr notice carry -- never a value.
[[nodiscard]] nlohmann::json field_names(const ReloadReport& report);

/// One MCP server as the snapshot holds it: plain data, so the served read
/// needs no MCP type.
struct ServedMcpServer {
    std::string name{};
    bool enabled = false;
    bool connected = false;
    std::string error{};
    std::size_t tools = 0;
};

/// The set a request runs under. Immutable once published.
struct ServedSnapshot {
    virtual ~ServedSnapshot() = default;

    /// The config as the file held it when this set was built -- before any
    /// flag's override -- which drift is measured from.
    harness::Config file{};
    /// The Harness, its providers registered.
    std::shared_ptr<const harness::Harness> engine{};
    HandlerOptions options{};
    /// Null: no tool is ever offered (`serve` without `--tools`).
    std::shared_ptr<const agent::ToolRegistry> tools{};
    std::vector<ServedMcpServer> mcp{};
    /// The effective flags, as the runtime record states them.
    nlohmann::json flags = nlohmann::json::object();
    /// A short hash of the file's text this set was built from.
    std::string id{};
};

/// The effective snapshot as `GET /v1/admin/served` and `serve status`'s
/// `served` member say it: the backends with their models and kinds, the
/// default and the model roles, the permission levels, the allowed hosts,
/// the MCP servers with their connect state, the tools count and the flags.
/// No secret: a backend says `api_key_set`, never the key.
[[nodiscard]] nlohmann::json served_view(const ServedSnapshot& snapshot);

/// A field of the file not yet applied, or never to be by a reload.
struct DriftEntry {
    FieldState state{};
    /// `unapplied` (a reload would apply it), `restart`, `held_by_flag`.
    [[nodiscard]] std::string_view status() const noexcept;
};

/// `{field, served, on_disk, status, why?, flag?, redacted?}`.
[[nodiscard]] nlohmann::json to_json(const DriftEntry& entry);

/// A file the server would not start on (62b): the builder throws it, and a
/// reload is refused with its words.
class ReloadRefused : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class SnapshotHolder {
public:
    /// Builds a snapshot from the file's config, given the snapshot it
    /// replaces (null at startup) to carry over what did not change. Throws
    /// `ReloadRefused` (or `harness::ConfigError`) when the file would not
    /// start the server.
    using Builder = std::function<std::shared_ptr<const ServedSnapshot>(
        const harness::Config& file, const std::shared_ptr<const ServedSnapshot>& previous)>;

    /// A holder that never reloads: `initial` is served for good (tests, and
    /// a handler made the old way).
    explicit SnapshotHolder(std::shared_ptr<const ServedSnapshot> initial);

    /// A server's holder: `initial` is what startup built from `config_path`
    /// with `build`, under `held`.
    SnapshotHolder(std::shared_ptr<const ServedSnapshot> initial, std::filesystem::path config_path,
                   Builder build, HeldFlags held);

    SnapshotHolder(const SnapshotHolder&) = delete;
    SnapshotHolder& operator=(const SnapshotHolder&) = delete;
    SnapshotHolder(SnapshotHolder&&) = delete;
    SnapshotHolder& operator=(SnapshotHolder&&) = delete;
    ~SnapshotHolder() = default;

    /// The snapshot a request starting now runs under.
    [[nodiscard]] std::shared_ptr<const ServedSnapshot> current() const;

    /// Whether this holder reloads at all.
    [[nodiscard]] bool reloads() const noexcept {
        return static_cast<bool>(build_);
    }

    /// Reloads from the file as it is now. Never throws: a refusal is in the
    /// report, and the old snapshot keeps serving.
    ReloadReport reload(std::string_view trigger);

    /// The last reload's report, if any ran.
    [[nodiscard]] std::optional<ReloadReport> last() const;

    /// The file as it is now against what is served: each field a reload
    /// would apply (`unapplied`), each a flag holds, and each only a restart
    /// applies -- the latter two measured from the config the server started
    /// on too, since no reload ever moves one. Empty when the file cannot be read
    /// (`error` says why) or matches.
    [[nodiscard]] std::vector<DriftEntry> drift(std::string* error = nullptr) const;

    /// `drift` given the file's config, for a caller that already read it.
    [[nodiscard]] std::vector<DriftEntry> drift_against(const harness::Config& file) const;

    /// Called after every reload, refused or not, with its report -- under
    /// no lock of the holder's.
    void on_reloaded(std::function<void(const ReloadReport&)> listener);

    [[nodiscard]] const HeldFlags& held() const noexcept {
        return held_;
    }

private:
    mutable std::mutex mutex_;
    std::shared_ptr<const ServedSnapshot> current_;
    /// The file at startup: what the restart-only fields are measured from.
    harness::Config startup_file_;
    std::filesystem::path config_path_;
    Builder build_;
    HeldFlags held_;

    std::mutex reload_mutex_;
    std::atomic<std::uint64_t> asked_{0};
    std::uint64_t started_ = 0;
    std::optional<ReloadReport> last_;
    std::function<void(const ReloadReport&)> listener_;
};

/// The `GET /v1/admin/served` body: `{served, matches_file, drift}`.
[[nodiscard]] nlohmann::json served_document(const SnapshotHolder& holder);

/// A short hash of `text` (the first 16 hex characters of its SHA-256): a
/// snapshot's `id`, and what the runtime record names it by.
[[nodiscard]] std::string snapshot_id(std::string_view text);

}  // namespace apogee::httpserver
