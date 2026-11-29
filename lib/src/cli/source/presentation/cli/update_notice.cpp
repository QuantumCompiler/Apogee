#include "cli/update_notice.h"

#include <CLI/CLI.hpp>

#include <chrono>
#include <exception>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "cli/notes.h"
#include "contracts/cancellation.h"
#include "contracts/config.h"
#include "contracts/layout.h"
#include "contracts/paths.h"
#include "contracts/suggested_command.h"
#include "platform/platform.h"
#include "transport/http_client.h"
#include "version/version.h"

namespace apogee::commands {
namespace {

/// The commands `app` ran, outermost first.
[[nodiscard]] std::vector<std::string> chosen_path(const CLI::App& app) {
    std::vector<std::string> path;
    const CLI::App* level = &app;
    for (;;) {
        const auto chosen = level->get_subcommands();
        if (chosen.empty()) {
            break;
        }
        level = chosen.front();
        path.push_back(level->get_name());
    }
    return path;
}

/// The config's `update.check`: on with no config at all, off when the
/// config does not read -- a broken config is no time to reach out.
[[nodiscard]] bool check_enabled() {
    const harness::RootResolution root = harness::current_root();
    if (!root.ok()) {
        return false;
    }
    std::error_code code;
    if (!std::filesystem::exists(root.config, code)) {
        return true;
    }
    try {
        return harness::load_config(root.config).update.check;
    } catch (const std::exception&) {
        return false;
    }
}

}  // namespace

releases::NoticeFacts notice_facts(const std::vector<std::string>& path,
                                   const std::vector<std::string>& words) {
    releases::NoticeFacts facts;
    const harness::Channel channel = harness::baked_channel();
    facts.release_channel = channel == harness::Channel::Release;
    std::string program = platform::executable_path().filename().string();
    if (program.ends_with(".exe")) {
        program.resize(program.size() - 4);
    }
    facts.release_binary = !program.empty() && program == harness::channel_program(channel);
    facts.terminal = platform::is_terminal(platform::StandardStream::In) &&
                     platform::is_terminal(platform::StandardStream::Out) &&
                     platform::is_terminal(platform::StandardStream::Err);
    facts.opted_out = releases::opts_out(platform::utf8_environment(releases::kNoUpdateCheckVar));
    facts.skipped_command = releases::skipped_run(path, words);
    try {
        std::error_code code;
        facts.cache_present = std::filesystem::is_directory(harness::cache_dir(), code);
    } catch (const std::exception&) {
        facts.cache_present = false;
    }
    return facts;
}

std::string notice_after_command(const NoticeSeams& seams) {
    if (!releases::notice_allowed(seams.facts)) {
        return {};
    }
    const auto now = seams.now ? seams.now() : std::chrono::system_clock::now();
    if (!releases::check_due(releases::read_check_record(seams.record), now)) {
        return {};
    }
    if (seams.enabled && !seams.enabled()) {
        return {};
    }
    std::unique_ptr<releases::ReleaseHost> host = seams.host ? seams.host() : nullptr;
    if (host == nullptr) {
        return {};
    }
    const releases::Lookup lookup = host->lookup("", harness::CancellationToken::create());
    // Recorded whatever it answered: an offline machine pays one attempt a
    // day, never one a command.
    releases::CheckRecord record{.checked = now, .latest = {}};
    if (lookup.outcome == releases::LookupOutcome::Found && lookup.release.has_value()) {
        record.latest = lookup.release->version;
    }
    (void)releases::write_check_record(seams.record, record);
    const std::string line =
        releases::notice_line(seams.installed, record.latest,
                              harness::render(harness::SuggestedCommand{
                                  .program = {}, .verbs = {"update"}, .parts = {}}));
    if (!line.empty()) {
        say_note("update", line);
    }
    return line;
}

std::unique_ptr<releases::ReleaseHost> notice_host() {
    return releases::github_host(
        std::make_unique<backends::CurlTransport>(),
        releases::HostTimeouts{
            .lookup = std::chrono::seconds{4}, .connect = std::chrono::seconds{2}, .attempts = 1});
}

void after_command(const CLI::App& app, int argc, const char* const* argv,
                   const std::function<std::unique_ptr<releases::ReleaseHost>()>& host) {
    try {
        const std::vector<std::string> path = chosen_path(app);
        std::vector<std::string> words;
        for (int i = 1; i < argc; ++i) {
            words.emplace_back(argv[i]);
        }
        const releases::NoticeFacts facts = notice_facts(path, words);

        // A binary an earlier update renamed aside, gone once nothing runs
        // it (Windows alone renames one): said when it is.
        if (!platform::running_binary_deletable() && facts.release_binary) {
            for (const std::filesystem::path& removed :
                 platform::remove_replaced_binaries(platform::executable_path())) {
                say_note("update",
                         "removed " + removed.string() + ", the binary an earlier update replaced");
            }
        }

        if (!releases::notice_allowed(facts)) {
            return;  // before the config is read or a host made
        }
        NoticeSeams seams;
        seams.facts = facts;
        seams.record = harness::update_check_path();
        seams.installed = std::string{version::semantic()};
        seams.enabled = check_enabled;
        seams.host = host;
        seams.now = []() { return std::chrono::system_clock::now(); };
        (void)notice_after_command(seams);
    } catch (const std::exception&) {
        // A notice is never a command's failure.
    }
}

}  // namespace apogee::commands
