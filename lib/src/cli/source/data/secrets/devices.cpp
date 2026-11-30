#include "secrets/devices.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <ctime>
#include <fstream>
#include <iomanip>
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
    std::string name;
    std::string kind;
    std::string paired_at;
    std::string last_seen;
    std::string token_sha256;
};

/// The pairing waiting, as stored. Private for the same reason.
struct StoredPending {
    std::string code_sha256;
    std::string secret_sha256;
    std::string name;
    std::int64_t expires_unix = 0;
    int attempts_left = 0;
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
    if (kind.empty() || kind.size() > kKindLimit) {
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
                      .last_seen = device.last_seen.empty() ? device.paired_at : device.last_seen};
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
        state->devices.push_back(
            StoredDevice{.name = entry["name"].get<std::string>(),
                         .kind = entry.value("kind", std::string{kDefaultKind}),
                         .paired_at = entry.value("paired_at", std::string{}),
                         .last_seen = entry.value("last_seen", std::string{}),
                         .token_sha256 = entry["token_sha256"].get<std::string>()});
    }
    if (const auto pending = root.find("pending"); pending != root.end() && pending->is_object()) {
        state->pending =
            StoredPending{.code_sha256 = pending->value("code_sha256", std::string{}),
                          .secret_sha256 = pending->value("secret_sha256", std::string{}),
                          .name = pending->value("name", std::string{}),
                          .expires_unix = pending->value("expires_unix", std::int64_t{0}),
                          .attempts_left = pending->value("attempts_left", 0)};
    }
    return state;
}

void write_state(const std::filesystem::path& path, const DeviceRegistry::State& state) {
    nlohmann::json devices = nlohmann::json::array();
    for (const StoredDevice& device : state.devices) {
        devices.push_back({{"name", device.name},
                           {"kind", device.kind},
                           {"paired_at", device.paired_at},
                           {"last_seen", device.last_seen},
                           {"token_sha256", device.token_sha256}});
    }
    nlohmann::json root{{"version", kDevicesVersion}, {"devices", devices}};
    if (state.pending.has_value()) {
        root["pending"] = {{"code_sha256", state.pending->code_sha256},
                           {"secret_sha256", state.pending->secret_sha256},
                           {"name", state.pending->name},
                           {"expires_unix", state.pending->expires_unix},
                           {"attempts_left", state.pending->attempts_left}};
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
    return PendingView{.name = state.pending->name,
                       .expires_at = utc_text(std::chrono::system_clock::time_point{
                           std::chrono::seconds{state.pending->expires_unix}}),
                       .attempts_left = state.pending->attempts_left};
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
}

RedeemResult DeviceRegistry::redeem(const ProofCheck& proves, std::string_view offered_name,
                                    std::string_view offered_kind, std::string_view token) {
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
    return mutate([&](State& state) {
        RedeemResult result;
        if (!state.pending.has_value()) {
            result.refusal = no_pairing;
            return result;
        }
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
        const std::string chosen =
            pending.name.empty() ? clean_device_name(offered_name) : pending.name;
        StoredDevice device{.name = unique_name(state.devices, chosen),
                            .kind = clean_kind(offered_kind),
                            .paired_at = stamp,
                            .last_seen = stamp,
                            .token_sha256 = models::sha256_hex(token)};
        result.paired = true;
        result.device = view_of(device);
        state.devices.push_back(std::move(device));
        return result;
    });
}

DeviceView DeviceRegistry::add(std::string_view name, std::string_view kind,
                               std::string_view token) {
    const std::lock_guard<std::mutex> guard{mutex_};
    const std::string stamp = utc_text(now());
    const std::string cleaned = clean_device_name(name);
    return mutate([&](State& state) {
        StoredDevice device{.name = unique_name(state.devices, cleaned),
                            .kind = clean_kind(kind),
                            .paired_at = stamp,
                            .last_seen = stamp,
                            .token_sha256 = models::sha256_hex(token)};
        DeviceView view = view_of(device);
        state.devices.push_back(std::move(device));
        return view;
    });
}

std::optional<DeviceView> DeviceRegistry::authenticate(std::string_view token) {
    if (token.empty() || !token.starts_with(kDeviceTokenPrefix)) {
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
    if (match == nullptr) {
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

bool DeviceRegistry::revoke(std::string_view name) {
    const std::lock_guard<std::mutex> guard{mutex_};
    const bool removed = mutate([&](State& state) {
        const auto before = state.devices.size();
        std::erase_if(state.devices,
                      [&](const StoredDevice& device) { return same_name(device.name, name); });
        return state.devices.size() != before;
    });
    if (removed) {
        std::erase_if(seen_, [&](const auto& entry) { return same_name(entry.first, name); });
        std::erase_if(seen_written_,
                      [&](const auto& entry) { return same_name(entry.first, name); });
    }
    return removed;
}

std::string DeviceRegistry::warning() const {
    const std::lock_guard<std::mutex> guard{mutex_};
    return current().warning;
}

}  // namespace apogee::secrets
