#include "secrets/devices.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <random>
#include <sstream>
#include <stdexcept>
#include <utility>

#include "contracts/config_edit.h"
#include "contracts/sha256.h"
#include "contracts/suggested_command.h"
#include "contracts/utf8.h"
#include "platform/file_lock.h"

namespace apogee::secrets {

/// One paired device as stored. PRIVATE to this file: nothing outside it
/// can name a type that carries a token's hash.
struct StoredDevice {
    std::string name{};
    std::string kind{};
    std::string paired_at{};
    std::string last_seen{};
    std::string token_sha256{};
    /// An app's (59f): its device, its scope, what it asked for.
    std::string device{};
    std::optional<AppScope> scope{};
    std::optional<AppScope> requested{};
    /// The owner's mark (62g): a device's alone.
    bool admin = false;
    std::string admin_since{};
    /// The stable id and the former names (62h).
    std::string id{};
    std::vector<std::string> aliases{};
    /// The person it is bound to (63a); empty for the owner's.
    std::string person{};
};

/// A pending pairing, as stored (59a; a list of rows with ids and states
/// since 62h). Private for the same reason: a waiting row holds the code's
/// and the QR secret's hashes, dropped the moment it ends.
struct StoredPending {
    std::string id{};
    std::string code_sha256{};
    std::string secret_sha256{};
    std::string name{};
    std::int64_t created_unix = 0;
    std::int64_t expires_unix = 0;
    int attempts_left = 0;
    /// An app's pairing (59f): its kind, device and approved scope.
    std::string kind{};
    std::string device{};
    std::optional<AppScope> scope{};
    /// `waiting` or how it ended, and what it paired as (62h).
    std::string state{};
    std::string paired_as{};
    /// The person the row it mints is bound to (63a).
    std::string person{};
};

struct DeviceRegistry::State {
    std::vector<StoredDevice> devices;
    /// Every pending row kept, in minting order (62h).
    std::vector<StoredPending> pairings;
    bool exists = false;
    bool ok = true;
    std::string warning;
    /// What the file was when this was read: re-read when either moves.
    std::filesystem::file_time_type written{};
    std::uintmax_t size = 0;
};

namespace {

constexpr std::chrono::milliseconds kLockWait{10000};
constexpr std::string_view kDefaultKind = "device";
constexpr std::string_view kDefaultName = "device";
constexpr std::size_t kKindLimit = 32;
/// A row keeps this many former names, the newest (62h).
constexpr std::size_t kAliasLimit = 16;
constexpr std::size_t kIdLength = 8;

std::string utc_text(std::chrono::system_clock::time_point when) {
    const std::time_t time = std::chrono::system_clock::to_time_t(when);
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &time);
#else
    gmtime_r(&time, &utc);
#endif
    std::ostringstream out;
    out << std::put_time(&utc, "%Y-%m-%dT%H:%M:%SZ");
    return out.str();
}

std::int64_t unix_seconds(std::chrono::system_clock::time_point when) {
    return std::chrono::duration_cast<std::chrono::seconds>(when.time_since_epoch()).count();
}

std::string lower_ascii(std::string_view text) {
    std::string out{text};
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

bool same_name(std::string_view lhs, std::string_view rhs) {
    return lower_ascii(lhs) == lower_ascii(rhs);
}

bool constant_time_equal(std::string_view lhs, std::string_view rhs) noexcept {
    if (lhs.size() != rhs.size()) {
        return false;
    }
    unsigned char difference = 0;
    for (std::size_t i = 0; i < lhs.size(); ++i) {
        difference = static_cast<unsigned char>(
            difference | static_cast<unsigned char>(static_cast<unsigned char>(lhs[i]) ^
                                                    static_cast<unsigned char>(rhs[i])));
    }
    return difference == 0;
}

std::string clean_kind(std::string_view kind) {
    // `app` is a kind the registry gives (59f), never one a device claims.
    if (kind.empty() || kind.size() > kKindLimit || kind == kAppKind) {
        return std::string{kDefaultKind};
    }
    for (const char c : kind) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) {
            return std::string{kDefaultKind};
        }
    }
    return std::string{kind};
}

DeviceView view_of(const StoredDevice& device) {
    return DeviceView{.name = device.name,
                      .kind = device.kind,
                      .paired_at = device.paired_at,
                      .last_seen = device.last_seen.empty() ? device.paired_at : device.last_seen,
                      .device = device.device,
                      .scope = device.scope,
                      .requested = device.requested,
                      .admin = device.admin,
                      .admin_since = device.admin_since,
                      .id = device.id,
                      .aliases = device.aliases,
                      .person = device.person};
}

/// 8 random hex characters (62h). Not a secret -- an id a listing shows and a
/// cancel takes -- so the standard generator serves, and never the code's
/// bytes: an id says nothing of the code it stands beside.
std::string random_id() {
    static std::mutex mutex;
    static std::mt19937_64 generator{std::random_device{}()};
    const std::lock_guard lock{mutex};
    constexpr std::string_view kHex = "0123456789abcdef";
    std::string out;
    for (std::size_t i = 0; i < kIdLength; ++i) {
        out += kHex[static_cast<std::size_t>(generator() % kHex.size())];
    }
    return out;
}

/// An id no row and no pending pairing of `state` holds.
std::string new_id(const DeviceRegistry::State& state) {
    for (;;) {
        std::string id = random_id();
        const bool row = std::any_of(state.devices.begin(), state.devices.end(),
                                     [&](const StoredDevice& d) { return d.id == id; });
        const bool pairing = std::any_of(state.pairings.begin(), state.pairings.end(),
                                         [&](const StoredPending& p) { return p.id == id; });
        if (!row && !pairing) {
            return id;
        }
    }
}

/// Gives every row a 59a or 59f registry holds its id, at the first locked
/// write that sees it (62h).
void mint_ids(DeviceRegistry::State& state) {
    for (StoredDevice& device : state.devices) {
        if (device.id.empty()) {
            device.id = new_id(state);
        }
    }
}

