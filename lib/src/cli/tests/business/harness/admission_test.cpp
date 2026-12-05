#include "harness/admission.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "contracts/errors.h"

/// The memory check before a load (59c): over planted footprints -- each
/// backend's bytes as the store would state them -- and a fixed budget. Fits,
/// loads; over, the least recently used idle model is freed and said; over
/// while the other is busy, the load waits as `memory`; over alone, refused
/// with the arithmetic; a held model is never freed; an unknown size loads,
/// said.
namespace {

using apogee::harness::Admission;
using apogee::harness::AdmissionHost;
using apogee::harness::AdmissionOptions;
using apogee::harness::ResidentModel;
using apogee::harness::StatusEvent;
using apogee::models::MemberFootprint;
using apogee::models::SuiteFootprint;

using namespace std::chrono_literals;

constexpr std::int64_t kGiB = std::int64_t{1024} * 1024 * 1024;

/// A server's models: which are in memory, held or busy, and their sizes.
struct Machine final : AdmissionHost {
    struct Model {
        std::optional<std::int64_t> bytes;
        bool resident = false;
        bool held = false;
        bool busy = false;
        int last_used = 0;
    };

    std::map<std::string, Model, std::less<>> models;
    std::vector<std::string> freed;
    std::int64_t budget = 10 * kGiB;
    /// Set from another thread: the busy model's call has ended.
    std::atomic<bool> calls_ended{false};

    [[nodiscard]] bool busy(const Model& model) const {
        return model.busy && !calls_ended.load();
    }

    [[nodiscard]] std::vector<ResidentModel> resident_models(
        std::string_view except) const override {
        std::vector<ResidentModel> out;
        for (const auto& [name, model] : models) {
            if (model.resident && name != except) {
                out.push_back(ResidentModel{.backend = name,
                                            .held = model.held,
                                            .busy = busy(model),
                                            .last_used = std::chrono::steady_clock::time_point{} +
                                                         std::chrono::seconds{model.last_used}});
            }
        }
        return out;
    }

    bool release(std::string_view backend) override {
        Model& model = models.find(backend)->second;
        if (busy(model)) {
            return false;
        }
        model.resident = false;
        freed.emplace_back(backend);
        return true;
    }

    [[nodiscard]] SuiteFootprint price(const std::vector<std::string>& resident,
                                       std::string_view candidate) const {
        SuiteFootprint out;
        out.suite = std::string{candidate};
        out.machine.bytes = budget;
        const auto member = [this](const std::string& name) {
            MemberFootprint priced;
            priced.backend = name;
            priced.local = true;
            priced.weights = models.find(name)->second.bytes;
            priced.window = apogee::models::LocalWindow{.cache_bytes = 0};
            if (!priced.weights.has_value()) {
                priced.unknown = "no recorded size";
            }
            return priced;
        };
        for (const std::string& name : resident) {
            out.members.push_back(member(name));
        }
        out.members.push_back(member(std::string{candidate}));
        return out;
    }

    [[nodiscard]] Admission admission(std::chrono::milliseconds wait = 2s) const {
        return Admission{AdmissionOptions{
            .price = [this](const std::vector<std::string>& resident,
                            std::string_view candidate) { return price(resident, candidate); },
            .describe =
                [](const SuiteFootprint& footprint) {
                    return "needs " + std::to_string(footprint.needed() / kGiB) + " GiB of " +
                           std::to_string(*footprint.machine.bytes / kGiB);
                },
            .memory_wait = wait,
            .poll = 5ms}};
    }
};

}  // namespace

TEST_CASE("a load that fits loads, saying nothing", "[harness][admission]") {
    Machine machine;
    machine.models["small"] = {.bytes = 2 * kGiB, .resident = true};
    machine.models["other"] = {.bytes = 3 * kGiB};
    std::vector<StatusEvent> heard;
    machine.admission().admit(machine, "other",
                              [&](const StatusEvent& event) { heard.push_back(event); }, {});
    CHECK(heard.empty());
    CHECK(machine.freed.empty());
}

