#include "httpserver/activity.h"

#include <algorithm>
#include <mutex>
#include <utility>

#include "httpserver/request_audit.h"

namespace apogee::httpserver {

namespace {

/// The most addresses one row lists: the latest are kept.
constexpr std::size_t kAddressesKept = 16;

using TimePoint = std::chrono::system_clock::time_point;

struct Entry {
    InFlightView view{};
    int status = 0;
    bool failed = false;
    bool cancelled = false;
};

struct Row {
    std::string kind{};
    std::string name{};
    std::vector<std::string> addresses{};
    std::int64_t open = 0;
    std::optional<TimePoint> connected_since{};
    std::optional<TimePoint> last_seen{};
    std::map<std::uint64_t, Entry> entries{};
    std::map<std::string, std::string> sessions{};
    OutcomeCounts requests{};
    std::map<std::string, BackendCountsView, std::less<>> backends{};
    std::map<std::string, std::int64_t> tools{};
    std::int64_t folded = 0;
};

void add_counts(OutcomeCounts& into, const OutcomeCounts& from) {
    into.ok += from.ok;
    into.refused += from.refused;
    into.failed += from.failed;
    into.cancelled += from.cancelled;
}

}  // namespace

/// The table's state, shared by the table and every handle it opened, so a
/// stream that outlives the table ends into state that is still there.
class ActivityState {
public:
    explicit ActivityState(ActivityOptions options)
        : options_{std::move(options)},
          since_{options_.clock ? options_.clock() : std::chrono::system_clock::now()} {}

    [[nodiscard]] TimePoint now() const {
        return options_.clock ? options_.clock() : std::chrono::system_clock::now();
    }

    std::mutex mutex;

    /// The row `caller` is counted on, made when it is new -- past the
    /// anonymous cap, by folding the oldest idle anonymous row, or into the
    /// others row when every one is busy. Under the lock.
    std::string row_for(const CallerView& caller) {
        std::string key = caller_key(caller);
        if (rows_.contains(key)) {
            return key;
        }
        if (caller.kind == kCallerAnonymous) {
            std::size_t anonymous = 0;
            for (const auto& [name, row] : rows_) {
                if (row.kind == kCallerAnonymous && name != kAnonymousOthers) {
                    ++anonymous;
                }
            }
            if (anonymous >= options_.anonymous_cap) {
                if (!fold_oldest_idle()) {
                    others();
                    return std::string{kAnonymousOthers};
                }
            }
        }
        Row& row = rows_[key];
        row.kind = caller.kind;
        row.name = caller.name;
        return key;
    }

    [[nodiscard]] Row* find(const std::string& key) {
        const auto it = rows_.find(key);
        return it == rows_.end() ? nullptr : &it->second;
    }

    /// A caller seen now: its spell begun if it was not connected, its
    /// address noted.
    void seen(Row& row, const std::string& key, const CallerView& caller, TimePoint at) {
        if (!connected(row, at)) {
            row.connected_since = at;
        }
        if (key == kAnonymousOthers || caller.address.empty()) {
            return;
        }
        auto& list = row.addresses;
        if (std::ranges::find(list, caller.address) == list.end()) {
            list.push_back(caller.address);
            if (list.size() > kAddressesKept) {
                list.erase(list.begin());
            }
        }
    }

    [[nodiscard]] bool connected(const Row& row, TimePoint at) const {
        return row.open > 0 ||
               (row.last_seen.has_value() && at - *row.last_seen <= options_.window);
    }

    std::uint64_t next_id = 1;
    std::map<std::string, std::string, std::less<>> session_rows;

    [[nodiscard]] ActivityDocument snapshot() {
        const TimePoint at = now();
        ActivityDocument out{.since = since_, .window = options_.window};
        for (const auto& [key, row] : rows_) {
            ActivityRowView view{.key = key,
                                 .kind = row.kind,
                                 .name = row.name,
                                 .addresses = row.addresses,
                                 .connected = connected(row, at),
                                 .connected_since = row.connected_since,
                                 .last_seen = row.last_seen,
                                 .sessions = row.sessions,
                                 .requests = row.requests,
                                 .tools = row.tools,
                                 .folded = row.folded};
            for (const auto& [id, entry] : row.entries) {
                view.in_flight.push_back(entry.view);
            }
            for (const auto& [name, counts] : row.backends) {
                view.backends.push_back(counts);
            }
            out.rows.push_back(std::move(view));
        }
        return out;
    }

    std::map<std::string, Row, std::less<>>& rows() {
        return rows_;
    }

private:
    Row& others() {
        Row& row = rows_[std::string{kAnonymousOthers}];
        row.kind = std::string{kCallerAnonymous};
        return row;
    }