/// Drops an ended row's hashes: nothing can complete it again.
void end_pairing(StoredPending& pairing, std::string_view state) {
    pairing.state = std::string{state};
    pairing.code_sha256.clear();
    pairing.secret_sha256.clear();
}

/// A pending row's state as of `now`: a waiting one past its expiry is
/// expired, and one with no attempt left burned.
std::string state_at(const StoredPending& pairing, std::int64_t now) {
    if (pairing.state != kPairingWaiting) {
        return pairing.state;
    }
    if (pairing.attempts_left <= 0) {
        return std::string{kPairingBurned};
    }
    if (pairing.expires_unix <= now) {
        return std::string{kPairingExpired};
    }
    return pairing.state;
}

/// Removes every pending row whose original expiry has passed, whatever its
/// state (62h): an ended row is kept until then so a screen sees how it
/// ended.
void prune_pairings(DeviceRegistry::State& state, std::int64_t now) {
    std::erase_if(state.pairings,
                  [&](const StoredPending& pairing) { return pairing.expires_unix <= now; });
}

/// The row still waiting for its code, if any -- expired or not.
StoredPending* waiting_row(DeviceRegistry::State& state) {
    for (auto it = state.pairings.rbegin(); it != state.pairings.rend(); ++it) {
        if (it->state == kPairingWaiting) {
            return &*it;
        }
    }
    return nullptr;
}

bool is_app_row(const StoredDevice& device) {
    return device.kind == kAppKind;
}

bool name_taken(const std::vector<StoredDevice>& devices, std::string_view name) {
    return std::any_of(devices.begin(), devices.end(),
                       [&](const StoredDevice& device) { return same_name(device.name, name); });
}

/// `name`, or `name (2)`, `name (3)`, … -- the first no device has.
std::string unique_name(const std::vector<StoredDevice>& devices, std::string name) {
    if (name.empty()) {
        name = std::string{kDefaultName};
    }
    if (!name_taken(devices, name)) {
        return name;
    }
    for (int n = 2;; ++n) {
        const std::string suffix = " (" + std::to_string(n) + ")";
        std::string base = name;
        // The suffix fits within the limit too, cut on a character boundary.
        while (base.size() + suffix.size() > kDeviceNameLimit && !base.empty()) {
            base.pop_back();
            while (!base.empty() && (static_cast<unsigned char>(base.back()) & 0xC0U) == 0x80U) {
                base.pop_back();
            }
            if (!base.empty() && static_cast<unsigned char>(base.back()) >= 0xC0U) {
                base.pop_back();
            }
        }
        std::string candidate = base + suffix;
        if (!name_taken(devices, candidate)) {
            return candidate;
        }
    }
}

std::unique_ptr<DeviceRegistry::State> read_state(const std::filesystem::path& path) {
    auto state = std::make_unique<DeviceRegistry::State>();
    std::error_code code;
    if (!std::filesystem::exists(path, code)) {
        return state;
    }
    state->exists = true;
    state->written = std::filesystem::last_write_time(path, code);
    state->size = std::filesystem::file_size(path, code);
    std::ifstream in{path, std::ios::binary};
    if (!in) {
        state->ok = false;
        state->warning = "the device registry at " + path.string() + " could not be read";
        return state;
    }
    std::stringstream buffer;
    buffer << in.rdbuf();
    const nlohmann::json root = nlohmann::json::parse(buffer.str(), nullptr, false);
    const auto devices = root.is_object() ? root.find("devices") : root.end();
    if (root.is_discarded() || !root.is_object() || devices == root.end() || !devices->is_array()) {
        state->ok = false;
        state->warning = "the device registry at " + path.string() +
                         " is not the expected JSON; treating it as empty -- no device is "
                         "admitted, and nothing is overwritten until it is repaired or removed";
        return state;
    }
    // A file written before 63c split `shell` from `write`: an app scope
    // naming `write` then granted the shell, so it still does (ADR 0006).
    const auto version_field = root.find("version");
    const bool before_shell = !(version_field != root.end() && version_field->is_number_integer() &&
                                version_field->get<int>() >= 2);
    const auto keep_shell = [before_shell](AppScope scope) {
        if (before_shell && std::ranges::find(scope.tools, "write") != scope.tools.end() &&
            std::ranges::find(scope.tools, "shell") == scope.tools.end()) {
            scope.tools.emplace_back("shell");
        }
        return scope;
    };
    for (const nlohmann::json& entry : *devices) {
        if (!entry.is_object() || !entry.contains("token_sha256") ||
            !entry["token_sha256"].is_string() || !entry.contains("name") ||
            !entry["name"].is_string()) {
            continue;
        }
        StoredDevice device{.name = entry["name"].get<std::string>(),
                            .kind = entry.value("kind", std::string{kDefaultKind}),
                            .paired_at = entry.value("paired_at", std::string{}),
                            .last_seen = entry.value("last_seen", std::string{}),
                            .token_sha256 = entry["token_sha256"].get<std::string>()};
        // The stable id and former names (62h); an older row has neither.
        device.id = entry.value("id", std::string{});
        // Bound to a person (63a): absent is the owner's. A value that is
        // not a string is kept as unreadable, so the row fails closed.
        if (const auto person = entry.find("person"); person != entry.end()) {
            device.person = person->is_string() ? person->get<std::string>() : std::string{"?"};
        }
        if (const auto aliases = entry.find("aliases");
            aliases != entry.end() && aliases->is_array()) {
            for (const nlohmann::json& alias : *aliases) {
                if (alias.is_string()) {
                    device.aliases.push_back(alias.get<std::string>());
                }
            }
        }
        if (device.kind == kAppKind) {
            device.device = entry.value("device", std::string{});
            device.scope =
                keep_shell(app_scope_from_json(entry.value("scope", nlohmann::json::object())));
            if (const auto asked = entry.find("requested"); asked != entry.end()) {
                device.requested = app_scope_from_json(*asked);
            }
        } else if (const auto mark = entry.find("admin");
                   mark != entry.end() && mark->is_boolean()) {
            // An older file has no field: unmarked (62g).
            device.admin = mark->get<bool>();
            if (device.admin) {
                device.admin_since = entry.value("admin_since", std::string{});
            }
        }
        state->devices.push_back(std::move(device));
    }
    const auto read_pending = [&keep_shell](const nlohmann::json& entry) {
        StoredPending pending{.id = entry.value("id", std::string{}),
                              .code_sha256 = entry.value("code_sha256", std::string{}),
                              .secret_sha256 = entry.value("secret_sha256", std::string{}),
                              .name = entry.value("name", std::string{}),
                              .created_unix = entry.value("created_unix", std::int64_t{0}),
                              .expires_unix = entry.value("expires_unix", std::int64_t{0}),
                              .attempts_left = entry.value("attempts_left", 0),
                              .kind = entry.value("kind", std::string{kDefaultKind}),
                              .device = entry.value("device", std::string{}),
                              .scope = std::nullopt,
                              .state = entry.value("state", std::string{kPairingWaiting}),
                              .paired_as = entry.value("paired_as", std::string{}),
                              .person = entry.value("person", std::string{})};
        if (pending.kind == kAppKind) {
            pending.scope =
                keep_shell(app_scope_from_json(entry.value("scope", nlohmann::json::object())));
        }
        return pending;
    };
    if (const auto rows = root.find("pairings"); rows != root.end() && rows->is_array()) {
        for (const nlohmann::json& entry : *rows) {
            if (entry.is_object() && entry.contains("id") && entry["id"].is_string()) {
                state->pairings.push_back(read_pending(entry));
            }
        }
    } else if (const auto pending = root.find("pending");
               pending != root.end() && pending->is_object()) {
        // A 59a/59f registry's one waiting pairing (62h): a waiting row, its
        // id fixed by its expiry -- never by its code -- so two reads before
        // the first write name it alike.
        StoredPending legacy = read_pending(*pending);
        std::ostringstream id;
        id << std::hex << std::setw(static_cast<int>(kIdLength)) << std::setfill('0')
           << (static_cast<std::uint64_t>(legacy.expires_unix) & 0xFFFFFFFFULL);
        legacy.id = id.str();
        legacy.state = std::string{kPairingWaiting};
        legacy.created_unix =
            legacy.expires_unix -
            std::chrono::duration_cast<std::chrono::seconds>(kPairingLifetime).count();
        state->pairings.push_back(std::move(legacy));
    }
    return state;
}

