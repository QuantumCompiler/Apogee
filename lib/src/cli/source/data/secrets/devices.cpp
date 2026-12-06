#include "secrets/devices.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <mutex>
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
};

/// The pairing waiting, as stored. Private for the same reason.
struct StoredPending {
    std::string code_sha256;
    std::string secret_sha256;
    std::string name;
    std::int64_t expires_unix = 0;
    int attempts_left = 0;
    /// An app's pairing (59f): its kind, device and approved scope.
    std::string kind{};
    std::string device{};
    std::optional<AppScope> scope{};
};

struct DeviceRegistry::State {
    std::vector<StoredDevice> devices;
    std::optional<StoredPending> pending;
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
                      .admin_since = device.admin_since};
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
        if (device.kind == kAppKind) {
            device.device = entry.value("device", std::string{});
            device.scope = app_scope_from_json(entry.value("scope", nlohmann::json::object()));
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
    if (const auto pending = root.find("pending"); pending != root.end() && pending->is_object()) {
        state->pending =
            StoredPending{.code_sha256 = pending->value("code_sha256", std::string{}),
                          .secret_sha256 = pending->value("secret_sha256", std::string{}),
                          .name = pending->value("name", std::string{}),
                          .expires_unix = pending->value("expires_unix", std::int64_t{0}),
                          .attempts_left = pending->value("attempts_left", 0),
                          .kind = pending->value("kind", std::string{kDefaultKind}),
                          .device = pending->value("device", std::string{})};
        if (state->pending->kind == kAppKind) {
            state->pending->scope =
                app_scope_from_json(pending->value("scope", nlohmann::json::object()));
        }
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
    if (state.pending.has_value()) {
        root["pending"] = {{"code_sha256", state.pending->code_sha256},
                           {"secret_sha256", state.pending->secret_sha256},
                           {"name", state.pending->name},
                           {"expires_unix", state.pending->expires_unix},
                           {"attempts_left", state.pending->attempts_left}};
        if (state.pending->kind == kAppKind) {
            root["pending"]["kind"] = state.pending->kind;
            root["pending"]["device"] = state.pending->device;
            root["pending"]["scope"] = app_scope_to_json(state.pending->scope.value_or(AppScope{}));
        }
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
    auto result = std::forward<Change>(change)(*fresh);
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

std::optional<PendingView> DeviceRegistry::pending() const {
    const std::lock_guard<std::mutex> guard{mutex_};
    const State& state = current();
    if (!state.pending.has_value() || state.pending->expires_unix <= unix_seconds(now()) ||
        state.pending->attempts_left <= 0) {
        return std::nullopt;
    }
    return PendingView{
        .name = state.pending->name,
        .expires_at = utc_text(std::chrono::system_clock::time_point{
            std::chrono::seconds{state.pending->expires_unix}}),
        .attempts_left = state.pending->attempts_left,
        .kind = state.pending->kind.empty() ? std::string{kDefaultKind} : state.pending->kind};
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

void DeviceRegistry::begin_pairing(std::string_view code, std::string_view secret,
                                   std::string_view name) {
    const std::lock_guard<std::mutex> guard{mutex_};
    const std::string cleaned = clean_device_name(name);
    const auto expires = unix_seconds(now() + kPairingLifetime);
    mutate([&](State& state) {
        if (!cleaned.empty() && name_taken(state.devices, cleaned)) {
            throw std::runtime_error("a device named '" + cleaned +
                                     "' is already paired -- revoke it first, or give another "
                                     "--name");
        }
        state.pending = StoredPending{.code_sha256 = pairing_verifier(code),
                                      .secret_sha256 = pairing_verifier(secret),
                                      .name = cleaned,
                                      .expires_unix = expires,
                                      .attempts_left = kPairingAttempts};
        return 0;
    });
    tell(RegistryChange{
        .act = "pairing minted",
        .kind = std::string{kDeviceKind},
        .names = cleaned.empty() ? std::vector<std::string>{} : std::vector<std::string>{cleaned}});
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
    } else if (!seen.pending.has_value()) {
        // Nothing to burn: a probe writes nothing, and makes no file.
        return RedeemResult{.refusal = no_pairing};
    }
    std::string pending_kind{kDeviceKind};
    std::string pending_name;
    RedeemResult redeemed = mutate([&](State& state) {
        RedeemResult result;
        if (!state.pending.has_value()) {
            result.refusal = no_pairing;
            return result;
        }
        pending_kind =
            state.pending->kind == kAppKind ? std::string{kAppKind} : std::string{kDeviceKind};
        pending_name = state.pending->name;
        if (state.pending->expires_unix <= at || state.pending->attempts_left <= 0) {
            state.pending.reset();
            result.refusal = "the pairing code has expired -- run '" + harness::printed_program() +
                             " devices pair' again";
            return result;
        }
        const StoredPending pending = *state.pending;
        const bool proven = (!pending.code_sha256.empty() && proves(pending.code_sha256)) ||
                            (!pending.secret_sha256.empty() && proves(pending.secret_sha256));
        if (!proven) {
            state.pending->attempts_left -= 1;
            if (state.pending->attempts_left <= 0) {
                state.pending.reset();
                result.refusal =
                    "the pairing proof does not match, and that was the last try: the code is "
                    "burned -- run '" +
                    harness::printed_program() + " devices pair' again";
            } else {
                result.refusal = "the pairing proof does not match (" +
                                 std::to_string(state.pending->attempts_left) + " tries left)";
            }
            return result;
        }
        state.pending.reset();
        const bool app = pending.kind == kAppKind;
        result.token = mint(app);
        StoredDevice device{.token_sha256 = models::sha256_hex(result.token)};
        device.paired_at = stamp;
        device.last_seen = stamp;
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
        state.devices.push_back(std::move(device));
        return result;
    });
    if (redeemed.paired) {
        tell(RegistryChange{
            .act = "pairing exchanged", .kind = pending_kind, .names = {redeemed.device.name}});
    } else {
        const bool expired = redeemed.refusal.find("expired") != std::string::npos;
        tell(RegistryChange{.act = "pairing refused",
                            .kind = pending_kind,
                            .names = pending_name.empty() ? std::vector<std::string>{}
                                                          : std::vector<std::string>{pending_name},
                            .ok = false,
                            .reason = expired ? "expired" : "wrong_code"});
    }
    return redeemed;
}

void DeviceRegistry::begin_app_pairing(std::string_view code, std::string_view secret,
                                       std::string_view name, std::string_view device,
                                       const AppScope& scope) {
    const std::lock_guard<std::mutex> guard{mutex_};
    const std::string cleaned = clean_device_name(name);
    const std::string on = clean_device_name(device);
    const auto expires = unix_seconds(now() + kPairingLifetime);
    if (cleaned.empty()) {
        throw std::runtime_error("an app needs a name -- give --name");
    }
    mutate([&](State& state) {
        if (name_taken(state.devices, cleaned)) {
            throw std::runtime_error("'" + cleaned +
                                     "' is already paired -- revoke it first, or give another "
                                     "--name");
        }
        state.pending = StoredPending{.code_sha256 = pairing_verifier(code),
                                      .secret_sha256 = pairing_verifier(secret),
                                      .name = cleaned,
                                      .expires_unix = expires,
                                      .attempts_left = kPairingAttempts,
                                      .kind = std::string{kAppKind},
                                      .device = on,
                                      .scope = scope};
        return 0;
    });
    tell(
        RegistryChange{.act = "pairing minted", .kind = std::string{kAppKind}, .names = {cleaned}});
}

DeviceView DeviceRegistry::add_app(std::string_view name, std::string_view device,
                                   const AppScope& scope, std::string_view token) {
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
                         .scope = scope};
        DeviceView view = view_of(row);
        state.devices.push_back(std::move(row));
        return view;
    });
    tell(RegistryChange{.act = "paired", .kind = std::string{kAppKind}, .names = {added.name}});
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

DeviceView DeviceRegistry::add(std::string_view name, std::string_view kind,
                               std::string_view token) {
    const std::lock_guard<std::mutex> guard{mutex_};
    const std::string stamp = utc_text(now());
    const std::string cleaned = clean_device_name(name);
    DeviceView added = mutate([&](State& state) {
        StoredDevice device{.name = unique_name(state.devices, cleaned),
                            .kind = clean_kind(kind),
                            .paired_at = stamp,
                            .last_seen = stamp,
                            .token_sha256 = models::sha256_hex(token)};
        DeviceView view = view_of(device);
        state.devices.push_back(std::move(device));
        return view;
    });
    tell(RegistryChange{.act = "paired", .kind = std::string{kDeviceKind}, .names = {added.name}});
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
        mark.device = view_of(*row);
        if (mark.app || row->admin == on) {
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
            if (!made.app && device.admin != on) {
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

std::string DeviceRegistry::warning() const {
    const std::lock_guard<std::mutex> guard{mutex_};
    return current().warning;
}

}  // namespace apogee::secrets
