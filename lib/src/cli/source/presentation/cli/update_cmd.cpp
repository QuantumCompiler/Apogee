#include "cli/update_cmd.h"

#include <CLI/CLI.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <exception>
#include <fstream>
#include <iostream>
#include <istream>
#include <iterator>
#include <memory>
#include <ostream>
#include <sstream>
#include <system_error>
#include <utility>

#include "cli/helpers.h"
#include "cli/interrupt.h"
#include "cli/notes.h"
#include "cli/tui_child.h"
#include "contracts/config_edit.h"
#include "contracts/layout.h"
#include "contracts/suggested_command.h"
#include "machine/json_reporter.h"
#include "platform/child_process.h"
#include "releases/stage.h"
#include "transport/http_client.h"
#include "version/version.h"

namespace apogee::commands {
namespace {

constexpr std::string_view kVerb = "update";

/// The installers' one-liners, the README's.
constexpr std::string_view kInstallSh =
    "curl -fsSL https://raw.githubusercontent.com/QuantumCompiler/Apogee/stable/lib/scripts/"
    "install.sh | bash";
constexpr std::string_view kInstallPs1 =
    "irm https://raw.githubusercontent.com/QuantumCompiler/Apogee/stable/lib/scripts/"
    "install.ps1 | iex";

[[nodiscard]] std::string command_line(std::vector<std::string> verbs,
                                       std::vector<harness::CommandPart> parts = {}) {
    return harness::render(harness::SuggestedCommand{
        .program = {}, .verbs = std::move(verbs), .parts = std::move(parts)});
}

[[nodiscard]] std::string check_fix_line() {
    return command_line({"check"}, {harness::option("--fix")});
}

[[nodiscard]] std::string bootstrap_line() {
    return command_line({"bootstrap"});
}

/// A refusal: the house voice, the reason, the run's last stderr line.
int refuse(std::ostream& err, std::string_view words, int code = kUserError) {
    err << house_voice(kVerb) << words << "\n";
    return code;
}

int stopped(std::ostream& err) {
    return refuse(err, "stopped -- nothing was replaced", kCancelled);
}

/// The program running is this channel's own binary, by its name.
[[nodiscard]] bool channel_binary(const std::filesystem::path& binary, harness::Channel channel) {
    std::string name = binary.filename().string();
    if (name.ends_with(".exe")) {
        name.resize(name.size() - 4);
    }
    return name == harness::channel_program(channel);
}

[[nodiscard]] std::string retry_words(const releases::Lookup& lookup,
                                      std::chrono::system_clock::time_point now) {
    if (!lookup.retry_at.has_value()) {
        return "try again in an hour";
    }
    const auto wait = std::chrono::duration_cast<std::chrono::minutes>(*lookup.retry_at - now +
                                                                       std::chrono::seconds{59});
    const std::int64_t minutes = std::max<std::int64_t>(1, wait.count());
    return "try again in " + std::to_string(minutes) + (minutes == 1 ? " minute" : " minutes") +
           " (at " + platform::utc_time(*lookup.retry_at, "%Y-%m-%dT%H:%M:%SZ") + ")";
}

/// The lookup, said as a refusal when it found nothing.
[[nodiscard]] std::optional<releases::Release> resolve(UpdateSeams& seams, const std::string& tag,
                                                       std::ostream& err, int& code) {
    const releases::Lookup lookup = seams.host->lookup(tag, seams.cancellation);
    if (seams.cancellation.stop_requested()) {
        code = stopped(err);
        return std::nullopt;
    }
    switch (lookup.outcome) {
        case releases::LookupOutcome::Found:
            if (lookup.release.has_value()) {
                return lookup.release;
            }
            break;
        case releases::LookupOutcome::RateLimited:
            code =
                refuse(err, lookup.error + " -- " +
                                retry_words(lookup, seams.now ? seams.now()
                                                              : std::chrono::system_clock::now()) +
                                "; nothing was changed");
            return std::nullopt;
        case releases::LookupOutcome::NoSuchRelease:
        case releases::LookupOutcome::Unreachable:
        case releases::LookupOutcome::Failed:
            break;
    }
    code = refuse(err,
                  (lookup.error.empty() ? std::string{"the release lookup failed"} : lookup.error) +
                      " -- nothing was changed");
    return std::nullopt;
}

void announce(UpdateSeams& seams, UpdateStep step) {
    if (seams.step) {
        seams.step(step);
    }
}

int report_check(const UpdateRequest& request, const UpdateSeams& seams,
                 const releases::Release& latest, std::ostream& out) {
    if (request.json) {
        write_document(out, update_document(seams.channel, seams.installed, latest));
        return kSuccess;
    }
    out << "installed  " << seams.installed << "\n";
    out << "latest     " << (latest.version.empty() ? latest.tag : latest.version) << " ("
        << latest.tag << ")\n";
    const std::optional<int> order = releases::compare_versions(seams.installed, latest.version);
    if (order.has_value() && *order < 0) {
        out << "an update is out -- run: " << command_line({std::string{kVerb}}) << "\n";
    } else if (order.has_value() && *order > 0) {
        out << "this build is newer than the latest release\n";
    } else {
        out << "up to date\n";
    }
    return kSuccess;
}

/// The stubs an installer put down, each once, by what the archive carries.
void refresh_completions(const UpdateSeams& seams, const releases::Unpacked& unpacked,
                         std::ostream& out) {
    std::vector<std::filesystem::path> done;
    for (const std::filesystem::path& stub : completion_stub_paths(seams.completion_roots)) {
        std::error_code code;
        if (!std::filesystem::is_regular_file(stub, code)) {
            continue;  // none is made for a shell that has none
        }
        const bool seen = std::ranges::any_of(done, [&stub](const std::filesystem::path& other) {
            std::error_code same;
            return std::filesystem::equivalent(other, stub, same);
        });
        if (seen) {
            continue;
        }
        done.push_back(stub);
        const auto source = unpacked.completions.find(completion_stub_for(stub));
        if (source == unpacked.completions.end()) {
            say_note(kVerb, "the release carries no stub for " + stub.string() + " -- it is kept");
            continue;
        }
        std::ifstream in{source->second, std::ios::binary};
        const std::string text{std::istreambuf_iterator<char>{in},
                               std::istreambuf_iterator<char>{}};
        try {
            harness::write_file_atomically(stub, text);
            out << "refreshed " << stub.string() << "\n";
        } catch (const std::exception& e) {
            say_note(kVerb, "could not refresh " + stub.string() + ": " + e.what());
        }
    }
}

}  // namespace

int run_update(const UpdateRequest& request, UpdateSeams& seams, std::ostream& out,
               std::ostream& err) {
    // --- refused first, before anything is asked of anyone ------------------
    const bool release_build = seams.channel == harness::Channel::Release;
    if (!release_build && !request.check) {
        const std::string channel{harness::channel_name(seams.channel)};
        return refuse(err, "a " + channel +
                               " channel build is updated from its source, never from a release "
                               "-- run, in the repository it was built from: " +
                               harness::render(harness::SuggestedCommand{
                                   .program = "make",
                                   .verbs = {"-C", "lib/src/cli", "install", "MODE=" + channel},
                                   .parts = {}}));
    }
    if (request.check && !request.version.empty()) {
        return refuse(err,
                      "--check says the latest release and --version installs one: ask "
                      "one question at a time");
    }
    if (request.json && !request.check) {
        return refuse(err, "--output-format json is --check's document; an update narrates");
    }
    if (!(request.check && request.offline_host)) {
        if (seams.binary.empty()) {
            return refuse(err,
                          "could not tell where the running binary is, so there is nothing "
                          "to replace -- nothing was changed");
        }
        if (!channel_binary(seams.binary, seams.channel)) {
            return refuse(err, seams.binary.string() +
                                   " is not an installed apogee, and only the binary an "
                                   "installer put down is replaced -- nothing was changed");
        }
    }
    if (!request.check) {
        std::string why;
        if (!platform::directory_writable(seams.binary.parent_path(), why)) {
            const bool windows = seams.binary_name.ends_with(".exe");
            return refuse(err, seams.binary.parent_path().string() +
                                   " is not a folder this user can write, so " +
                                   seams.binary.string() +
                                   " cannot be replaced -- reinstall with the installer: " +
                                   std::string{windows ? kInstallPs1 : kInstallSh});
        }
    }

    // --- the release ------------------------------------------------------------
    announce(seams, UpdateStep::Lookup);
    if (seams.cancellation.stop_requested()) {
        return stopped(err);
    }
    const std::string tag = releases::release_tag(request.version);
    int code = kSuccess;
    const std::optional<releases::Release> release = resolve(seams, tag, err, code);
    if (!release.has_value()) {
        return code;
    }
    if (request.check) {
        return report_check(request, seams, *release, out);
    }
    const std::optional<int> order = releases::compare_versions(seams.installed, release->version);
    const std::string target = release->version.empty() ? release->tag : release->version;
    if (order.has_value() && *order == 0) {
        out << "Apogee " << seams.installed << " is installed"
            << (tag.empty() ? ", the latest release" : "") << " -- nothing to update.\n";
        return kSuccess;
    }
    if (tag.empty() && order.has_value() && *order > 0) {
        out << "Apogee " << seams.installed << " is installed, newer than the latest release ("
            << target << ") -- nothing to update.\n";
        return kSuccess;
    }
    if (seams.archive.empty()) {
        return refuse(err, "no release ships an archive for this machine (" +
                               std::string{platform::to_string(platform::host_os())} + "-" +
                               std::string{platform::to_string(platform::host_architecture())} +
                               ") -- nothing was changed");
    }
    const releases::ReleaseAsset* asset = releases::find_asset(*release, seams.archive);
    if (asset == nullptr) {
        return refuse(err, release->tag + " has no " + seams.archive +
                               " for this machine -- nothing was changed");
    }

    // --- the plan, said before anything changes ---------------------------------
    const bool older = order.has_value() && *order > 0;
    if (older) {
        out << "Installing Apogee " << target << ", older than the installed " << seams.installed
            << ":\n";
    } else {
        out << "Updating Apogee " << seams.installed << " to " << target
            << (tag.empty() ? ", the latest release" : "") << ":\n";
    }
    out << "  binary    " << seams.binary.string() << "\n";
    out << "  archive   " << asset->name;
    if (asset->size > 0) {
        out << " (" << asset->size << " bytes)";
    }
    out << ", checked against the sha256 the release publishes\n";
    if (!seams.starts_programs) {
        out << "  then      " << check_fix_line() << " and " << bootstrap_line()
            << ", which you run -- this build starts no program\n";
    } else if (request.minimal) {
        out << "  then      " << check_fix_line() << " (the bootstrap skipped: --minimal)\n";
    } else {
        out << "  then      " << check_fix_line() << ", then " << bootstrap_line() << "\n";
    }
    if (older) {
        std::istringstream nothing;
        switch (confirm_removal(kVerb, request.yes, seams.interactive,
                                seams.in != nullptr ? *seams.in : nothing, out, err)) {
            case Confirmation::Refused:
                return kUserError;
            case Confirmation::Cancelled:
                return kSuccess;
            case Confirmation::Proceed:
                break;
        }
    }

    // --- staged: downloaded, checked, unpacked ---------------------------------
    std::string why;
    const releases::StagingFolder staging{seams.staging_parent, why};
    if (staging.path().empty()) {
        return refuse(err, why + " -- nothing was changed");
    }
    const releases::Staged staged =
        releases::stage_release(*seams.host, *release, *asset, staging.path(), seams.binary_name,
                                {}, seams.cancellation, [&](releases::StageStep step) {
                                    if (step == releases::StageStep::Download) {
                                        announce(seams, UpdateStep::Download);
                                        out << "downloading " << asset->name << "\n" << std::flush;
                                    } else {
                                        announce(seams, UpdateStep::Unpack);
                                    }
                                });
    switch (staged.outcome) {
        case releases::StageOutcome::Cancelled:
            return stopped(err);
        case releases::StageOutcome::Refused:
            return refuse(err, "refused: " + staged.error + " -- nothing was replaced");
        case releases::StageOutcome::Ready:
            break;
    }
    out << "checked its sha256: " << staged.sha256 << "\n";

    // --- replaced: the last moment a stop is honoured is before this ---------------
    announce(seams, UpdateStep::Replace);
    if (seams.cancellation.stop_requested()) {
        return stopped(err);
    }
    const platform::BinaryReplacement replaced =
        seams.replace ? seams.replace(seams.binary, staged.unpacked.binary)
                      : platform::replace_binary(seams.binary, staged.unpacked.binary);
    if (!replaced.ok) {
        return refuse(err, replaced.error + " -- nothing was replaced");
    }
    out << "installed " << seams.binary.string() << " (" << seams.installed << " -> " << target
        << ")\n";
    if (!replaced.aside.empty()) {
        say_note(kVerb, "renamed the running " + seams.binary.filename().string() + " to " +
                            replaced.aside.string() +
                            ": Windows cannot replace a running program -- the next run of Apogee "
                            "removes it");
    }

    announce(seams, UpdateStep::Completions);
    refresh_completions(seams, staged.unpacked, out);

    // --- repaired by the new binary, as the installers end -------------------
    announce(seams, UpdateStep::Repair);
    if (!seams.starts_programs) {
        out << "Apogee " << target << " is installed.\n";
        out << "To finish, as the installers do -- run: " << check_fix_line()
            << ", then: " << bootstrap_line() << "\n";
        return kSuccess;
    }
    const auto relay = [&out](std::string line) { out << line << "\n" << std::flush; };
    out << "\n";
    if (seams.run(seams.binary, {"check", "--fix"}, relay) != 0) {
        return refuse(
            err, target + " is installed, but its check --fix failed -- run: " + check_fix_line());
    }
    out << "\n";
    std::vector<std::string> bootstrap{"bootstrap"};
    if (request.minimal) {
        bootstrap.emplace_back("--minimal");
    }
    if (seams.run(seams.binary, bootstrap, relay) != 0) {
        say_note(kVerb, "the bootstrap did not finish -- run: " + bootstrap_line());
    }
    out << "Apogee " << target << " is installed.\n";
    return kSuccess;
}

nlohmann::json update_document(harness::Channel channel, std::string_view installed,
                               const releases::Release& latest) {
    const std::optional<int> order = releases::compare_versions(installed, latest.version);
    return {
        {"object", "apogee.update"},
        {"channel", std::string{harness::channel_name(channel)}},
        {"installed", std::string{installed}},
        {"latest", latest.version.empty() ? latest.tag : latest.version},
        {"tag", latest.tag},
        {"update_available", order.has_value() && *order < 0},
    };
}

std::string completion_stub_for(const std::filesystem::path& path) {
    const std::string name = path.filename().string();
    if (name == "apogee") {
        return "apogee.bash";
    }
    return name;
}

std::string_view UpdateCommand::name() const noexcept {
    return kVerb;
}

std::string_view UpdateCommand::summary() const noexcept {
    return "Bring this install to the latest release (or the one --version names), checked "
           "against its published sha256 -- the installers' path, from the binary";
}

void UpdateCommand::bind(CLI::App& root, const RootContext& context) {
    struct Flags {
        bool check = false;
        std::string version;
        bool yes = false;
        bool minimal = false;
        std::string release_folder;
    };

    auto flags = std::make_shared<Flags>();
    auto format = std::make_shared<ReadFormat>(ReadFormat::Text);

    CLI::App* cmd = root.add_subcommand(std::string{name()}, std::string{summary()});
    // The parity gate's host (64a): a folder standing in for GitHub, so the
    // update path is tested end to end with nothing off the machine. Hidden
    // -- no help, no completion. Made before the help flag, which is made
    // again after it, as execute's hidden options are.
    cmd->set_help_flag();
    cmd->add_option("--release-folder", flags->release_folder,
                    "A folder standing in for the release host (the install-parity gate's)")
        ->group("");
    cmd->set_help_flag("-h,--help", "Print this help message and exit");
    cmd->add_flag(
        "--check", flags->check,
        "Say the installed and the latest version and whether an update is out; change nothing");
    cmd->add_option("--version", flags->version,
                    "The release to install, by its tag (v0.2.1) or its number (0.2.1) -- an "
                    "older one asks first")
        ->type_name("TAG");
    cmd->add_flag("-y,--yes", flags->yes, "Do not ask before installing an older release");
    cmd->add_flag("--minimal", flags->minimal,
                  "Skip the new binary's bootstrap, as APOGEE_MINIMAL_INSTALL does");
    add_read_format(cmd, format);

    cmd->callback([&context, flags, format]() {
        const InterruptScope interrupt;
        std::unique_ptr<releases::ReleaseHost> host =
            flags->release_folder.empty()
                ? releases::github_host(std::make_unique<backends::CurlTransport>())
                : releases::folder_host(platform::path_from_utf8(flags->release_folder));

        UpdateSeams seams;
        seams.channel = harness::baked_channel();
        seams.installed = std::string{version::semantic()};
        seams.binary = platform::executable_path();
        seams.archive = releases::archive_name();
        seams.binary_name = releases::binary_name(platform::host_os());
        seams.host = host.get();
        try {
            seams.staging_parent = releases::staging_parent(harness::cache_dir());
        } catch (const std::exception&) {
            seams.staging_parent = releases::staging_parent({});
        }
        seams.completion_roots = completion_roots();
        seams.interactive = !stdin_is_piped();
        seams.in = &std::cin;
        seams.starts_programs = platform::supports_child_processes();
        seams.run = [&context](const std::filesystem::path& binary,
                               const std::vector<std::string>& words,
                               const std::function<void(std::string)>& line) {
            return run_child_lines(self_command(context, binary, words), line);
        };
        seams.replace = platform::replace_binary;
        seams.cancellation = InterruptScope::token();
        seams.now = []() { return std::chrono::system_clock::now(); };

        UpdateRequest request;
        request.check = flags->check;
        request.version = flags->version;
        request.yes = flags->yes;
        request.minimal = flags->minimal;
        request.json = *format == ReadFormat::Json;
        request.offline_host = !flags->release_folder.empty();
        if (const int code = run_update(request, seams, std::cout, std::cerr); code != 0) {
            throw CLI::RuntimeError(code);
        }
    });
}

}  // namespace apogee::commands