void write_state(const std::filesystem::path& path, const DeviceRegistry::State& state) {
    nlohmann::json devices = nlohmann::json::array();
    for (const StoredDevice& device : state.devices) {
        nlohmann::json row{{"name", device.name},
                           {"kind", device.kind},
                           {"paired_at", device.paired_at},
                           {"last_seen", device.last_seen},
                           {"token_sha256", device.token_sha256}};
        if (!device.id.empty()) {
            row["id"] = device.id;
        }
        if (!device.aliases.empty()) {
            row["aliases"] = device.aliases;
        }
        if (!device.person.empty()) {
            // Written only when bound, so an owner's registry is byte for
            // byte what 62h wrote (63a).
            row["person"] = device.person;
        }
        if (is_app_row(device)) {
            row["device"] = device.device;
            row["scope"] = app_scope_to_json(device.scope.value_or(AppScope{}));
            if (device.requested.has_value()) {
                row["requested"] = app_scope_to_json(*device.requested);
            }
        } else if (device.admin) {
            // Written only when marked, so an unmarked registry is byte for
            // byte what 59a wrote (62g).
            row["admin"] = true;
            row["admin_since"] = device.admin_since;
        }
        devices.push_back(std::move(row));
    }
    nlohmann::json root{{"version", kDevicesVersion}, {"devices", devices}};
    if (!state.pairings.empty()) {
        // Every pending row kept (62h); a waiting row's hashes, an ended
        // row's dropped.
        nlohmann::json pairings = nlohmann::json::array();
        for (const StoredPending& pending : state.pairings) {
            nlohmann::json row{
                {"id", pending.id},
                {"state", pending.state},
                {"code_sha256", pending.code_sha256},
                {"secret_sha256", pending.secret_sha256},
                {"name", pending.name},
                {"created_unix", pending.created_unix},
                {"expires_unix", pending.expires_unix},
                {"attempts_left", pending.attempts_left},
                {"kind", pending.kind.empty() ? std::string{kDefaultKind} : pending.kind}};
            if (pending.kind == kAppKind) {
                row["device"] = pending.device;
                row["scope"] = app_scope_to_json(pending.scope.value_or(AppScope{}));
            }
            if (!pending.paired_as.empty()) {
                row["paired_as"] = pending.paired_as;
            }
            if (!pending.person.empty()) {
                row["person"] = pending.person;
            }
            pairings.push_back(std::move(row));
        }
        root["pairings"] = std::move(pairings);
    }
    std::error_code code;
    std::filesystem::create_directories(path.parent_path(), code);
    // 0600 on the temporary file before its first byte: a hash of a live
    // credential is never on disk under the umask's mode.
    harness::write_file_atomically(
        path, root.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) + "\n",
        /*private_mode=*/true);
}

}  // namespace

std::filesystem::path devices_path(const std::filesystem::path& config_path) {
    return config_path.parent_path() / std::string{kDevicesFileName};
}

std::string normalize_pairing_code(std::string_view code) {
    std::string out;
    for (const char raw : code) {
        if (raw == '-' || raw == ' ') {
            continue;
        }
        char c = static_cast<char>(std::toupper(static_cast<unsigned char>(raw)));
        if (c == 'O') {
            c = '0';
        } else if (c == 'I' || c == 'L') {
            c = '1';
        }
        out += c;
    }
    return out;
}

std::string pairing_verifier(std::string_view code) {
    return models::sha256_hex(normalize_pairing_code(code));
}

