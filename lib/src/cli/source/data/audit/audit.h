#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/// The audit log (62f): who changed, approved or used what, and when.
///
/// **What it is.** An append-only record, one JSON line per act, in one
/// private file per UTC day -- `audit/audit-YYYY-MM-DD.jsonl`, `0600` in a
/// `0700` directory -- of the time, the **actor**, the **door** and
/// **action**, the **target** and the **outcome**, refusals included. It is
/// kept `audit.keep_days` days (90 by default): the first write of a new day
/// removes the day files older than that and records the prune itself. No
/// daemon or timer runs.
///
/// **What it never holds** (CLAUDE.md -> Secrets are unleakable by
/// construction): request contents or a secret. An `AuditEntry` is a view --
/// it has no field for a prompt, a message, a tool's arguments, a command's
/// arguments, a file path, a config value outside an allow-list, a key, a
/// token, a pairing code or a query string -- and it is the only thing
/// serialized. A refusal is recorded by its error **type**, never its message,
/// which can echo the request. Every field is mended to UTF-8 and bounded to
/// 256 bytes as it is written, since names reach it from the wire.
///
/// **Who writes it.** Whatever the composition roots point at `record`: the
/// config editor's observer (every config change, `config_key_diff`), the
/// auth verbs, the device and app registry, `serve`'s mux (admin writes, gate
/// refusals, every inference and gated request) and the permission gate on a
/// served request. With the recorder not opened -- tests, and any library
/// caller -- `record` does nothing.
///
/// **A write never fails the act it records** (the anti-goal): `record` never
/// throws; a failure is said once per process through the report callback
/// (stderr and the operational log) and `check` shows the directory.
///
/// **Not tamper-proof, and said so**: no verb or route edits or deletes a
/// line, but the OS account that owns the install can.
namespace apogee::audit {

/// An entry's shape version: the shape only grows (63a's `person` next).
inline constexpr int kEntryVersion = 1;
/// The most bytes any one field keeps, after mending.
inline constexpr std::size_t kFieldBound = 256;
/// How many entries `read` returns by default.
inline constexpr std::size_t kDefaultLimit = 200;

// The actor kinds.
inline constexpr std::string_view kLocal = "local";
inline constexpr std::string_view kAdmin = "admin";
inline constexpr std::string_view kDevice = "device";
inline constexpr std::string_view kApp = "app";
inline constexpr std::string_view kAnonymous = "anonymous";
inline constexpr std::string_view kUnknown = "unknown";

// The doors.
inline constexpr std::string_view kDoorCli = "cli";
inline constexpr std::string_view kDoorAdmin = "admin";
inline constexpr std::string_view kDoorInference = "inference";
inline constexpr std::string_view kDoorHarness = "harness";
inline constexpr std::string_view kDoorCommand = "command";
inline constexpr std::string_view kDoorTask = "task";

// The outcomes.
inline constexpr std::string_view kOk = "ok";
inline constexpr std::string_view kRefused = "refused";
inline constexpr std::string_view kError = "error";

/// Who acted.
struct Actor {
    /// `local`, `admin`, `device`, `app`, `anonymous` or `unknown`; empty
    /// takes the current scope's actor (`in_scope`), and is written
    /// `unknown` when none is open.
    std::string kind{};
    /// A device's or app's registry name; empty otherwise.
    std::string name{};
    /// An app's device.
    std::string device{};
    /// A local actor's OS account.
    std::string user{};
    /// A local actor's channel: `terminal`, `pipe` or `machine`.
    std::string via{};
    /// An HTTP actor's peer: the socket's own address, never a header.
    std::string peer{};
    /// The task the act ran inside, by id.
    std::string task{};
    /// The person who acted (63a): a member's id, or `owner` for the owner's
    /// account, the admin token and the owner's devices and apps; empty for
    /// an anonymous or unknown caller.
    std::string person{};
    /// The person's name at that moment, when known.
    std::string person_name{};
};

/// A backend's reported usage on an inference request.
struct Tokens {
    std::int64_t prompt = 0;
    std::int64_t completion = 0;
    /// Estimated, where the backend reported none.
    bool estimated = false;
};

/// One act. Names and outcomes only (above).
struct AuditEntry {
    int v = kEntryVersion;
    /// UTC with milliseconds; `record` stamps it when empty.
    std::string time{};
    Actor actor{};
    /// `cli`, `admin`, `inference`, `harness`, `command` or `task`.
    std::string door{};
    /// The command's words without arguments (`config set-permission`), or
    /// the method and route pattern (`PUT /v1/admin/permissions/{tool}`).
    std::string action{};
    /// What it touched, by name: key paths, a backend, a tool, a device.
    std::vector<std::string> target{};
    /// Allow-listed values only: a permission's level, an allowed host, a
    /// role pointer, `keep_days`, a provider type.
    std::map<std::string, std::string> detail{};
    /// `ok`, `refused` or `error`.
    std::string outcome{kOk};
    /// The HTTP status, over HTTP.
    std::optional<int> status{};
    /// The error's type -- `authentication_error`, `permission_denied` --
    /// never its message.
    std::string reason{};
    /// The backend that served an inference request, and its session.
    std::string backend{};
    std::string session{};
    std::optional<Tokens> tokens{};
    /// Identical refusals collapsed into this one entry (more than 1 only
    /// then).
    std::int64_t count = 1;
};

/// The entry as its line's object: every string mended and bounded, empty
/// fields left out.
[[nodiscard]] nlohmann::json to_json(const AuditEntry& entry);

/// `text` as valid UTF-8 cut to at most `kFieldBound` bytes on a character
/// boundary.
[[nodiscard]] std::string bounded(std::string_view text);

// ---- Whose act it is ---------------------------------------------------------

/// The context a recording made beneath it reads: the actor, the door and the
/// action.
struct Scope {
    Actor actor{};
    std::string door{};
    std::string action{};
    /// When set, an entry a recording beneath this scope would write -- a
    /// config change made by an admin route -- is handed here instead, so the
    /// request records one entry for its one act.
    std::function<void(const AuditEntry&)> absorb{};
};

/// The process's scope: the actor and action of the command this process
/// runs (the CLI root's), read wherever no request scope is open.
void set_process_scope(Scope scope);

/// The scope a recording made now reads: this thread's innermost
/// `ScopedActor`, else the process's.
[[nodiscard]] Scope current_scope();

/// A served request's scope, on this thread, for its lifetime (nested: the
/// innermost wins).
class ScopedActor {
public:
    explicit ScopedActor(Scope scope);
    ~ScopedActor();
    ScopedActor(const ScopedActor&) = delete;
    ScopedActor& operator=(const ScopedActor&) = delete;
    ScopedActor(ScopedActor&&) = delete;
    ScopedActor& operator=(ScopedActor&&) = delete;

private:
    Scope scope_;
    const Scope* outer_ = nullptr;
};

// ---- The recorder ------------------------------------------------------------

struct RecorderOptions {
    using Clock = std::function<std::chrono::system_clock::time_point()>;
    /// The audit directory (`harness::audit_dir()`).
    std::filesystem::path dir{};
    int keep_days = 90;
    /// When set, asked for the keep at each prune instead of `keep_days` --
    /// the root reads `audit.keep_days` from the config only when a new day
    /// needs it, never on every command.
    std::function<int()> keep_source{};
    /// Null reads the system clock.
    Clock clock{};
    /// Told once per process, the first time a write fails, with why.
    std::function<void(const std::string&)> report{};
    /// How long identical refusals from one peer on one route collapse.
    std::chrono::seconds collapse_window{60};
};

/// Starts recording to `options.dir`: what `record` writes from now on. A
/// second call replaces the first (a test's home, a reloaded `keep_days`).
void open(RecorderOptions options);

/// Stops recording, writing any collapsed refusals still counted.
void close() noexcept;

/// Whether a recorder is open.
[[nodiscard]] bool enabled() noexcept;

/// The open recorder's directory and keep, or empty.
[[nodiscard]] std::filesystem::path directory();
[[nodiscard]] int keep_days() noexcept;

/// Sets the keep the next prune applies (a config change to
/// `audit.keep_days`, read when the recorder opened).
void set_keep_days(int days) noexcept;

/// Appends `entry` to today's file. Never throws; a failure is reported once
/// per process and the act goes on. On the first write of a new UTC day,
/// removes the day files older than `keep_days` first and records that as
/// `audit prune`. A refusal identical to one recorded within the collapse
/// window (same peer, door, action and reason) is counted, not written, and
/// said as one entry with its `count` when the window has passed or the
/// recorder closes.
void record(AuditEntry entry) noexcept;

/// `entry` with the current scope's actor, door and action filled where it
/// leaves them empty.
[[nodiscard]] AuditEntry in_scope(AuditEntry entry);

/// Whether the last write failed, and why (`check`'s row): empty when every
/// write since the recorder opened landed.
[[nodiscard]] std::string last_failure();

// ---- Config changes ----------------------------------------------------------

/// What a config edit changed: the dotted key paths, and the allow-listed
/// values.
struct ConfigChange {
    std::vector<std::string> paths{};
    std::map<std::string, std::string> detail{};
};

/// The key paths that differ between two config texts (either format), at
/// most three levels deep -- a named entry stops at its name
/// (`backends.<name>`, `mcp_servers.<name>`), a list at its key
/// (`tools.allowed_hosts`) -- in the file's order. Values reach `detail` only
/// from the allow-list: a permission's level (`level` when one changed),
/// the allowed hosts added and removed, the role pointers under `models`, and
/// `audit.keep_days`. A text that does not parse changes nothing it can name.
[[nodiscard]] ConfigChange config_key_diff(std::string_view before, std::string_view after);

/// The entry a config edit is recorded as, in the current scope: the changed
/// paths as its target, `ok` -- or, when it did not land, `error` with the
/// refusal's type.
[[nodiscard]] AuditEntry config_entry(std::string_view before, std::string_view after, bool landed,
                                      std::string_view reason);

/// Records `entry` in the current scope (`in_scope`): handed to the scope's
/// `absorb` when it has one -- so a request records one entry for its one
/// act -- else written. A registry write is recorded this way.
void record_in_scope(AuditEntry entry) noexcept;

/// Records a config edit: handed to the current scope's `absorb` when it has
/// one (one entry per request), else written. An edit that changed nothing
/// and landed is not recorded.
void record_config_edit(std::string_view before, std::string_view after, bool landed,
                        std::string_view reason) noexcept;

// ---- Reading -------------------------------------------------------------------

struct Filter {
    std::optional<std::chrono::system_clock::time_point> since{};
    std::optional<std::chrono::system_clock::time_point> until{};
    /// `KIND` or `KIND:NAME`.
    std::string actor{};
    std::string door{};
    /// The action begins with this.
    std::string action{};
    /// One of the target's names, exactly.
    std::string target{};
    std::string outcome{};
    std::size_t limit = kDefaultLimit;
};

/// A filter as words -- `audit list`'s flags and `GET /v1/admin/audit`'s
/// query parameters, the same names -- before they are read.
struct FilterWords {
    std::string since{};
    std::string until{};
    std::string actor{};
    std::string door{};
    std::string action{};
    std::string target{};
    std::string outcome{};
    std::string limit{};
};

/// `words` read into a filter, `now` the base of a duration -- or nullopt
/// with `error` naming the word that is not one: an outcome that is not
/// `ok`, `refused` or `error`, a door not in the six, a limit that is not a
/// whole number from 1, a time that is no `WHEN`.
[[nodiscard]] std::optional<Filter> make_filter(const FilterWords& words,
                                                std::chrono::system_clock::time_point now,
                                                std::string& error);

/// The outcomes and the doors, as their words, for help and completion.
[[nodiscard]] const std::vector<std::string>& outcome_words();
[[nodiscard]] const std::vector<std::string>& door_words();

/// What `read` found: the `audit list` document's facts.
struct ReadResult {
    /// Newest first, each a line's object as written.
    std::vector<nlohmann::json> entries{};
    /// Lines that did not parse, skipped and counted -- never rewritten.
    std::int64_t skipped = 0;
    /// More matched than `limit`.
    bool truncated = false;
    /// The oldest and newest day file kept, `YYYY-MM-DD`; empty with none.
    std::string oldest{};
    std::string newest{};
};

/// Reads `dir`'s day files under `filter`. A missing directory is an empty
/// log.
[[nodiscard]] ReadResult read(const std::filesystem::path& dir, const Filter& filter);

/// The `audit list` document: `{entries, keep_days, oldest, newest, skipped,
/// truncated}` -- one shape for the verb and `GET /v1/admin/audit`.
[[nodiscard]] nlohmann::json document(const ReadResult& result, int keep_days);

/// `WHEN` as a time: a date (`2026-12-01`, from its UTC midnight), a full
/// UTC timestamp, or a duration back from `now` (`7d`, `12h`, `30m`). Empty
/// with `error` saying why.
[[nodiscard]] std::optional<std::chrono::system_clock::time_point> parse_when(
    std::string_view text, std::chrono::system_clock::time_point now, std::string& error);

/// The day files under `dir`, oldest first, as `YYYY-MM-DD`.
[[nodiscard]] std::vector<std::string> day_files(const std::filesystem::path& dir);

/// The day file's name for `day` (`YYYY-MM-DD`).
[[nodiscard]] std::string day_file_name(std::string_view day);

/// `when`'s UTC day, `YYYY-MM-DD`.
[[nodiscard]] std::string utc_day(std::chrono::system_clock::time_point when);

/// `when` as an entry's time: UTC with milliseconds.
[[nodiscard]] std::string entry_time(std::chrono::system_clock::time_point when);

}  // namespace apogee::audit