TEST_CASE("over the budget, the least recently used idle model is freed first, and said",
          "[harness][admission]") {
    Machine machine;
    machine.models["old"] = {.bytes = 4 * kGiB, .resident = true, .last_used = 1};
    machine.models["recent"] = {.bytes = 4 * kGiB, .resident = true, .last_used = 5};
    machine.models["big"] = {.bytes = 4 * kGiB};
    std::vector<StatusEvent> heard;
    machine.admission().admit(machine, "big",
                              [&](const StatusEvent& event) { heard.push_back(event); }, {});
    CHECK(machine.freed == std::vector<std::string>{"old"});
    REQUIRE(heard.size() == 1);
    CHECK(heard[0].type == StatusEvent::Type::Notice);
    CHECK(heard[0].detail == "freed old, idle, to make room for big");
}

TEST_CASE("a held model is never freed for another", "[harness][admission]") {
    Machine machine;
    machine.models["held"] = {.bytes = 4 * kGiB, .resident = true, .held = true, .last_used = 1};
    machine.models["recent"] = {.bytes = 4 * kGiB, .resident = true, .last_used = 5};
    machine.models["big"] = {.bytes = 4 * kGiB};
    machine.admission().admit(machine, "big", {}, {});
    CHECK(machine.freed == std::vector<std::string>{"recent"});
}

TEST_CASE("over while the other model is busy, the load waits as memory", "[harness][admission]") {
    Machine machine;
    machine.models["busy"] = {.bytes = 6 * kGiB, .resident = true, .busy = true};
    machine.models["big"] = {.bytes = 4 * kGiB};
    std::vector<StatusEvent> heard;
    const auto sink = [&](const StatusEvent& event) { heard.push_back(event); };

    SECTION("it waits, then loads once the other is freed") {
        std::thread finisher{[&] {
            std::this_thread::sleep_for(60ms);
            machine.calls_ended = true;
        }};
        machine.admission().admit(machine, "big", sink, {});
        finisher.join();
        CHECK(machine.freed == std::vector<std::string>{"busy"});
        REQUIRE(heard.size() >= 3);
        CHECK(heard[0].type == StatusEvent::Type::Queued);
        CHECK(heard[0].phase == StatusEvent::Phase::Start);
        CHECK(heard[0].detail == "memory");
        CHECK(heard[0].name == "big");
        CHECK(heard.back().type == StatusEvent::Type::Queued);
        CHECK(heard.back().phase == StatusEvent::Phase::Done);
        CHECK(heard.back().position == 0);
    }

    SECTION("past the wait it is busy, with the arithmetic") {
        try {
            machine.admission(50ms).admit(machine, "big", sink, {});
            FAIL("the load went ahead over the budget");
        } catch (const apogee::harness::ServerBusyError& e) {
            CHECK(std::string{e.what()} ==
                  "big: waited 0 s for memory -- needs 11 GiB of 10 -- try again");
        }
        CHECK(machine.freed.empty());
    }

    SECTION("a cancel ends the wait") {
        const apogee::harness::CancellationToken cancel =
            apogee::harness::CancellationToken::create();
        cancel.cancel();
        CHECK_THROWS_AS(machine.admission().admit(machine, "big", sink, cancel),
                        apogee::harness::CancelledError);
    }
}

TEST_CASE("a model over the budget alone is refused at once, with the arithmetic",
          "[harness][admission]") {
    Machine machine;
    machine.models["idle"] = {.bytes = 2 * kGiB, .resident = true};
    machine.models["huge"] = {.bytes = 12 * kGiB};
    try {
        machine.admission().admit(machine, "huge", {}, {});
        FAIL("a model that can never fit was loaded");
    } catch (const apogee::harness::ProviderError& e) {
        CHECK(std::string{e.what()}.find("needs 13 GiB of 10") != std::string::npos);
    }
    // Nothing was freed for a load that could never happen.
    CHECK(machine.freed.empty());
}

TEST_CASE("an unknown size loads, and says so", "[harness][admission]") {
    Machine machine;
    machine.models["small"] = {.bytes = 2 * kGiB, .resident = true};
    machine.models["mystery"] = {.bytes = std::nullopt};
    std::vector<StatusEvent> heard;
    machine.admission().admit(machine, "mystery",
                              [&](const StatusEvent& event) { heard.push_back(event); }, {});
    REQUIRE(heard.size() == 1);
    CHECK(heard[0].type == StatusEvent::Type::Notice);
    CHECK(heard[0].detail == "needs 3 GiB of 10");
    CHECK(machine.freed.empty());
}
