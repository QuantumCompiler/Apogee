#include "scope/meter.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <ctime>
#include <sstream>
#include <utility>

#include "harness/lanes.h"
#include "scope/scope.h"
#include "secrets/people.h"

namespace apogee::scope {

namespace {

constexpr double kNoticeShare = 0.8;
constexpr double kPerMillion = 1'000'000.0;

[[nodiscard]] bool is_member(const MeterCaller& caller) {
    return caller.allowance.has_value() && caller.person.starts_with(secrets::kPersonIdPrefix);
}

[[nodiscard]] std::string grouped(long long value) {
    std::string digits = std::to_string(value);
    for (int at = static_cast<int>(digits.size()) - 3; at > 0; at -= 3) {
        digits.insert(static_cast<std::size_t>(at), ",");
    }
    return digits;
}

[[nodiscard]] std::string amount_words(const secrets::AllowanceLimit& limit, double value) {
    if (limit.unit == "tokens") {
        return grouped(static_cast<long long>(std::llround(value)));
    }
    std::ostringstream out;
    out.setf(std::ios::fixed);
    out.precision(2);
    out << value;
    return out.str();
}

/// `November`, `the week of 2026-11-30`, `2026-12-06`.
[[nodiscard]] std::string period_words(const usage::Period& period) {
    static constexpr std::array<const char*, 12> kMonths{
        "January", "February", "March",     "April",   "May",      "June",
        "July",    "August",   "September", "October", "November", "December"};
    if (period.unit == "month") {
        const int month = std::stoi(period.start.substr(5, 2));
        return kMonths.at(static_cast<std::size_t>(month - 1));
    }
    if (period.unit == "week") {
        return "the week of " + period.start;
    }
    return period.start;
}

}  // namespace

double estimated_cost(const harness::Usage& usage, const harness::BackendPrice& price) noexcept {
    return (static_cast<double>(usage.prompt_tokens) * price.input_per_million +
            static_cast<double>(usage.completion_tokens) * price.output_per_million) /
           kPerMillion;
}

std::map<std::string, harness::BackendPrice, std::less<>> prices_of(const harness::Config& config) {
    std::map<std::string, harness::BackendPrice, std::less<>> out;
    for (const auto& [name, entry] : config.backends) {
        if (entry.price.has_value()) {
            out.emplace(name, *entry.price);
        }
    }
    return out;
}

std::optional<double> period_used(const usage::Ledger& ledger, std::string_view person,
                                  const secrets::AllowanceLimit& limit,
                                  std::chrono::system_clock::time_point when) {
    const usage::Period period = usage::period_of(limit.period, when);
    const usage::UsageRead read = ledger.read(period.start, period.end);
    if (!read.ok) {
        return std::nullopt;
    }
    double used = 0.0;
    for (const usage::UsageRow& row : read.rows) {
        if (row.person != person || !row.metered) {
            continue;
        }
        used += limit.unit == "tokens" ? static_cast<double>(row.counts.tokens()) : row.counts.cost;
    }
    return used;
}

PersonMeter::PersonMeter(std::shared_ptr<const MeterShared> shared, MeterCaller caller,
                         std::map<std::string, harness::BackendPrice, std::less<>> prices)
    : shared_{std::move(shared)}, caller_{std::move(caller)}, prices_{std::move(prices)} {}

std::optional<harness::GateRefusal> PersonMeter::decide(std::string_view backend, bool metered,
                                                        std::optional<double>* left) const {
    if (!metered || !is_member(caller_)) {
        return std::nullopt;  // local calls and the owner's are never refused
    }
    const secrets::Allowance& allowance = *caller_.allowance;
    const std::string who =
        caller_.person_name.empty() ? std::string{"This person"} : caller_.person_name;
    const std::string locals =
        caller_.local_backends.empty() ? std::string{"none is granted"} : [&] {
            std::string out;
            for (const std::string& name : caller_.local_backends) {
                out += (out.empty() ? "" : ", ") + name;
            }
            return out;
        }();
    harness::GateRefusal refusal{.backend = std::string{backend}};
    const bool granted = std::ranges::any_of(allowance.cloud, [&](const std::string& name) {
        return name.size() == backend.size() &&
               std::equal(name.begin(), name.end(), backend.begin(), [](char a, char b) {
                   return std::tolower(static_cast<unsigned char>(a)) ==
                          std::tolower(static_cast<unsigned char>(b));
               });
    });
    const auto now = shared_->ledger->now();
    if (!granted || !allowance.limit.has_value()) {
        refusal.message = who + "'s access holds no cloud grant for '" + std::string{backend} +
                          "': the owner grants one on the server with " +
                          cloud_line(caller_.person_name, backend) +
                          ". This server's local models are still " + who + "'s: " + locals + ".";
        refusal.retry_after_seconds = 3600;
        refusal.resets_on = usage::local_day(now);
        return refusal;
    }
    const secrets::AllowanceLimit& limit = *allowance.limit;
    if (limit.unit == "cost" && prices_.find(backend) == prices_.end()) {
        // A cost limit over a backend that lost its price (63c) cannot be
        // counted, so it is held, never spent unlimited.
        refusal.message = who + "'s cloud allowance is a cost, and '" + std::string{backend} +
                          "' has no price to count it by, so its calls are held until the "
                          "owner states one. This server's local models are still " +
                          who + "'s: " + locals + ".";
        refusal.retry_after_seconds = 3600;
        refusal.resets_on = usage::local_day(now);
        return refusal;
    }
    const usage::Period period = usage::period_of(limit.period, now);
    refusal.resets_on = period.end;
    refusal.retry_after_seconds = std::max<long long>(
        1, std::chrono::duration_cast<std::chrono::seconds>(period.resets - now).count());
    const std::optional<double> used = period_used(*shared_->ledger, caller_.person, limit, now);
    if (!used.has_value()) {
        refusal.message = who +
                          "'s cloud allowance cannot be read right now (the usage "
                          "ledger's month is unreadable), so metered calls are held "
                          "until it is repaired. This server's local models are still " +
                          who + "'s: " + locals + ".";
        refusal.retry_after_seconds = 60;
        return refusal;
    }
    if (*used >= limit.amount) {
        const std::string unit =
            limit.unit == "tokens" ? std::string{" tokens"} : " (estimated cost)";
        refusal.message = who + "'s cloud allowance for " + period_words(period) + " is used up (" +
                          amount_words(limit, *used) + " of " + amount_words(limit, limit.amount) +
                          unit + "). It resets on " + period.end +
                          ". This server's local models are still " + who + "'s: " + locals + ".";
        return refusal;
    }
    if (left != nullptr) {
        *left = limit.amount - *used;
    }
    // The once-a-period notice at 80% (the people registry's mark decides
    // which call says it), through the thread's status sink: the turn's
    // reporter, the harness plane's notice event.
    if (*used >= kNoticeShare * limit.amount && shared_->notify_once) {
        try {
            if (shared_->notify_once(caller_.person, limit.period + ":" + period.start)) {
                if (const harness::StatusSink& sink = harness::current_status_sink(); sink) {
                    harness::StatusEvent notice;
                    notice.type = harness::StatusEvent::Type::Notice;
                    notice.detail = who + " has used " + amount_words(limit, *used) + " of " +
                                    amount_words(limit, limit.amount) +
                                    (limit.unit == "tokens" ? " tokens" : " (estimated cost)") +
                                    " of the cloud allowance for " + period_words(period) +
                                    "; it resets on " + period.end + ".";
                    sink(notice);
                }
            }
        } catch (...) {  // NOLINT(bugprone-empty-catch): a notice is never worth a call
        }
    }
    return std::nullopt;
}

std::optional<harness::GateRefusal> PersonMeter::would_refuse(std::string_view backend,
                                                              bool metered) const {
    return decide(backend, metered, nullptr);
}

std::optional<harness::GateRefusal> PersonMeter::admit(std::string_view backend, bool metered,
                                                       harness::ChatRequest* request) {
    std::optional<double> left;
    std::optional<harness::GateRefusal> refusal = decide(backend, metered, &left);
    if (refusal.has_value()) {
        // Counted, and the first of a person's period told to the audit.
        bool first = false;
        if (is_member(caller_) && caller_.allowance->limit.has_value()) {
            const usage::Period period =
                usage::period_of(caller_.allowance->limit->period, shared_->ledger->now());
            const usage::UsageRead read = shared_->ledger->read(period.start, period.end);
            first = read.ok && std::ranges::none_of(read.rows, [&](const usage::UsageRow& row) {
                        return row.person == caller_.person && row.counts.refusals > 0;
                    });
        }
        add(backend, metered, usage::UsageCounts{.refusals = 1});
        if (first && shared_->on_first_refusal) {
            try {
                shared_->on_first_refusal(caller_.person, backend);
            } catch (...) {  // NOLINT(bugprone-empty-catch): the trail never fails the call
            }
        }
        return refusal;
    }
    // Lower the bound to what the limit leaves, when that is smaller: the
    // overshoot is then at most this call's prompt.
    if (left.has_value() && request != nullptr) {
        double tokens = *left;
        if (caller_.allowance->limit->unit == "cost") {
            const auto price = prices_.find(backend);
            tokens = price != prices_.end() && price->second.output_per_million > 0.0
                         ? *left / price->second.output_per_million * kPerMillion
                         : -1.0;
        }
        if (tokens >= 0.0) {
            const auto bound = std::max<std::int64_t>(1, static_cast<std::int64_t>(tokens));
            if (!request->max_tokens.has_value() || *request->max_tokens > bound) {
                request->max_tokens = bound;
            }
        }
    }
    return std::nullopt;
}

void PersonMeter::record(std::string_view backend, bool metered, const harness::Usage& usage,
                         bool estimated) noexcept {
    usage::UsageCounts counts{.calls = 1,
                              .prompt_tokens = usage.prompt_tokens,
                              .completion_tokens = usage.completion_tokens,
                              .estimated_tokens = estimated ? usage.total_tokens() : 0};
    if (metered) {
        if (const auto price = prices_.find(backend); price != prices_.end()) {
            counts.cost = estimated_cost(usage, price->second);
        }
    }
    add(backend, metered, counts);
}

void PersonMeter::count_request(std::string_view backend, bool metered) noexcept {
    add(backend, metered, usage::UsageCounts{.requests = 1});
}

void PersonMeter::add(std::string_view backend, bool metered, usage::UsageCounts counts) noexcept {
    try {
        usage::UsageRow row;
        row.person = caller_.person;
        row.credential = caller_.credential;
        row.credential_kind = caller_.credential_kind;
        row.backend = std::string{backend};
        row.metered = metered;
        row.counts = counts;
        (void)shared_->ledger->add(std::move(row));
    } catch (...) {  // NOLINT(bugprone-empty-catch): a count is never worth a call
    }
}

}  // namespace apogee::scope
