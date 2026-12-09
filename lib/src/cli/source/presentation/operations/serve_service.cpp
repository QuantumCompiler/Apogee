#include "operations/serve_service.h"

#include <algorithm>
#include <deque>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "contracts/config.h"
#include "contracts/paths.h"
#include "contracts/suggested_command.h"
#include "operations/serve_settings.h"
#include "platform/platform.h"
#include "secrets/store.h"

namespace apogee::operations {
namespace {

std::string command(std::vector<std::string> verbs, std::vector<harness::CommandPart> parts = {}) {
    return harness::render(
        harness::SuggestedCommand{.verbs = std::move(verbs), .parts = std::move(parts)});
}

std::string service_command(std::string_view verb) {
    return command({"serve", "service", std::string{verb}});
}

std::optional<std::string> read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    if (in.bad()) {
        return std::nullopt;
    }
    return buffer.str();
}

bool present(const std::filesystem::path& path) {
    std::error_code code;
    return !path.empty() && std::filesystem::exists(path, code);
}

/// What launchd says of the agent now: two read-only calls.
struct Observed {
    bool installed = false;
    bool loaded = false;
    bool enabled = true;
    platform::LaunchState state{};

    [[nodiscard]] bool running() const noexcept {
        return loaded && state.pid.has_value() && *state.pid > 0;
    }
};

Observed observe(ServiceContext& context) {
    Observed out;
    out.installed = present(context.plan.plist);
    const platform::LaunchResult printed = context.control->print(context.plan.label);
    out.loaded = printed.ok();
    if (out.loaded) {
        out.state = platform::parse_print(printed.out);
    }
    const platform::LaunchResult disabled = context.control->print_disabled();
    out.enabled = !(disabled.ok() && platform::parse_disabled(disabled.out, context.plan.label));
    return out;
}

runtime::ProcessProbe probe_of(const ServiceContext& context) {
    return context.running ? context.running : runtime::running_processes();
}

/// A live serve on this root the service did not start: the refusal naming
/// it, or empty.
std::string hand_started(const ServiceContext& context) {
    const runtime::ProcessProbe running = probe_of(context);
    for (const runtime::RecordsRead::Entry& entry :
         runtime::read_records(context.plan.config).records) {
        const runtime::ServeRecord& record = entry.record;
        if (record.managed_by == context.plan.label || runtime::is_stale(record, running)) {
            continue;
        }
        return "a serve started by hand already serves this install (pid " +
               std::to_string(record.pid) + ", " + record.address.url + ") -- stop it (kill " +
               std::to_string(record.pid) + ", or Ctrl-C at its prompt), then run this again";
    }
    return {};
}

/// The service's own live record, when its server runs.
std::optional<runtime::ServeRecord> service_record(const ServiceContext& context,
                                                   std::optional<long> pid) {
    const runtime::ProcessProbe running = probe_of(context);
    std::optional<runtime::ServeRecord> fallback;
    for (const runtime::RecordsRead::Entry& entry :
         runtime::read_records(context.plan.config).records) {
        const runtime::ServeRecord& record = entry.record;
        if (runtime::is_stale(record, running)) {
            continue;
        }
        if (pid.has_value() && record.pid == *pid) {
            return record;
        }
        if (record.managed_by == context.plan.label && !fallback.has_value()) {
            fallback = record;
        }
    }
    return fallback;
}

/// `serve.log`: rolled past the limit, then made `0600` before launchd
/// opens it -- serve's stderr carries MCP servers' bytes.
std::string prepare_log(const std::filesystem::path& log) {
    std::error_code code;
    std::filesystem::create_directories(log.parent_path(), code);
    if (code) {
        return "cannot make " + log.parent_path().string() + ": " + code.message();
    }
    if (std::filesystem::exists(log, code)) {
        const std::uintmax_t size = std::filesystem::file_size(log, code);
        if (!code && size > kServeLogRollBytes) {
            std::filesystem::path rolled = log;
            rolled += ".1";
            std::filesystem::remove(rolled, code);
            std::filesystem::rename(log, rolled, code);
            if (code) {
                return "cannot roll " + log.string() + ": " + code.message();
            }
        }
    }
    if (!std::filesystem::exists(log, code)) {
        std::string error;
        if (!platform::write_new_file(
                log, "", std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
                error)) {
            return error;
        }
    } else {
        std::filesystem::permissions(
            log, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
            std::filesystem::perm_options::replace, code);
    }
    return {};
}

/// The plist written whole beside itself and renamed into place, `0644`.
std::string write_plist(const ServicePlan& plan, const std::string& text) {
    std::error_code code;
    std::filesystem::create_directories(plan.plist.parent_path(), code);
    if (code) {
        return "cannot make " + plan.plist.parent_path().string() + ": " + code.message();
    }
    std::filesystem::path temporary = plan.plist;
    temporary += ".tmp-" + std::to_string(platform::current_process_id());
    std::filesystem::remove(temporary, code);
    std::string error;
    if (!platform::write_new_file(
            temporary, text,
            std::filesystem::perms::owner_read | std::filesystem::perms::owner_write |
                std::filesystem::perms::group_read | std::filesystem::perms::others_read,
            error)) {
        return error;
    }
    std::filesystem::rename(temporary, plan.plist, code);
    if (code) {
        // A rename that will not replace (MinGW's libstdc++): the old one
        // goes first.
        std::error_code removed;
        std::filesystem::remove(plan.plist, removed);
        code.clear();
        std::filesystem::rename(temporary, plan.plist, code);
    }
    if (code) {
        std::filesystem::remove(temporary, code);
        return "cannot write " + plan.plist.string();
    }
    return {};
}

ServiceOutcome refused(std::string line, std::vector<std::string> notes = {}) {
    return ServiceOutcome{.exit = 1,
                          .changed = false,
                          .line = std::move(line),
                          .notes = std::move(notes),
                          .warnings = {}};
}

ServiceOutcome done(std::string line, bool changed) {
    return ServiceOutcome{
        .exit = 0, .changed = changed, .line = std::move(line), .notes = {}, .warnings = {}};
}

ServiceOutcome failed(std::string_view act, const platform::LaunchResult& result) {
    return refused("launchctl " + std::string{act} + " failed: " +
                   (result.error.empty() ? std::string{"no reason given"} : result.error));
}

/// Preflight and the hand-started guard: an outcome when refused.
std::optional<ServiceOutcome> guard(ServiceContext& context, std::vector<std::string>& warnings) {
    const ServicePreflight checked =
        preflight_service(context.plan.config, context.checks, context.env);
    warnings = checked.warnings;
    if (!checked.refusals.empty()) {
        std::vector<std::string> notes(checked.refusals.begin(), checked.refusals.end() - 1);
        return refused(checked.refusals.back() + " -- the service was not handed to launchd",
                       std::move(notes));
    }
    if (std::string other = hand_started(context); !other.empty()) {
        return refused(std::move(other));
    }
    return std::nullopt;
}

std::string pid_words(const Observed& observed) {
    return observed.state.pid.has_value() ? " (pid " + std::to_string(*observed.state.pid) + ")"
                                          : std::string{};
}

ServiceOutcome install(ServiceContext& context, bool replace) {
    const ServicePlan& plan = context.plan;
    std::vector<std::string> warnings;
    if (std::optional<ServiceOutcome> no = guard(context, warnings)) {
        return *no;
    }
    const std::string text = platform::render_plist(plan.agent);
    const std::optional<std::string> current = read_file(plan.plist);
    if (current.has_value() && *current != text && !replace) {
        const std::optional<platform::LaunchAgent> theirs = platform::read_plist(*current);
        const std::string their_root =
            theirs.has_value() ? theirs->working_directory.string() : std::string{"(unreadable)"};
        if (!theirs.has_value() || !harness::same_path(theirs->working_directory, plan.root)) {
            return refused(
                "the service is installed for another root, " + their_root + " (this one is " +
                plan.root.string() + ") -- '" +
                command({"serve", "service", "install"}, {harness::option("--replace")}) +
                "' moves it here");
        }
    }
    Observed observed = observe(context);
    if (current.has_value() && *current == text && observed.loaded) {
        ServiceOutcome out = done("already installed: " + plan.label + pid_words(observed), false);
        out.warnings = std::move(warnings);
        return out;
    }
    if (observed.loaded) {
        const platform::LaunchResult out = context.control->bootout(plan.label);
        if (!out.ok()) {
            return failed("bootout", out);
        }
    }
    if (std::string error = prepare_log(plan.log); !error.empty()) {
        return refused(std::move(error));
    }
    if (std::string error = write_plist(plan, text); !error.empty()) {
        return refused(std::move(error));
    }
    if (const platform::LaunchResult enabled = context.control->enable(plan.label); !enabled.ok()) {
        return failed("enable", enabled);
    }
    if (const platform::LaunchResult loaded = context.control->bootstrap(plan.plist);
        !loaded.ok()) {
        return failed("bootstrap", loaded);
    }
    ServiceOutcome out = done("installed " + plan.label + " (" + plan.plist.string() +
                                  ") and started it; it starts again at each login, and logs "
                                  "to " +
                                  plan.log.string(),
                              true);
    out.warnings = std::move(warnings);
    return out;
}

std::string not_installed_words(const ServicePlan& plan) {
    return plan.label + " is not installed -- '" + service_command("install") + "' installs it";
}

ServiceOutcome start(ServiceContext& context) {
    const ServicePlan& plan = context.plan;
    if (!present(plan.plist)) {
        return refused(not_installed_words(plan));
    }
    std::vector<std::string> warnings;
    if (std::optional<ServiceOutcome> no = guard(context, warnings)) {
        return *no;
    }
    const Observed observed = observe(context);
    if (observed.running() && observed.enabled) {
        ServiceOutcome out = done("already running: " + plan.label + pid_words(observed), false);
        out.warnings = std::move(warnings);
        return out;
    }
    if (std::string error = prepare_log(plan.log); !error.empty()) {
        return refused(std::move(error));
    }
    if (const platform::LaunchResult enabled = context.control->enable(plan.label); !enabled.ok()) {
        return failed("enable", enabled);
    }
    if (observed.loaded) {
        if (const platform::LaunchResult kicked = context.control->kickstart(plan.label, false);
            !kicked.ok()) {
            return failed("kickstart", kicked);
        }
    } else if (const platform::LaunchResult loaded = context.control->bootstrap(plan.plist);
               !loaded.ok()) {
        return failed("bootstrap", loaded);
    }
    ServiceOutcome out = done("started " + plan.label, true);
    out.warnings = std::move(warnings);
    return out;
}

ServiceOutcome stop(ServiceContext& context) {
    const ServicePlan& plan = context.plan;
    const Observed observed = observe(context);
    if (!observed.installed && !observed.loaded) {
        return done(plan.label + " is not installed -- nothing to stop", false);
    }
    if (!observed.loaded && !observed.enabled) {
        return done("already stopped: " + plan.label, false);
    }
    if (observed.loaded) {
        if (const platform::LaunchResult out = context.control->bootout(plan.label); !out.ok()) {
            return failed("bootout", out);
        }
    }
    if (const platform::LaunchResult disabled = context.control->disable(plan.label);
        !disabled.ok()) {
        return failed("disable", disabled);
    }
    return done("stopped " + plan.label +
                    "; it stays stopped, through the next login too, until '" +
                    service_command("start") + "'",
                true);
}

ServiceOutcome restart(ServiceContext& context) {
    const ServicePlan& plan = context.plan;
    if (!present(plan.plist)) {
        return refused(not_installed_words(plan));
    }
    std::vector<std::string> warnings;
    if (std::optional<ServiceOutcome> no = guard(context, warnings)) {
        return *no;
    }
    const Observed observed = observe(context);
    if (std::string error = prepare_log(plan.log); !error.empty()) {
        return refused(std::move(error));
    }
    if (!observed.enabled) {
        if (const platform::LaunchResult enabled = context.control->enable(plan.label);
            !enabled.ok()) {
            return failed("enable", enabled);
        }
    }
    if (observed.loaded) {
        if (const platform::LaunchResult kicked = context.control->kickstart(plan.label, true);
            !kicked.ok()) {
            return failed("kickstart", kicked);
        }
    } else if (const platform::LaunchResult loaded = context.control->bootstrap(plan.plist);
               !loaded.ok()) {
        return failed("bootstrap", loaded);
    }
    ServiceOutcome out = done("restarted " + plan.label, true);
    out.warnings = std::move(warnings);
    return out;
}

ServiceOutcome uninstall(ServiceContext& context) {
    const ServicePlan& plan = context.plan;
    const Observed observed = observe(context);
    if (!observed.installed && !observed.loaded) {
        return done(plan.label + " is not installed -- nothing to remove", false);
    }
    if (observed.loaded) {
        if (const platform::LaunchResult out = context.control->bootout(plan.label); !out.ok()) {
            return failed("bootout", out);
        }
    }
    std::error_code code;
    std::filesystem::remove(plan.plist, code);
    if (code) {
        return refused("cannot remove " + plan.plist.string() + ": " + code.message());
    }
    // Clears a stop's override, so nothing of the label is left behind.
    (void)context.control->enable(plan.label);
    return done("removed " + plan.label + " (" + plan.plist.string() + "); " + plan.log.string() +
                    " stays with the data directory",
                true);
}

/// The last `count` lines of `path`.
std::vector<std::string> tail_lines(const std::filesystem::path& path, std::size_t count) {
    std::ifstream in(path, std::ios::binary);
    std::deque<std::string> lines;
    std::string line;
    while (std::getline(in, line)) {
        lines.push_back(line);
        if (lines.size() > count) {
            lines.pop_front();
        }
    }
    return {lines.begin(), lines.end()};
}

nlohmann::json optional_json(const std::optional<long>& value) {
    return value.has_value() ? nlohmann::json(*value) : nlohmann::json();
}

}  // namespace