std::string clean_device_name(std::string_view name) {
    const std::string mended = harness::valid_utf8(name);
    std::string kept;
    for (const char c : mended) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte < 0x20U || byte == 0x7FU) {
            kept += ' ';
            continue;
        }
        kept += c;
    }
    const std::size_t first = kept.find_first_not_of(' ');
    if (first == std::string::npos) {
        return {};
    }
    kept = kept.substr(first, kept.find_last_not_of(' ') - first + 1);
    if (kept.size() > kDeviceNameLimit) {
        std::size_t cut = kDeviceNameLimit;
        // Back up to the start of the character the limit falls inside.
        while (cut > 0 && (static_cast<unsigned char>(kept[cut]) & 0xC0U) == 0x80U) {
            --cut;
        }
        kept.resize(cut);
        while (!kept.empty() && kept.back() == ' ') {
            kept.pop_back();
        }
    }
    return kept;
}

DeviceRegistry::DeviceRegistry(std::filesystem::path path, Clock clock)
    : path_{std::move(path)}, clock_{std::move(clock)} {}

DeviceRegistry::~DeviceRegistry() = default;

std::chrono::system_clock::time_point DeviceRegistry::now() const {
    return clock_ ? clock_() : std::chrono::system_clock::now();
}

const DeviceRegistry::State& DeviceRegistry::current() const {
    std::error_code code;
    const bool exists = std::filesystem::exists(path_, code);
    if (state_ != nullptr && state_->exists == exists) {
        if (!exists) {
            return *state_;
        }
        const auto written = std::filesystem::last_write_time(path_, code);
        const auto size = std::filesystem::file_size(path_, code);
        if (!code && written == state_->written && size == state_->size) {
            return *state_;
        }
    }
    state_ = read_state(path_);
    return *state_;
}

template <typename Change>
auto DeviceRegistry::mutate(Change&& change) {
    std::filesystem::path lock_path = path_;
    lock_path += ".lock";
    std::error_code code;
    std::filesystem::create_directories(path_.parent_path(), code);
    platform::FileLock::Refusal refusal;
    const std::optional<platform::FileLock> lock =
        platform::FileLock::acquire(lock_path, kLockWait, refusal);
    if (!lock.has_value()) {
        throw std::runtime_error("cannot lock the device registry at " + path_.string() + " -- " +
                                 refusal.error + "; nothing was changed");
    }
    std::unique_ptr<State> fresh = read_state(path_);
    if (!fresh->ok) {
        // Never clobber a registry that could not be read.
        state_ = std::move(fresh);
        throw std::runtime_error(state_->warning);
    }
    // Every row its id (62h), before the change sees the rows.
    mint_ids(*fresh);
    auto result = std::forward<Change>(change)(*fresh);
    mint_ids(*fresh);
    prune_pairings(*fresh, unix_seconds(now()));
    try {
        write_state(path_, *fresh);
    } catch (const harness::ConfigEditError& e) {
        state_.reset();
        throw std::runtime_error(std::string{"could not write the device registry: "} + e.what());
    }
    state_.reset();  // the next read sees what was written
    return result;
}

std::vector<DeviceView> DeviceRegistry::list() const {
    const std::lock_guard<std::mutex> guard{mutex_};
    const State& state = current();
    std::vector<DeviceView> out;
    out.reserve(state.devices.size());
    for (const StoredDevice& device : state.devices) {
        DeviceView view = view_of(device);
        // Seen by this process since its last write: the fresher time.
        if (const auto seen = seen_.find(device.name); seen != seen_.end()) {
            view.last_seen = utc_text(seen->second);
        }
        out.push_back(std::move(view));
    }
    return out;
}

namespace {

PendingView pending_view_of(const StoredPending& pending, std::int64_t now) {
    const auto when = [](std::int64_t unix) {
        return utc_text(std::chrono::system_clock::time_point{std::chrono::seconds{unix}});
    };
    return PendingView{.id = pending.id,
                       .name = pending.name,
                       .created_at = pending.created_unix > 0 ? when(pending.created_unix) : "",
                       .expires_at = when(pending.expires_unix),
                       .attempts_left = std::max(0, pending.attempts_left),
                       .kind = pending.kind.empty() ? std::string{kDefaultKind} : pending.kind,
                       .device = pending.kind == kAppKind ? pending.device : std::string{},
                       .scope = pending.kind == kAppKind ? pending.scope : std::nullopt,
                       .state = state_at(pending, now),
                       .paired_as = pending.paired_as,
                       .person = pending.person};
}

}  // namespace

std::optional<PendingView> DeviceRegistry::pending() const {
    const std::lock_guard<std::mutex> guard{mutex_};
    const State& state = current();
    const std::int64_t at = unix_seconds(now());
    for (auto it = state.pairings.rbegin(); it != state.pairings.rend(); ++it) {
        if (state_at(*it, at) == kPairingWaiting) {
            return pending_view_of(*it, at);
        }
    }
    return std::nullopt;
}

std::vector<PendingView> DeviceRegistry::pairings() const {
    const std::lock_guard<std::mutex> guard{mutex_};
    const State& state = current();
    const std::int64_t at = unix_seconds(now());
    std::vector<PendingView> out;
    out.reserve(state.pairings.size());
    for (const StoredPending& pending : state.pairings) {
        out.push_back(pending_view_of(pending, at));
    }
    return out;
}

namespace {

/// A device's row kind in what the observer is told (62f).
constexpr std::string_view kDeviceKind = "device";

std::mutex& registry_observer_mutex() {
    static std::mutex mutex;
    return mutex;
}

RegistryObserver& registry_observer_slot() {
    static RegistryObserver observer;
    return observer;
}

/// Tells the observer, if one is set; never throws.
void tell(const RegistryChange& change) noexcept {
    try {
        RegistryObserver observer;
        {
            const std::lock_guard lock{registry_observer_mutex()};
            observer = registry_observer_slot();
        }
        if (observer) {
            observer(change);
        }
    } catch (...) {  // NOLINT(bugprone-empty-catch): watching a write never fails it
    }
}

}  // namespace

RegistryObserver set_registry_observer(RegistryObserver observer) {
    const std::lock_guard lock{registry_observer_mutex()};
    RegistryObserver previous = std::move(registry_observer_slot());
    registry_observer_slot() = std::move(observer);
    return previous;
}

