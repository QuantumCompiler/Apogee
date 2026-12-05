#pragma once

#include <chrono>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "contracts/cancellation.h"
#include "contracts/provider.h"
#include "modelstore/footprint.h"

/// Memory honesty before a load (59c): before a server loads another local
/// model beside the ones in memory, the set is priced against the machine
/// with the footprint's arithmetic (`models::served_footprint`) -- what
/// fits loads; what does not frees an idle model to make room, waits for
/// memory a busy one will give back, or, when the model could never fit even
/// alone, is refused at once with the arithmetic. A load is never made over a
/// known budget. Unknown -- the budget, a size -- loads, and says so: it is
/// never the reason a load is refused.
///
/// Composed only by `serve`, beside the lanes; a standalone surface loads as
/// it always has.
namespace apogee::harness {

/// A model in memory now, as the check sees it.
struct ResidentModel {
    std::string backend;
    /// Held against its idle clock (a session's hold, `serve
    /// --ignore-timeout`): never freed for another.
    bool held = false;
    /// A call runs or waits on its lane.
    bool busy = false;
    /// Its last use, for least-recently-used order.
    std::chrono::steady_clock::time_point last_used{};
};

/// What the check asks of the server it guards.
class AdmissionHost {
public:
    AdmissionHost() = default;
    virtual ~AdmissionHost() = default;
    AdmissionHost(const AdmissionHost&) = delete;
    AdmissionHost& operator=(const AdmissionHost&) = delete;
    AdmissionHost(AdmissionHost&&) = delete;
    AdmissionHost& operator=(AdmissionHost&&) = delete;

    /// The local models in memory now, `except` left out.
    [[nodiscard]] virtual std::vector<ResidentModel> resident_models(
        std::string_view except) const = 0;
    /// Frees `backend`'s model if no call runs or waits on it. Whether it did.
    virtual bool release(std::string_view backend) = 0;
};

struct AdmissionOptions {
    /// Prices `resident` and `candidate` together (`served_footprint` over
    /// the config and the machine's budget); a test plants its own.
    std::function<models::SuiteFootprint(const std::vector<std::string>& resident,
                                         std::string_view candidate)>
        price{};
    /// The arithmetic in the surface's words (`commands::admission_line`).
    std::function<std::string(const models::SuiteFootprint&)> describe{};
    /// How long a load waits for memory a busy model will give back.
    std::chrono::milliseconds memory_wait{std::chrono::seconds{120}};
    /// How often a waiting load looks again.
    std::chrono::milliseconds poll{std::chrono::milliseconds{100}};
    /// Every model freed, in the server's log.
    std::function<void(std::string_view)> on_log{};
};

class Admission {
public:
    explicit Admission(AdmissionOptions options);

    /// Before `candidate`'s model loads: returns once it may, freeing what
    /// it must and saying so through `on_status` (a `Notice`), waiting as
    /// `Queued` with reason `memory` while another model is busy. Throws
    /// ProviderError with the arithmetic when it can never fit, and
    /// ServerBusyError when the memory did not come free in time.
    void admit(AdmissionHost& host, std::string_view candidate, const StatusSink& on_status,
               const CancellationToken& cancellation) const;

private:
    AdmissionOptions options_;
};

}  // namespace apogee::harness