std::string service_label(harness::Channel channel) {
    std::string stem{kServiceBundle};
    // The release channel's program is `apogee`, the bundle's last word.
    if (channel != harness::Channel::Release) {
        stem = std::string{"com.quantumcompiler."} + std::string{harness::channel_program(channel)};
    }
    return stem + ".serve";
}

std::string_view to_string(ServiceVerb verb) noexcept {
    switch (verb) {
        case ServiceVerb::Install:
            return "install";
        case ServiceVerb::Start:
            return "start";
        case ServiceVerb::Stop:
            return "stop";
        case ServiceVerb::Restart:
            return "restart";
        case ServiceVerb::Status:
            return "status";
        case ServiceVerb::Uninstall:
            break;
    }
    return "uninstall";
}

const std::vector<std::string>& service_verbs() {
    static const std::vector<std::string> verbs{"install", "start",  "stop",
                                                "restart", "status", "uninstall"};
    return verbs;
}

std::string service_unsupported_words() {
    return "the background service is macOS's (a launchd user agent); on this system run '" +
           command({"serve"}) +
           "' under your own service manager -- a systemd --user unit, a Windows service, or "
           "a scheduler";
}

ServicePlan plan_service(const ServiceInputs& inputs) {
    ServicePlan plan;
    plan.label = service_label(inputs.channel);
    plan.channel = std::string{harness::channel_name(inputs.channel)};
    if (inputs.executable.empty()) {
        plan.error =
            "this platform does not say where the running binary is, so no service "
            "can name it";
        return plan;
    }
    if (inputs.agents_dir.empty()) {
        plan.error = "no home directory to put ~/Library/LaunchAgents under";
        return plan;
    }
    const harness::CustomRoot custom = harness::custom_root(inputs.config_path);
    if (!custom.error.empty()) {
        plan.error = "the service names its root by the root's own config file -- " + custom.error;
        return plan;
    }
    plan.root = custom.root;
    plan.config = custom.config;
    plan.binary = inputs.executable;
    plan.plist = inputs.agents_dir / (plan.label + ".plist");
    plan.log = plan.root / "logs" / "serve.log";

    platform::LaunchAgent& agent = plan.agent;
    agent.label = plan.label;
    agent.program_arguments = {plan.binary.string(), std::string{harness::kCustomFlag},
                               plan.config.string(), "serve"};
    // The fixed list, never the process environment: no key or token can
    // reach a file every process of the account may read.
    if (!inputs.path.empty()) {
        agent.environment.emplace_back("PATH", inputs.path);
    }
    if (!inputs.apogee_home.empty()) {
        agent.environment.emplace_back(harness::kHomeEnvVar, plan.root.string());
    }
    agent.environment.emplace_back(std::string{kServiceVariable}, plan.label);
    agent.working_directory = plan.root;
    agent.log_path = plan.log;
    agent.associated_bundle = std::string{kServiceBundle};
    return plan;
}

