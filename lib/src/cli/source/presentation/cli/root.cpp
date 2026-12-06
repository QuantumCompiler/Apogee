#include "cli/root.h"

#include <CLI/CLI.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cli/app_view.h"
#include "cli/audit_scope.h"
#include "cli/helpers.h"
#include "cli/interrupt.h"
#include "cli/served_notice.h"
#include "cli/update_notice.h"
#include "cli/version_command.h"
#include "contracts/paths.h"
#include "contracts/suggested_command.h"
#include "httpserver/scope_file.h"
#include "platform/platform.h"

namespace apogee::commands {

namespace {
constexpr auto kDescription =
    "Apogee -- run local and cloud LLMs from one harness.\n"
    "\n"
    "Cloud backends (Anthropic, OpenAI, Google, Ollama) and local inference via\n"
    "llama.cpp sit behind one interface, so which model runs is configuration\n"
    "rather than architecture.";

/// The variable CLI11 reads `--config` from when the flag is absent.
constexpr auto kConfigEnvVar = "APOGEE_CONFIG";

[[nodiscard]] std::string channel_help(harness::Channel channel) {
    return "Use the " + std::string{harness::channel_name(channel)} +
           " channel's data directory, ~/" + std::string{harness::channel_directory(channel)} +
           ", for this run only: the whole layout, never saved (uninstall ignores it)";
}

/// Refuses the run before any command starts, saying why.
[[noreturn]] void refuse(const std::string& why) {
    std::cerr << "apogee: " << why << "\n";
    throw CLI::RuntimeError(1);
}

/// CLI11's help, with an option's `Needs:` and `Excludes:` named in
/// alphabetical order. CLI11 keeps both as sets of pointers and prints them in
/// address order, so the same help read differently from one platform to the
/// next (the root flags' lists, on Linux and Windows).
class StableHelpFormatter final : public CLI::Formatter {
public:
    [[nodiscard]] std::string make_option_opts(const CLI::Option* opt) const override {
        std::string text = CLI::Formatter::make_option_opts(opt);
        const std::set<CLI::Option*> needs = opt->get_needs();
        const std::set<CLI::Option*> excludes = opt->get_excludes();
        // Both lists close CLI11's text, the needs first: cut from the first
        // and say them again, sorted.
        const std::string first = " " + get_label(needs.empty() ? "Excludes" : "Needs") + ":";
        const std::size_t cut = text.rfind(first);
        if ((needs.empty() && excludes.empty()) || cut == std::string::npos) {
            return text;
        }
        text.erase(cut);
        const auto say = [&text, this](const char* label, const std::set<CLI::Option*>& options) {
            if (options.empty()) {
                return;
            }
            std::vector<std::string> names;
            for (const CLI::Option* option : options) {
                names.push_back(option->get_name());
            }
            std::ranges::sort(names);
            text += " " + get_label(label) + ":";
            for (const std::string& name : names) {
                text += " " + name;
            }
        };
        say("Needs", needs);
        say("Excludes", excludes);
        return text;
    }