    /// Folds the anonymous row with nothing open that was seen longest ago
    /// into the others row. False when every one is busy.
    bool fold_oldest_idle() {
        auto victim = rows_.end();
        for (auto it = rows_.begin(); it != rows_.end(); ++it) {
            const Row& row = it->second;
            if (row.kind != kCallerAnonymous || it->first == kAnonymousOthers || row.open > 0) {
                continue;
            }
            if (victim == rows_.end() || row.last_seen.value_or(TimePoint{}) <
                                             victim->second.last_seen.value_or(TimePoint{})) {
                victim = it;
            }
        }
        if (victim == rows_.end()) {
            return false;
        }
        Row folded = std::move(victim->second);
        rows_.erase(victim);
        Row& into = others();
        add_counts(into.requests, folded.requests);
        for (const auto& [name, counts] : folded.backends) {
            BackendCountsView& target = into.backends[name];
            target.name = name;
            target.requests += counts.requests;
            target.prompt_tokens += counts.prompt_tokens;
            target.completion_tokens += counts.completion_tokens;
            target.estimated_prompt_tokens += counts.estimated_prompt_tokens;
            target.estimated_completion_tokens += counts.estimated_completion_tokens;
            if (counts.last_used.has_value() &&
                (!target.last_used.has_value() || *counts.last_used > *target.last_used)) {
                target.last_used = counts.last_used;
            }
        }
        for (const auto& [name, count] : folded.tools) {
            into.tools[name] += count;
        }
        for (const auto& [id, backend] : folded.sessions) {
            into.sessions[id] = backend;
            session_rows[id] = std::string{kAnonymousOthers};
        }
        if (folded.last_seen.has_value() &&
            (!into.last_seen.has_value() || *folded.last_seen > *into.last_seen)) {
            into.last_seen = folded.last_seen;
        }
        into.folded += 1 + folded.folded;
        return true;
    }

