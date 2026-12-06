#include "usage/ledger.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <sstream>
#include <utility>

#include "contracts/config_edit.h"
#include "contracts/layout.h"
#include "contracts/utf8.h"
#include "platform/file_lock.h"
#include "platform/platform.h"

namespace apogee::usage {

namespace {

constexpr std::chrono::milliseconds kLockWait{10000};

/// A civil date as numbers.
struct Civil {
    int year = 1970;
    int month = 1;
    int day = 1;
};

/// Days since 1970-01-01 for a proleptic Gregorian date (Howard Hinnant's
/// `days_from_civil`).
[[nodiscard]] long long days_from_civil(Civil date) noexcept {
    const int y = date.year - (date.month <= 2 ? 1 : 0);
    const int era = (y >= 0 ? y : y - 399) / 400;
    const auto yoe = static_cast<unsigned>(y - era * 400);
    const auto mp = static_cast<unsigned>(date.month + (date.month > 2 ? -3 : 9));
    const unsigned doy = (153 * mp + 2) / 5 + static_cast<unsigned>(date.day) - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return static_cast<long long>(era) * 146097 + static_cast<long long>(doe) - 719468;
}

[[nodiscard]] Civil civil_from_days(long long z) noexcept {
    z += 719468;
    const long long era = (z >= 0 ? z : z - 146096) / 146097;
    const auto doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const long long y = static_cast<long long>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp < 10 ? mp + 3 : mp - 9;
    return Civil{.year = static_cast<int>(y + (m <= 2 ? 1 : 0)),
                 .month = static_cast<int>(m),
                 .day = static_cast<int>(d)};
}

[[nodiscard]] std::string day_text(Civil date) {
    std::array<char, 16> out{};
    (void)std::snprintf(out.data(), out.size(), "%04d-%02d-%02d", date.year, date.month, date.day);
    return out.data();
}

[[nodiscard]] Civil parse_day(std::string_view text) {
    Civil date;
    if (!is_day(text)) {
        return date;
    }
    const auto number = [&](std::size_t at, std::size_t length) {
        int value = 0;
        for (std::size_t i = at; i < at + length; ++i) {
            value = value * 10 + (text[i] - '0');
        }
        return value;
    };
    date.year = number(0, 4);
    date.month = number(5, 2);
    date.day = number(8, 2);
    return date;
}

/// Local midnight at the start of `date`, by the system's zone.
[[nodiscard]] std::chrono::system_clock::time_point local_midnight(Civil date) {
    std::tm local{};
    local.tm_year = date.year - 1900;
    local.tm_mon = date.month - 1;
    local.tm_mday = date.day;
    local.tm_isdst = -1;
    const std::time_t seconds = std::mktime(&local);
    return std::chrono::system_clock::from_time_t(seconds);
}

[[nodiscard]] std::string month_of(std::string_view day) {
    return std::string{day.substr(0, 7)};
}

[[nodiscard]] std::string next_month(std::string_view month) {
    Civil date = parse_day(std::string{month} + "-01");
    date.month += 1;
    if (date.month > 12) {
        date.month = 1;
        date.year += 1;
    }
    return month_of(day_text(date));
}

/// Whether the two rows are the same row, counts aside.
[[nodiscard]] bool same_row(const UsageRow& a, const UsageRow& b) {
    return a.day == b.day && a.person == b.person && a.credential == b.credential &&
           a.credential_kind == b.credential_kind && a.backend == b.backend &&
           a.metered == b.metered;
}

[[nodiscard]] nlohmann::json row_json(const UsageRow& row) {
    return nlohmann::json{{"day", row.day},
                          {"person", row.person},
                          {"credential", row.credential},
                          {"credential_kind", row.credential_kind},
                          {"backend", row.backend},
                          {"metered", row.metered},
                          {"requests", row.counts.requests},
                          {"calls", row.counts.calls},
                          {"prompt_tokens", row.counts.prompt_tokens},
                          {"completion_tokens", row.counts.completion_tokens},
                          {"estimated_tokens", row.counts.estimated_tokens},
                          {"cost", row.counts.cost},
                          {"refusals", row.counts.refusals},
                          {"last_used", row.last_used}};
}

[[nodiscard]] std::string text_of(const nlohmann::json& entry, const char* key) {
    const auto found = entry.find(key);
    return found != entry.end() && found->is_string() ? found->get<std::string>() : std::string{};
}

[[nodiscard]] std::int64_t count_of(const nlohmann::json& entry, const char* key) {
    const auto found = entry.find(key);
    return found != entry.end() && found->is_number_integer() ? found->get<std::int64_t>() : 0;
}

[[nodiscard]] UsageRow row_from(const nlohmann::json& entry) {
    UsageRow row;
    row.day = text_of(entry, "day");
    row.person = text_of(entry, "person");
    row.credential = text_of(entry, "credential");
    row.credential_kind = text_of(entry, "credential_kind");
    row.backend = text_of(entry, "backend");
    row.metered = entry.value("metered", false);
    row.counts.requests = count_of(entry, "requests");
    row.counts.calls = count_of(entry, "calls");
    row.counts.prompt_tokens = count_of(entry, "prompt_tokens");
    row.counts.completion_tokens = count_of(entry, "completion_tokens");
    row.counts.estimated_tokens = count_of(entry, "estimated_tokens");
    if (const auto cost = entry.find("cost"); cost != entry.end() && cost->is_number()) {
        row.counts.cost = cost->get<double>();
    }
    row.counts.refusals = count_of(entry, "refusals");
    row.last_used = text_of(entry, "last_used");
    return row;
}

/// One month file, read. `exists` false for a month never written.
struct Month {
    bool exists = false;
    bool ok = true;
    std::string warning{};
    std::vector<UsageRow> rows{};
};

[[nodiscard]] Month read_month(const std::filesystem::path& path) {
    Month month;
    std::error_code code;
    if (!std::filesystem::exists(path, code)) {
        return month;
    }
    month.exists = true;
    std::ifstream in{path, std::ios::binary};
    std::stringstream buffer;
    buffer << in.rdbuf();
    const nlohmann::json root = nlohmann::json::parse(buffer.str(), nullptr, false);
    const auto rows = root.is_object() ? root.find("rows") : root.end();
    if (!in || root.is_discarded() || !root.is_object() || rows == root.end() ||
        !rows->is_array()) {
        month.ok = false;
        month.warning = "the usage ledger's month " + path.filename().string() +
                        " is not the expected JSON; it is read as empty and never overwritten "
                        "until it is repaired or removed";
        return month;
    }
    for (const nlohmann::json& entry : *rows) {
        if (entry.is_object()) {
            month.rows.push_back(row_from(entry));
        }
    }
    return month;
}

void write_month(const std::filesystem::path& path, std::string_view month,
                 const std::vector<UsageRow>& rows) {
    nlohmann::json list = nlohmann::json::array();
    for (const UsageRow& row : rows) {
        list.push_back(row_json(row));
    }
    const nlohmann::json root{
        {"version", kLedgerVersion}, {"month", std::string{month}}, {"rows", std::move(list)}};
    harness::write_file_atomically(
        path, root.dump(1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n",
        /*private_mode=*/true);
}

/// Removes month files older than the kept window ending at `month`.
void prune(const std::filesystem::path& dir, std::string_view month) {
    Civil oldest = parse_day(std::string{month} + "-01");
    oldest.month -= (kKeepMonths - 1);
    while (oldest.month < 1) {
        oldest.month += 12;
        oldest.year -= 1;
    }
    const std::string keep_from = month_of(day_text(oldest));
    std::error_code code;
    for (std::filesystem::directory_iterator it{dir, code}, end; !code && it != end;
         it.increment(code)) {
        const std::string name = it->path().filename().string();
        // Only the ledger's own month files: `YYYY-MM.json`.
        if (name.size() != 12 || !name.ends_with(".json") || !is_day(name.substr(0, 7) + "-01")) {
            continue;
        }
        if (name.substr(0, 7) < keep_from) {
            std::error_code removed;
            std::filesystem::remove(it->path(), removed);
        }
    }
}

}  // namespace

UsageCounts& UsageCounts::operator+=(const UsageCounts& other) noexcept {
    requests += other.requests;
    calls += other.calls;
    prompt_tokens += other.prompt_tokens;
    completion_tokens += other.completion_tokens;
    estimated_tokens += other.estimated_tokens;
    cost += other.cost;
    refusals += other.refusals;
    return *this;
}

std::string local_day(std::chrono::system_clock::time_point when) {
    const platform::LocalDate date = platform::local_date(when);
    return day_text(Civil{.year = date.year, .month = date.month, .day = date.day});
}

bool is_period(std::string_view unit) noexcept {
    return unit == "day" || unit == "week" || unit == "month";
}

bool is_day(std::string_view text) noexcept {
    if (text.size() != 10 || text[4] != '-' || text[7] != '-') {
        return false;
    }
    for (const std::size_t i : {0U, 1U, 2U, 3U, 5U, 6U, 8U, 9U}) {
        if (text[i] < '0' || text[i] > '9') {
            return false;
        }
    }
    const int month = (text[5] - '0') * 10 + (text[6] - '0');
    const int day = (text[8] - '0') * 10 + (text[9] - '0');
    return month >= 1 && month <= 12 && day >= 1 && day <= 31;
}

std::string add_days(std::string_view day, int days) {
    return day_text(civil_from_days(days_from_civil(parse_day(day)) + days));
}

Period period_of(std::string_view unit, std::chrono::system_clock::time_point when) {
    const platform::LocalDate local = platform::local_date(when);
    const Civil today{.year = local.year, .month = local.month, .day = local.day};
    Period period;
    Civil start = today;
    Civil end = today;
    if (unit == "day") {
        period.unit = "day";
        end = civil_from_days(days_from_civil(today) + 1);
    } else if (unit == "week") {
        period.unit = "week";
        // Monday starts the week: weekday 0 is Sunday.
        const int back = (local.weekday + 6) % 7;
        start = civil_from_days(days_from_civil(today) - back);
        end = civil_from_days(days_from_civil(start) + 7);
    } else {
        period.unit = "month";
        start.day = 1;
        end = start;
        end.month += 1;
        if (end.month > 12) {
            end.month = 1;
            end.year += 1;
        }
    }
    period.start = day_text(start);
    period.end = day_text(end);
    period.resets = local_midnight(end);
    return period;
}

Ledger::Ledger(std::filesystem::path dir, Clock clock)
    : dir_{std::move(dir)}, clock_{std::move(clock)} {}

std::chrono::system_clock::time_point Ledger::now() const {
    return clock_ ? clock_() : std::chrono::system_clock::now();
}

std::filesystem::path Ledger::month_path(std::string_view month) const {
    return dir_ / (std::string{month} + ".json");
}

bool Ledger::add(UsageRow delta, std::string* error) {
    const auto fail = [&](std::string why) {
        if (error != nullptr) {
            *error = std::move(why);
        }
        return false;
    };
    try {
        const auto when = now();
        if (delta.day.empty()) {
            delta.day = local_day(when);
        }
        if (delta.last_used.empty()) {
            delta.last_used = platform::utc_time(when, "%Y-%m-%dT%H:%M:%SZ");
        }
        // Names reach it from the wire: mended and bounded as the audit's are.
        for (std::string* field :
             {&delta.person, &delta.credential, &delta.credential_kind, &delta.backend}) {
            if (field->size() > 256) {
                field->resize(256);
            }
            *field = harness::valid_utf8(*field);
        }
        const std::string month = month_of(delta.day);
        if (const std::string made = harness::create_private_folders(dir_); !made.empty()) {
            return fail(made);
        }
        const std::filesystem::path path = month_path(month);
        platform::FileLock::Refusal refusal;
        const std::optional<platform::FileLock> lock =
            platform::FileLock::acquire(dir_ / (month + ".json.lock"), kLockWait, refusal);
        if (!lock.has_value()) {
            return fail("the usage ledger's lock was not taken: " + refusal.error);
        }
        Month current = read_month(path);
        if (!current.ok) {
            return fail(current.warning);
        }
        if (!current.exists) {
            prune(dir_, month);
        }
        bool merged = false;
        for (UsageRow& row : current.rows) {
            if (same_row(row, delta)) {
                row.counts += delta.counts;
                row.last_used = std::max(row.last_used, delta.last_used);
                merged = true;
                break;
            }
        }
        if (!merged) {
            current.rows.push_back(std::move(delta));
        }
        write_month(path, month, current.rows);
        return true;
    } catch (const std::exception& e) {
        return fail(std::string{"the usage ledger could not be written: "} + e.what());
    }
}

UsageRead Ledger::read(std::string_view from, std::string_view to) const {
    UsageRead out;
    if (!is_day(from) || !is_day(to) || !(from < to)) {
        return out;
    }
    const std::string last = month_of(add_days(to, -1));
    for (std::string month = month_of(from); month <= last; month = next_month(month)) {
        Month read = read_month(month_path(month));
        if (!read.ok) {
            out.ok = false;
            out.warnings.push_back(std::move(read.warning));
            continue;
        }
        for (UsageRow& row : read.rows) {
            if (row.day >= from && row.day < to) {
                out.rows.push_back(std::move(row));
            }
        }
    }
    return out;
}

std::optional<std::string> Ledger::earliest_day() const {
    std::optional<std::string> earliest;
    std::error_code code;
    for (std::filesystem::directory_iterator it{dir_, code}, end; !code && it != end;
         it.increment(code)) {
        const std::string name = it->path().filename().string();
        if (name.size() != 12 || !name.ends_with(".json")) {
            continue;
        }
        for (const UsageRow& row : read_month(it->path()).rows) {
            if (!earliest.has_value() || row.day < *earliest) {
                earliest = row.day;
            }
        }
    }
    return earliest;
}

}  // namespace apogee::usage
