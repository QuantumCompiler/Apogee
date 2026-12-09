#pragma once

#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "contracts/config.h"
#include "contracts/provider.h"
#include "secrets/app_scope.h"
#include "usage/ledger.h"

/// One meter, at the Harness (63c): what each person a server serves used,
/// and a member held to their cloud allowance.
///
/// **What it decides.** A `PersonMeter` is the `CallGate` for one caller --
/// a request at one of `serve`'s doors, a served task, a member's child. An
/// unmetered call (a local model, by the provider's own word) is admitted
/// and counted. A member's metered call is refused when the backend is not
/// in their `cloud` grant, or when the period's recorded metered total has
/// reached their limit; otherwise admitted, with `max_tokens` lowered to
/// what the limit leaves when that is smaller. The owner's and anonymous
/// callers are counted and never refused: the owner is never limited
/// anywhere, and an open plane was always unlimited.
///
/// **Fail closed.** A meter that cannot read its period's month refuses a
/// member's metered calls and admits their local ones.
///
/// **What it holds.** A backend name and counts -- never a `KeyResolution`,
/// a prompt or an answer. A refusal names the person, the limit, what was
/// used, when it resets and the local backends still theirs, never where a
/// key came from.
namespace apogee::scope {

/// Who a meter counts for.
struct MeterCaller {
    /// A member's `p_` id, `owner`, or `anonymous`.
    std::string person{};
    /// Their name at that moment, for the words a refusal is said in.
    std::string person_name{};
    /// The credential's registry name; empty for the admin token, an
    /// anonymous caller or a local child.
    std::string credential{};
    /// `device`, `app`, `admin`, `anonymous` or `local`.
    std::string credential_kind{};
    /// A member's allowance; null for the owner and anonymous callers.
    std::optional<secrets::Allowance> allowance{};
    /// The local backends theirs, for the refusal's last words.
    std::vector<std::string> local_backends{};
};

/// What every meter of one server shares: the ledger, the prices the
/// config states, the notice's once-a-period mark and the clock.
struct MeterShared {
    std::shared_ptr<usage::Ledger> ledger;
    /// Says whether member `id`'s 80% notice for `period` is this caller's
    /// to say (the people registry's `mark_notified`): true exactly once.
    std::function<bool(std::string_view id, std::string_view period)> notify_once{};
    /// A refusal worth the audit (the first of a person's period): told the
    /// person's id and the backend, never more.
    std::function<void(std::string_view id, std::string_view backend)> on_first_refusal{};
};

class PersonMeter final : public harness::CallGate {
public:
    /// `prices` and `currency` are the config's at the meter's start (a
    /// reload's reach the next request's meter).
    PersonMeter(std::shared_ptr<const MeterShared> shared, MeterCaller caller,
                std::map<std::string, harness::BackendPrice, std::less<>> prices);

    [[nodiscard]] std::optional<harness::GateRefusal> admit(std::string_view backend, bool metered,
                                                            harness::ChatRequest* request) override;
    void record(std::string_view backend, bool metered, const harness::Usage& usage,
                bool estimated) noexcept override;

    /// One request at a door (an OpenAI-door request, a harness turn, a
    /// command, a task round), on `backend` when it names one.
    void count_request(std::string_view backend, bool metered) noexcept;

    /// The refusal a request on `backend` would meet now, asked at a door
    /// before anything streams; nullopt when it would be admitted. Counts
    /// nothing.
    [[nodiscard]] std::optional<harness::GateRefusal> would_refuse(std::string_view backend,
                                                                   bool metered) const;

    [[nodiscard]] const MeterCaller& caller() const noexcept {
        return caller_;
    }

private:
    struct Standing;
    [[nodiscard]] std::optional<harness::GateRefusal> decide(std::string_view backend, bool metered,
                                                             std::optional<double>* left) const;
    void add(std::string_view backend, bool metered, usage::UsageCounts counts) noexcept;

    std::shared_ptr<const MeterShared> shared_;
    MeterCaller caller_;
    std::map<std::string, harness::BackendPrice, std::less<>> prices_;
};

/// The estimated cost of `usage` at `price`, per million tokens.
[[nodiscard]] double estimated_cost(const harness::Usage& usage,
                                    const harness::BackendPrice& price) noexcept;

/// Every config entry's price, by backend key.
[[nodiscard]] std::map<std::string, harness::BackendPrice, std::less<>> prices_of(
    const harness::Config& config);

/// A member's metered use so far in `limit`'s period holding `when`: the
/// tokens, or the estimated cost, their rows record; nullopt when a month in
/// it could not be read (a limit then fails closed).
[[nodiscard]] std::optional<double> period_used(const usage::Ledger& ledger,
                                                std::string_view person,
                                                const secrets::AllowanceLimit& limit,
                                                std::chrono::system_clock::time_point when);

}  // namespace apogee::scope
