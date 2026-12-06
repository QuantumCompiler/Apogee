#include "cli/usage_cmd.h"

#include <CLI/CLI.hpp>

#include <iostream>
#include <memory>

#include "cli/notes.h"
#include "contracts/config.h"
#include "contracts/layout.h"
#include "contracts/paths.h"
#include "machine/json_reporter.h"
#include "secrets/people.h"
#include "usage/ledger.h"

namespace apogee::commands {
namespace {

constexpr std::string_view kVerb = "usage";

std::string currency_at(const std::filesystem::path& config_path) {
    try {
        return harness::load_config(config_path).usage.currency;
    } catch (const std::exception&) {
        return harness::UsageConfig{}.currency;
    }
}

}  // namespace

int run_usage(const std::filesystem::path& config_path, const operations::UsageQuery& query,
              ReadFormat format, std::ostream& out) {
    const secrets::PeopleRegistry people{secrets::people_path(config_path)};
    operations::UsageQuery asked = query;
    // A member's process reads their own row alone (63c).
    if (const std::string self = harness::process_person(); !self.empty()) {
        std::string own;
        for (const secrets::Person& person : people.list()) {
            if (person.id == self) {
                own = person.name;
            }
        }
        const std::optional<secrets::Person> named =
            asked.person == "all" ? std::nullopt : people.by_name(asked.person);
        if (own.empty() || (asked.person != "all" && (!named.has_value() || named->id != self))) {
            say_note(kVerb,
                     "a member reads their own usage alone -- the owner reads everyone's on "
                     "the server");
            return kUserError;
        }
        asked.person = own;
    }
    const usage::Ledger ledger{harness::usage_dir()};
    std::string error;
    const nlohmann::json document =
        operations::usage_document(ledger, people, asked, currency_at(config_path), error);
    if (!error.empty()) {
        say_note(kVerb, error);
        return kUserError;
    }
    if (format == ReadFormat::Json) {
        write_document(out, document);
    } else {
        out << operations::render_usage(document, asked.by);
    }
    return 0;
}

std::string_view UsageCommand::name() const noexcept {
    return "usage";
}

std::string_view UsageCommand::summary() const noexcept {
    return "What each person this server serves used: requests, calls, tokens and estimated "
           "cost, against their limit";
}

void UsageCommand::bind(CLI::App& root, const RootContext& context) {
    CLI::App* cmd = root.add_subcommand(std::string{name()}, std::string{summary()});
    auto query = std::make_shared<operations::UsageQuery>();
    auto format = std::make_shared<ReadFormat>(ReadFormat::Text);
    cmd->add_option("--person", query->person,
                    "Whose: all (the default), owner, anonymous or a member's name")
        ->type_name(kPersonOrAllValue);
    cmd->add_option("--period", query->period,
                    "The period holding now: day, week (from Monday) or month (the default)")
        ->check(CLI::IsMember({"day", "week", "month"}));
    cmd->add_option("--since", query->since, "From this day to today, instead of --period")
        ->type_name("DATE");
    cmd->add_option("--by", query->by, "Break each person's use down by backend, credential or day")
        ->check(CLI::IsMember({"backend", "credential", "day"}));
    add_read_format(cmd, format);
    cmd->footer(
        "Reads this install's usage/ directly, which only 'serve' writes: no server is needed "
        "and nothing is written. Cost is estimated from each backend's price, never a bill. "
        "--output-format json prints the document GET /v1/admin/usage answers for the same "
        "words as query parameters.");
    cmd->callback([&context, query, format]() {
        std::filesystem::path config_path;
        try {
            config_path = harness::resolve_config_path(context.config_path);
        } catch (const std::exception& e) {
            say_note(kVerb, e.what());
            throw CLI::RuntimeError(kUserError);
        }
        if (const int code = run_usage(config_path, *query, *format, std::cout); code != 0) {
            throw CLI::RuntimeError(code);
        }
    });
}

}  // namespace apogee::commands