    ActivityOptions options_;
    TimePoint since_;
    std::map<std::string, Row, std::less<>> rows_;
};

// ---------------------------------------------------------------------------
// ActivityEntry
// ---------------------------------------------------------------------------

namespace {

/// Runs `change` on the entry `id` of the row `key`, under the lock.
template <typename Change>
void with_entry(ActivityState& state, const std::string& key, std::uint64_t id, Change&& change) {
    const std::lock_guard lock{state.mutex};
    Row* row = state.find(key);
    if (row == nullptr) {
        return;
    }
    const auto it = row->entries.find(id);
    if (it == row->entries.end()) {
        return;
    }
    change(*row, it->second);
}

}  // namespace

ActivityEntry::ActivityEntry(std::shared_ptr<ActivityState> state, std::string key,
                             std::uint64_t id, CallerView caller)
    : state_{std::move(state)}, key_{std::move(key)}, id_{id}, caller_{std::move(caller)} {}

ActivityEntry::~ActivityEntry() {
    const TimePoint at = state_->now();
    const std::lock_guard lock{state_->mutex};
    Row* row = state_->find(key_);
    if (row == nullptr) {
        return;
    }
    const auto it = row->entries.find(id_);
    if (it == row->entries.end()) {
        return;
    }
    const Entry& entry = it->second;
    if (entry.cancelled) {
        ++row->requests.cancelled;
    } else if (entry.failed || entry.status >= 500) {
        ++row->requests.failed;
    } else if (entry.status >= 400) {
        ++row->requests.refused;
    } else {
        ++row->requests.ok;
    }
    row->entries.erase(it);
    row->open = std::max<std::int64_t>(0, row->open - 1);
    row->last_seen = at;
}

void ActivityEntry::backend(std::string_view name) {
    if (audit_ != nullptr) {
        audit_->backend(name);
    }
    with_entry(*state_, key_, id_, [&](Row&, Entry& entry) { entry.view.backend = name; });
}

void ActivityEntry::session(std::string_view id) {
    if (audit_ != nullptr) {
        audit_->session(id);
    }
    with_entry(*state_, key_, id_, [&](Row&, Entry& entry) { entry.view.session_id = id; });
}

void ActivityEntry::running() {
    with_entry(*state_, key_, id_, [](Row&, Entry& entry) {
        entry.view.state = "running";
        entry.view.place.reset();
        entry.view.question_kind.clear();
        entry.view.tool.clear();
    });
}

void ActivityEntry::queued(std::int64_t place) {
    with_entry(*state_, key_, id_, [place](Row&, Entry& entry) {
        entry.view.state = "queued";
        entry.view.place = place;
    });
}

void ActivityEntry::attached() {
    with_entry(*state_, key_, id_, [](Row&, Entry& entry) {
        entry.view.state = "attached";
        entry.view.place.reset();
    });
}

void ActivityEntry::waiting(std::string_view kind, std::string_view tool) {
    with_entry(*state_, key_, id_, [&](Row&, Entry& entry) {
        entry.view.state = "waiting";
        entry.view.place.reset();
        entry.view.question_kind = kind;
        entry.view.tool = tool;
    });
}

void ActivityEntry::turn(std::string_view backend, const TurnTokens& tokens) {
    if (audit_ != nullptr) {
        audit_->backend(backend);
        audit_->tokens(tokens.prompt_tokens, tokens.completion_tokens, tokens.estimated);
    }
    const TimePoint at = state_->now();
    with_entry(*state_, key_, id_, [&](Row& row, Entry& entry) {
        entry.view.backend = backend;
        auto found = row.backends.find(backend);
        if (found == row.backends.end()) {
            found = row.backends.emplace(std::string{backend}, BackendCountsView{}).first;
            found->second.name = backend;
        }
        BackendCountsView& counts = found->second;
        ++counts.requests;
        if (tokens.estimated) {
            counts.estimated_prompt_tokens += tokens.prompt_tokens;
            counts.estimated_completion_tokens += tokens.completion_tokens;
        } else {
            counts.prompt_tokens += tokens.prompt_tokens;
            counts.completion_tokens += tokens.completion_tokens;
        }
        counts.last_used = at;
    });
}

void ActivityEntry::tool(std::string_view name) {
    with_entry(*state_, key_, id_, [&](Row& row, Entry&) { ++row.tools[std::string{name}]; });
}

void ActivityEntry::session_minted(std::string_view id, std::string_view backend) {
    if (audit_ != nullptr) {
        audit_->session(id);
        audit_->backend(backend);
    }
    const std::string key = key_;
    with_entry(*state_, key_, id_, [&](Row& row, Entry&) {
        row.sessions[std::string{id}] = backend;
        state_->session_rows[std::string{id}] = key;
    });
}

void ActivityEntry::status(int code) {
    if (audit_ != nullptr) {
        audit_->status(code);
    }
    with_entry(*state_, key_, id_, [code](Row&, Entry& entry) { entry.status = code; });
}

void ActivityEntry::failed() {
    if (audit_ != nullptr) {
        audit_->failed();
    }
    with_entry(*state_, key_, id_, [](Row&, Entry& entry) { entry.failed = true; });
}

void ActivityEntry::cancelled() {
    if (audit_ != nullptr) {
        audit_->cancelled();
    }
    with_entry(*state_, key_, id_, [](Row&, Entry& entry) { entry.cancelled = true; });
}

void ActivityEntry::audit(std::shared_ptr<RequestAudit> request) {
    audit_ = std::move(request);
}

std::shared_ptr<RequestAudit> ActivityEntry::request_audit() const {
    return audit_;
}

// ---------------------------------------------------------------------------
// ActivityTable
// ---------------------------------------------------------------------------

ActivityTable::ActivityTable(ActivityOptions options)
    : state_{std::make_shared<ActivityState>(std::move(options))} {}

ActivityTable::~ActivityTable() = default;

std::shared_ptr<ActivityEntry> ActivityTable::begin(const CallerView& caller, std::string method,
                                                    std::string route) {
    const TimePoint at = state_->now();
    std::uint64_t id = 0;
    std::string key;
    {
        const std::lock_guard lock{state_->mutex};
        key = state_->row_for(caller);
        Row& row = *state_->find(key);
        state_->seen(row, key, caller, at);
        ++row.open;
        id = state_->next_id++;
        row.entries[id] = Entry{.view = InFlightView{.method = std::move(method),
                                                     .route = std::move(route),
                                                     .state = "running",
                                                     .started = at}};
    }
    return std::make_shared<ActivityEntry>(state_, std::move(key), id, caller);
}

void ActivityTable::touch(const CallerView& caller) {
    const TimePoint at = state_->now();
    const std::lock_guard lock{state_->mutex};
    const std::string key = state_->row_for(caller);
    Row& row = *state_->find(key);
    state_->seen(row, key, caller, at);
    row.last_seen = at;
}

void ActivityTable::note_session(const CallerView& caller, std::string_view id,
                                 std::string_view backend) {
    const std::lock_guard lock{state_->mutex};
    const std::string key = state_->row_for(caller);
    state_->find(key)->sessions[std::string{id}] = backend;
    state_->session_rows[std::string{id}] = key;
}

void ActivityTable::end_session(std::string_view id) {
    const std::lock_guard lock{state_->mutex};
    const auto it = state_->session_rows.find(id);
    if (it == state_->session_rows.end()) {
        return;
    }
    if (Row* row = state_->find(it->second); row != nullptr) {
        row->sessions.erase(std::string{id});
    }
    state_->session_rows.erase(it);
}

ActivityDocument ActivityTable::snapshot() const {
    const std::lock_guard lock{state_->mutex};
    return state_->snapshot();
}

std::chrono::system_clock::time_point ActivityTable::now() const {
    return state_->now();
}

}  // namespace apogee::httpserver
