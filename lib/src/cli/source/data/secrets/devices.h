#pragma once

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "secrets/app_scope.h"

/// The device registry (59a): the person's paired devices, and the one
/// pairing waiting to be traded for a token.
///
/// A `0600` JSON file beside the config (`devices.json`, following
/// `--config`, where the admin token and the credential store live), written
/// only through `harness::write_file_atomically(…, /*private_mode=*/true)`
/// while holding an advisory lock beside it (`devices.json.lock`), since
/// `apogee devices pair` and a running `serve` write the same file. It is
/// read fresh whenever the file changed (its time and size), so a revocation
/// made by another process applies at the next request.
///
/// **Hashes only, by construction.** A device token is handed back once, by
/// the exchange that mints it, and the registry keeps its SHA-256 alone; the
/// pairing code and the QR secret likewise. The record types holding the
/// hashes are private to `devices.cpp`. What this header hands out is
/// `DeviceView` -- name, kind, paired, last seen -- which structurally has no
/// hash, so no listing, route, event or log line can carry one.
///
/// Nothing reads it but `devices` and `serve`: chat, complete and the rest
/// of standalone Apogee never need it, and it does not exist until the
/// person pairs a device.
namespace apogee::secrets {

inline constexpr std::string_view kDevicesFileName = "devices.json";
/// 2 since 63c: an app scope in an earlier file that names `write` is read
/// as `write` plus `shell`, the shell `write` granted before the split.
inline constexpr int kDevicesVersion = 2;
/// A device token's prefix, so a leaked one is recognisable.
inline constexpr std::string_view kDeviceTokenPrefix = "apd_";
/// An app token's prefix (59f), beside a device's: an app pairs into the
/// same registry as a row of kind `app`, and its token opens only that row.
inline constexpr std::string_view kAppTokenPrefix = "apa_";
/// The device an app runs on when it runs on the server itself.
inline constexpr std::string_view kThisMachine = "this machine";
/// The longest device name, in bytes, cut on a character boundary.
inline constexpr std::size_t kDeviceNameLimit = 64;
/// How long a pairing code waits, and how many wrong proofs burn it.
inline constexpr std::chrono::minutes kPairingLifetime{10};
inline constexpr int kPairingAttempts = 5;
/// How often a device's `last_seen` reaches the file, at most.
inline constexpr std::chrono::seconds kLastSeenWriteInterval{60};

/// Everything a listing, response or event may carry about a device. No
/// token or hash, by design.
struct DeviceView {
    std::string name{};
    /// `device` unless the device said what it is (`phone`, `desktop`).
    std::string kind{};
    /// RFC 3339 UTC.
    std::string paired_at{};
    /// RFC 3339 UTC; the pairing's own time until it is first seen.
    std::string last_seen{};
    /// An app's (59f): the device it runs on, by name, or `this machine`.
    /// Empty for a device.
    std::string device{};
    /// An app's approved scope; absent for a device, which keeps the whole
    /// harness.
    std::optional<AppScope> scope{};
    /// What the app asked for at its exchange, recorded beside its scope and
    /// never applied; absent when it asked for nothing.
    std::optional<AppScope> requested{};
    /// Whether the owner marked this device to administer the server through
    /// the command door (62g): `devices admin NAME on`, made at the server's
    /// Mac. Never an app's; a file with no field reads false.
    bool admin = false;
    /// RFC 3339 UTC, when the mark was made; empty when unmarked.
    std::string admin_since{};
    /// The row's stable id (62h): 8 hex characters, minted at the first locked
    /// write that sees the row, kept through a rename. Empty for a row a 59a
    /// or 59f registry holds until then. Records that refer to a row (a served
    /// session's owner, a task's `started_by`) use it.
    std::string id{};
    /// The row's former names, oldest first (62h): a record written by name
    /// before ids still resolves through one, and no other row may take one.
    std::vector<std::string> aliases{};
    /// The person the row is bound to (63a): a member's id (`p_…`), or empty
    /// for the owner's -- a 59a or 59f row has none, and is the owner's. Set
    /// at pairing and never changed.
    std::string person{};
    /// Filled where the people registry is read (the gate, the listings):
    /// the person's name at that moment, and whether anything of theirs is
    /// kept (false for a Limited guest). Never stored in this registry.
    std::string person_name{};
    bool keeps = true;
    /// A member's cloud grant, its limit and their files root (63c), filled
    /// with `person_name` where the registry is read: what the meter holds
    /// the credential to. Empty for the owner's. Never stored here.
    Allowance allowance{};

