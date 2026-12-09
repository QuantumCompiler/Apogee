#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/// The usage ledger (63c): what each person a server serves used, counted.
///
/// **What it is.** One private file per local calendar month --
/// `usage/<YYYY-MM>.json`, `0600` in a `0700` folder, the layout's `usage`
/// row -- holding a row per (day, person, credential, backend): requests,
/// model calls, prompt, completion and estimated tokens, the estimated cost
/// and the refusals. A person's metered total for a period is what a limit
/// reads, so every count is written at once, under `<YYYY-MM>.json.lock`,
/// through `write_file_atomically(…, true)`: `serve` and the children it
/// hands a scope file write the same month.
///
/// **What it never holds** (the metadata rule): ids, names, backends, times
/// and counts. A `UsageRow` has no field for a prompt, an answer, a session's
/// title, a task's goal, a tool's arguments, or a key or where one came
/// from, so no reader can return one.
///
/// **Who writes it.** Only `serve`'s meter (and a child's, from the scope
/// file `serve` hands it). Standalone Apogee never writes it; `apogee usage`
/// reads it.
///
/// **Kept 13 months**, the first write of a new month removing older files.
/// A month that does not parse is read as empty with a warning and is never
/// overwritten; a reader that must not guess (a limit) is told it failed.
namespace apogee::usage {

/// How many months of files the ledger keeps, this one included.
inline constexpr int kKeepMonths = 13;
inline constexpr int kLedgerVersion = 1;

/// The person words a row may hold beside a member's `p_` id.
inline constexpr std::string_view kOwnerPerson = "owner";
inline constexpr std::string_view kAnonymousPerson = "anonymous";

/// The counts one row holds; every one only grows.
struct UsageCounts {
    std::int64_t requests = 0;
    std::int64_t calls = 0;
    std::int64_t prompt_tokens = 0;
    std::int64_t completion_tokens = 0;
    /// Of the tokens above, how many were estimated (the provider reported
    /// none).
    std::int64_t estimated_tokens = 0;
    /// Estimated from the owner's prices; 0 where the backend has none.
    double cost = 0.0;
    std::int64_t refusals = 0;

    [[nodiscard]] std::int64_t tokens() const noexcept {
        return prompt_tokens + completion_tokens;
    }

    UsageCounts& operator+=(const UsageCounts& other) noexcept;
};

/// One row: what one credential of one person used on one backend in one
/// day. A view in the secrets rule's sense: names and counts alone.
struct UsageRow {
    /// The local calendar day, `YYYY-MM-DD`.
    std::string day{};
    /// A member's `p_` id, `owner`, or `anonymous`.
    std::string person{};
    /// The credential's registry name (a device's or an app's); empty for
    /// the admin token or an anonymous caller.
    std::string credential{};
    /// `device`, `app`, `admin`, `anonymous`, or `local` for a child.
    std::string credential_kind{};
    std::string backend{};
    /// Whether the backend's provider says each call costs money.
    bool metered = false;
    UsageCounts counts{};
    /// The last count's time, RFC 3339 UTC.
    std::string last_used{};
};

/// What a read found.
struct UsageRead {
    std::vector<UsageRow> rows{};
    /// False when a month in range could not be read: a limit must then
    /// refuse rather than read it as nothing used.
    bool ok = true;
    std::vector<std::string> warnings{};
};

/// The local calendar day `when` falls on, `YYYY-MM-DD`.
[[nodiscard]] std::string local_day(std::chrono::system_clock::time_point when);

/// A limit's period: `day`, `week` (from Monday) or `month`, on the server's
/// local calendar.
struct Period {
    std::string unit{};
    /// The first day in it, `YYYY-MM-DD`.
    std::string start{};
    /// The first day after it.
    std::string end{};
    /// Local midnight at `end`.
    std::chrono::system_clock::time_point resets{};
};

/// Whether `unit` is a period word.
[[nodiscard]] bool is_period(std::string_view unit) noexcept;

/// The period of `unit` holding `when`. An unknown unit is read as `month`.
[[nodiscard]] Period period_of(std::string_view unit, std::chrono::system_clock::time_point when);

/// `day` moved by `days` on the calendar.
[[nodiscard]] std::string add_days(std::string_view day, int days);

/// Whether `text` is a calendar day `YYYY-MM-DD`.
[[nodiscard]] bool is_day(std::string_view text) noexcept;

class Ledger {
public:
    using Clock = std::function<std::chrono::system_clock::time_point()>;

    /// The ledger over `dir` (the layout's `usage_dir()`); `clock` stands in
    /// for the system clock in tests.
    explicit Ledger(std::filesystem::path dir, Clock clock = {});

    /// Adds `delta`'s counts to its row (matched by everything but the
    /// counts), in its day's month file, under the month's lock. `day` and
    /// `last_used` are filled from the clock when empty. False, with
    /// `error`, when nothing was written: the lock not taken, the month
    /// unreadable (never overwritten), or the write failed.
    bool add(UsageRow delta, std::string* error = nullptr);

    /// Every row whose day is in `[from, to)`, reading the months between.
    [[nodiscard]] UsageRead read(std::string_view from, std::string_view to) const;

    /// The earliest day any kept month holds a row for, or nullopt.
    [[nodiscard]] std::optional<std::string> earliest_day() const;

    [[nodiscard]] std::chrono::system_clock::time_point now() const;

    [[nodiscard]] const std::filesystem::path& dir() const noexcept {
        return dir_;
    }

    /// `<dir>/<YYYY-MM>.json`.
    [[nodiscard]] std::filesystem::path month_path(std::string_view month) const;

private:
    std::filesystem::path dir_;
    Clock clock_;
};

}  // namespace apogee::usage