ServicePreflight preflight_service(const std::filesystem::path& config_path,
                                   const ServiceChecks& checks, const secrets::EnvSnapshot& env) {
    ServicePreflight out;
    harness::Config file;
    try {
        file = harness::load_config(config_path);
    } catch (const harness::ConfigError& e) {
        out.refusals.emplace_back(e.what());
        return out;
    }
    const ServeSettings settings =
        resolve_serve_settings(file.serve, ServeOverrides{}, config_path);
    out.refusals = settings.refusals;
    if (!out.refusals.empty()) {
        return out;
    }
    if (checks.bind) {
        const std::string from_config =
            settings.bind.source == SettingSource::Config ? config_path.string() : std::string{};
        if (std::string refusal = checks.bind(settings.bind.value, settings.port.value,
                                              settings.allow_remote.value, from_config);
            !refusal.empty()) {
            out.refusals.push_back(std::move(refusal));
            return out;
        }
    }
    if (checks.served) {
        if (std::string refusal = checks.served(file, config_path); !refusal.empty()) {
            out.refusals.push_back(std::move(refusal));
            return out;
        }
    }
    // A key the shell's environment supplies is no key at all to launchd.
    std::map<std::string, std::string> references;
    if (const std::optional<std::string> text = read_file(config_path)) {
        references = harness::api_key_references(*text);
    }
    const secrets::CredentialStore store{secrets::credentials_path(config_path)};
    for (const auto& [name, entry] : file.backends) {
        const auto reference = references.find(name);
        const std::string variable = secrets::environment_key_variable(
            entry, reference == references.end() ? std::string_view{} : reference->second, &store,
            env);
        if (variable.empty()) {
            continue;
        }
        const std::optional<std::string> slot = secrets::slot_name(entry.type);
        out.warnings.push_back("'" + name + "''s key comes from " + variable +
                               " in this shell; a background service does not see it -- '" +
                               command({"auth", "add"}, {harness::operand(slot.value_or(name))}) +
                               "' stores it");
    }
    return out;
}

