#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "contracts/config_edit.h"
#include "support/env_guard.h"

namespace {

struct Seen {
    std::string before;
    std::string after;
    bool landed = false;
    std::string reason;
};

/// Installs an observer recording what it is told, and puts back the one it
/// replaced.
struct Watch {
    std::vector<Seen> seen;
    apogee::harness::ConfigEditObserver previous;

    Watch() {
        previous = apogee::harness::set_config_edit_observer(
            [this](const apogee::harness::ConfigEditEvent& event) {
                seen.push_back(Seen{.before = std::string{event.before},
                                    .after = std::string{event.after},
                                    .landed = event.landed,
                                    .reason = event.reason});
            });
    }

    ~Watch() {
        (void)apogee::harness::set_config_edit_observer(std::move(previous));
    }

    Watch(const Watch&) = delete;
    Watch& operator=(const Watch&) = delete;
    Watch(Watch&&) = delete;
    Watch& operator=(Watch&&) = delete;
};

std::string slurp(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

constexpr std::string_view kConfig =
    "{\n  // the user's comment\n  \"permissions\": {\n    \"write_file\": \"ask\"\n  }\n}\n";

}  // namespace

TEST_CASE("the observer is told once per landed edit, with the text before and after",
          "[contracts][config_edit][62f]") {
    const apogee::testing::TempDir root{"observer-" + std::to_string(std::random_device{}())};
    const std::filesystem::path path = root.path() / "config.json";
    std::ofstream{path, std::ios::binary} << kConfig;
    const Watch watch;
    apogee::harness::edit_config_file(path, [](std::string_view text) {
        return apogee::harness::set_permission(text, "write_file", "allow");
    });
    REQUIRE(watch.seen.size() == 1);
    CHECK(watch.seen[0].landed);
    CHECK(watch.seen[0].before == kConfig);
    CHECK(watch.seen[0].after == slurp(path));
    CHECK(watch.seen[0].reason.empty());
}

TEST_CASE("the observer is told once when an edit is refused, with the reason's type",
          "[contracts][config_edit][62f]") {
    const apogee::testing::TempDir root{"observer-" + std::to_string(std::random_device{}())};
    const std::filesystem::path path = root.path() / "config.json";
    std::ofstream{path, std::ios::binary} << kConfig;
    const Watch watch;
    CHECK_THROWS(apogee::harness::edit_config_file(path, [](std::string_view) -> std::string {
        throw apogee::harness::ConfigEditError("refused for the test");
    }));
    REQUIRE(watch.seen.size() == 1);
    CHECK_FALSE(watch.seen[0].landed);
    CHECK(watch.seen[0].reason == "config_edit_refused");
    CHECK(slurp(path) == kConfig);

    // A transform that leaves the config unloadable is refused by the
    // re-parse, told the same way.
    CHECK_THROWS(apogee::harness::edit_config_file(
        path, [](std::string_view) { return std::string{"{ not json"}; }));
    REQUIRE(watch.seen.size() == 2);
    CHECK_FALSE(watch.seen[1].landed);
    CHECK_FALSE(watch.seen[1].reason.empty());
}

TEST_CASE("with no observer an edit lands exactly as before", "[contracts][config_edit][62f]") {
    const apogee::testing::TempDir root{"observer-" + std::to_string(std::random_device{}())};
    const std::filesystem::path path = root.path() / "config.json";
    std::ofstream{path, std::ios::binary} << kConfig;
    const apogee::harness::ConfigEditObserver previous =
        apogee::harness::set_config_edit_observer({});
    apogee::harness::edit_config_file(path, [](std::string_view text) {
        return apogee::harness::set_permission(text, "write_file", "allow");
    });
    (void)apogee::harness::set_config_edit_observer(previous);
    const std::string edited = slurp(path);
    CHECK(edited.find("// the user's comment") != std::string::npos);
    CHECK(edited.find("\"allow\"") != std::string::npos);
}

TEST_CASE("an observer that throws never fails the edit", "[contracts][config_edit][62f]") {
    const apogee::testing::TempDir root{"observer-" + std::to_string(std::random_device{}())};
    const std::filesystem::path path = root.path() / "config.json";
    std::ofstream{path, std::ios::binary} << kConfig;
    const apogee::harness::ConfigEditObserver previous = apogee::harness::set_config_edit_observer(
        [](const apogee::harness::ConfigEditEvent&) { throw std::runtime_error("boom"); });
    CHECK_NOTHROW(apogee::harness::edit_config_file(path, [](std::string_view text) {
        return apogee::harness::set_permission(text, "write_file", "deny");
    }));
    (void)apogee::harness::set_config_edit_observer(previous);
    CHECK(slurp(path).find("\"deny\"") != std::string::npos);
}