    /// Whether the row is a paired app (59f).
    [[nodiscard]] bool is_app() const noexcept {
        return kind == kAppKind;
    }
};

/// A pending pairing's states (62h): `waiting` for its code, or how it
/// ended -- `redeemed`, `cancelled`, `expired` or `burned` (its last attempt
/// failed). An ended row is kept until its original expiry, so a screen that
/// opened on it sees how it ended, then pruned at the next locked write.
inline constexpr std::string_view kPairingWaiting = "waiting";
inline constexpr std::string_view kPairingRedeemed = "redeemed";
inline constexpr std::string_view kPairingCancelled = "cancelled";
inline constexpr std::string_view kPairingExpired = "expired";
inline constexpr std::string_view kPairingBurned = "burned";

/// A pending pairing, as a listing may say it (59a; its id, times, state and
/// outcome since 62h). **No code, secret or hash**: the code and the QR
/// secret reach only the stdout of the `pair` that minted them, and this
/// view has no field for either, or for their hashes.
struct PendingView {
    /// 8 random hex characters, not derived from the code (62h).
    std::string id{};
    /// The name the operator gave, or empty for the device's own.
    std::string name{};
    /// RFC 3339 UTC.
    std::string created_at{};
    std::string expires_at{};
    int attempts_left = 0;
    /// `device`, or `app` for an app's pairing (59f).
    std::string kind{};
    /// An app's pairing: the device it will run on; empty for a device's.
    std::string device{};
    /// An app's pairing: the scope approved; absent for a device's.
    std::optional<AppScope> scope{};
    /// One of the states above, as of the read: a waiting row past its
    /// expiry reads `expired`.
    std::string state{};
    /// The row's name once `redeemed`, else empty.
    std::string paired_as{};
    /// The person the row it mints is bound to (63a): empty for the owner.
    std::string person{};
};

/// What a cancel came to (62h).
enum class CancelOutcome {
    Cancelled,
    /// No pending row has the id.
    NotFound,
    /// The row was redeemed: what it paired is revoked, never cancelled.
    Redeemed,
    /// The row had already ended (cancelled, expired, burned).
    Ended,
};

struct CancelResult {
    CancelOutcome outcome = CancelOutcome::NotFound;
    /// The row as it now stands (its view; nothing on NotFound).
    PendingView pairing{};
};

/// What a rename came to (62h).
enum class RenameOutcome {
    Renamed,
    /// The new name is the row's own, exactly: nothing written.
    Unchanged,
    /// No row of any kind is named so.
    NotFound,
    /// The row named is of the other kind (a device for `apps rename`).
    WrongKind,
    /// The new name is empty once mended, or `this machine`.
    Invalid,
    /// Another row holds the name, or held it (`holder`).
    Taken,
};

struct RenameResult {
    RenameOutcome outcome = RenameOutcome::NotFound;
    /// The row as it now stands (or as found, on a refusal of it).
    DeviceView row{};
    /// Its name before.
    std::string from{};
    /// The row that holds the name asked for, on `Taken`.
    std::string holder{};
    /// A device's apps that now name it (renamed with it, in the same write).
    std::vector<std::string> apps{};
};

/// What one exchange attempt came to.
struct RedeemResult {
    bool paired = false;
    /// The device as stored, on success.
    DeviceView device{};
    /// Why not, in a sentence, on refusal.
    std::string refusal{};
    /// The token minted, on success -- said once, by the exchange.
    std::string token{};
};

/// What a device or an app offers at the exchange (59f).
struct RedeemOffer {
    std::string name{};
    std::string kind{};
    /// An app's `requested_scope`: recorded, never applied.
    std::optional<AppScope> requested{};
};

/// What `set_admin` came to (62g).
struct AdminMark {
    /// A row is named so (case ignored).
    bool found = false;
    /// The row is an app's: never marked, and nothing written.
    bool app = false;
    /// The row is a member's device (63a): never marked, nothing written.
    bool member = false;
    /// The mark moved: false when it already stood as asked.
    bool changed = false;
    /// The device as it now stands.
    DeviceView device{};
};

/// Mints the token the exchange hands back: an app's when `app`.
using TokenMinter = std::function<std::string(bool app)>;

/// What a revoke took (59f): the row, and the apps recorded on a revoked
/// device, by name.
struct RevokeResult {
    bool removed = false;
    std::vector<std::string> apps{};
};

/// Whether the device's proof was made from `verifier` -- the SHA-256 (hex)
/// of the code or secret the registry holds. The caller owns the proof's
/// shape (`httpserver/device_auth.h`); the registry never sees a code.
using ProofCheck = std::function<bool(std::string_view verifier)>;

using Clock = std::function<std::chrono::system_clock::time_point()>;

/// `<dir of config_path>/devices.json`.
[[nodiscard]] std::filesystem::path devices_path(const std::filesystem::path& config_path);

/// A typed code as the registry hashes it: upper-cased, dashes and spaces
/// dropped, and Crockford base32's look-alikes read as it reads them (`O` as
/// `0`, `I` and `L` as `1`).
[[nodiscard]] std::string normalize_pairing_code(std::string_view code);

/// The verifier of `code`: the SHA-256, lower-case hex, of its normal form.
[[nodiscard]] std::string pairing_verifier(std::string_view code);

/// A device name as stored: mended to UTF-8, control characters dropped,
/// trimmed, cut to `kDeviceNameLimit` bytes on a character boundary; empty
/// when nothing is left.
[[nodiscard]] std::string clean_device_name(std::string_view name);

/// One write to the registry (62f), told to the observer: what happened
/// (`pairing minted`, `pairing exchanged`, `pairing refused`, `paired`,
/// `scope changed`, `revoked`), the row's kind, and the names it touched --
/// never a code, a secret, a token or a hash.
struct RegistryChange {
    std::string act{};
    /// The row's or the pending pairing's id, when the act has one (62h).
    std::string id{};
    /// `device` or `app`.
    std::string kind{};
    std::vector<std::string> names{};
    /// The person a pairing binds the row to (63a), by id; empty for the
    /// owner's.
    std::string person{};
    bool ok = true;
    /// Why a refused act was refused, as a word: `wrong_code`, `expired`.
    std::string reason{};
};

/// Watches every registry write (62f): the composition roots point it at the
/// audit, so `secrets/` never links it. With none set, nothing changes. It
/// is called under the registry's lock, so it must not call back into one.
using RegistryObserver = std::function<void(const RegistryChange&)>;

/// Sets the process's one observer (empty clears it); returns the one it
/// replaced.
RegistryObserver set_registry_observer(RegistryObserver observer);

/// How a record refers to `row` (62h): `app:<id>` or `device:<id>`, or the
/// name in the id's place for a row not yet given one. A served session's
/// owner and a task's `started_by` are written so.
[[nodiscard]] std::string record_owner(const DeviceView& row);

/// Whether the record `owner` (`app:...` or `device:...`) is `row`'s: its
/// kind's prefix, then its id, its name or a former one (case ignored) --
/// so a record written by name before ids, or before a rename, still
/// resolves, and a rename never orphans a session or a task.
[[nodiscard]] bool owns_record(std::string_view owner, const DeviceView& row);

class DeviceRegistry {
public:
    /// `clock` stands in for the system clock in tests.
    explicit DeviceRegistry(std::filesystem::path path, Clock clock = {});