namespace {

/// One code live at a time (59a): a pairing still waiting ends `cancelled`
/// when another is minted (62h).
void cancel_waiting(DeviceRegistry::State& state) {
    for (StoredPending& pending : state.pairings) {
        if (pending.state == kPairingWaiting) {
            end_pairing(pending, kPairingCancelled);
        }
    }
}

/// The verifier of a QR secret, or empty when none was minted (62h).
std::string secret_verifier(std::string_view secret) {
    return secret.empty() ? std::string{} : pairing_verifier(secret);
}

}  // namespace

PendingView DeviceRegistry::begin_pairing(std::string_view code, std::string_view secret,
                                          std::string_view name, std::string_view person) {
    const std::lock_guard<std::mutex> guard{mutex_};
    const std::string cleaned = clean_device_name(name);
    const auto created = unix_seconds(now());
    const auto expires = unix_seconds(now() + kPairingLifetime);
    PendingView minted = mutate([&](State& state) {
        if (!cleaned.empty() && name_taken(state.devices, cleaned)) {
            throw std::runtime_error("a device named '" + cleaned +
                                     "' is already paired -- revoke it first, or give another "
                                     "--name");
        }
        cancel_waiting(state);
        StoredPending row{.id = new_id(state),
                          .code_sha256 = pairing_verifier(code),
                          .secret_sha256 = secret_verifier(secret),
                          .name = cleaned,
                          .created_unix = created,
                          .expires_unix = expires,
                          .attempts_left = kPairingAttempts,
                          .kind = std::string{kDefaultKind},
                          .state = std::string{kPairingWaiting},
                          .person = std::string{person}};
        PendingView view = pending_view_of(row, created);
        state.pairings.push_back(std::move(row));
        return view;
    });
    tell(RegistryChange{
        .act = "pairing minted",
        .id = minted.id,
        .kind = std::string{kDeviceKind},
        .names = cleaned.empty() ? std::vector<std::string>{} : std::vector<std::string>{cleaned},
        .person = std::string{person}});
    return minted;
}

RedeemResult DeviceRegistry::redeem(const ProofCheck& proves, std::string_view offered_name,
                                    std::string_view offered_kind, std::string_view token) {
    return redeem(proves,
                  RedeemOffer{.name = std::string{offered_name}, .kind = std::string{offered_kind}},
                  [&](bool /*app*/) { return std::string{token}; });
}

RedeemResult DeviceRegistry::redeem(const ProofCheck& proves, const RedeemOffer& offer,
                                    const TokenMinter& mint) {
    const std::lock_guard<std::mutex> guard{mutex_};
    const std::int64_t at = unix_seconds(now());
    const std::string stamp = utc_text(now());
    const std::string no_pairing = "no pairing is waiting -- run '" + harness::printed_program() +
                                   " devices pair' on the server first";
    if (const State& seen = current(); !seen.ok) {
        return RedeemResult{.refusal = seen.warning};
    } else if (std::none_of(seen.pairings.begin(), seen.pairings.end(),
                            [](const StoredPending& p) { return p.state == kPairingWaiting; })) {
        // Nothing to burn: a probe writes nothing, and makes no file.
        return RedeemResult{.refusal = no_pairing};
    }
    std::string pending_kind{kDeviceKind};
    std::string pending_name;
    std::string pending_id;
    RedeemResult redeemed = mutate([&](State& state) {
        RedeemResult result;
        StoredPending* waiting = waiting_row(state);
        if (waiting == nullptr) {
            result.refusal = no_pairing;
            return result;
        }
        pending_kind = waiting->kind == kAppKind ? std::string{kAppKind} : std::string{kDeviceKind};
        pending_name = waiting->name;
        pending_id = waiting->id;
        if (waiting->expires_unix <= at || waiting->attempts_left <= 0) {
            end_pairing(*waiting, waiting->attempts_left <= 0 ? kPairingBurned : kPairingExpired);
            result.refusal = "the pairing code has expired -- run '" + harness::printed_program() +
                             " devices pair' again";
            return result;
        }
        const StoredPending pending = *waiting;
        const bool proven = (!pending.code_sha256.empty() && proves(pending.code_sha256)) ||
                            (!pending.secret_sha256.empty() && proves(pending.secret_sha256));
        if (!proven) {
            waiting->attempts_left -= 1;
            if (waiting->attempts_left <= 0) {
                end_pairing(*waiting, kPairingBurned);
                result.refusal =
                    "the pairing proof does not match, and that was the last try: the code is "
                    "burned -- run '" +
                    harness::printed_program() + " devices pair' again";
            } else {
                result.refusal = "the pairing proof does not match (" +
                                 std::to_string(waiting->attempts_left) + " tries left)";
            }
            return result;
        }
        // Used once: the row is kept, redeemed, its hashes dropped (62h).
        end_pairing(*waiting, kPairingRedeemed);
        const bool app = pending.kind == kAppKind;
        result.token = mint(app);
        StoredDevice device{.token_sha256 = models::sha256_hex(result.token)};
        device.id = new_id(state);
        device.paired_at = stamp;
        device.last_seen = stamp;
        // The person the operator bound the pairing to (63a).
        device.person = pending.person;
        if (app) {
            // The operator named the app at pairing; its name is never the
            // app's own offer, and its scope never what it asked for.
            device.name = unique_name(state.devices, pending.name);
            device.kind = std::string{kAppKind};
            device.device = pending.device;
            device.scope = pending.scope.value_or(AppScope{});
            device.requested = offer.requested;
        } else {
            const std::string chosen =
                pending.name.empty() ? clean_device_name(offer.name) : pending.name;
            device.name = unique_name(state.devices, chosen);
            device.kind = clean_kind(offer.kind);
        }
        result.paired = true;
        result.device = view_of(device);
        waiting->paired_as = device.name;
        state.devices.push_back(std::move(device));
        return result;
    });
    if (redeemed.paired) {
        tell(RegistryChange{.act = "pairing exchanged",
                            .id = pending_id,
                            .kind = pending_kind,
                            .names = {redeemed.device.name}});
    } else {
        const bool expired = redeemed.refusal.find("expired") != std::string::npos;
        tell(RegistryChange{.act = "pairing refused",
                            .id = pending_id,
                            .kind = pending_kind,
                            .names = pending_name.empty() ? std::vector<std::string>{}
                                                          : std::vector<std::string>{pending_name},
                            .ok = false,
                            .reason = expired ? "expired" : "wrong_code"});
    }
    return redeemed;
}