    /// CLI11's help, less the blank line CLI11 adds after the root's last
    /// shown group when a hidden one (`--scope-file`, 59f) follows it: the
    /// root's help reads as it always has. A subcommand's is CLI11's own.
    [[nodiscard]] std::string make_help(const CLI::App* app, std::string name,
                                        CLI::AppFormatMode mode) const override {
        std::string text = CLI::Formatter::make_help(app, std::move(name), mode);
        if (app->get_parent() == nullptr) {
            constexpr std::string_view kDoubled = "\n\n\nSubcommands:";
            if (const std::size_t at = text.find(kDoubled); at != std::string::npos) {
                text.erase(at, 1);
            }
        }
        return text;
    }
};

}  // namespace

RootCommand::RootCommand(CommandRegistry registry, ShellEntry shell)
    : registry_{std::move(registry)},
      shell_{std::move(shell)},
      update_host_{notice_host},
      app_{std::make_unique<CLI::App>(kDescription, "apogee")} {
    // Set before any subcommand exists: each takes its parent's formatter.
    app_->formatter(std::make_shared<StableHelpFormatter>());

    // A plain flag, answered in apply_root_flags(), rather than CLI11's
    // set_version_flag: that one is answered while the flags are still being
    // read, before a root flag is in force -- and `--dev --version` must name
    // the dev root.
    version_option_ = app_->add_flag("-V,--version", "Print version information and exit");

    // Deliberately NOT ->check(CLI::ExistingFile): `apogee config init --config
    // <new path>` has to name a file that does not exist yet. A missing config
    // is reported by the config engine, whose message names the fix ("run
    // 'apogee config init'") rather than CLI11's generic one.
    config_option_ = app_->add_option("--config", context_.config_path,
                                      "Path to the config file (default: config/config.json in "
                                      "the data directory). Names a file only -- the data "
                                      "directory stays put; --custom names both")
                         ->type_name(kPathValue)
                         ->envname(kConfigEnvVar);

    // The root flags (M10): the first rung of the one chain that chooses the
    // data directory (contracts/paths.h) -- a flag, then APOGEE_HOME, then the
    // channel baked into this build. At most one, and only for this run.
    std::vector<CLI::Option*> root_flags;
    for (std::size_t i = 0; i < harness::kChannels.size(); ++i) {
        const harness::Channel channel = harness::kChannels.at(i);
        const std::string help = channel_help(channel);
        channel_options_.at(i) = app_->add_flag(std::string{harness::channel_flag(channel)}, help);
        root_flags.push_back(channel_options_.at(i));
    }
    custom_option_ =
        app_->add_option(std::string{harness::kCustomFlag}, custom_config_,
                         "Use the install a config file sits in, for this run only: "
                         "<root>/config/<file> roots the whole layout at <root> and reads that "
                         "file (uninstall ignores it)")
            ->type_name(kPathValue);
    root_flags.push_back(custom_option_);
    for (std::size_t i = 0; i < root_flags.size(); ++i) {
        for (std::size_t j = i + 1; j < root_flags.size(); ++j) {
            root_flags.at(i)->excludes(root_flags.at(j));  // both ways: CLI11 adds the reverse
        }
    }

    // The grant `serve` hands a child it starts for a paired app (59f):
    // hidden, a protocol between serve and its own binary, never a person's.
    scope_file_option_ = app_->add_option(std::string{httpserver::kScopeFileFlag}, scope_file_,
                                          "Hold this run to a paired app's scope (serve's own)")
                             ->type_name(kPathValue)
                             ->group("");

    // After the parse and its checks, before any command's callback.
    app_->parse_complete_callback([this]() { apply_root_flags(); });

    // At most one subcommand per invocation; zero is legal and prints help
    // (handled in run(), so that `apogee` with no arguments is a success, not
    // a usage error).
    app_->require_subcommand(0, 1);

    // Populated BEFORE binding: the completion protocol reads it from the
    // context it is handed, so it has to be complete by then.
    for (const std::string_view name : registry_.names()) {
        context_.command_names.emplace_back(name);
    }

    registry_.bind_all(*app_, context_);
}

RootCommand::~RootCommand() = default;

CLI::App& RootCommand::app() noexcept {
    return *app_;
}

const CLI::App& RootCommand::app() const noexcept {
    return *app_;
}

const RootContext& RootCommand::context() const noexcept {
    return context_;
}

void RootCommand::apply_root_flags() {
    // A parse of its own: an earlier run's flag is that run's, and is put
    // back before this one decides anything.
    root_scope_.reset();

    // A paired app's grant (59f), before any command reads its config: held
    // for the run, or let go of when this run was handed none.
    if (const std::string refused =
            adopt_scope_file(scope_file_option_->count() > 0 ? scope_file_ : std::string{});
        !refused.empty()) {
        refuse(refused);
    }

    std::optional<harness::RootFlag> flag;
    for (std::size_t i = 0; i < harness::kChannels.size(); ++i) {
        if (channel_options_.at(i)->count() > 0) {
            flag = harness::RootFlag{.channel = harness::kChannels.at(i), .custom_config = {}};
        }
    }
    if (custom_option_->count() > 0) {
        flag = harness::RootFlag{.channel = std::nullopt, .custom_config = custom_config_};
    }

    if (flag.has_value()) {
        harness::RootInputs inputs = harness::current_root_inputs();
        inputs.flag = flag;
        const harness::RootResolution resolved = harness::resolve_root(inputs);
        if (!resolved.ok()) {
            refuse(resolved.error);
        }
        // `--custom` names the config file too, so a `--config` naming
        // another one is a second answer to the same question: refused, not
        // guessed. A channel flag claims no file, so `--config` beside it reads
        // that file over the channel's data directory, as it does beside
        // APOGEE_HOME.
        if (!flag->channel.has_value() && config_option_->count() > 0 &&
            !harness::same_path(resolved.config, context_.config_path)) {
            const char* from_env = std::getenv(kConfigEnvVar);
            const std::string source = from_env != nullptr && context_.config_path == from_env
                                           ? std::string{kConfigEnvVar}
                                           : std::string{"--config"};
            refuse(flag->spelling() + " reads " + resolved.config.string() + ", but " + source +
                   " names " + context_.config_path +
                   " -- a run reads one config; drop one of them");
        }
        root_scope_ = std::make_unique<harness::RootFlagScope>(std::move(flag));
    }

    if (version_option_->count() > 0) {
        throw CLI::CallForVersion(version_report(context_), 0);
    }
    notice_legacy_config();
    take_notice_baseline();
    // Whose acts this run's are, and where they are recorded (62f).
    open_process_audit(*app_, context_.config_path);
}

void RootCommand::take_notice_baseline() const {
    // The config's content before the command (62b): compared after it, so
    // a change reaches a running server. `serve` runs the server itself.
    const std::vector<CLI::App*> chosen = app_->get_subcommands();
    if (chosen.empty() || chosen.front()->get_name() == "serve") {
        clear_notice_baseline();
        return;
    }
    try {
        notice_baseline(harness::resolve_config_path(context_.config_path));
    } catch (const std::exception&) {
        clear_notice_baseline();
    }
}

void RootCommand::notice_legacy_config() const {
    if (config_option_->count() > 0 || custom_option_->count() > 0) {
        return;
    }
    const std::vector<CLI::App*> chosen = app_->get_subcommands();
    if (chosen.empty() || chosen.front()->get_group().empty() ||
        chosen.front()->get_name() == "check") {
        return;
    }
    if (chosen.front()->get_name() == "config") {
        const std::vector<CLI::App*> verbs = chosen.front()->get_subcommands();
        if (!verbs.empty() &&
            (verbs.front()->get_name() == "migrate" || verbs.front()->get_name() == "init")) {
            return;
        }
    }
    const harness::RootResolution resolved = harness::current_root();
    if (!resolved.ok() || !harness::is_legacy_config_path(resolved.config)) {
        return;
    }
    std::cerr << "apogee: " << resolved.config.string()
              << " is in the older YAML format and still loads -- '" + harness::printed_program() +
                     " config migrate' converts it to "
              << harness::kConfigFileName << "\n";
}

namespace {

/// Whether `option` is a read's output format: its words are `text` and
/// `json` -- a read's `text|json`, not a turn's `text|stream-json`, and not
/// an agent's own `json|markdown` answer format.
[[nodiscard]] bool takes_json(const CLI::Option& option) {
    std::string words = option.get_type_name();
    for (char& c : words) {
        if (c != '_' && (std::isalnum(static_cast<unsigned char>(c)) == 0) && c != '-') {
            c = ' ';
        }
    }
    std::istringstream split{words};
    std::string word;
    bool text = false;
    bool json = false;
    while (split >> word) {
        text = text || word == "text";
        json = json || word == "json";
    }
    return text && json;
}

void collect_json_readers(const CLI::App& app, const std::string& prefix,
                          std::vector<std::string>& out) {
    for (const CLI::App* sub : app.get_subcommands({})) {
        if (sub->get_group().empty()) {
            continue;  // hidden: a protocol, not a command a person types
        }
        const std::string name = prefix.empty() ? sub->get_name() : prefix + " " + sub->get_name();
        if (const CLI::Option* option = sub->get_option_no_throw("--output-format");
            option != nullptr && takes_json(*option)) {
            out.push_back(name);
        }
        collect_json_readers(*sub, name, out);
    }
}

}  // namespace

std::string json_readers(const CLI::App& app) {
    std::vector<std::string> names;
    collect_json_readers(app, "", names);
    std::string out;
    for (const std::string& name : names) {
        out += out.empty() ? "" : ", ";
        out += name;
    }
    return out;
}

namespace {

/// The running server told of a config change the command made (62b): one
/// line, on stderr, last.
void say_served_notice() {
    if (const std::string line = served_notice(); !line.empty()) {
        std::cerr << "apogee: " << line << "\n";
    }
}

}  // namespace

int RootCommand::run(int argc, const char* const* argv) {
    // A Windows console reads and writes UTF-8 with escape sequences on for
    // the run, and is put back as it was found when the run ends (57j); a
    // no-op elsewhere. Held here, around the shell too, not in `main`.
    const platform::ConsoleScope console;
    if (argc <= 1) {
        // The shell at an interactive terminal (32b); the help, unchanged,
        // everywhere else.
        return open_bare(shell_, context_, *app_);
    }

    try {
        app_->parse(argc, argv);
    } catch (const CLI::ParseError& e) {
        // Covers --help and --version (exit 0) as well as usage errors and any
        // CLI::RuntimeError a command threw to set its own exit code -- a
        // cancel SIGTERM caused reported as 143 (57g), whichever command
        // threw it.
        const int code = InterruptScope::exit_code(app_->exit(e));
        // A command that ran and failed still ends as a command does (64a);
        // a usage error, a help, a version or a stop is no command's end.
        if (dynamic_cast<const CLI::RuntimeError*>(&e) != nullptr && code != kCancelled &&
            code != kTerminated) {
            after_command(*app_, argc, argv, update_host_);
            say_served_notice();
        }
        close_process_audit();
        // A JSON face asked of a command that has none (28h): the refusal
        // names the commands that take one -- read from the parser itself,
        // so a new read joins the list the day it gains the flag.
        if (dynamic_cast<const CLI::ExtrasError*>(&e) != nullptr) {
            for (int i = 1; i < argc; ++i) {
                if (std::string_view{argv[i]}.starts_with("--output-format")) {
                    std::cerr << "apogee: --output-format json is taken by: " << json_readers(*app_)
                              << "\n";
                    break;
                }
            }
        }
        return code;
    }

    after_command(*app_, argc, argv, update_host_);
    say_served_notice();
    close_process_audit();
    return 0;
}

void RootCommand::set_update_host(std::function<std::unique_ptr<releases::ReleaseHost>()> host) {
    update_host_ = std::move(host);
}

}  // namespace apogee::commands
