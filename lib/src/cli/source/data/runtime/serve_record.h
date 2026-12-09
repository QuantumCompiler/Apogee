#pragma once

#include <nlohmann/json.hpp>

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

/// The runtime record (62a): one private file per running `serve`, so any
/// local process -- `serve status`, `check`, the Mac app over pipes -- can
/// find the server and ask it, without having started it.
///
/// **Where.** `<dir of the config file>/servers/<pid>.json`, beside the admin
/// token it names, so it follows `--config` and `--custom` as the token does.
/// The directory is `0700` and made by the first `serve`, never seeded; each
/// record is `0600`, written whole to a temporary file and renamed into
/// place, so a reader never sees half of one.
///
/// **What.** The pid, an instance id, version and channel, the start time,
/// the address, the admin plane's URL and the token's **file** -- never the
/// token, and no field here can hold it -- the config path, the effective
/// flags and the served backends; since 62b the served set's id, the last
/// reload by field name, and whether SIGHUP reloads it; since 62d the
/// background service's label when the service started it (`managed_by`). A reload rewrites
/// the record whole. `"schema": 1`; later items add fields,
/// never rename or remove one.
///
/// **Who reads it.** `serve` writes it once its port is bound and removes it
/// on every stop; `serve status` and `check` read it. Nothing else does: a
/// standalone command never needs a server (the anti-goal), and a read here
/// never creates the directory, never writes and never deletes. A record
/// whose pid is not running is **stale**: the next `serve` and `check --fix`
/// remove it (`sweep_stale`), and a record that does not parse is reported
/// by its file's name and left alone.
namespace apogee::runtime {

inline constexpr int kServeRecordSchema = 1;
inline constexpr std::string_view kServersDirName = "servers";

/// Where a running server is reached.
struct ServeAddress {
    /// `http`, or `https` once the listener speaks TLS (59a).
    std::string scheme = "http";
    /// The bind, as given (`127.0.0.1`, `0.0.0.0`).
    std::string host;
    /// The port actually bound -- `--port 0`'s choice included.
    int port = 0;
    /// `<scheme>://<host>:<port>`, a local process's way in: an any-address
    /// bind is reached on loopback.
    std::string url;
    bool loopback = true;
    /// The TLS pin (`sha256//<base64>`) a local query pins, when `https`.
    std::string pin{};
};

/// The admin plane's location. The token's file, never the token.
struct ServeAdmin {
    std::string url;
    std::string token_file;
};

struct ServeRecord {
    int schema = kServeRecordSchema;
    long pid = 0;
    std::string instance;
    std::string version;
    std::string channel;
    /// UTC, `%Y-%m-%dT%H:%M:%SZ`.
    std::string started;
    ServeAddress address{};
    ServeAdmin admin{};
    std::string config;
    /// The effective values of serve's flags, never the raw argv.
    nlohmann::json flags = nlohmann::json::object();
    std::vector<std::string> served{};
    std::string default_backend{};
    /// The served set's id (62b): a short hash of the config file's text it
    /// was built from. Empty in a record an older server wrote.
    std::string snapshot{};
    /// The last reload's report as field names alone -- `{trigger, at,
    /// applied, needs_restart, held_by_flag, refused}` -- or null before
    /// the first (62b).
    nlohmann::json last_reload = nullptr;
    /// Whether SIGHUP reloads this server (its stderr is not a terminal) or
    /// stops it (62b).
    bool hangup_reloads = false;
    /// The background service's label when launchd started this server
    /// (62d, from `APOGEE_SERVICE`), else empty -- `null` in the document.
    std::string managed_by{};
};

[[nodiscard]] nlohmann::json to_json(const ServeRecord& record);

/// Reads a record's document. Throws std::invalid_argument naming what is
/// missing when it is not one.
[[nodiscard]] ServeRecord record_from_json(const nlohmann::json& document);

/// `<dir of config_path>/servers`.
[[nodiscard]] std::filesystem::path records_dir(const std::filesystem::path& config_path);

/// `<records_dir>/<pid>.json`.
[[nodiscard]] std::filesystem::path record_path(const std::filesystem::path& config_path, long pid);

/// A fresh instance id: 32 hex characters from the platform's random device.
[[nodiscard]] std::string new_instance_id();

/// Writes `record` under `config_path`'s records directory, made `0700` when
/// absent, the file `0600` before its first byte and renamed into place.
/// One file per pid: a file already under this pid's name was left by an
/// earlier process the OS gave the same id, and is replaced. Returns the
/// path, or throws std::runtime_error saying why it could not.
std::filesystem::path write_record(const std::filesystem::path& config_path,
                                   const ServeRecord& record);

/// Removes the record at `path`. False when it could not; absent is done.
bool remove_record(const std::filesystem::path& path) noexcept;

/// A file in the records directory that is not a record.
struct UnreadableRecord {
    std::string file;
    std::string reason;
};

struct RecordsRead {
    /// Each record, with the file it was read from.
    struct Entry {
        ServeRecord record;
        std::filesystem::path file;
    };

    std::vector<Entry> records{};
    std::vector<UnreadableRecord> unreadable{};
    /// Set when the directory exists and cannot be listed: why.
    std::string error{};
};

/// Every `*.json` in `config_path`'s records directory, sorted by pid. No
/// directory is no record; nothing is created, written or deleted, and
/// nothing throws.
[[nodiscard]] RecordsRead read_records(const std::filesystem::path& config_path);

/// Whether a process is running, injected so a test can name the dead.
using ProcessProbe = std::function<bool(long pid)>;

/// The probe a real run uses: `platform::process_running`.
[[nodiscard]] ProcessProbe running_processes();

/// Whether `record`'s pid is not running.
[[nodiscard]] bool is_stale(const ServeRecord& record, const ProcessProbe& running);

/// Removes every record whose pid is not running, sparing every other file
/// -- a live pid's and one that does not parse. Returns the files removed.
std::vector<std::filesystem::path> sweep_stale(const std::filesystem::path& config_path,
                                               const ProcessProbe& running);

/// Holds a written record and removes it when it goes -- on a normal return
/// and on a throw alike.
class ScopedServeRecord {
public:
    explicit ScopedServeRecord(std::filesystem::path path) : path_{std::move(path)} {}

    ~ScopedServeRecord();

    ScopedServeRecord(const ScopedServeRecord&) = delete;
    ScopedServeRecord& operator=(const ScopedServeRecord&) = delete;
    ScopedServeRecord(ScopedServeRecord&&) = delete;
    ScopedServeRecord& operator=(ScopedServeRecord&&) = delete;

    [[nodiscard]] const std::filesystem::path& path() const noexcept {
        return path_;
    }

private:
    std::filesystem::path path_;
};

}  // namespace apogee::runtime