PendingView DeviceRegistry::begin_app_pairing(std::string_view code, std::string_view secret,
                                              std::string_view name, std::string_view device,
                                              const AppScope& scope, std::string_view person) {
    const std::lock_guard<std::mutex> guard{mutex_};
    const std::string cleaned = clean_device_name(name);
    const std::string on = clean_device_name(device);
    const auto created = unix_seconds(now());
    const auto expires = unix_seconds(now() + kPairingLifetime);
    if (cleaned.empty()) {
        throw std::runtime_error("an app needs a name -- give --name");
    }
    PendingView minted = mutate([&](State& state) {
        if (name_taken(state.devices, cleaned)) {
            throw std::runtime_error("'" + cleaned +
                                     "' is already paired -- revoke it first, or give another "
                                     "--name");
        }
        cancel_waiting(state);
        StoredPending row{.id = new_id(state),
                          .code_sha256 = pairing_verifier(code),
                          .secret_sha256 = secret_verifier(secret),
                          .name = cleaned,
                          .created_unix = created,
                          .expires_unix = expires,
                          .attempts_left = kPairingAttempts,
                          .kind = std::string{kAppKind},
                          .device = on,
                          .scope = scope,
                          .state = std::string{kPairingWaiting},
                          .person = std::string{person}};
        PendingView view = pending_view_of(row, created);
        state.pairings.push_back(std::move(row));
        return view;
    });
    tell(RegistryChange{.act = "pairing minted",
                        .id = minted.id,
                        .kind = std::string{kAppKind},
                        .names = {cleaned},
                        .person = std::string{person}});
    return minted;
}

DeviceView DeviceRegistry::add_app(std::string_view name, std::string_view device,
                                   const AppScope& scope, std::string_view token,
                                   std::string_view person) {
    const std::lock_guard<std::mutex> guard{mutex_};
    const std::string stamp = utc_text(now());
    const std::string cleaned = clean_device_name(name);
    const std::string on = clean_device_name(device);
    if (cleaned.empty()) {
        throw std::runtime_error("an app needs a name -- give --name");
    }
    DeviceView added = mutate([&](State& state) {
        if (name_taken(state.devices, cleaned)) {
            throw std::runtime_error("'" + cleaned +
                                     "' is already paired -- revoke it first, or give another "
                                     "--name");
        }
        StoredDevice row{.name = cleaned,
                         .kind = std::string{kAppKind},
                         .paired_at = stamp,
                         .last_seen = stamp,
                         .token_sha256 = models::sha256_hex(token),
                         .device = on,
                         .scope = scope,
                         .id = new_id(state),
                         .person = std::string{person}};
        DeviceView view = view_of(row);
        state.devices.push_back(std::move(row));
        return view;
    });
    tell(RegistryChange{.act = "paired",
                        .kind = std::string{kAppKind},
                        .names = {added.name},
                        .person = std::string{person}});
    return added;
}

bool DeviceRegistry::set_scope(std::string_view name, const AppScope& scope) {
    const std::lock_guard<std::mutex> guard{mutex_};
    std::string changed;
    const bool found = mutate([&](State& state) {
        for (StoredDevice& device : state.devices) {
            if (is_app_row(device) && same_name(device.name, name)) {
                device.scope = scope;
                changed = device.name;
                return true;
            }
        }
        return false;
    });
    if (found) {
        tell(RegistryChange{
            .act = "scope changed", .kind = std::string{kAppKind}, .names = {changed}});
    }
    return found;
}

DeviceView DeviceRegistry::add(std::string_view name, std::string_view kind, std::string_view token,
                               std::string_view person) {
    const std::lock_guard<std::mutex> guard{mutex_};
    const std::string stamp = utc_text(now());
    const std::string cleaned = clean_device_name(name);
    DeviceView added = mutate([&](State& state) {
        StoredDevice device{.name = unique_name(state.devices, cleaned),
                            .kind = clean_kind(kind),
                            .paired_at = stamp,
                            .last_seen = stamp,
                            .token_sha256 = models::sha256_hex(token),
                            .id = new_id(state),
                            .person = std::string{person}};
        DeviceView view = view_of(device);
        state.devices.push_back(std::move(device));
        return view;
    });
    tell(RegistryChange{.act = "paired",
                        .kind = std::string{kDeviceKind},
                        .names = {added.name},
                        .person = std::string{person}});
    return added;
}

std::optional<DeviceView> DeviceRegistry::authenticate(std::string_view token) {
    const bool app_token = token.starts_with(kAppTokenPrefix);
    if (token.empty() || (!app_token && !token.starts_with(kDeviceTokenPrefix))) {
        return std::nullopt;
    }
    const std::string hash = models::sha256_hex(token);
    const std::lock_guard<std::mutex> guard{mutex_};
    const State& state = current();
    if (!state.ok) {
        return std::nullopt;  // fail closed
    }
    const StoredDevice* match = nullptr;
    for (const StoredDevice& device : state.devices) {
        // Every hash compared, whatever matched: the time says nothing.
        if (constant_time_equal(device.token_sha256, hash) && match == nullptr) {
            match = &device;
        }
    }
    // A token opens only a row of its own kind (59f): an `apa_` token an
    // app, an `apd_` token a device.
    if (match == nullptr || is_app_row(*match) != app_token) {
        return std::nullopt;
    }
    DeviceView view = view_of(*match);
    const auto at = now();
    seen_[view.name] = at;
    view.last_seen = utc_text(at);
    const auto written = seen_written_.find(view.name);
    if (written == seen_written_.end() || at - written->second >= kLastSeenWriteInterval) {
        seen_written_[view.name] = at;
        const std::string name = view.name;
        const std::string stamp = view.last_seen;
        try {
            mutate([&](State& fresh) {
                for (StoredDevice& device : fresh.devices) {
                    if (device.name == name) {
                        device.last_seen = stamp;
                    }
                }
                return 0;
            });
        } catch (const std::runtime_error&) {
            // A last-seen time is a courtesy: a write that fails never
            // refuses a device the registry admitted.
        }
    }
    return view;
}