ServiceOutcome run_service_verb(ServiceVerb verb, ServiceContext& context, bool replace) {
    if (!context.supported) {
        return refused(service_unsupported_words());
    }
    if (!context.plan.error.empty()) {
        return refused(context.plan.error);
    }
    if (context.control == nullptr) {
        return refused("no launchctl to act through");
    }
    switch (verb) {
        case ServiceVerb::Install:
            return install(context, replace);
        case ServiceVerb::Start:
            return start(context);
        case ServiceVerb::Stop:
            return stop(context);
        case ServiceVerb::Restart:
            return restart(context);
        case ServiceVerb::Uninstall:
            return uninstall(context);
        case ServiceVerb::Status:
            break;
    }
    return done("", false);
}

nlohmann::json service_status(ServiceContext& context) {
    const ServicePlan& plan = context.plan;
    nlohmann::json out{{"object", "serve.service"},
                       {"schema", 1},
                       {"label", plan.label},
                       {"channel", plan.channel},
                       {"root", plan.root.string()},
                       {"binary", plan.binary.string()},
                       {"plist", plan.plist.string()},
                       {"log", plan.log.string()},
                       {"supported", context.supported},
                       {"installed", false},
                       {"enabled", false},
                       {"loaded", false},
                       {"running", false},
                       {"pid", nullptr},
                       {"last_exit", nullptr},
                       {"state", nullptr},
                       {"address", nullptr},
                       {"started", nullptr},
                       {"started_by_service", false},
                       {"version_running", nullptr},
                       {"version_installed", context.version},
                       {"problems", nlohmann::json::array()},
                       {"log_tail", nlohmann::json::array()},
                       {"starts",
                        "at login, not at boot: a Mac that must serve after a power cut "
                        "needs automatic login"}};
    if (!context.supported || !plan.error.empty() || context.control == nullptr) {
        out["problems"].push_back(!context.supported   ? service_unsupported_words()
                                  : plan.error.empty() ? std::string{"no launchctl to ask"}
                                                       : plan.error);
        return out;
    }
    const Observed observed = observe(context);
    out["installed"] = observed.installed;
    out["enabled"] = observed.installed && observed.enabled;
    out["loaded"] = observed.loaded;
    out["running"] = observed.running();
    out["pid"] = observed.running() ? optional_json(observed.state.pid) : nlohmann::json();
    if (observed.state.last_exit.has_value()) {
        out["last_exit"] = *observed.state.last_exit;
    }
    if (!observed.state.state.empty()) {
        out["state"] = observed.state.state;
    }
    nlohmann::json& problems = out["problems"];
    if (observed.installed) {
        const std::optional<std::string> text = read_file(plan.plist);
        const std::optional<platform::LaunchAgent> agent =
            text.has_value() ? platform::read_plist(*text) : std::nullopt;
        if (!agent.has_value()) {
            problems.push_back("the plist " + plan.plist.string() + " cannot be read");
        } else {
            if (agent->program_arguments.empty() || !present(agent->program_arguments.front())) {
                problems.push_back(
                    "stale: the plist names a binary that is gone (" +
                    (agent->program_arguments.empty() ? std::string{"none"}
                                                      : agent->program_arguments.front()) +
                    ") -- '" + service_command("install") + " --replace' rewrites it");
            }
            if (!present(agent->working_directory)) {
                problems.push_back("stale: the plist names a root that is gone (" +
                                   agent->working_directory.string() + ")");
            } else if (!harness::same_path(agent->working_directory, plan.root)) {
                problems.push_back("installed for another root, " +
                                   agent->working_directory.string() + " -- this one is " +
                                   plan.root.string());
            }
        }
    }
    const bool failing = observed.loaded && !observed.running() &&
                         observed.state.last_exit.has_value() && *observed.state.last_exit != 0;
    if (failing) {
        problems.push_back("restarting after a failure: the last run exited " +
                           std::to_string(*observed.state.last_exit) + " -- see " +
                           plan.log.string());
        out["log_tail"] = tail_lines(plan.log, 5);
    }
    if (observed.running()) {
        if (const std::optional<runtime::ServeRecord> record =
                service_record(context, observed.state.pid)) {
            out["address"] = record->address.url;
            out["started"] = record->started;
            out["started_by_service"] = record->managed_by == plan.label;
            out["version_running"] = record->version;
            if (!context.version.empty() && record->version != context.version) {
                problems.push_back("running " + record->version + ", installed " + context.version +
                                   " -- '" + service_command("restart") + "' applies it");
            }
        }
    }
    return out;
}

