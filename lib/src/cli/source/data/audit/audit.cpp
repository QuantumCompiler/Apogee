#include "audit/audit.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <mutex>
#include <set>
#include <sstream>
#include <system_error>
#include <utility>

#include "contracts/config_yaml.h"
#include "contracts/jsonc.h"
#include "contracts/utf8.h"
#include "platform/file_lock.h"
#include "platform/platform.h"

namespace apogee::audit {
namespace {

using Clock = std::chrono::system_clock;
using TimePoint = Clock::time_point;

constexpr std::string_view kFilePrefix = "audit-";
constexpr std::string_view kFileSuffix = ".jsonl";
constexpr std::string_view kLockName = ".lock";
/// How long a write waits for another process's prune to finish before it
/// appends without the lock: one line is one `write`, whole either way.
constexpr std::chrono::milliseconds kLockWait{2000};
/// The most distinct refusal keys counted at once; past it the oldest is
/// written out.
constexpr std::size_t kCollapseKeys = 1024;

// ---- Fields ------------------------------------------------------------------

void put(nlohmann::json& object, std::string_view key, std::string_view value) {
    if (!value.empty()) {
        object[std::string{key}] = bounded(value);
    }
}

// ---- Days --------------------------------------------------------------------

[[nodiscard]] bool is_day(std::string_view text) {
    if (text.size() != 10 || text[4] != '-' || text[7] != '-') {
        return false;
    }
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (i != 4 && i != 7 && std::isdigit(static_cast<unsigned char>(text[i])) == 0) {
            return false;
        }
    }
    return true;
}

/// Days since the epoch of a `YYYY-MM-DD` (civil, proleptic Gregorian).
[[nodiscard]] std::int64_t day_number(std::string_view day) {
    int y = 0;
    int m = 0;
    int d = 0;
    (void)std::from_chars(day.data(), day.data() + 4, y);
    (void)std::from_chars(day.data() + 5, day.data() + 7, m);
    (void)std::from_chars(day.data() + 8, day.data() + 10, d);
    const std::chrono::sys_days days{std::chrono::year{y} /
                                     std::chrono::month{static_cast<unsigned>(m)} /
                                     std::chrono::day{static_cast<unsigned>(d)}};
    return days.time_since_epoch().count();
}

// ---- The scope ---------------------------------------------------------------

struct ProcessScope {
    std::mutex mutex;
    Scope scope{};
};

ProcessScope& process_scope() {
    static ProcessScope state;
    return state;
}

thread_local const Scope* t_scope = nullptr;

// ---- The recorder ------------------------------------------------------------

struct Pending {
    AuditEntry entry{};
    TimePoint window_start{};
    std::int64_t counted = 0;
};

struct Recorder {
    std::mutex mutex;
    bool open = false;
    RecorderOptions options{};
    bool reported = false;
    std::string last_failure{};
    std::map<std::string, Pending> pending{};
};

Recorder& recorder() {
    static Recorder state;
    return state;
}

[[nodiscard]] TimePoint now_of(const RecorderOptions& options) {
    return options.clock ? options.clock() : Clock::now();
}

void fail(Recorder& state, const std::string& why) {
    state.last_failure = why;
    if (state.reported) {
        return;
    }
    state.reported = true;
    try {
        if (state.options.report) {
            state.options.report("the audit log could not be written (" + why +
                                 "); the act went on unrecorded");
        }
    } catch (...) {  // NOLINT(bugprone-empty-catch): a report never fails the act
    }
}

[[nodiscard]] bool ensure_directory(const std::filesystem::path& dir, std::string& error) {
    std::error_code code;
    if (std::filesystem::is_directory(dir, code)) {
        return true;
    }
    if (const std::filesystem::path parent = dir.parent_path(); !parent.empty()) {
        std::filesystem::create_directories(parent, code);
    }
    bool exists = false;
    if (platform::create_private_directory(dir, exists) || exists) {
        if (std::filesystem::is_directory(dir, code)) {
            return true;
        }
    }
    error = "cannot make " + dir.string();
    return false;
}

[[nodiscard]] std::string line_of(const AuditEntry& entry) {
    return to_json(entry).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
}

/// Removes the day files older than `keep` days before `today`; the days
/// removed, oldest first.
[[nodiscard]] std::vector<std::string> prune(const std::filesystem::path& dir,
                                             std::string_view today, int keep) {
    std::vector<std::string> removed;
    const std::int64_t today_number = day_number(today);
    for (const std::string& day : day_files(dir)) {
        if (today_number - day_number(day) >= keep) {
            std::error_code code;
            if (std::filesystem::remove(dir / day_file_name(day), code)) {
                removed.push_back(day);
            }
        }
    }
    return removed;
}

/// Writes `entry` (already stamped) under the recorder's lock held by the
/// caller.
void write_locked(Recorder& state, const AuditEntry& entry) {
    const RecorderOptions& options = state.options;
    std::string error;
    if (!ensure_directory(options.dir, error)) {
        fail(state, error);
        return;
    }
    const std::string today =
        entry.time.size() >= 10 ? entry.time.substr(0, 10) : utc_day(now_of(options));
    const std::filesystem::path file = options.dir / day_file_name(today);

    std::string lines;
    // Across processes: the first write of a new day prunes, once.
    platform::FileLock::Refusal refusal;
    std::optional<platform::FileLock> lock =
        platform::FileLock::acquire(options.dir / std::string{kLockName}, kLockWait, refusal);
    std::error_code code;
    if (lock.has_value() && !std::filesystem::exists(file, code)) {
        int keep = options.keep_days;
        if (options.keep_source) {
            try {
                keep = options.keep_source();
            } catch (...) {  // NOLINT(bugprone-empty-catch): the keep it opened with stands
            }
        }
        keep = std::max(keep, 1);
        const std::vector<std::string> removed = prune(options.dir, today, keep);
        if (!removed.empty()) {
            AuditEntry pruned;
            pruned.time = entry.time;
            pruned.actor = entry.actor;
            pruned.door = entry.door;
            pruned.action = "audit prune";
            pruned.target = removed;
            pruned.detail["keep_days"] = std::to_string(keep);
            pruned.detail["removed"] = std::to_string(removed.size());
            lines += line_of(pruned);
        }
    }
    lines += line_of(entry);
    if (!platform::append_private(file, lines, error)) {
        fail(state, file.string() + ": " + error);
        return;
    }
    state.last_failure.clear();
}

[[nodiscard]] std::string collapse_key(const AuditEntry& entry) {
    std::string key = entry.actor.peer + "\n" + entry.door + "\n" + entry.action + "\n" +
                      entry.reason + "\n" + entry.actor.kind + "\n" + entry.actor.name;
    for (const std::string& name : entry.target) {
        key += "\n" + name;
    }
    // Identical means the whole entry but its time: a deny by the config
    // and an ask no one answered are two refusals.
    for (const auto& [name, value] : entry.detail) {
        key += "\n" + name + "=" + value;
    }
    return key;
}

void flush_pending(Recorder& state, Pending& pending) {
    if (pending.counted <= 0) {
        return;
    }
    AuditEntry entry = pending.entry;
    entry.count = pending.counted;
    write_locked(state, entry);
    pending.counted = 0;
}

[[nodiscard]] std::string lowered(std::string_view text) {
    std::string out{text};
    std::ranges::transform(out, out.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

// ---- Config diffs ------------------------------------------------------------

[[nodiscard]] nlohmann::ordered_json tree_of(std::string_view text) {
    try {
        nlohmann::ordered_json tree = harness::jsonc::looks_like_jsonc(text)
                                          ? harness::jsonc::parse_json(text)
                                          : harness::json_of_yaml(text, nlohmann::ordered_json{});
        return tree.is_object() ? tree : nlohmann::ordered_json::object();
    } catch (const std::exception&) {
        return nlohmann::ordered_json::object();
    }
}

/// The sections whose members are named entries: a change stops at the name.
[[nodiscard]] bool named_section(std::string_view key) {
    static constexpr std::array<std::string_view, 9> kNamed{
        "backends", "mcp_servers", "suites",         "agents",     "embeddings",
        "graphs",   "symphonies",  "review_targets", "collections"};
    return std::ranges::find(kNamed, key) != kNamed.end();
}

void diff_into(const nlohmann::ordered_json& before, const nlohmann::ordered_json& after,
               const std::string& path, int depth, int max_depth, std::vector<std::string>& out) {
    if (before == after) {
        return;
    }
    // A section or entry added or removed whole is named by its leaves, as
    // a change inside it would be.
    static const nlohmann::ordered_json kEmpty = nlohmann::ordered_json::object();
    if (before.is_null() && after.is_object()) {
        diff_into(kEmpty, after, path, depth, max_depth, out);
        return;
    }
    if (after.is_null() && before.is_object()) {
        diff_into(before, kEmpty, path, depth, max_depth, out);
        return;
    }
    if (depth >= max_depth || !before.is_object() || !after.is_object()) {
        out.push_back(path);
        return;
    }
    std::vector<std::string> keys;
    for (const auto& [key, value] : before.items()) {
        keys.push_back(key);
    }
    for (const auto& [key, value] : after.items()) {
        if (!before.contains(key)) {
            keys.push_back(key);
        }
    }
    static const nlohmann::ordered_json kNull{};
    for (const std::string& key : keys) {
        const nlohmann::ordered_json& lhs = before.contains(key) ? before.at(key) : kNull;
        const nlohmann::ordered_json& rhs = after.contains(key) ? after.at(key) : kNull;
        const int limit = depth == 0 && named_section(key) ? 2 : max_depth;
        diff_into(lhs, rhs, path.empty() ? key : path + "." + key, depth + 1, limit, out);
    }
}

[[nodiscard]] const nlohmann::ordered_json* at_path(const nlohmann::ordered_json& tree,
                                                    std::string_view path) {
    const nlohmann::ordered_json* node = &tree;
    std::size_t start = 0;
    while (start <= path.size()) {
        const std::size_t dot = path.find('.', start);
        const std::string key{path.substr(
            start, dot == std::string_view::npos ? std::string_view::npos : dot - start)};
        if (!node->is_object() || !node->contains(key)) {
            return nullptr;
        }
        node = &node->at(key);
        if (dot == std::string_view::npos) {
            break;
        }
        start = dot + 1;
    }
    return node;
}

[[nodiscard]] std::string scalar_text(const nlohmann::ordered_json* node) {
    if (node == nullptr || node->is_null()) {
        return "unset";
    }
    if (node->is_string()) {
        return node->get<std::string>();
    }
    if (node->is_primitive()) {
        return node->dump();
    }
    return {};
}

[[nodiscard]] std::set<std::string> host_set(const nlohmann::ordered_json* node) {
    std::set<std::string> out;
    if (node != nullptr && node->is_array()) {
        for (const auto& item : *node) {
            if (item.is_string()) {
                out.insert(lowered(item.get<std::string>()));
            }
        }
    }
    return out;
}

[[nodiscard]] std::string joined(const std::vector<std::string>& items) {
    std::string out;
    for (const std::string& item : items) {
        out += (out.empty() ? "" : ",") + item;
    }
    return out;
}

}  // namespace

// ---- Fields ------------------------------------------------------------------

std::string bounded(std::string_view text) {
    std::string mended = harness::valid_utf8(text);
    if (mended.size() <= kFieldBound) {
        return mended;
    }
    std::size_t cut = kFieldBound;
    // Back off a continuation byte so the cut lands on a character's start.
    while (cut > 0 && (static_cast<unsigned char>(mended[cut]) & 0xC0U) == 0x80U) {
        --cut;
    }
    mended.resize(cut);
    return mended;
}

nlohmann::json to_json(const AuditEntry& entry) {
    nlohmann::json actor = nlohmann::json::object();
    actor["kind"] = bounded(entry.actor.kind.empty() ? kUnknown : entry.actor.kind);
    put(actor, "name", entry.actor.name);
    put(actor, "device", entry.actor.device);
    put(actor, "user", entry.actor.user);
    put(actor, "via", entry.actor.via);
    put(actor, "peer", entry.actor.peer);
    put(actor, "task", entry.actor.task);
    put(actor, "person", entry.actor.person);
    put(actor, "person_name", entry.actor.person_name);

    nlohmann::json out = nlohmann::json::object();
    out["v"] = entry.v;
    out["time"] = bounded(entry.time);
    out["actor"] = std::move(actor);
    out["door"] = bounded(entry.door);
    out["action"] = bounded(entry.action);
    nlohmann::json target = nlohmann::json::array();
    for (const std::string& name : entry.target) {
        target.push_back(bounded(name));
    }
    out["target"] = std::move(target);
    if (!entry.detail.empty()) {
        nlohmann::json detail = nlohmann::json::object();
        for (const auto& [key, value] : entry.detail) {
            detail[bounded(key)] = bounded(value);
        }
        out["detail"] = std::move(detail);
    }
    out["outcome"] = bounded(entry.outcome);
    if (entry.status.has_value()) {
        out["status"] = *entry.status;
    }
    put(out, "reason", entry.reason);
    put(out, "backend", entry.backend);
    put(out, "session", entry.session);
    if (entry.tokens.has_value()) {
        out["tokens"] = nlohmann::json{{"prompt", entry.tokens->prompt},
                                       {"completion", entry.tokens->completion},
                                       {"estimated", entry.tokens->estimated}};
    }
    if (entry.count > 1) {
        out["count"] = entry.count;
    }
    return out;
}

// ---- The scope ---------------------------------------------------------------

void set_process_scope(Scope scope) {
    ProcessScope& state = process_scope();
    const std::lock_guard lock{state.mutex};
    state.scope = std::move(scope);
}

Scope current_scope() {
    if (t_scope != nullptr) {
        return *t_scope;
    }
    ProcessScope& state = process_scope();
    const std::lock_guard lock{state.mutex};
    return state.scope;
}

ScopedActor::ScopedActor(Scope scope) : scope_{std::move(scope)}, outer_{t_scope} {
    t_scope = &scope_;
}

ScopedActor::~ScopedActor() {
    t_scope = outer_;
}

// ---- The recorder ------------------------------------------------------------

void open(RecorderOptions options) {
    Recorder& state = recorder();
    const std::lock_guard lock{state.mutex};
    for (auto& [key, pending] : state.pending) {
        if (state.open) {
            flush_pending(state, pending);
        }
    }
    state.pending.clear();
    state.options = std::move(options);
    state.open = !state.options.dir.empty();
    state.reported = false;
    state.last_failure.clear();
}

void close() noexcept {
    try {
        Recorder& state = recorder();
        const std::lock_guard lock{state.mutex};
        if (state.open) {
            for (auto& [key, pending] : state.pending) {
                flush_pending(state, pending);
            }
        }
        state.pending.clear();
        state.open = false;
        state.options = RecorderOptions{};
    } catch (...) {  // NOLINT(bugprone-empty-catch): closing never throws
    }
}

bool enabled() noexcept {
    Recorder& state = recorder();
    const std::lock_guard lock{state.mutex};
    return state.open;
}

std::filesystem::path directory() {
    Recorder& state = recorder();
    const std::lock_guard lock{state.mutex};
    return state.open ? state.options.dir : std::filesystem::path{};
}

int keep_days() noexcept {
    Recorder& state = recorder();
    const std::lock_guard lock{state.mutex};
    return state.options.keep_days;
}

void set_keep_days(int days) noexcept {
    Recorder& state = recorder();
    const std::lock_guard lock{state.mutex};
    state.options.keep_days = days;
}

std::string last_failure() {
    Recorder& state = recorder();
    const std::lock_guard lock{state.mutex};
    return state.last_failure;
}

AuditEntry in_scope(AuditEntry entry) {
    const Scope scope = current_scope();
    if (entry.actor.kind.empty()) {
        entry.actor = scope.actor;
    }
    if (entry.door.empty()) {
        entry.door = scope.door;
    }
    if (entry.action.empty()) {
        entry.action = scope.action;
    }
    return entry;
}

void record(AuditEntry entry) noexcept {
    try {
        Recorder& state = recorder();
        const std::lock_guard lock{state.mutex};
        if (!state.open) {
            return;
        }
        const TimePoint now = now_of(state.options);
        if (entry.time.empty()) {
            entry.time = entry_time(now);
        }
        if (entry.outcome == kRefused) {
            const std::string key = collapse_key(entry);
            auto found = state.pending.find(key);
            if (found != state.pending.end() &&
                now - found->second.window_start < state.options.collapse_window) {
                ++found->second.counted;
                return;
            }
            if (found != state.pending.end()) {
                // The window has passed: what it counted is said, and this
                // one opens the next.
                flush_pending(state, found->second);
                state.pending.erase(found);
            }
            if (state.pending.size() >= kCollapseKeys) {
                auto oldest =
                    std::ranges::min_element(state.pending, [](const auto& a, const auto& b) {
                        return a.second.window_start < b.second.window_start;
                    });
                flush_pending(state, oldest->second);
                state.pending.erase(oldest);
            }
            state.pending.emplace(key, Pending{.entry = entry, .window_start = now, .counted = 0});
        }
        write_locked(state, entry);
    } catch (...) {  // NOLINT(bugprone-empty-catch): a write never fails the act
        try {
            Recorder& state = recorder();
            const std::lock_guard lock{state.mutex};
            fail(state, "an unexpected error");
        } catch (...) {  // NOLINT(bugprone-empty-catch)
        }
    }
}

// ---- Config changes ----------------------------------------------------------

ConfigChange config_key_diff(std::string_view before, std::string_view after) {
    ConfigChange out;
    const nlohmann::ordered_json lhs = tree_of(before);
    const nlohmann::ordered_json rhs = tree_of(after);
    diff_into(lhs, rhs, "", 0, 3, out.paths);

    std::vector<std::string> permissions;
    for (const std::string& path : out.paths) {
        if (path.starts_with("permissions.")) {
            permissions.push_back(path);
        } else if (path == "tools.allowed_hosts" || path == "tools") {
            const std::set<std::string> was = host_set(at_path(lhs, "tools.allowed_hosts"));
            const std::set<std::string> now = host_set(at_path(rhs, "tools.allowed_hosts"));
            std::vector<std::string> added;
            std::vector<std::string> removed;
            std::ranges::set_difference(now, was, std::back_inserter(added));
            std::ranges::set_difference(was, now, std::back_inserter(removed));
            if (!added.empty()) {
                out.detail["added"] = joined(added);
            }
            if (!removed.empty()) {
                out.detail["removed"] = joined(removed);
            }
        } else if (path.starts_with("models.") || path == "audit.keep_days") {
            const std::string value = scalar_text(at_path(rhs, path));
            if (!value.empty()) {
                out.detail[path.substr(path.find('.') + 1)] = value;
            }
        }
    }
    if (permissions.size() == 1) {
        out.detail["level"] = scalar_text(at_path(rhs, permissions.front()));
    } else {
        for (const std::string& path : permissions) {
            out.detail[path] = scalar_text(at_path(rhs, path));
        }
    }
    return out;
}

AuditEntry config_entry(std::string_view before, std::string_view after, bool landed,
                        std::string_view reason) {
    AuditEntry entry = in_scope(AuditEntry{});
    if (landed) {
        const ConfigChange change = config_key_diff(before, after);
        entry.target = change.paths;
        entry.detail = change.detail;
        entry.outcome = std::string{kOk};
    } else {
        // A change the editor or the validator turned away is a refusal;
        // anything else that stopped it (a disk, a lock) an error.
        entry.reason = reason.empty() ? std::string{"error"} : std::string{reason};
        entry.outcome = entry.reason == "config_edit_refused" || entry.reason == "config_invalid"
                            ? std::string{kRefused}
                            : std::string{kError};
    }
    return entry;
}

void record_config_edit(std::string_view before, std::string_view after, bool landed,
                        std::string_view reason) noexcept {
    try {
        if (!enabled()) {
            return;
        }
        if (landed && before == after) {
            return;
        }
        AuditEntry entry = config_entry(before, after, landed, reason);
        if (landed && entry.target.empty()) {
            return;  // a rewrite the loader reads the same: nothing named changed
        }
        record_in_scope(std::move(entry));
    } catch (...) {  // NOLINT(bugprone-empty-catch): watching an edit never fails it
    }
}

void record_in_scope(AuditEntry entry) noexcept {
    try {
        if (!enabled()) {
            return;
        }
        entry = in_scope(std::move(entry));
        const Scope scope = current_scope();
        if (scope.absorb) {
            scope.absorb(entry);
            return;
        }
        record(std::move(entry));
    } catch (...) {  // NOLINT(bugprone-empty-catch): recording never fails the act
    }
}

// ---- Reading -------------------------------------------------------------------

std::string day_file_name(std::string_view day) {
    return std::string{kFilePrefix} + std::string{day} + std::string{kFileSuffix};
}

std::vector<std::string> day_files(const std::filesystem::path& dir) {
    std::vector<std::string> days;
    std::error_code code;
    for (std::filesystem::directory_iterator it{dir, code}, end; !code && it != end;
         it.increment(code)) {
        const std::string name = it->path().filename().string();
        if (name.starts_with(kFilePrefix) && name.ends_with(kFileSuffix)) {
            const std::string day = name.substr(
                kFilePrefix.size(), name.size() - kFilePrefix.size() - kFileSuffix.size());
            if (is_day(day)) {
                days.push_back(day);
            }
        }
    }
    std::ranges::sort(days);
    return days;
}

std::string utc_day(TimePoint when) {
    return platform::utc_time(when, "%Y-%m-%d");
}

std::string entry_time(TimePoint when) {
    const auto millis =
        std::chrono::duration_cast<std::chrono::milliseconds>(when.time_since_epoch()).count() %
        1000;
    std::ostringstream out;
    out << platform::utc_time(when, "%Y-%m-%dT%H:%M:%S") << '.' << std::setw(3) << std::setfill('0')
        << (millis < 0 ? millis + 1000 : millis) << 'Z';
    return out.str();
}

std::optional<TimePoint> parse_when(std::string_view text, TimePoint now, std::string& error) {
    if (text.empty()) {
        error = "an empty time";
        return std::nullopt;
    }
    if (is_day(text.substr(0, std::min<std::size_t>(text.size(), 10)))) {
        const std::int64_t days = day_number(text.substr(0, 10));
        TimePoint at{std::chrono::sys_days{std::chrono::days{days}}};
        if (text.size() == 10) {
            return at;
        }
        // `YYYY-MM-DDTHH:MM[:SS]` and an optional `Z`.
        int h = 0;
        int m = 0;
        int s = 0;
        const std::string_view rest = text.substr(10);
        if (rest.size() >= 6 && (rest[0] == 'T' || rest[0] == ' ') && rest[3] == ':' &&
            std::from_chars(rest.data() + 1, rest.data() + 3, h).ec == std::errc{} &&
            std::from_chars(rest.data() + 4, rest.data() + 6, m).ec == std::errc{}) {
            if (rest.size() >= 9 && rest[6] == ':') {
                (void)std::from_chars(rest.data() + 7, rest.data() + 9, s);
            }
            return at + std::chrono::hours{h} + std::chrono::minutes{m} + std::chrono::seconds{s};
        }
        error = "'" + std::string{text} + "' is not a date (YYYY-MM-DD) or a UTC time";
        return std::nullopt;
    }
    std::int64_t amount = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), amount);
    const std::string_view unit{end, static_cast<std::size_t>(text.data() + text.size() - end)};
    if (ec != std::errc{} || amount < 0 || unit.size() != 1) {
        error =
            "'" + std::string{text} + "' is not a date (YYYY-MM-DD) or a duration (7d, 12h, 30m)";
        return std::nullopt;
    }
    switch (unit.front()) {
        case 'd':
            return now - std::chrono::hours{24 * amount};
        case 'h':
            return now - std::chrono::hours{amount};
        case 'm':
            return now - std::chrono::minutes{amount};
        default:
            error = "'" + std::string{text} + "': a duration ends in d, h or m";
            return std::nullopt;
    }
}