AdminMark DeviceRegistry::set_admin(std::string_view name, bool on) {
    const std::lock_guard<std::mutex> guard{mutex_};
    const std::string stamp = utc_text(now());
    AdminMark mark;
    {
        // An app or an unknown name writes nothing: read, never locked.
        const State& state = current();
        const auto row =
            std::find_if(state.devices.begin(), state.devices.end(),
                         [&](const StoredDevice& d) { return same_name(d.name, name); });
        if (row == state.devices.end()) {
            return mark;
        }
        mark.found = true;
        mark.app = is_app_row(*row);
        mark.member = !row->person.empty();
        mark.device = view_of(*row);
        if (mark.app || (mark.member && on) || row->admin == on) {
            return mark;
        }
    }
    mark = mutate([&](State& state) {
        AdminMark made;
        for (StoredDevice& device : state.devices) {
            if (!same_name(device.name, name)) {
                continue;
            }
            made.found = true;
            made.app = is_app_row(device);
            made.member = !device.person.empty();
            if (!made.app && !(made.member && on) && device.admin != on) {
                device.admin = on;
                device.admin_since = on ? stamp : std::string{};
                made.changed = true;
            }
            made.device = view_of(device);
        }
        return made;
    });
    if (mark.changed) {
        tell(RegistryChange{.act = on ? "admin on" : "admin off",
                            .kind = std::string{kDeviceKind},
                            .names = {mark.device.name}});
    }
    return mark;
}

bool DeviceRegistry::revoke(std::string_view name) {
    return revoke_named(name).removed;
}

RevokeResult DeviceRegistry::revoke_named(std::string_view name) {
    const std::lock_guard<std::mutex> guard{mutex_};
    std::string taken_kind;
    std::string taken_name;
    RevokeResult result = mutate([&](State& state) {
        RevokeResult taken;
        const auto row =
            std::find_if(state.devices.begin(), state.devices.end(),
                         [&](const StoredDevice& d) { return same_name(d.name, name); });
        if (row == state.devices.end()) {
            return taken;
        }
        taken.removed = true;
        const bool device = !is_app_row(*row);
        const std::string device_name = row->name;
        taken_kind = device ? std::string{kDeviceKind} : std::string{kAppKind};
        taken_name = device_name;
        state.devices.erase(row);
        if (device) {
            // A device takes the apps recorded on it (59f), in this write.
            for (const StoredDevice& app : state.devices) {
                if (is_app_row(app) && same_name(app.device, device_name)) {
                    taken.apps.push_back(app.name);
                }
            }
            std::erase_if(state.devices, [&](const StoredDevice& app) {
                return is_app_row(app) && same_name(app.device, device_name);
            });
        }
        return taken;
    });
    if (result.removed) {
        std::vector<std::string> names{taken_name};
        names.insert(names.end(), result.apps.begin(), result.apps.end());
        tell(RegistryChange{.act = "revoked", .kind = taken_kind, .names = std::move(names)});
        std::vector<std::string> gone = result.apps;
        gone.emplace_back(name);
        for (const std::string& each : gone) {
            std::erase_if(seen_, [&](const auto& entry) { return same_name(entry.first, each); });
            std::erase_if(seen_written_,
                          [&](const auto& entry) { return same_name(entry.first, each); });
        }
    }
    return result;
}

std::vector<std::string> DeviceRegistry::revoke_person(std::string_view person) {
    if (person.empty()) {
        return {};  // the owner's rows are never revoked wholesale
    }
    const std::lock_guard<std::mutex> guard{mutex_};
    std::vector<std::string> taken = mutate([&](State& state) {
        std::vector<std::string> names;
        for (const bool apps : {false, true}) {
            for (const StoredDevice& row : state.devices) {
                if (row.person == person && is_app_row(row) == apps) {
                    names.push_back(row.name);
                }
            }
        }
        std::erase_if(state.devices, [&](const StoredDevice& row) { return row.person == person; });
        for (StoredPending& pending : state.pairings) {
            if (pending.person == person && pending.state == kPairingWaiting) {
                end_pairing(pending, kPairingCancelled);
            }
        }
        return names;
    });
    if (!taken.empty()) {
        tell(RegistryChange{.act = "revoked",
                            .kind = std::string{kDeviceKind},
                            .names = taken,
                            .person = std::string{person}});
    }
    for (const std::string& each : taken) {
        std::erase_if(seen_, [&](const auto& entry) { return same_name(entry.first, each); });
        std::erase_if(seen_written_,
                      [&](const auto& entry) { return same_name(entry.first, each); });
    }
    return taken;
}

CancelResult DeviceRegistry::cancel_pending(std::string_view id) {
    const std::lock_guard<std::mutex> guard{mutex_};
    const std::int64_t at = unix_seconds(now());
    CancelResult result;
    {
        // Only a waiting row is written: read, never locked, for the rest.
        const State& state = current();
        const auto row = std::find_if(state.pairings.begin(), state.pairings.end(),
                                      [&](const StoredPending& p) { return p.id == id; });
        if (row == state.pairings.end()) {
            return result;
        }
        result.pairing = pending_view_of(*row, at);
        if (result.pairing.state == kPairingRedeemed) {
            result.outcome = CancelOutcome::Redeemed;
            return result;
        }
        if (result.pairing.state != kPairingWaiting) {
            result.outcome = CancelOutcome::Ended;
            return result;
        }
    }
    result = mutate([&](State& state) {
        CancelResult made;
        for (StoredPending& pending : state.pairings) {
            if (pending.id != id) {
                continue;
            }
            const std::string now_state = state_at(pending, at);
            if (now_state == kPairingWaiting) {
                end_pairing(pending, kPairingCancelled);
                made.outcome = CancelOutcome::Cancelled;
            } else {
                made.outcome =
                    now_state == kPairingRedeemed ? CancelOutcome::Redeemed : CancelOutcome::Ended;
            }
            made.pairing = pending_view_of(pending, at);
        }
        return made;
    });
    if (result.outcome == CancelOutcome::Cancelled) {
        tell(RegistryChange{.act = "pairing cancelled",
                            .id = result.pairing.id,
                            .kind = result.pairing.kind,
                            .names = result.pairing.name.empty()
                                         ? std::vector<std::string>{}
                                         : std::vector<std::string>{result.pairing.name}});
    }
    return result;
}