    /// Every paired device, in pairing order.
    [[nodiscard]] std::vector<DeviceView> list() const;

    /// The pairing waiting, unexpired, or nullopt.
    [[nodiscard]] std::optional<PendingView> pending() const;

    /// Every pending row kept (62h): the one waiting and those ended within
    /// their lifetime, in minting order. A read: no file is made.
    [[nodiscard]] std::vector<PendingView> pairings() const;

    /// Withdraws the waiting pairing `id` (62h): `cancelled`, both hashes
    /// dropped in the same locked write, so the exchange then refuses its
    /// code exactly as it refuses one never minted. Throws as `begin_pairing`
    /// does.
    CancelResult cancel_pending(std::string_view id);

    /// Withdraws every waiting pairing; returns them, as they now stand.
    std::vector<PendingView> cancel_all_pending();

    /// Renames the row `from` (case ignored) of `kind` (`device` or `app`) to
    /// `to`, mended and bounded as a name at pairing is (62h): unique ignoring
    /// case across every row's name and former names, never `this machine`.
    /// A device's apps, and a waiting app pairing on it, name it anew in the
    /// same locked write. The token, the id and the mark are unchanged; the
    /// old name is kept as a former one. Throws as `begin_pairing` does.
    RenameResult rename(std::string_view from, std::string_view to, std::string_view kind);

    /// Begins a pairing that `code` (typed) or `secret` (the QR's) can
    /// complete, replacing any pairing still waiting: one code is live at a
    /// time (a pairing still waiting is `cancelled`, 62h). `name` is the
    /// operator's name for the device, or empty to take the device's own. An
    /// empty `secret` mints no QR secret (62h: `--no-qr`), and only the code
    /// completes it. Returns the pending row's view. Throws std::runtime_error
    /// when the file cannot be read (a corrupt registry is never overwritten),
    /// locked or written, or when `name` is already a paired device's.
    PendingView begin_pairing(std::string_view code, std::string_view secret, std::string_view name,
                              std::string_view person = {});