std::string render_service_status(const nlohmann::json& document) {
    const auto text = [&](const char* key) {
        const auto found = document.find(key);
        return found != document.end() && found->is_string() ? found->get<std::string>()
                                                             : std::string{};
    };
    std::string out = text("label") + " (" + text("channel") + " channel)\n";
    if (!document.value("installed", false)) {
        out += "  not installed -- '" + service_command("install") + "' installs it\n";
    } else if (document.value("running", false)) {
        out += "  running, pid " + document.at("pid").dump();
        if (document.at("address").is_string()) {
            out += ", " + text("address");
        }
        if (document.at("started").is_string()) {
            out += ", since " + text("started");
        }
        out += "\n";
    } else {
        out += std::string{"  installed, stopped and "} +
               (document.value("enabled", false) ? "enabled" : "disabled") +
               (document.value("loaded", false) ? " (loaded)" : "") + "\n";
    }
    if (document.at("last_exit").is_number_integer()) {
        out += "  last exit " + document.at("last_exit").dump() + "\n";
    }
    out += "  root " + text("root") + "\n";
    out += "  plist " + text("plist") + "\n";
    out += "  log " + text("log") + "\n";
    out += "  starts " + text("starts") + "\n";
    for (const nlohmann::json& problem : document.at("problems")) {
        out += "  problem: " + problem.get<std::string>() + "\n";
    }
    for (const nlohmann::json& line : document.at("log_tail")) {
        out += "  | " + line.get<std::string>() + "\n";
    }
    return out;
}

