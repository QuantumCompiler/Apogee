#include "operations/usage_view.h"

#include <algorithm>
#include <iomanip>
#include <map>
#include <optional>
#include <sstream>
#include <utility>

#include "scope/meter.h"
#include "scope/scope.h"

namespace apogee::operations {
namespace {

nlohmann::json counts_json(const usage::UsageCounts& counts) {
    return nlohmann::json{{"requests", counts.requests},
                          {"calls", counts.calls},
                          {"prompt_tokens", counts.prompt_tokens},
                          {"completion_tokens", counts.completion_tokens},
                          {"estimated_tokens", counts.estimated_tokens},
                          {"cost", counts.cost},
                          // Cost is never a bill: always estimated from the
                          // owner's prices (63c).
                          {"cost_estimated", counts.cost > 0.0},
                          {"refusals", counts.refusals}};
}

/// One person's rows, gathered.
struct Gathered {
    usage::UsageCounts total{};
    std::string last_used{};
    std::map<std::string, std::pair<bool, usage::UsageCounts>> by_backend{};
    std::map<std::pair<std::string, std::string>, usage::UsageCounts> by_credential{};
    std::map<std::string, usage::UsageCounts> by_day{};
};

void gather(Gathered& into, const usage::UsageRow& row) {
    into.total += row.counts;
    into.last_used = std::max(into.last_used, row.last_used);
    auto& backend = into.by_backend[row.backend];
    backend.first = backend.first || row.metered;
    backend.second += row.counts;
    into.by_credential[{row.credential, row.credential_kind}] += row.counts;
    into.by_day[row.day] += row.counts;
}

nlohmann::json person_usage(const PersonRef& person, const Gathered& rows,
                            const std::optional<secrets::Person>& member,
                            const usage::Ledger& ledger, bool days) {
    nlohmann::json out{
        {"id", person.id}, {"name", person.name}, {"owner", person.id == secrets::kOwnerWord}};
    nlohmann::json used = counts_json(rows.total);
    used.erase("refusals");
    out["used"] = std::move(used);
    out["limit"] = nullptr;
    out["remaining"] = nullptr;
    out["over"] = nullptr;
    if (member.has_value() && member->allowance.limit.has_value()) {
        const secrets::AllowanceLimit& limit = *member->allowance.limit;
        const usage::Period period = usage::period_of(limit.period, ledger.now());
        out["limit"] = {{"unit", limit.unit},     {"amount", limit.amount},
                        {"period", limit.period}, {"text", scope::limit_text(limit)},
                        {"start", period.start},  {"resets_on", period.end}};
        if (const std::optional<double> spent =
                scope::period_used(ledger, member->id, limit, ledger.now())) {
            out["limit"]["used"] = *spent;
            out["remaining"] = std::max(0.0, limit.amount - *spent);
            out["over"] = std::max(0.0, *spent - limit.amount);
        }
    }
    out["refusals"] = rows.total.refusals;
    out["last_used"] =
        rows.last_used.empty() ? nlohmann::json(nullptr) : nlohmann::json(rows.last_used);
    nlohmann::json backends = nlohmann::json::array();
    for (const auto& [name, entry] : rows.by_backend) {
        nlohmann::json row = counts_json(entry.second);
        row["backend"] = name;
        row["metered"] = entry.first;
        backends.push_back(std::move(row));
    }
    out["by_backend"] = std::move(backends);
    nlohmann::json credentials = nlohmann::json::array();
    for (const auto& [key, counts] : rows.by_credential) {
        nlohmann::json row = counts_json(counts);
        row["credential"] = key.first;
        row["kind"] = key.second;
        credentials.push_back(std::move(row));
    }
    out["by_credential"] = std::move(credentials);
    if (days) {
        nlohmann::json list = nlohmann::json::array();
        for (const auto& [day, counts] : rows.by_day) {
            nlohmann::json row = counts_json(counts);
            row["day"] = day;
            list.push_back(std::move(row));
        }
        out["days"] = std::move(list);
    }
    return out;
}

std::string money(double value) {
    std::ostringstream out;
    out << std::fixed << std::setprecision(2) << value;
    return out.str();
}

std::string column(const std::string& text, std::size_t width) {
    return text.size() >= width ? text + " " : text + std::string(width - text.size(), ' ');
}

std::string grouped(std::int64_t value) {
    std::string digits = std::to_string(value);
    for (int at = static_cast<int>(digits.size()) - 3; at > 0; at -= 3) {
        digits.insert(static_cast<std::size_t>(at), ",");
    }
    return digits;
}

std::int64_t int_at(const nlohmann::json& row, const char* key) {
    return row.value(key, std::int64_t{0});
}

std::string line_of(const nlohmann::json& row, std::string_view currency) {
    const std::int64_t tokens = int_at(row, "prompt_tokens") + int_at(row, "completion_tokens");
    std::string out = grouped(int_at(row, "requests")) + " requests, " +
                      grouped(int_at(row, "calls")) + " calls, " + grouped(tokens) + " tokens";
    if (const std::int64_t estimated = int_at(row, "estimated_tokens"); estimated > 0) {
        out += " (" + grouped(estimated) + " estimated)";
    }
    if (const double cost = row.value("cost", 0.0); cost > 0.0) {
        out += ", about " + money(cost) + " " + std::string{currency} + " estimated";
    }
    if (const std::int64_t refusals = int_at(row, "refusals"); refusals > 0) {
        out += ", " + grouped(refusals) + " refused";
    }
    return out;
}

}  // namespace

std::string usage_query_refusal(const UsageQuery& query) {
    if (!usage::is_period(query.period)) {
        return "--period " + query.period + " -- day, week or month";
    }
    if (!query.since.empty() && !usage::is_day(query.since)) {
        return "--since " + query.since + " -- a day, YYYY-MM-DD";
    }
    if (!query.by.empty() && query.by != "backend" && query.by != "credential" &&
        query.by != "day") {
        return "--by " + query.by + " -- backend, credential or day";
    }
    return {};
}

nlohmann::json usage_document(const usage::Ledger& ledger, const secrets::PeopleRegistry& people,
                              const UsageQuery& query, std::string_view currency,
                              std::string& error) {
    error = usage_query_refusal(query);
    if (!error.empty()) {
        return nullptr;
    }
    // Who: the people a word names, and on `all` anyone else the ledger
    // counted (anonymous callers, a member since removed).
    std::vector<PersonRef> named;
    if (query.person == usage::kAnonymousPerson) {
        named.push_back(PersonRef{.id = std::string{usage::kAnonymousPerson},
                                  .name = std::string{usage::kAnonymousPerson},
                                  .folder = {}});
    } else {
        named = people_named(people, query.person, error);
        if (!error.empty()) {
            return nullptr;
        }
    }
    const auto now = ledger.now();
    usage::Period period = usage::period_of(query.period, now);
    if (!query.since.empty()) {
        period.unit = "since";
        period.start = query.since;
        period.end = usage::add_days(usage::local_day(now), 1);
    }
    const usage::UsageRead read = ledger.read(period.start, period.end);
    std::map<std::string, Gathered> rows;
    for (const usage::UsageRow& row : read.rows) {
        gather(rows[row.person], row);
    }
    if (query.person == "all") {
        for (const auto& [id, gathered] : rows) {
            const bool listed = std::ranges::any_of(
                named, [&id](const PersonRef& person) { return person.id == id; });
            if (!listed) {
                // A member since removed (63a) stays in past months under
                // their id.
                named.push_back(PersonRef{
                    .id = id,
                    .name = id.starts_with(secrets::kPersonIdPrefix) ? "a removed person" : id,
                    .folder = {}});
            }
        }
    }
    nlohmann::json list = nlohmann::json::array();
    for (const PersonRef& person : named) {
        std::optional<secrets::Person> member;
        for (const secrets::Person& candidate : people.list()) {
            if (candidate.id == person.id) {
                member = candidate;
            }
        }
        const auto found = rows.find(person.id);
        list.push_back(person_usage(person, found == rows.end() ? Gathered{} : found->second,
                                    member, ledger, query.by == "day"));
    }
    nlohmann::json out{
        {"object", "usage"},
        {"period", {{"unit", period.unit}, {"start", period.start}, {"end", period.end}}},
        {"currency", std::string{currency}},
        {"people", std::move(list)}};
    if (!read.warnings.empty()) {
        out["warnings"] = read.warnings;
    }
    return out;
}

std::string render_usage(const nlohmann::json& document, std::string_view by) {
    const std::string currency = document.value("currency", std::string{"USD"});
    const nlohmann::json period = document.value("period", nlohmann::json::object());
    std::ostringstream out;
    out << "Usage from " << period.value("start", std::string{}) << " up to "
        << period.value("end", std::string{}) << " (not including it):\n";
    for (const nlohmann::json& person : document.value("people", nlohmann::json::array())) {
        nlohmann::json used = person.value("used", nlohmann::json::object());
        used["refusals"] = person.value("refusals", std::int64_t{0});
        out << "  " << column(person.value("name", std::string{}), 14) << line_of(used, currency);
        if (const auto limit = person.find("limit"); limit != person.end() && limit->is_object()) {
            out << "; limit " << limit->value("text", std::string{});
            if (const auto left = person.find("remaining");
                left != person.end() && left->is_number()) {
                const bool tokens = limit->value("unit", std::string{}) == "tokens";
                const double value = left->get<double>();
                out << ", "
                    << (tokens ? grouped(static_cast<std::int64_t>(value)) + " tokens"
                               : money(value) + " " + currency)
                    << " left until " << limit->value("resets_on", std::string{});
                if (const double over = person.value("over", 0.0); over > 0.0) {
                    out << " (over by "
                        << (tokens ? grouped(static_cast<std::int64_t>(over)) : money(over)) << ")";
                }
            }
        }
        out << "\n";
        const char* key = by == "credential" ? "by_credential"
                          : by == "day"      ? "days"
                          : by == "backend"  ? "by_backend"
                                             : nullptr;
        if (key == nullptr) {
            continue;
        }
        for (const nlohmann::json& row : person.value(key, nlohmann::json::array())) {
            std::string label;
            if (by == "credential") {
                label = row.value("credential", std::string{});
                label = (label.empty() ? std::string{"-"} : label) + " (" +
                        row.value("kind", std::string{}) + ")";
            } else if (by == "day") {
                label = row.value("day", std::string{});
            } else {
                label = row.value("backend", std::string{}) +
                        (row.value("metered", false) ? " (metered)" : "");
            }
            out << "      " << column(label, 24) << line_of(row, currency) << "\n";
        }
    }
    for (const nlohmann::json& warning : document.value("warnings", nlohmann::json::array())) {
        out << "warning: " << warning.get<std::string>() << "\n";
    }
    return out.str();
}

}  // namespace apogee::operations
