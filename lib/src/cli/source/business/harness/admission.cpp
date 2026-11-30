#include "harness/admission.h"

#include <algorithm>
#include <iterator>
#include <thread>
#include <utility>

#include "contracts/errors.h"

namespace apogee::harness {
namespace {

void say(const StatusSink& sink, const StatusEvent& event) noexcept {
    if (!sink) {
        return;
    }
    try {
        sink(event);
    } catch (...) {
        // A line not said costs the load nothing.
    }
}

[[nodiscard]] StatusEvent notice(std::string text) {
    StatusEvent event;
    event.type = StatusEvent::Type::Notice;
    event.phase = StatusEvent::Phase::Done;
    event.detail = std::move(text);
    return event;
}

[[nodiscard]] StatusEvent waiting_for_memory(std::string_view backend, bool done) {
    StatusEvent event;
    event.type = StatusEvent::Type::Queued;
    event.phase = done ? StatusEvent::Phase::Done : StatusEvent::Phase::Start;
    event.name = std::string{backend};
    event.detail = "memory";
    event.position = 0;
    return event;
}

}  // namespace

Admission::Admission(AdmissionOptions options) : options_{std::move(options)} {}

void Admission::admit(AdmissionHost& host, std::string_view candidate, const StatusSink& on_status,
                      const CancellationToken& cancellation) const {
    if (!options_.price) {
        return;
    }
    const auto describe = [this](const models::SuiteFootprint& footprint) {
        return options_.describe ? options_.describe(footprint) : std::string{};
    };
    const auto deadline = std::chrono::steady_clock::now() + options_.memory_wait;
    bool waited = false;
    for (;;) {
        const std::vector<ResidentModel> resident = host.resident_models(candidate);
        std::vector<std::string> names;
        names.reserve(resident.size());
        for (const ResidentModel& model : resident) {
            names.push_back(model.backend);
        }
        const models::SuiteFootprint footprint = options_.price(names, candidate);
        const models::Admission verdict = footprint.admission();
        if (verdict != models::Admission::OverBudget) {
            if (verdict == models::Admission::FitsAsFarAsKnown ||
                verdict == models::Admission::BudgetUnknown) {
                // Unknown loads, and says so: never guessed, never a refusal.
                say(on_status, notice(describe(footprint)));
            }
            if (waited) {
                say(on_status, waiting_for_memory(candidate, true));
            }
            return;
        }

        // Over on its own: no freeing or waiting would ever make room.
        const models::SuiteFootprint alone = options_.price({}, candidate);
        if (alone.admission() == models::Admission::OverBudget) {
            throw ProviderError(std::string{candidate}, describe(alone));
        }

        // Free the least recently used idle model nobody holds, and price
        // again.
        std::vector<ResidentModel> idle;
        std::ranges::copy_if(resident, std::back_inserter(idle),
                             [](const ResidentModel& model) { return !model.held && !model.busy; });
        std::ranges::sort(idle, [](const ResidentModel& a, const ResidentModel& b) {
            return a.last_used < b.last_used;
        });
        bool freed = false;
        for (const ResidentModel& model : idle) {
            if (host.release(model.backend)) {
                const std::string line =
                    "freed " + model.backend + ", idle, to make room for " + std::string{candidate};
                say(on_status, notice(line));
                if (options_.on_log) {
                    options_.on_log(line);
                }
                freed = true;
                break;
            }
        }
        if (freed) {
            continue;
        }

        // Nothing to free now: wait for memory a busy model will give back.
        cancellation.throw_if_cancelled();
        if (std::chrono::steady_clock::now() >= deadline) {
            throw ServerBusyError(
                std::string{candidate},
                std::string{candidate} + ": waited " +
                    std::to_string(
                        std::chrono::duration_cast<std::chrono::seconds>(options_.memory_wait)
                            .count()) +
                    " s for memory -- " + describe(footprint) + " -- try again");
        }
        if (!waited) {
            waited = true;
            say(on_status, waiting_for_memory(candidate, false));
        }
        std::this_thread::sleep_for(options_.poll);
    }
}

}  // namespace apogee::harness
