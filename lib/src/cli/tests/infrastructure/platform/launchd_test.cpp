#include "platform/launchd.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "platform/child_process.h"
#include "support/env_guard.h"

/// launchd's seam (62d): the plist golden and its escaping, the reader
/// round-tripping it, `launchctl print`'s three fields read leniently, the
/// disabled overrides, and the real runner's argv -- through a fake program,
/// never `/bin/launchctl`.
namespace {

using apogee::platform::LaunchAgent;
using apogee::platform::parse_disabled;
using apogee::platform::parse_print;
using apogee::platform::read_plist;
using apogee::platform::render_plist;

LaunchAgent sample() {
    LaunchAgent agent;
    agent.label = "com.quantumcompiler.apogee-dev.serve";
    agent.program_arguments = {"/Users/me/.local/bin/apogee-dev", "--custom",
                               "/Users/me/.apogee-dev/config/config.json", "serve"};
    agent.environment = {{"PATH", "/opt/homebrew/bin:/usr/bin:/bin"},
                         {"APOGEE_SERVICE", "com.quantumcompiler.apogee-dev.serve"}};
    agent.working_directory = "/Users/me/.apogee-dev";
    agent.log_path = "/Users/me/.apogee-dev/logs/serve.log";
    agent.associated_bundle = "com.quantumcompiler.apogee";
    return agent;
}

std::string read_all(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

}  // namespace

TEST_CASE("the plist golden: a bare serve, the fixed environment, keep-alive on failure only",
          "[platform][launchd]") {
    const std::string expected =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
        "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
        "<plist version=\"1.0\">\n"
        "<dict>\n"
        "\t<key>Label</key>\n"
        "\t<string>com.quantumcompiler.apogee-dev.serve</string>\n"
        "\t<key>ProgramArguments</key>\n"
        "\t<array>\n"
        "\t\t<string>/Users/me/.local/bin/apogee-dev</string>\n"
        "\t\t<string>--custom</string>\n"
        "\t\t<string>/Users/me/.apogee-dev/config/config.json</string>\n"
        "\t\t<string>serve</string>\n"
        "\t</array>\n"
        "\t<key>EnvironmentVariables</key>\n"
        "\t<dict>\n"
        "\t\t<key>PATH</key>\n"
        "\t\t<string>/opt/homebrew/bin:/usr/bin:/bin</string>\n"
        "\t\t<key>APOGEE_SERVICE</key>\n"
        "\t\t<string>com.quantumcompiler.apogee-dev.serve</string>\n"
        "\t</dict>\n"
        "\t<key>WorkingDirectory</key>\n"
        "\t<string>/Users/me/.apogee-dev</string>\n"
        "\t<key>StandardOutPath</key>\n"
        "\t<string>/Users/me/.apogee-dev/logs/serve.log</string>\n"
        "\t<key>StandardErrorPath</key>\n"
        "\t<string>/Users/me/.apogee-dev/logs/serve.log</string>\n"
        "\t<key>RunAtLoad</key>\n"
        "\t<true/>\n"
        "\t<key>KeepAlive</key>\n"
        "\t<dict>\n"
        "\t\t<key>SuccessfulExit</key>\n"
        "\t\t<false/>\n"
        "\t</dict>\n"
        "\t<key>ThrottleInterval</key>\n"
        "\t<integer>10</integer>\n"
        "\t<key>ProcessType</key>\n"
        "\t<string>Interactive</string>\n"
        "\t<key>AssociatedBundleIdentifiers</key>\n"
        "\t<array>\n"
        "\t\t<string>com.quantumcompiler.apogee</string>\n"
        "\t</array>\n"
        "</dict>\n"
        "</plist>\n";
    CHECK(render_plist(sample()) == expected);
}

TEST_CASE("every string is escaped: spaces, &, quotes and non-ASCII survive a round trip",
          "[platform][launchd]") {
    LaunchAgent agent = sample();
    agent.program_arguments = {"/Users/José Q/bin & tools/apogee", "--custom",
                               "/Users/José Q/<root>/config/config.json", "serve"};
    agent.working_directory = "/Users/José Q/it's \"here\"";
    agent.log_path = "/Users/José Q/logs/serve.log";
    const std::string xml = render_plist(agent);
    CHECK(xml.find("bin &amp; tools") != std::string::npos);
    CHECK(xml.find("&lt;root&gt;") != std::string::npos);
    CHECK(xml.find("it&apos;s &quot;here&quot;") != std::string::npos);
    CHECK(xml.find("José") != std::string::npos);
    CHECK(xml.find(" & ") == std::string::npos);

    const auto back = read_plist(xml);
    REQUIRE(back.has_value());
    CHECK(back->label == agent.label);
    CHECK(back->program_arguments == agent.program_arguments);
    CHECK(back->environment == agent.environment);
    CHECK(back->working_directory == agent.working_directory);
    CHECK(back->log_path == agent.log_path);
    CHECK(back->associated_bundle == "com.quantumcompiler.apogee");
}

TEST_CASE("a control character no plist can hold is refused, naming the field",
          "[platform][launchd]") {
    LaunchAgent agent = sample();
    agent.environment.emplace_back("ODD", std::string{"a\x01z"});
    CHECK_THROWS_AS(render_plist(agent), std::invalid_argument);
}

TEST_CASE("the reader takes a plist a person wrote, and refuses what is not one",
          "[platform][launchd]") {
    const std::string written =
        "<?xml version=\"1.0\"?>\n<!-- edited -->\n<plist version=\"1.0\"><dict>"
        "<key>Unknown</key><dict><key>x</key><integer>3</integer></dict>"
        "<key>Label</key><string>com.example.x</string>"
        "<key>ProgramArguments</key><array><string>/bin/a&#233;</string></array>"
        "<key>RunAtLoad</key><false/>"
        "</dict></plist>";
    const auto agent = read_plist(written);
    REQUIRE(agent.has_value());
    CHECK(agent->label == "com.example.x");
    REQUIRE(agent->program_arguments.size() == 1);
    CHECK(agent->program_arguments.front() == "/bin/aé");

    CHECK_FALSE(read_plist("").has_value());
    CHECK_FALSE(read_plist("not xml at all").has_value());
    CHECK_FALSE(read_plist("<plist><dict><key>Label</key>").has_value());
    CHECK_FALSE(read_plist("<plist><dict></dict></plist>").has_value());  // no label
}

TEST_CASE("launchctl print: running, exited 1, never exited -- three fields, leniently",
          "[platform][launchd]") {
    const std::string running =
        "gui/501/com.quantumcompiler.apogee.serve = {\n"
        "\tactive count = 1\n"
        "\tpath = /Users/me/Library/LaunchAgents/com.quantumcompiler.apogee.serve.plist\n"
        "\ttype = LaunchAgent\n"
        "\tstate = running\n"
        "\n"
        "\tprogram = /Users/me/.local/bin/apogee\n"
        "\tpid = 4242\n"
        "\timmediate reason = speculative\n"
        "\tlast exit code = 0\n"
        "\tendpoints = {\n"
        "\t\tstate = active\n"
        "\t}\n"
        "}\n";
    const auto up = parse_print(running);
    CHECK(up.state == "running");
    REQUIRE(up.pid.has_value());
    CHECK(*up.pid == 4242);
    REQUIRE(up.last_exit.has_value());
    CHECK(*up.last_exit == 0);

    const auto failed =
        parse_print("gui/501/x = {\n\tstate = not running\n\tlast exit code = 1\n\truns = 7\n}\n");
    CHECK(failed.state == "not running");
    CHECK_FALSE(failed.pid.has_value());
    REQUIRE(failed.last_exit.has_value());
    CHECK(*failed.last_exit == 1);

    const auto fresh = parse_print(
        "gui/501/x = {\n\tstate = waiting\n"
        "\tlast exit code = (never exited)\n}\n");
    CHECK(fresh.state == "waiting");
    CHECK_FALSE(fresh.last_exit.has_value());

    // Not loaded: print says so on stderr and exits 113 -- nothing to read.
    const auto none = parse_print("");
    CHECK(none.state.empty());
    CHECK_FALSE(none.pid.has_value());
}

TEST_CASE("print-disabled: disabled, enabled, the older true/false, and absent",
          "[platform][launchd]") {
    const std::string text =
        "disabled services = {\n"
        "\t\"com.apple.x\" => disabled\n"
        "\t\"com.quantumcompiler.apogee.serve\" => disabled\n"
        "\t\"com.quantumcompiler.apogee-dev.serve\" => enabled\n"
        "\t\"com.old.y\" => true\n"
        "\t\"com.old.z\" => false\n"
        "}\n";
    CHECK(parse_disabled(text, "com.quantumcompiler.apogee.serve"));
    CHECK_FALSE(parse_disabled(text, "com.quantumcompiler.apogee-dev.serve"));
    CHECK(parse_disabled(text, "com.old.y"));
    CHECK_FALSE(parse_disabled(text, "com.old.z"));
    CHECK_FALSE(parse_disabled(text, "com.quantumcompiler.apogee-test.serve"));
    // A label that is a prefix of another is not that other.
    CHECK_FALSE(parse_disabled(text, "com.quantumcompiler.apogee"));
}

TEST_CASE("APOGEE_LAUNCHCTL names the program; unset or empty is /bin/launchctl",
          "[platform][launchd]") {
    {
        const apogee::testing::EnvGuard substitute{"APOGEE_LAUNCHCTL", "/tmp/fake-launchctl"};
        CHECK(apogee::platform::launchctl_program() == "/tmp/fake-launchctl");
    }
    {
        const apogee::testing::EnvGuard empty{"APOGEE_LAUNCHCTL", ""};
        CHECK(apogee::platform::launchctl_program() == "/bin/launchctl");
    }
    CHECK(apogee::platform::user_domain().starts_with("gui/"));
}

TEST_CASE("the runner calls its program with each verb's argv in the gui domain",
          "[platform][launchd]") {
    if (!apogee::platform::supports_child_processes()) {
        SKIP("this build starts no child process");
    }
    const apogee::testing::TempDir dir{"launchd-runner-" + std::to_string(std::random_device{}())};
    const std::filesystem::path log = dir.path() / "calls.txt";
    const std::filesystem::path fake = dir.path() / "fake-launchctl";
    {
        std::ofstream script{fake};
        script << "#!/bin/sh\n"
                  "echo \"$*\" >> '"
               << log.string()
               << "'\n"
                  "if [ \"$1\" = print ]; then echo 'state = running'; echo 'pid = 7'; fi\n"
                  "if [ \"$1\" = bootout ]; then echo 'Boot-out failed: 3: No such process' >&2; "
                  "exit 3; fi\n";
    }
    std::filesystem::permissions(fake, std::filesystem::perms::owner_all);
    // Guard: the program under test is the fake, never the real launchctl.
    REQUIRE(fake.string() != "/bin/launchctl");

    apogee::platform::LaunchctlRunner runner{fake.string(), "gui/501"};
    CHECK(runner.bootstrap("/x/L.plist").ok());
    CHECK(runner.enable("L").ok());
    CHECK(runner.disable("L").ok());
    CHECK(runner.kickstart("L", true).ok());
    CHECK(runner.kickstart("L", false).ok());
    const auto printed = runner.print("L");
    CHECK(printed.ok());
    CHECK(parse_print(printed.out).pid == 7);
    CHECK(runner.print_disabled().ok());
    const auto out = runner.bootout("L");
    CHECK(out.ran);
    CHECK(out.status == 3);
    CHECK(out.error.find("No such process") != std::string::npos);

    CHECK(read_all(log) ==
          "bootstrap gui/501 /x/L.plist\n"
          "enable gui/501/L\n"
          "disable gui/501/L\n"
          "kickstart -k gui/501/L\n"
          "kickstart gui/501/L\n"
          "print gui/501/L\n"
          "print-disabled gui/501\n"
          "bootout gui/501/L\n");

    apogee::platform::LaunchctlRunner missing{(dir.path() / "absent").string(), "gui/501"};
    const auto none = missing.print("L");
    CHECK_FALSE(none.ok());
    CHECK_FALSE(none.error.empty());
}