namespace {

[[nodiscard]] bool matches(const nlohmann::json& entry, const Filter& filter) {
    const auto text = [&entry](std::string_view key) {
        const auto found = entry.find(std::string{key});
        return found != entry.end() && found->is_string() ? found->get<std::string>()
                                                          : std::string{};
    };
    if (filter.since.has_value() || filter.until.has_value()) {
        std::string error;
        const std::optional<TimePoint> at = parse_when(text("time"), Clock::now(), error);
        if (!at.has_value()) {
            return false;
        }
        if (filter.since.has_value() && *at < *filter.since) {
            return false;
        }
        if (filter.until.has_value() && *at > *filter.until) {
            return false;
        }
    }
    if (!filter.actor.empty()) {
        const nlohmann::json actor = entry.value("actor", nlohmann::json::object());
        const std::string kind = actor.value("kind", std::string{});
        const std::string name = actor.value("name", std::string{});
        const std::size_t colon = filter.actor.find(':');
        const std::string want_kind = lowered(filter.actor.substr(0, colon));
        if (lowered(kind) != want_kind) {
            return false;
        }
        if (colon != std::string::npos &&
            lowered(name) != lowered(std::string_view{filter.actor}.substr(colon + 1))) {
            return false;
        }
    }
    if (!filter.door.empty() && text("door") != filter.door) {
        return false;
    }
    if (!filter.action.empty() && !text("action").starts_with(filter.action)) {
        return false;
    }
    if (!filter.outcome.empty() && text("outcome") != filter.outcome) {
        return false;
    }
    if (!filter.target.empty()) {
        const nlohmann::json target = entry.value("target", nlohmann::json::array());
        if (!target.is_array() ||
            std::ranges::none_of(target, [&filter](const nlohmann::json& name) {
                return name.is_string() && name.get<std::string>() == filter.target;
            })) {
            return false;
        }
    }
    return true;
}

}  // namespace