bool service_installed(const std::filesystem::path& agents_dir, harness::Channel channel) {
    return !agents_dir.empty() && present(agents_dir / (service_label(channel) + ".plist"));
}

ServiceCheck check_service(const std::filesystem::path& agents_dir, harness::Channel channel,
                           const std::filesystem::path& config_path,
                           const runtime::ProcessProbe& running) {
    const std::string label = service_label(channel);
    const std::filesystem::path plist = agents_dir / (label + ".plist");
    if (agents_dir.empty() || !present(plist)) {
        return ServiceCheck{.state = "not installed", .detail = label};
    }
    const std::optional<std::string> text = read_file(plist);
    const std::optional<platform::LaunchAgent> agent =
        text.has_value() ? platform::read_plist(*text) : std::nullopt;
    if (!agent.has_value()) {
        return ServiceCheck{.state = "stale", .detail = plist.string() + " cannot be read"};
    }
    if (agent->program_arguments.empty() || !present(agent->program_arguments.front())) {
        return ServiceCheck{.state = "stale",
                            .detail = plist.string() + " names a binary that is gone"};
    }
    if (!present(agent->working_directory)) {
        return ServiceCheck{.state = "stale",
                            .detail = plist.string() + " names a root that is gone (" +
                                      agent->working_directory.string() + ")"};
    }
    const runtime::ProcessProbe probe = running ? running : runtime::running_processes();
    for (const runtime::RecordsRead::Entry& entry : runtime::read_records(config_path).records) {
        if (entry.record.managed_by == label && !runtime::is_stale(entry.record, probe)) {
            return ServiceCheck{.state = "running",
                                .detail = label + ", pid " + std::to_string(entry.record.pid) +
                                          ", " + entry.record.address.url};
        }
    }
    return ServiceCheck{.state = "stopped", .detail = label + " (" + plist.string() + ")"};
}

}  // namespace apogee::operations
