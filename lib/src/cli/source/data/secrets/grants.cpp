#include "secrets/grants.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <utility>

#include "contracts/config_edit.h"
#include "contracts/host.h"
#include "contracts/layout.h"
#include "platform/file_lock.h"
#include "secrets/people.h"

namespace apogee::secrets {

struct GrantsStore::State {
    PersonGrants grants;
    bool exists = false;
    bool ok = true;
    std::string warning;
    std::filesystem::file_time_type written{};
    std::uintmax_t size = 0;
};

namespace {

constexpr std::chrono::milliseconds kLockWait{10000};

std::string utc_now() {
    const std::time_t time = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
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

std::vector<Grant> read_list(const nlohmann::json& root, const char* key, bool& ok) {
    std::vector<Grant> out;
    const auto found = root.find(key);
    if (found == root.end()) {
        return out;
    }
    if (!found->is_array()) {
        ok = false;
        return out;
    }
    for (const nlohmann::json& entry : *found) {
        if (!entry.is_object() || !entry.contains("name") || !entry["name"].is_string()) {
            ok = false;
            return {};
        }
        Grant grant{.name = entry["name"].get<std::string>(), .granted_at = {}};
        if (const auto at = entry.find("granted_at"); at != entry.end() && at->is_string()) {
            grant.granted_at = at->get<std::string>();
        }
        out.push_back(std::move(grant));
    }
    return out;
}

std::unique_ptr<GrantsStore::State> read_state(const std::filesystem::path& path) {
    auto state = std::make_unique<GrantsStore::State>();
    std::error_code code;
    if (path.empty() || !std::filesystem::exists(path, code)) {
        return state;
    }
    state->exists = true;
    state->written = std::filesystem::last_write_time(path, code);
    state->size = std::filesystem::file_size(path, code);
    std::ifstream in{path, std::ios::binary};
    std::stringstream buffer;
    if (in) {
        buffer << in.rdbuf();
    }
    const nlohmann::json root = nlohmann::json::parse(buffer.str(), nullptr, false);
    bool ok = in && !root.is_discarded() && root.is_object();
    if (ok) {
        state->grants.tools = read_list(root, "tools", ok);
        state->grants.hosts = read_list(root, "hosts", ok);
    }
    if (!ok) {
        state->ok = false;
        state->grants = {};
        state->warning = "the grants file at " + path.string() +
                         " is not the expected JSON; treating it as holding nothing -- it is "
                         "never overwritten until it is repaired or removed";
    }
    return state;
}

nlohmann::json list_json(const std::vector<Grant>& grants) {
    nlohmann::json out = nlohmann::json::array();
    for (const Grant& grant : grants) {
        out.push_back({{"name", grant.name}, {"granted_at", grant.granted_at}});
    }
    return out;
}

void write_state(const std::filesystem::path& path, const PersonGrants& grants) {
    nlohmann::json root = nlohmann::json::object();
    root["version"] = kGrantsVersion;
    root["tools"] = list_json(grants.tools);
    root["hosts"] = list_json(grants.hosts);
    harness::write_file_atomically(
        path, root.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) + "\n",
        /*private_mode=*/true);
}

bool holds(const std::vector<Grant>& grants, std::string_view name) {
    return std::ranges::any_of(grants, [name](const Grant& grant) { return grant.name == name; });
}

bool file_exists(const std::filesystem::path& path) {
    std::error_code code;
    return !path.empty() && std::filesystem::exists(path, code);
}

/// A plain person id: no separator, never `.`/`..`, never empty.
bool plain_id(std::string_view id) {
    return !id.empty() && id != "." && id != ".." && id.find('/') == std::string_view::npos &&
           id.find('\\') == std::string_view::npos && id.find('\0') == std::string_view::npos;
}

}  // namespace

bool PersonGrants::has_tool(std::string_view tool) const {
    return holds(tools, tool);
}

bool PersonGrants::has_host(std::string_view host) const {
    const std::optional<std::string> canonical = harness::canonical_host(host);
    return canonical.has_value() && holds(hosts, *canonical);
}

std::filesystem::path grants_dir(const std::filesystem::path& config_path) {
    return config_path.parent_path() / kGrantsDirName;
}

std::filesystem::path grants_path(const std::filesystem::path& config_path,
                                  std::string_view person) {
    if (!plain_id(person)) {
        return {};
    }
    if (person == kOwnerWord) {
        return grants_dir(config_path) / (std::string{person} + ".json");
    }
    return config_path.parent_path().parent_path() / harness::kPeopleDir / std::string{person} /
           kGrantsFileName;
}

GrantsStore::GrantsStore(std::filesystem::path path) : path_{std::move(path)} {}

GrantsStore::~GrantsStore() = default;

const GrantsStore::State& GrantsStore::current() const {
    std::error_code code;
    const bool exists = !path_.empty() && std::filesystem::exists(path_, code);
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

PersonGrants GrantsStore::load() const {
    const std::lock_guard guard{mutex_};
    return current().grants;
}

bool GrantsStore::exists() const {
    const std::lock_guard guard{mutex_};
    return current().exists;
}

bool GrantsStore::ok() const {
    const std::lock_guard guard{mutex_};
    return current().ok;
}

std::string GrantsStore::warning() const {
    const std::lock_guard guard{mutex_};
    return current().warning;
}

template <typename Change>
auto GrantsStore::mutate(Change&& change) {
    if (path_.empty()) {
        throw std::runtime_error("no grants file for this person");
    }
    std::filesystem::path lock_path = path_;
    lock_path += ".lock";
    // The folder is private before the lock file is made in it (63g).
    if (const std::string made = harness::create_private_folders(path_.parent_path());
        !made.empty()) {
        throw std::runtime_error("cannot make the grants folder -- " + made +
                                 "; nothing was changed");
    }
    platform::FileLock::Refusal refusal;
    const std::optional<platform::FileLock> lock =
        platform::FileLock::acquire(lock_path, kLockWait, refusal);
    if (!lock.has_value()) {
        throw std::runtime_error("cannot lock the grants file at " + path_.string() + " -- " +
                                 refusal.error + "; nothing was changed");
    }
    std::unique_ptr<State> fresh = read_state(path_);
    if (!fresh->ok) {
        state_ = std::move(fresh);
        throw std::runtime_error(state_->warning);
    }
    bool write = true;
    auto result = std::forward<Change>(change)(*fresh, write);
    if (write) {
        if (fresh->grants.empty()) {
            std::error_code code;
            std::filesystem::remove(path_, code);
        } else {
            try {
                write_state(path_, fresh->grants);
            } catch (const harness::ConfigEditError& e) {
                state_.reset();
                throw std::runtime_error(std::string{"could not write the grants file: "} +
                                         e.what());
            }
        }
    }
    state_.reset();
    return result;
}

bool GrantsStore::add_tool(std::string_view tool) {
    const std::lock_guard guard{mutex_};
    return mutate([tool](State& state, bool& write) {
        if (holds(state.grants.tools, tool)) {
            write = false;
            return false;
        }
        state.grants.tools.push_back(Grant{.name = std::string{tool}, .granted_at = utc_now()});
        return true;
    });
}

bool GrantsStore::add_host(std::string_view host) {
    const std::optional<std::string> canonical = harness::canonical_host(host);
    if (!canonical.has_value()) {
        throw std::runtime_error("'" + std::string{host} + "' is not a website");
    }
    const std::lock_guard guard{mutex_};
    return mutate([&canonical](State& state, bool& write) {
        if (holds(state.grants.hosts, *canonical)) {
            write = false;
            return false;
        }
        state.grants.hosts.push_back(Grant{.name = *canonical, .granted_at = utc_now()});
        return true;
    });
}

ForgetOutcome GrantsStore::forget(std::string_view name) {
    const std::optional<std::string> canonical = harness::canonical_host(name);
    const std::lock_guard guard{mutex_};
    if (!file_exists(path_)) {
        return ForgetOutcome::NotFound;
    }
    return mutate([name, &canonical](State& state, bool& write) {
        const auto before = state.grants.tools.size() + state.grants.hosts.size();
        std::erase_if(state.grants.tools, [name](const Grant& g) { return g.name == name; });
        if (canonical.has_value()) {
            std::erase_if(state.grants.hosts,
                          [&canonical](const Grant& g) { return g.name == *canonical; });
        }
        if (state.grants.tools.size() + state.grants.hosts.size() == before) {
            write = false;
            return ForgetOutcome::NotFound;
        }
        return ForgetOutcome::Forgotten;
    });
}

std::size_t GrantsStore::forget_all() {
    const std::lock_guard guard{mutex_};
    if (!file_exists(path_)) {
        return 0;
    }
    return mutate([](State& state, bool& write) {
        const std::size_t count = state.grants.tools.size() + state.grants.hosts.size();
        write = count > 0;
        state.grants = {};
        return count;
    });
}

void remove_person_grants(const std::filesystem::path& config_path,
                          std::string_view person) noexcept {
    try {
        const std::filesystem::path path = grants_path(config_path, person);
        if (path.empty()) {
            return;
        }
        std::error_code code;
        std::filesystem::remove(path, code);
        std::filesystem::path lock = path;
        lock += ".lock";
        std::filesystem::remove(lock, code);
    } catch (...) {  // NOLINT(bugprone-empty-catch): a cascade never fails its removal
    }
}

}  // namespace apogee::secrets