ReadResult read(const std::filesystem::path& dir, const Filter& filter) {
    ReadResult out;
    const std::vector<std::string> days = day_files(dir);
    if (days.empty()) {
        return out;
    }
    out.oldest = days.front();
    out.newest = days.back();
    const std::size_t limit = filter.limit == 0 ? kDefaultLimit : filter.limit;
    for (auto day = days.rbegin(); day != days.rend(); ++day) {
        std::ifstream in{dir / day_file_name(*day), std::ios::binary};
        std::vector<nlohmann::json> lines;
        std::string line;
        while (std::getline(in, line)) {
            if (line.empty()) {
                continue;
            }
            nlohmann::json entry = nlohmann::json::parse(line, nullptr, false);
            if (entry.is_discarded() || !entry.is_object()) {
                ++out.skipped;
                continue;
            }
            if (matches(entry, filter)) {
                lines.push_back(std::move(entry));
            }
        }
        for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
            if (out.entries.size() >= limit) {
                out.truncated = true;
                break;
            }
            out.entries.push_back(std::move(*it));
        }
        if (out.truncated) {
            break;
        }
    }
    return out;
}

nlohmann::json document(const ReadResult& result, int keep_days) {
    nlohmann::json entries = nlohmann::json::array();
    for (const nlohmann::json& entry : result.entries) {
        entries.push_back(entry);
    }
    return nlohmann::json{
        {"object", "audit"},
        {"entries", std::move(entries)},
        {"keep_days", keep_days},
        {"oldest", result.oldest.empty() ? nlohmann::json(nullptr) : nlohmann::json(result.oldest)},
        {"newest", result.newest.empty() ? nlohmann::json(nullptr) : nlohmann::json(result.newest)},
        {"skipped", result.skipped},
        {"truncated", result.truncated},
    };
}