    /// The exchange: when `proves` accepts the waiting pairing's code or
    /// secret, the pairing is used up and a device is stored under `token`'s
    /// hash -- named as the operator said, else `offered_name` cleaned and
    /// made unique (" (2)"), else `device` -- with `offered_kind` when it is
    /// a word. A wrong proof burns one attempt, and the last burns the code.
    /// An expired, used or absent pairing is refused. Throws as
    /// `begin_pairing` does when the file cannot be read or written.
    [[nodiscard]] RedeemResult redeem(const ProofCheck& proves, std::string_view offered_name,
                                      std::string_view offered_kind, std::string_view token);

    /// The exchange (59f), the token minted for the waiting pairing's kind:
    /// an app's pairing mints an app row named as the operator said, on the
    /// device and with the scope approved, its offered `requested` scope
    /// recorded beside it. A device's is `redeem` above.
    [[nodiscard]] RedeemResult redeem(const ProofCheck& proves, const RedeemOffer& offer,
                                      const TokenMinter& mint);

    /// Begins an app's pairing (59f): as `begin_pairing`, the row it mints
    /// of kind `app`, named `name` (required, unique across the registry
    /// ignoring case), on `device`, with `scope`.
    PendingView begin_app_pairing(std::string_view code, std::string_view secret,
                                  std::string_view name, std::string_view device,
                                  const AppScope& scope, std::string_view person = {});

    /// Stores an app under `token`'s hash directly (`apps pair
    /// --print-token`). Throws std::runtime_error when `name` is empty or
    /// already any row's (case ignored), and as `begin_pairing` does.
    [[nodiscard]] DeviceView add_app(std::string_view name, std::string_view device,
                                     const AppScope& scope, std::string_view token,
                                     std::string_view person = {});

    /// Replaces the app `name`'s scope whole. False when no app is named so.
    bool set_scope(std::string_view name, const AppScope& scope);

    /// Stores a device under `token`'s hash directly, with no exchange
    /// (`devices pair --print-token`), named `name` made unique. Returns the
    /// device. Throws as `begin_pairing` does.
    [[nodiscard]] DeviceView add(std::string_view name, std::string_view kind,
                                 std::string_view token, std::string_view person = {});

    /// The device `token` belongs to, or nullopt -- compared in constant
    /// time against every stored hash. Marks it seen, written to the file at
    /// most once per `kLastSeenWriteInterval`. A registry that cannot be read
    /// admits nobody.
    [[nodiscard]] std::optional<DeviceView> authenticate(std::string_view token);

    /// Marks (`on`) or unmarks the device `name` (case ignored) as one that
    /// may administer the server through the command door (62g), under the
    /// registry's lock. An app's row and an unknown name write nothing and
    /// say which (`AdminMark`); a mark already standing as asked writes
    /// nothing either. Throws as `begin_pairing` does.
    AdminMark set_admin(std::string_view name, bool on);

    /// Removes the device named `name` (case ignored). False when there is
    /// none. Throws as `begin_pairing` does.
    bool revoke(std::string_view name);

    /// Removes the row named `name` (case ignored) and, for a device, every
    /// app recorded on it, in the same locked write (59f).
    RevokeResult revoke_named(std::string_view name);

    /// Removes every row bound to the person `person` (63a) -- their
    /// devices, their apps and any waiting pairing for them -- in one locked
    /// write; returns the rows' names, devices first. Throws as
    /// `begin_pairing` does.
    std::vector<std::string> revoke_person(std::string_view person);

    /// Why the last read treated the registry as empty, or empty.
    [[nodiscard]] std::string warning() const;

    [[nodiscard]] const std::filesystem::path& path() const noexcept {
        return path_;
    }

    DeviceRegistry(const DeviceRegistry&) = delete;
    DeviceRegistry& operator=(const DeviceRegistry&) = delete;
    DeviceRegistry(DeviceRegistry&&) = delete;
    DeviceRegistry& operator=(DeviceRegistry&&) = delete;
    ~DeviceRegistry();

    /// The file as read: defined in `devices.cpp`, where the records that
    /// hold the hashes live, and nowhere else.
    struct State;

private:
    [[nodiscard]] std::chrono::system_clock::time_point now() const;
    /// The file as it is now, re-read when it changed. Caller holds mutex_.
    const State& current() const;
    /// Re-reads under the file lock, applies `change`, writes. Caller holds
    /// mutex_.
    template <typename Change>
    auto mutate(Change&& change);

    std::filesystem::path path_;
    Clock clock_;
    mutable std::mutex mutex_;
    mutable std::unique_ptr<State> state_;
    /// When each device's `last_seen` last reached the file, by name.
    std::map<std::string, std::chrono::system_clock::time_point> seen_written_;
    /// When each device was last seen, by name, written or not.
    std::map<std::string, std::chrono::system_clock::time_point> seen_;
};

}  // namespace apogee::secrets
