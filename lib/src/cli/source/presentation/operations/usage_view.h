#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <string>
#include <string_view>
#include <vector>

#include "operations/person_meta.h"
#include "secrets/people.h"
#include "usage/ledger.h"

/// The usage document (63c): what each person a server serves used, read
/// from the usage ledger -- one builder, so `apogee usage --output-format
/// json`, `GET /v1/admin/usage` and a member's `GET /v1/harness/usage`
/// answer alike.
///
/// `{"object": "usage", "period": {unit, start, end}, "currency", "people":
/// [{id, name, owner, limit, used: {requests, calls, prompt_tokens,
/// completion_tokens, estimated_tokens, cost, cost_estimated}, remaining,
/// over, refusals, last_used, by_backend, by_credential}]}`; `by: day` adds
/// each person's `days`. Names and counts only: never a key, a prompt or an
/// answer -- the ledger holds none.
namespace apogee::operations {

/// What a usage read asks.
struct UsageQuery {
    /// `all`, `owner`, `anonymous` or a member's name.
    std::string person = "all";
    /// `day`, `week` or `month`: the period holding now.
    std::string period = "month";
    /// A day `YYYY-MM-DD`: from it to today, instead of `period`.
    std::string since{};
    /// Empty, `backend`, `credential` or `day`: what the text groups by
    /// (the JSON always carries `by_backend` and `by_credential`; `day`
    /// adds `days`).
    std::string by{};
};

/// Why `query` cannot be read, or empty: a period, `--since` or `--by` word
/// that is not one.
[[nodiscard]] std::string usage_query_refusal(const UsageQuery& query);

/// The document for `query`, or a null document with `error` naming the
/// person nobody has. `currency` is the config's `usage.currency`.
[[nodiscard]] nlohmann::json usage_document(const usage::Ledger& ledger,
                                            const secrets::PeopleRegistry& people,
                                            const UsageQuery& query, std::string_view currency,
                                            std::string& error);

/// The document's text: one row per person, then the grouping `by` asks.
[[nodiscard]] std::string render_usage(const nlohmann::json& document, std::string_view by);

}  // namespace apogee::operations