const std::vector<std::string>& outcome_words() {
    static const std::vector<std::string> kWords{std::string{kOk}, std::string{kRefused},
                                                 std::string{kError}};
    return kWords;
}

const std::vector<std::string>& door_words() {
    static const std::vector<std::string> kWords{
        std::string{kDoorCli},     std::string{kDoorAdmin},   std::string{kDoorInference},
        std::string{kDoorHarness}, std::string{kDoorCommand}, std::string{kDoorTask}};
    return kWords;
}

std::optional<Filter> make_filter(const FilterWords& words, TimePoint now, std::string& error) {
    Filter out;
    if (!words.since.empty()) {
        out.since = parse_when(words.since, now, error);
        if (!out.since.has_value()) {
            error = "since: " + error;
            return std::nullopt;
        }
    }
    if (!words.until.empty()) {
        out.until = parse_when(words.until, now, error);
        if (!out.until.has_value()) {
            error = "until: " + error;
            return std::nullopt;
        }
    }
    if (!words.outcome.empty() &&
        std::ranges::find(outcome_words(), words.outcome) == outcome_words().end()) {
        error = "outcome: '" + words.outcome + "' is not ok, refused or error";
        return std::nullopt;
    }
    if (!words.door.empty() && std::ranges::find(door_words(), words.door) == door_words().end()) {
        error = "door: '" + words.door + "' is not cli, admin, inference, harness, command or task";
        return std::nullopt;
    }
    if (!words.limit.empty()) {
        std::size_t limit = 0;
        const auto [end, ec] =
            std::from_chars(words.limit.data(), words.limit.data() + words.limit.size(), limit);
        if (ec != std::errc{} || end != words.limit.data() + words.limit.size() || limit == 0) {
            error = "limit: '" + words.limit + "' is not a whole number from 1";
            return std::nullopt;
        }
        out.limit = limit;
    }
    out.actor = words.actor;
    out.door = words.door;
    out.action = words.action;
    out.target = words.target;
    out.outcome = words.outcome;
    return out;
}

}  // namespace apogee::audit
