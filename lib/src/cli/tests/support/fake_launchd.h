#pragma once

#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "platform/launchd.h"

namespace apogee::testing {

/// launchd, simulated (62d): which labels are loaded, which disabled, each pid --
/// and every call recorded as launchctl's argv.
class FakeLaunchd final : public platform::LaunchControl {
public:
    std::vector<std::string> calls;
    std::map<std::string, long> loaded;  // label -> pid (0: not running)
    std::set<std::string> disabled;
    std::optional<int> last_exit;
    long next_pid = 1000;
    bool fail_bootstrap = false;

    platform::LaunchResult run(const std::vector<std::string>& arguments) override {
        std::string line;
        for (const std::string& word : arguments) {
            line += (line.empty() ? "" : " ") + word;
        }
        calls.push_back(line);
        const std::string& verb = arguments.at(0);
        const auto label_of = [](const std::string& target) {
            return target.substr(target.rfind('/') + 1);
        };
        platform::LaunchResult out;
        out.ran = true;
        out.status = 0;
        if (verb == "bootstrap") {
            const std::filesystem::path plist = arguments.at(2);
            const std::string label = plist.stem().string();
            if (fail_bootstrap || loaded.contains(label) || disabled.contains(label)) {
                out.status = 5;
                out.error = "Bootstrap failed: 5: Input/output error";
                return out;
            }
            loaded[label] = next_pid++;
        } else if (verb == "bootout") {
            if (loaded.erase(label_of(arguments.at(1))) == 0) {
                out.status = 3;
                out.error = "Boot-out failed: 3: No such process";
            }
        } else if (verb == "enable") {
            disabled.erase(label_of(arguments.at(1)));
        } else if (verb == "disable") {
            disabled.insert(label_of(arguments.at(1)));
        } else if (verb == "kickstart") {
            const std::string label = label_of(arguments.back());
            if (!loaded.contains(label)) {
                out.status = 113;
                return out;
            }
            if (arguments.at(1) == "-k" || loaded[label] == 0) {
                loaded[label] = next_pid++;
            }
        } else if (verb == "print") {
            const auto found = loaded.find(label_of(arguments.at(1)));
            if (found == loaded.end()) {
                out.status = 113;
                out.error = "Could not find service";
                return out;
            }
            out.out =
                "x = {\n\tstate = " + std::string{found->second > 0 ? "running" : "not running"} +
                "\n";
            if (found->second > 0) {
                out.out += "\tpid = " + std::to_string(found->second) + "\n";
            }
            out.out += "\tlast exit code = " +
                       (last_exit ? std::to_string(*last_exit) : std::string{"(never exited)"}) +
                       "\n}\n";
        } else if (verb == "print-disabled") {
            out.out = "disabled services = {\n";
            for (const std::string& label : disabled) {
                out.out += "\t\"" + label + "\" => disabled\n";
            }
            out.out += "}\n";
        }
        return out;
    }

    [[nodiscard]] std::string domain() const override {
        return "gui/501";
    }

    /// The calls that change launchd's state.
    [[nodiscard]] std::vector<std::string> acts() const {
        std::vector<std::string> out;
        for (const std::string& call : calls) {
            if (!call.starts_with("print")) {
                out.push_back(call);
            }
        }
        return out;
    }
};

}  // namespace apogee::testing
