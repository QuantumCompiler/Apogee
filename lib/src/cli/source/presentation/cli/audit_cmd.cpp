#include "cli/audit_cmd.h"

#include <CLI/CLI.hpp>

#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "cli/notes.h"
#include "contracts/paths.h"
#include "httpserver/admin_audit.h"
#include "machine/json_reporter.h"

namespace apogee::commands {
namespace {

[[nodiscard]] std::string text_of(const nlohmann::json& object, std::string_view key) {
    const auto found = object.find(std::string{key});
    if (found == object.end()) {
        return {};
    }
    return found->is_string() ? found->get<std::string>() : found->dump();
}

[[nodiscard]] std::string actor_text(const nlohmann::json& actor) {
    if (!actor.is_object()) {
        return "unknown";
    }
    std::string out = text_of(actor, "kind");
    if (const std::string name = text_of(actor, "name"); !name.empty()) {
        out += ":" + name;
    } else if (const std::string user = text_of(actor, "user"); !user.empty()) {
        out += ":" + user;
    }
    if (const std::string via = text_of(actor, "via"); !via.empty()) {
        out += " (" + via + ")";
    }
    if (const std::string peer = text_of(actor, "peer"); !peer.empty()) {
        out += " @" + peer;
    }
    return out;
}

}  // namespace

std::string render_audit(const nlohmann::json& document) {
    const nlohmann::json entries = document.value("entries", nlohmann::json::array());
    if (entries.empty()) {
        return "no audit entries match\n";
    }
    std::ostringstream out;
    for (const nlohmann::json& entry : entries) {
        std::string target;
        for (const nlohmann::json& name : entry.value("target", nlohmann::json::array())) {
            target += (target.empty() ? "" : ",") +
                      (name.is_string() ? name.get<std::string>() : name.dump());
        }
        std::string outcome = text_of(entry, "outcome");
        if (const std::string status = text_of(entry, "status"); !status.empty()) {
            outcome += " " + status;
        }
        if (const std::string reason = text_of(entry, "reason"); !reason.empty()) {
            outcome += " " + reason;
        }
        if (const std::string count = text_of(entry, "count"); !count.empty()) {
            outcome += " x" + count;
        }
        out << text_of(entry, "time") << "  " << actor_text(entry.value("actor", nlohmann::json{}))
            << "  " << text_of(entry, "door") << "  " << text_of(entry, "action");
        if (!target.empty()) {
            out << "  " << target;
        }
        if (const std::string backend = text_of(entry, "backend"); !backend.empty()) {
            out << "  backend " << backend;
        }
        out << "  " << outcome << "\n";
    }
    return out.str();
}

int run_audit_list(const std::filesystem::path& dir, int keep_days, const audit::FilterWords& words,
                   ReadFormat format, std::chrono::system_clock::time_point now,
                   std::ostream& out) {
    std::string error;
    const std::optional<nlohmann::json> document =
        httpserver::audit_document(dir, keep_days, words, now, error);
    if (!document.has_value()) {
        say_note("audit list", error);
        return kUserError;
    }
    if (format == ReadFormat::Json) {
        write_document(out, *document);
        return 0;
    }
    out << render_audit(*document);
    if (const std::int64_t skipped = document->value("skipped", std::int64_t{0}); skipped > 0) {
        say_note("audit list", std::to_string(skipped) +
                                   " line(s) did not parse and were skipped (left as written)");
    }
    if (document->value("truncated", false)) {
        say_note("audit list", "more entries match -- narrow the filters or raise --limit");
    }
    return 0;
}

std::string_view AuditCommand::name() const noexcept {
    return "audit";
}

std::string_view AuditCommand::summary() const noexcept {
    return "Who changed, approved or used what, and when -- the audit log";
}

void AuditCommand::bind(CLI::App& root, const RootContext& context) {
    CLI::App* cmd = root.add_subcommand(std::string{name()}, std::string{summary()});
    cmd->require_subcommand(1);
    cmd->footer(
        "Every config change, auth verb, device and app registry write, admin-plane write, gate "
        "refusal, served request and served permission decision is one line in a private file "
        "per day under audit/, kept audit.keep_days days (90 by default). Names and outcomes, "
        "never a prompt, a key or a token. Not tamper-proof: whoever controls this account can "
        "edit its files.");

    auto words = std::make_shared<audit::FilterWords>();
    auto format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* list = cmd->add_subcommand(
        "list", "The audit log's entries, newest first -- the twin of GET /v1/admin/audit");
    list->add_option("--since", words->since,
                     "From this time: a date (2026-12-01), a UTC time, or a duration back (7d, "
                     "12h, 30m)")
        ->type_name("WHEN");
    list->add_option("--until", words->until, "Up to this time, as --since takes it")
        ->type_name("WHEN");
    list->add_option("--actor", words->actor,
                     "Whose acts: local, admin, device, app, anonymous or unknown, or KIND:NAME "
                     "(device:phone)")
        ->type_name("KIND[:NAME]");
    list->add_option("--door", words->door,
                     "Which door: cli, admin, inference, harness, "
                     "command or task")
        ->check(CLI::IsMember(audit::door_words()));
    list->add_option("--action", words->action,
                     "Actions beginning with this (config, auth add, PUT /v1/admin)")
        ->type_name("PREFIX");
    list->add_option("--target", words->target,
                     "Acts on this name (permissions.write_file, a backend, a device)")
        ->type_name("NAME");
    list->add_option("--outcome", words->outcome, "ok, refused or error")
        ->check(CLI::IsMember(audit::outcome_words()));
    list->add_option("--limit", words->limit, "At most this many entries (default 200)")
        ->type_name("UINT");
    add_read_format(list, format);
    list->footer(
        "Reads this install's audit/ directly: no server is needed and nothing is written. "
        "--output-format json prints {object, entries, keep_days, oldest, newest, skipped, "
        "truncated}, the document GET /v1/admin/audit answers for the same filters as query "
        "parameters.");
    list->callback([&context, words, format]() {
        std::filesystem::path config_path;
        try {
            config_path = harness::resolve_config_path(context.config_path);
        } catch (const std::exception& e) {
            say_note("audit list", e.what());
            throw CLI::RuntimeError(kUserError);
        }
        const int code = run_audit_list(httpserver::audit_directory(),
                                        httpserver::configured_keep_days(config_path), *words,
                                        *format, std::chrono::system_clock::now(), std::cout);
        if (code != 0) {
            throw CLI::RuntimeError(code);
        }
    });
}

}  // namespace apogee::commands