std::vector<PendingView> DeviceRegistry::cancel_all_pending() {
    std::vector<std::string> ids;
    for (const PendingView& pairing : pairings()) {
        if (pairing.state == kPairingWaiting) {
            ids.push_back(pairing.id);
        }
    }
    std::vector<PendingView> out;
    for (const std::string& id : ids) {
        if (CancelResult result = cancel_pending(id); result.outcome == CancelOutcome::Cancelled) {
            out.push_back(std::move(result.pairing));
        }
    }
    return out;
}

namespace {

/// What a rename would come to over `state`, with nothing changed; `index`
/// the row's place when found.
RenameResult judge_rename(const DeviceRegistry::State& state, std::string_view from,
                          const std::string& to, std::string_view kind, std::size_t& index) {
    RenameResult result;
    const auto row = std::find_if(state.devices.begin(), state.devices.end(),
                                  [&](const StoredDevice& d) { return same_name(d.name, from); });
    if (row == state.devices.end()) {
        return result;
    }
    index = static_cast<std::size_t>(row - state.devices.begin());
    result.row = view_of(*row);
    result.from = row->name;
    if (is_app_row(*row) != (kind == kAppKind)) {
        result.outcome = RenameOutcome::WrongKind;
        return result;
    }
    if (to.empty() || same_name(to, kThisMachine)) {
        result.outcome = RenameOutcome::Invalid;
        return result;
    }
    if (to == row->name) {
        result.outcome = RenameOutcome::Unchanged;
        return result;
    }
    for (std::size_t i = 0; i < state.devices.size(); ++i) {
        if (i == index) {
            continue;
        }
        const StoredDevice& other = state.devices[i];
        const bool held =
            same_name(other.name, to) ||
            std::any_of(other.aliases.begin(), other.aliases.end(),
                        [&](const std::string& alias) { return same_name(alias, to); });
        if (held) {
            result.outcome = RenameOutcome::Taken;
            result.holder = other.name;
            return result;
        }
    }
    result.outcome = RenameOutcome::Renamed;
    return result;
}

}  // namespace

RenameResult DeviceRegistry::rename(std::string_view from, std::string_view to,
                                    std::string_view kind) {
    const std::lock_guard<std::mutex> guard{mutex_};
    const std::string wanted = clean_device_name(to);
    std::size_t index = 0;
    if (RenameResult judged = judge_rename(current(), from, wanted, kind, index);
        judged.outcome != RenameOutcome::Renamed) {
        return judged;
    }
    RenameResult result = mutate([&](State& state) {
        std::size_t at = 0;
        RenameResult made = judge_rename(state, from, wanted, kind, at);
        if (made.outcome != RenameOutcome::Renamed) {
            return made;
        }
        StoredDevice& row = state.devices[at];
        const std::string old = row.name;
        // The old name kept as a former one, unless only its case moved; the
        // new one never both a name and a former name.
        std::erase_if(row.aliases, [&](const std::string& alias) {
            return same_name(alias, wanted) || same_name(alias, old);
        });
        if (!same_name(old, wanted)) {
            row.aliases.push_back(old);
        }
        while (row.aliases.size() > kAliasLimit) {
            row.aliases.erase(row.aliases.begin());
        }
        row.name = wanted;
        if (!is_app_row(row)) {
            // Its apps, and an app pairing waiting on it, name it anew.
            for (StoredDevice& app : state.devices) {
                if (is_app_row(app) && same_name(app.device, old)) {
                    app.device = wanted;
                    made.apps.push_back(app.name);
                }
            }
            for (StoredPending& pending : state.pairings) {
                if (pending.kind == kAppKind && same_name(pending.device, old)) {
                    pending.device = wanted;
                }
            }
        }
        made.row = view_of(row);
        return made;
    });
    if (result.outcome == RenameOutcome::Renamed) {
        for (auto* seen : {&seen_, &seen_written_}) {
            if (const auto entry = seen->find(result.from); entry != seen->end()) {
                const auto when = entry->second;
                seen->erase(entry);
                (*seen)[result.row.name] = when;
            }
        }
        tell(RegistryChange{
            .act = "renamed",
            .id = result.row.id,
            .kind = result.row.is_app() ? std::string{kAppKind} : std::string{kDeviceKind},
            .names = {result.from, result.row.name}});
    }
    return result;
}

std::string record_owner(const DeviceView& row) {
    return (row.is_app() ? "app:" : "device:") + (row.id.empty() ? row.name : row.id);
}

bool owns_record(std::string_view owner, const DeviceView& row) {
    const std::string_view prefix = row.is_app() ? "app:" : "device:";
    if (!owner.starts_with(prefix)) {
        return false;
    }
    const std::string_view named = owner.substr(prefix.size());
    if (named.empty()) {
        return false;
    }
    if (!row.id.empty() && named == row.id) {
        return true;
    }
    if (same_name(named, row.name)) {
        return true;
    }
    return std::any_of(row.aliases.begin(), row.aliases.end(),
                       [&](const std::string& alias) { return same_name(alias, named); });
}

std::string DeviceRegistry::warning() const {
    const std::lock_guard<std::mutex> guard{mutex_};
    return current().warning;
}

}  // namespace apogee::secrets
