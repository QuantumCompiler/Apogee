#include "cli/datasets.h"

#include <CLI/CLI.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <sstream>
#include <system_error>
#include <utility>

#include "agentloop/loop.h"
#include "agentloop/reporter.h"
#include "backends/factory.h"
#include "cli/app_view.h"
#include "cli/helpers.h"
#include "cli/interrupt.h"
#include "cli/job_stream.h"
#include "cli/notes.h"
#include "cli/people_cmd.h"
#include "cli/train.h"
#include "contracts/assets.h"
#include "contracts/errors.h"
#include "contracts/layout.h"
#include "contracts/paths.h"
#include "contracts/suggested_command.h"
#include "httpserver/admin_auth.h"
#include "logger/session.h"
#include "machine/json_reporter.h"
#include "models/acquire.h"
#include "models/source_hf.h"
#include "operations/dataset_core.h"
#include "operations/session_export_core.h"
#include "platform/platform.h"
#include "secrets/people.h"
#include "training/datasets.h"
#include "training/protocol_suite.h"
#include "training/python_env.h"
#include "training/script_runner.h"
#include "transport/http_client.h"
#include "version/version.h"
#include "views/download_progress.h"

namespace apogee::commands {
namespace {

/// `apogee train run <snapshot> --dataset <name>`, by the one renderer
/// (CLI-M48): an option's value parses whole, so `-x` stays bare.
[[nodiscard]] std::string train_on_command(const std::string& dataset) {
    return harness::render(
        {.verbs = {"train", "run"},
         .parts = {harness::placeholder("<snapshot>"), harness::option("--dataset", dataset)}});
}

[[noreturn]] void fail_user(const std::string& message) {
    std::cerr << "apogee datasets: " << message << "\n";
    // A pull streaming (M30) says it as its error too.
    tell_job_failure(message);
    throw CLI::RuntimeError(kUserError);
}

/// A pull Ctrl-C stopped (M30): what it staged removed -- the folder, when
/// it had landed before the stop was seen -- and said as `models pull`
/// says it, exit 130.
[[noreturn]] void pull_cancelled(const std::filesystem::path& landed) {
    if (!landed.empty()) {
        std::error_code code;
        std::filesystem::remove_all(landed, code);
    }
    const std::string said = "cancelled -- nothing was written";
    std::cerr << "apogee datasets: " << said << "\n";
    tell_job_failure(said);
    throw CLI::RuntimeError(kCancelled);
}

/// The pull's work, under one `InterruptScope`: the listing, then the files.
void pull_dataset(const DatasetPullRequest& request, const TransportMaker& transport) {
    const std::optional<models::HfRef> parsed = models::parse_hf_ref(request.ref);
    if (!parsed.has_value()) {
        fail_user("'" + request.ref + "' is not a Hugging Face dataset ref (expected owner/name)");
    }
    backends::HttpClient client{transport()};
    const std::string token = models::hf_token({});
    const InterruptScope interrupt;
    const harness::CancellationToken& cancellation = InterruptScope::token();
    models::HfTree tree;
    try {
        tree = models::list_repo_tree(client, *parsed, models::HfRepoKind::Dataset, token,
                                      cancellation);
    } catch (const harness::CancelledError&) {
        pull_cancelled({});
    }
    if (!tree.ok) {
        fail_user(tree.error);
    }
    std::vector<models::HfFile> wanted;
    std::int64_t total = 0;
    for (const models::HfFile& file : tree.files) {
        if (!parsed->file.empty() ? file.path != parsed->file
                                  : !models::dataset_file_wanted(file.path)) {
            continue;
        }
        total += file.size;
        wanted.push_back(file);
    }
    if (wanted.empty()) {
        fail_user(parsed->file.empty()
                      ? "'" + parsed->repo_id() +
                            "' holds no data files (Parquet, JSONL, JSON, CSV, Arrow, text)"
                      : "no file named '" + parsed->file + "' in '" + parsed->repo_id() + "'");
    }
    const std::filesystem::path destination =
        harness::training_raw_datasets_dir() / models::repo_directory_name(*parsed);
    std::cout << "downloading " << wanted.size() << " file(s), " << human_size(total) << ", into "
              << destination.string() << "\n";
    std::vector<models::TreeItem> items;
    std::vector<models::SourcePromise> promises;
    promises.reserve(wanted.size());
    for (const models::HfFile& file : wanted) {
        promises.emplace_back();
        models::TreeItem item;
        item.relative = file.path;
        item.source = models::http_source(client, *parsed, models::HfRepoKind::Dataset, file, token,
                                          cancellation, promises.back());
        item.promise = promises.back();
        items.push_back(std::move(item));
    }
    // On a stream, the bytes are events (52b's relay); otherwise the line.
    DownloadProgress progress{std::cout, job_download_options()};
    const models::AcquireTreeResult result = models::acquire_tree(
        destination, items,
        [&progress](std::size_t index, std::size_t count, std::string_view relative,
                    std::int64_t written,
                    std::int64_t size) { progress.file(index, count, relative, written, size); });
    progress.finish();
    if (cancellation.stop_requested()) {
        // The ladder removed its staging tree; a folder that landed as the
        // stop came goes too, so a Ctrl-C always leaves nothing.
        pull_cancelled(result.ok ? result.path : std::filesystem::path{});
    }
    if (!result.ok) {
        fail_user(result.error);
    }
    std::cout << "\n"
              << result.path.string() << "\n"
              << result.files << " file(s), " << human_size(result.bytes) << "\n"
              << "\nConvert it with:  "
              << harness::render({.verbs = {"datasets", "prepare"},
                                  .parts = {harness::operand(result.path.string())}})
              << "\n";
    if (JobStream* job = JobStream::current(); job != nullptr) {
        // Last: where the dataset landed, the folder `datasets prepare` takes.
        job->events().emit_document(nlohmann::json{{"object", "dataset.pull"},
                                                   {"ref", request.ref},
                                                   {"path", result.path.string()},
                                                   {"files", result.files},
                                                   {"bytes", result.bytes}});
    }
}

[[nodiscard]] harness::Config load_config_strict(const RootContext& context,
                                                 std::filesystem::path& config_path) {
    try {
        config_path = harness::resolve_config_path(context.config_path);
        return harness::load_config(config_path);
    } catch (const harness::ConfigError& e) {
        fail_user(e.what());
    }
}

[[nodiscard]] harness::Config load_config_or_default(const RootContext& context) {
    try {
        const std::filesystem::path path = harness::resolve_config_path(context.config_path);
        std::error_code code;
        if (!std::filesystem::exists(path, code)) {
            return harness::Config{};
        }
        return harness::load_config(path);
    } catch (const harness::ConfigError& e) {
        fail_user(e.what());
    }
}

/// Every configured provider, built so the teacher is a real object.
struct Providers {
    harness::Harness harness;

    Providers(const harness::Config& config, const std::filesystem::path& config_path)
        : harness{config} {
        backends::BuildOptions options;
        options.config_path = config_path;
        (void)backends::build_providers(harness, options);
    }
};

bool confirmed(bool yes, std::string_view what) {
    if (yes) {
        return true;
    }
    std::cout << "\nre-run with --yes to " << what << ".\n";
    return false;
}

std::string pad(std::string value, std::size_t width) {
    if (value.size() < width) {
        value.append(width - value.size(), ' ');
    }
    return value;
}

/// `text` on one line, at most `most` bytes, never splitting a character.
std::string one_line(std::string text, std::size_t most) {
    std::ranges::replace(text, '\n', ' ');
    std::ranges::replace(text, '\r', ' ');
    std::ranges::replace(text, '\t', ' ');
    if (text.size() <= most) {
        return text;
    }
    std::size_t cut = most;
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0U) == 0x80U) {
        --cut;
    }
    return text.substr(0, cut) + "...";
}

/// What a chat message says, in a line: its words, else the tools it calls.
std::string said_by(const nlohmann::json& message) {
    std::string words = message.value("content", std::string{});
    if (words.empty() && message.contains("tool_calls")) {
        words = "calls";
        for (const nlohmann::json& call : message["tool_calls"]) {
            words +=
                " " + call.value(nlohmann::json::json_pointer{"/function/name"}, std::string{"?"});
        }
    }
    return words;
}

/// An entry of a staged export, in a line.
std::string entry_summary(const StagedEntry& entry) {
    const nlohmann::json line = nlohmann::json::parse(entry.line, nullptr, false);
    if (!line.is_object()) {
        return "(unreadable)";
    }
    if (entry.kind == "pair") {
        const auto first = [&line](const char* key) {
            const auto it = line.find(key);
            return it != line.end() && it->is_array() && !it->empty() ? said_by(it->front())
                                                                      : std::string{};
        };
        return one_line("rejected: " + first("rejected"), 34) +
               "  chosen: " + one_line(first("chosen"), 30);
    }
    const auto messages = line.find("messages");
    if (messages == line.end() || !messages->is_array() || messages->empty()) {
        return "(unreadable)";
    }
    return one_line(said_by(messages->back()), 72);
}

/// What the scrub did, in a line.
std::string scrub_line(const training::ScrubCounts& counts) {
    return "scrubbed: " + std::to_string(counts.secret) + " known secret(s), " +
           std::to_string(counts.pattern) + " key-shaped value(s), " + std::to_string(counts.path) +
           " path(s), " + std::to_string(counts.withheld) + " credential-file read(s) withheld\n";
}

/// What was left out, in a line, or nothing.
std::string left_out_line(const std::map<std::string, int>& left_out) {
    if (left_out.empty()) {
        return {};
    }
    std::string out = "left out:";
    bool first = true;
    for (const auto& [why, count] : left_out) {
        out += (first ? " " : ", ") + why + " " + std::to_string(count);
        first = false;
    }
    return out + "\n";
}

/// The paths the scrub could not rewrite, for the person to check.
std::string unrewritten_line(const training::ScrubCounts& counts) {
    if (counts.unrewritten.empty()) {
        return {};
    }
    std::string out = "paths left as they are -- check them:";
    for (const std::string& path : counts.unrewritten) {
        out += " " + path;
    }
    return out + "\n";
}

/// `--drop 2,5` or `--drop 2 --drop 5`: the numbers named.
std::vector<int> drop_numbers(const std::vector<std::string>& words) {
    std::vector<int> numbers;
    for (const std::string& word : words) {
        std::size_t used = 0;
        int number = 0;
        try {
            number = std::stoi(word, &used);
        } catch (const std::exception&) {
            used = 0;
        }
        if (used == 0 || used != word.size() || number < 1) {
            fail_user("--drop takes entry numbers, as review lists them (got '" + word + "')");
        }
        numbers.push_back(number);
    }
    return numbers;
}

/// The review on a terminal: each kept entry shown, and the person's
/// keep, drop, pair or quit. Ends on quit or after the last entry.
void review_interactively(const std::string& name) {
    const StagedExport staged = read_staged(name);
    for (const StagedEntry& entry : staged.entries) {
        if (entry.dropped) {
            continue;
        }
        std::cout << "\n#" << entry.number << " " << entry.kind << "\n"
                  << nlohmann::json::parse(entry.line, nullptr, false).dump(2) << "\n";
        const bool pairable = entry.kind == "step" && entry.pair_with != 0;
        std::cout << "[k]eep, [d]rop" << (pairable ? ", [p]air" : "") << ", [q]uit? " << std::flush;
        std::string answer;
        if (!std::getline(std::cin, answer) || answer == "q" || answer == "quit") {
            break;
        }
        try {
            if (answer == "d" || answer == "drop") {
                const int number = entry.number;
                drop_staged(name, std::span<const int>{&number, 1});
            } else if (pairable && (answer == "p" || answer == "pair")) {
                (void)pair_staged(name, entry.number);
            }
        } catch (const std::runtime_error& e) {
            fail_user(e.what());
        }
    }
}

}  // namespace

SessionScrub cli_session_scrub(const std::filesystem::path& config_path) {
    std::vector<std::string> also;
    if (std::optional<std::string> token = httpserver::read_admin_token(config_path);
        token.has_value()) {
        also.push_back(std::move(*token));
    }
    return session_scrub(config_path, also);
}

std::string staged_export_text(const StagedExport& staged) {
    std::ostringstream out;
    out << staged.name << ": staged " << staged.created_at << " from " << staged.chats.size()
        << " chat(s) -- " << staged.kept() << " of " << staged.entries.size() << " entries kept\n"
        << scrub_line(staged.scrub) << left_out_line(staged.left_out)
        << unrewritten_line(staged.scrub) << "\n";
    out << pad("#", 4) << "  " << pad("KIND", 8) << "  " << pad("KEEP", 4) << "  SAYS\n";
    for (const StagedEntry& entry : staged.entries) {
        out << pad(std::to_string(entry.number), 4) << "  " << pad(entry.kind, 8) << "  "
            << pad(entry.dropped ? "no" : "yes", 4) << "  " << entry_summary(entry);
        if (!entry.dropped && entry.pair_with != 0) {
            out << "  (--pair: with #" << entry.pair_with << ")";
        }
        out << "\n";
    }
    return out.str();
}

std::string human_size(std::int64_t bytes) {
    if (bytes < 1024) {
        return std::to_string(bytes) + " B";
    }
    if (bytes < 1024LL * 1024) {
        return std::to_string(bytes / 1024) + " KiB";
    }
    if (bytes < 1024LL * 1024 * 1024) {
        return std::to_string(bytes / (1024LL * 1024)) + " MiB";
    }
    return std::to_string(bytes / (1024LL * 1024 * 1024)) + " GiB";
}

std::string dataset_info_text(const training::DatasetInfo& info) {
    std::ostringstream out;
    out << "name:   " << info.name << "\n"
        << "path:   " << info.path.string() << "\n"
        << "lines:  " << info.lines << "\n"
        << "shape:  " << info.shape << "\n"
        << "size:   " << human_size(info.bytes) << "\n";
    return out.str();
}

std::string dataset_kits_text() {
    const std::vector<training::KitSummary> installed =
        training::list_kits(harness::training_kits_dir());
    std::ostringstream out;
    if (installed.empty()) {
        out << "no kits under " << harness::training_kits_dir().string()
            << " -- run '" + harness::printed_program() +
                   " check --fix' to seed the bundled ones\n";
        return out.str();
    }
    std::size_t width = 4;
    for (const training::KitSummary& kit : installed) {
        width = std::max(width, kit.name.size());
    }
    out << pad("NAME", width) << "  EVAL  DESCRIPTION\n";
    for (const training::KitSummary& kit : installed) {
        out << pad(kit.name, width) << "  " << pad(std::to_string(kit.eval_items), 4) << "  "
            << (kit.error.empty() ? kit.description : "ERROR: " + kit.error) << "\n";
    }
    return out.str();
}

std::string_view DatasetsCommand::name() const noexcept {
    return "datasets";
}

std::string_view DatasetsCommand::summary() const noexcept {
    return "Create, prepare, and distil training datasets";
}

void DatasetsCommand::bind(CLI::App& root, const RootContext& context) {
    CLI::App* cmd = root.add_subcommand(std::string{name()}, std::string{summary()});
    cmd->require_subcommand(1);

    // ---- prepare -----------------------------------------------------------
    auto prep_source = std::make_shared<std::string>();
    auto prep_format = std::make_shared<std::string>();
    auto prep_map = std::make_shared<std::string>();
    auto prep_split = std::make_shared<std::string>("train");
    auto prep_eval = std::make_shared<bool>(false);
    auto prep_flat = std::make_shared<bool>(false);
    auto prep_out = std::make_shared<std::string>();
    auto prep_force = std::make_shared<bool>(false);
    CLI::App* prepare = cmd->add_subcommand(
        "prepare", "Convert a local JSONL/JSON/CSV/Parquet file into a trainer-ready dataset");
    prepare->add_option("path", *prep_source, "A data file, or a directory of them")
        ->type_name(kPathValue)
        ->required();
    prepare
        ->add_option("--format", *prep_format,
                     "alpaca, sharegpt, chatml, oasst, or prompt-completion (auto-detected)")
        ->type_name(words_value(training::prepare_formats()));
    prepare->add_option("--map", *prep_map, "Column renames: dest=src[,dest2=src2]");
    prepare->add_option("--split", *prep_split, "The split to read (default train)");
    prepare->add_flag("--as-eval", *prep_eval, "Emit an eval suite {prompt, expected}");
    prepare->add_flag("--flat", *prep_flat, "Emit {prompt, completion} instead of chat messages");
    prepare->add_option("--out", *prep_out, "Output path (default training/datasets/<stem>.jsonl)")
        ->type_name(kPathValue);
    prepare->add_flag("-f,--force", *prep_force, "Overwrite an existing output");
    prepare->callback([&context, prep_source, prep_format, prep_map, prep_split, prep_eval,
                       prep_flat, prep_out, prep_force]() {
        const harness::Config config = load_config_or_default(context);
        const std::filesystem::path source{*prep_source};
        std::error_code code;
        if (!std::filesystem::exists(source, code)) {
            fail_user("no such file or directory: " + source.string());
        }
        // The name the output takes from its source, judged by the create
        // rule before the script or the environment is asked (CLI-M56): the
        // stem is what is judged, so `x.jsonl.csv` is refused rather than
        // written as `x.jsonl.jsonl`. An explicit `--out` is a path, never
        // a dataset name, and is not judged.
        std::string stem;
        if (prep_out->empty()) {
            stem = source.stem().string();
            if (stem.empty()) {
                stem = "dataset";
            }
            if (const std::string refused = training::dataset_create_error(stem + ".jsonl");
                !refused.empty()) {
                fail_user(refused + "; pass --out");
            }
        }
        const std::filesystem::path script = harness::training_scripts_dir() / "prepare_dataset.py";
        if (!std::filesystem::is_regular_file(script, code)) {
            fail_user("the shipped script is missing: " + script.string() + " -- run '" +
                      harness::printed_program() + " check --fix' to seed it");
        }
        const training::PythonEnv env = require_python_env(config, "datasets prepare");
        bool parquet = source.extension() == ".parquet";
        if (std::filesystem::is_directory(source, code)) {
            for (const auto& entry : std::filesystem::directory_iterator(source, code)) {
                if (entry.path().extension() == ".parquet") {
                    parquet = true;
                }
            }
        }
        if (parquet && !env.status().has(training::RequirementSet::Prepare)) {
            fail_user(
                "Parquet needs the 'prepare' requirement set in the Python environment -- "
                "run '" +
                harness::printed_program() + " train setup --with prepare'");
        }

        const std::filesystem::path out =
            !prep_out->empty() ? std::filesystem::path{*prep_out}
                               : harness::training_datasets_dir() /
                                     (stem + (*prep_eval ? ".eval.jsonl" : ".jsonl"));
        if (!*prep_force && std::filesystem::exists(out, code)) {
            fail_user("output already exists: " + out.string() + " (pass --force to overwrite it)");
        }
        std::filesystem::create_directories(out.parent_path(), code);

        training::ScriptRequest request;
        request.interpreter = env.interpreter();
        request.script = script;
        request.arguments = {"--source",   source.string(), "--out",
                             out.string(), "--split",       *prep_split};
        if (!prep_format->empty()) {
            request.arguments.insert(request.arguments.end(), {"--format", *prep_format});
        }
        if (!prep_map->empty()) {
            request.arguments.insert(request.arguments.end(), {"--map", *prep_map});
        }
        if (*prep_eval) {
            request.arguments.emplace_back("--as-eval");
        }
        if (*prep_flat) {
            request.arguments.emplace_back("--flat");
        }

        std::optional<nlohmann::json> record;
        const training::ScriptOutcome outcome = training::run_script(
            request,
            [&record](const training::ScriptEvent& event) {
                switch (event.kind) {
                    case training::ScriptEvent::Kind::Message:
                        std::cerr << "[prepare] " << event.text << "\n";
                        break;
                    case training::ScriptEvent::Kind::Error:
                        break;
                    case training::ScriptEvent::Kind::Record:
                        record = event.record;
                        break;
                }
            },
            harness::CancellationToken{});
        if (!outcome.ok) {
            fail_user(outcome.describe());
        }
        const int written = record.has_value() ? record->value("rows_written", 0) : 0;
        const int skipped = record.has_value() ? record->value("rows_skipped", 0) : 0;
        std::cout << "Done: " << written << " row(s) written";
        if (skipped > 0) {
            std::cout << ", " << skipped << " skipped";
        }
        std::cout << "\n" << out.string() << "\n";
        if (!*prep_eval) {
            std::cout << "\nTrain on it with:  " << train_on_command(out.stem().string()) << "\n";
        }
    });

    // ---- create ------------------------------------------------------------
    auto create_name = std::make_shared<std::string>();
    auto create_from = std::make_shared<std::string>("template");
    auto create_backend = std::make_shared<std::string>();
    auto create_since = std::make_shared<std::string>();
    auto create_until = std::make_shared<std::string>();
    auto create_force = std::make_shared<bool>(false);
    CLI::App* create = cmd->add_subcommand("create", "Scaffold a dataset");
    create->add_option("name", *create_name, "Dataset name")->required();
    create
        ->add_option("--from", *create_from,
                     "template (two example lines), sessions (your chats), or empty")
        ->type_name(words_value(training::create_source_names()));
    create->add_option("--backend", *create_backend, "sessions: only chats on this backend")
        ->type_name(kBackendValue);
    create->add_option("--since", *create_since, "sessions: on or after YYYY-MM-DD");
    create->add_option("--until", *create_until, "sessions: on or before YYYY-MM-DD");
    create->add_flag("-f,--force", *create_force, "Overwrite an existing dataset");
    auto create_person = std::make_shared<std::string>();
    create
        ->add_option("--person", *create_person,
                     "sessions: a member's chats instead of your own -- read only once they have "
                     "turned on 'datasets consent' themselves")
        ->type_name(kPersonValue);
    create->callback([&context, create_name, create_from, create_backend, create_since,
                      create_until, create_force, create_person]() {
        const std::optional<training::CreateSource> source =
            training::create_source_from_string(*create_from);
        if (!source.has_value()) {
            fail_user("--from must be template, sessions or empty (got '" + *create_from + "')");
        }
        DatasetCreateRequest request;
        request.name = *create_name;
        request.source = *source;
        request.filter = {*create_backend, *create_since, *create_until};
        request.force = *create_force;
        if (!create_person->empty()) {
            // Whose chats (63g): the owner's word alone, at the server's own
            // prompt -- never a member's run, nor one held to an app's grant.
            if (!harness::process_person().empty() ||
                (scope_caller() != nullptr && scope_caller()->is_held())) {
                fail_user(
                    "--person is the owner's: it names whose chats a dataset reads, at the "
                    "server's own prompt");
            }
            if (*source != training::CreateSource::Sessions) {
                fail_user("--person names whose chats --from sessions reads");
            }
            std::string error;
            std::filesystem::path config_path;
            try {
                config_path = harness::resolve_config_path(context.config_path);
            } catch (const std::exception& e) {
                fail_user(e.what());
            }
            const std::optional<std::string> id = person_for(config_path, *create_person, error);
            if (!id.has_value()) {
                fail_user(error);
            }
            request.filter.person = *id;
            request.person_name = secrets::clean_person_name(*create_person);
        }
        if (*source == training::CreateSource::Sessions) {
            // Scrubbed before a byte is written (61a), the admin token too.
            try {
                request.scrub =
                    cli_session_scrub(harness::resolve_config_path(context.config_path));
            } catch (const std::exception& e) {
                fail_user(e.what());
            }
        }
        const training::DatasetStore store{harness::training_datasets_dir()};
        DatasetCreateResult result;
        try {
            result = create_dataset(store, request);
        } catch (const std::runtime_error& e) {
            fail_user(e.what());
        }
        std::cout << result.path.string() << "\n" << result.examples << " example(s)";
        if (*source == training::CreateSource::Sessions) {
            std::cout << " from " << result.sessions << " session(s)";
            if (result.skipped > 0) {
                std::cout << ", " << result.skipped << " exchange(s) skipped";
            }
        }
        std::cout << "\n";
    });

    // ---- export / review (61a) ---------------------------------------------
    // The person's own sessions as training data: step records and
    // preference pairs, scrubbed, staged for their review. Nothing staged is
    // listed as a dataset, trained on or moved but by `review --accept`.
    auto export_name = std::make_shared<std::string>();
    auto export_chats = std::make_shared<std::vector<std::string>>();
    auto export_backend = std::make_shared<std::string>();
    auto export_since = std::make_shared<std::string>();
    auto export_until = std::make_shared<std::string>();
    auto export_task = std::make_shared<std::string>();
    auto export_all = std::make_shared<bool>(false);
    auto export_shape = std::make_shared<std::string>("both");
    CLI::App* exporter = cmd->add_subcommand(
        "export",
        "Stage your own chats as training data -- step records and preference pairs, scrubbed "
        "-- for 'datasets review'");
    exporter->add_option("name", *export_name, "The export's name, and the datasets it becomes")
        ->required();
    exporter->add_option("--chat", *export_chats, "A chat to export, by id or name (repeatable)")
        ->type_name(kChatValue);
    exporter->add_option("--backend", *export_backend, "Every chat on this backend")
        ->type_name(kBackendValue);
    exporter->add_option("--since", *export_since, "Every chat started on or after YYYY-MM-DD");
    exporter->add_option("--until", *export_until, "Every chat started on or before YYYY-MM-DD");
    exporter->add_option("--task", *export_task, "Every chat a task drove")->type_name(kTaskValue);
    exporter->add_flag("--all", *export_all, "Every chat that is not /private");
    exporter
        ->add_option("--shape", *export_shape,
                     "steps (SFT step records), pairs (preference pairs), or both")
        ->type_name(words_value(training::export_shape_names()));
    exporter->callback([&context, export_name, export_chats, export_backend, export_since,
                        export_until, export_task, export_all, export_shape]() {
        // The owner's chats alone: a member's run exports nothing of anyone.
        if (!harness::process_person().empty()) {
            fail_user("export reads the owner's own chats, so a member's run cannot run it");
        }
        const std::optional<training::ExportShape> shape =
            training::export_shape_from_string(*export_shape);
        if (!shape.has_value()) {
            fail_user("--shape must be steps, pairs or both (got '" + *export_shape + "')");
        }
        SessionExportRequest request;
        request.name = *export_name;
        request.shape = *shape;
        request.selection.chats = *export_chats;
        request.selection.filter.backend = *export_backend;
        request.selection.filter.since = *export_since;
        request.selection.filter.until = *export_until;
        request.selection.task = *export_task;
        request.selection.all = *export_all;
        SessionExportOutcome outcome;
        try {
            request.scrub = cli_session_scrub(harness::resolve_config_path(context.config_path));
            outcome = export_to_staging(request);
        } catch (const std::runtime_error& e) {
            fail_user(e.what());
        }
        const training::ExportResult& result = outcome.result;
        const int records = static_cast<int>(result.steps.size()) - result.plain;
        std::cout << "staged '" << request.name << "' from " << result.chats.size()
                  << " chat(s): " << records << " step record(s), " << result.plain
                  << " plain exchange(s), " << result.pairs.size() << " pair(s)\n"
                  << scrub_line(result.scrub) << left_out_line(result.left_out)
                  << unrewritten_line(result.scrub);
        say_note("datasets", "nothing is a dataset until you review it: " +
                                 harness::render({.verbs = {"datasets", "review"},
                                                  .parts = {harness::operand(request.name)}}));
    });

    auto review_name = std::make_shared<std::string>();
    auto review_show = std::make_shared<int>(0);
    auto review_drop = std::make_shared<std::vector<std::string>>();
    auto review_pair = std::make_shared<int>(0);
    auto review_accept = std::make_shared<bool>(false);
    auto review_discard = std::make_shared<bool>(false);
    CLI::App* review = cmd->add_subcommand(
        "review",
        "Look over a staged export, drop or pair its entries, then accept it as datasets or "
        "discard it");
    review->add_option("name", *review_name, "A staged export")
        ->type_name(kStagedExportValue)
        ->required();
    review->add_option("--show", *review_show, "Print entry N whole");
    review->add_option("--drop", *review_drop, "Drop entries by number (N,N,...)")
        ->type_name("INT")
        ->delimiter(',');
    review->add_option("--pair", *review_pair,
                       "Mark step N's answer rejected, paired with the step after your correction");
    CLI::Option* accept_flag =
        review->add_flag("--accept", *review_accept,
                         "Write what is kept as datasets: <name> (steps) and <name>-pairs (pairs)");
    review->add_flag("--discard", *review_discard, "Remove the staged export, writing nothing")
        ->excludes(accept_flag);
    review->callback([review_name, review_show, review_drop, review_pair, review_accept,
                      review_discard]() {
        const std::string& name = *review_name;
        const bool editing = !review_drop->empty() || *review_pair != 0;
        try {
            if (*review_discard) {
                if (editing || *review_show != 0) {
                    fail_user("--discard drops the whole export, so it takes no other flag");
                }
                discard_staged(name);
                std::cout << "discarded '" << name << "' -- nothing was written\n";
                return;
            }
            if (!review_drop->empty()) {
                const std::vector<int> numbers = drop_numbers(*review_drop);
                drop_staged(name, numbers);
            }
            if (*review_pair != 0) {
                const int made = pair_staged(name, *review_pair);
                std::cout << "paired #" << *review_pair << " as entry #" << made << "\n";
            }
            if (*review_show != 0) {
                const StagedExport staged = read_staged(name);
                if (*review_show < 1 || std::cmp_greater(*review_show, staged.entries.size())) {
                    fail_user("no entry " + std::to_string(*review_show) + " in '" + name + "'");
                }
                const StagedEntry& entry =
                    staged.entries[static_cast<std::size_t>(*review_show - 1)];
                std::cout << nlohmann::json::parse(entry.line, nullptr, false).dump(2) << "\n";
                return;
            }
            if (*review_accept) {
                const AcceptOutcome accepted = accept_staged(name, version::semantic());
                std::cout << "accepted '" << name << "': " << accepted.steps << " step line(s), "
                          << accepted.pairs << " pair(s)\n";
                for (const std::string& dataset : accepted.datasets) {
                    std::cout << "  " << dataset << "\n";
                }
                if (accepted.steps > 0) {
                    say_note("datasets", "train on it with: " + train_on_command(name));
                }
                return;
            }
            if (!editing && platform::is_terminal(platform::StandardStream::In) &&
                platform::is_terminal(platform::StandardStream::Out)) {
                review_interactively(name);
            }
            std::cout << staged_export_text(read_staged(name));
            say_note("datasets", "accept what is kept with " +
                                     harness::render({.verbs = {"datasets", "review"},
                                                      .parts = {harness::operand(name),
                                                                harness::option("--accept")}}));
        } catch (const std::runtime_error& e) {
            fail_user(e.what());
        }
    });

    // ---- holdout (61b) -----------------------------------------------------
    // Whole sessions held out of an accepted export by a hash of their id:
    // the rest a dataset to train on, the held-out part a protocol suite the
    // `apogee` regime gates on. Both private to the owner (0600).
    auto holdout_name = std::make_shared<std::string>();
    auto holdout_fraction = std::make_shared<double>(training::kDefaultHoldoutFraction);
    auto holdout_force = std::make_shared<bool>(false);
    CLI::App* holdout = cmd->add_subcommand(
        "holdout",
        "Split an accepted export: <name>-train to train on, and the held-out sessions as the "
        "protocol suite <name>.protocol");
    holdout->add_option("name", *holdout_name, "An accepted export's step dataset")
        ->type_name(kDatasetNameValue)
        ->required();
    holdout->add_option("--fraction", *holdout_fraction,
                        "The share of sessions held out, between 0 and 1 (default 0.1)");
    holdout->add_flag("--force", *holdout_force, "Overwrite an earlier split of the same name");
    holdout->callback([holdout_name, holdout_fraction, holdout_force]() {
        if (!harness::process_person().empty()) {
            fail_user("holdout splits the owner's own sessions, so a member's run cannot run it");
        }
        const std::string& name = *holdout_name;
        if (const std::string refused = training::dataset_read_error(name); !refused.empty()) {
            fail_user(refused);
        }
        const training::DatasetStore store{harness::training_datasets_dir()};
        if (!store.exists(name)) {
            fail_user("no dataset named '" + name + "' in " + store.dir().string());
        }
        const std::string train_name = name + std::string{training::kTrainPartSuffix};
        const std::filesystem::path suite_path =
            harness::training_suites_dir() /
            (name + std::string{training::kProtocolSuiteSuffix} + ".jsonl");
        std::error_code code;
        if (!*holdout_force &&
            (store.exists(train_name) || std::filesystem::exists(suite_path, code))) {
            fail_user("'" + name + "' is already split (" + train_name + ", " +
                      suite_path.string() + ") -- pass --force to split it again");
        }
        std::vector<std::string> lines;
        {
            std::ifstream in{store.path_for(name), std::ios::binary};
            for (std::string line; std::getline(in, line);) {
                if (!line.empty() && line.back() == '\r') {
                    line.pop_back();
                }
                if (!line.empty()) {
                    lines.push_back(std::move(line));
                }
            }
        }
        const training::HoldoutResult split = training::holdout(lines, *holdout_fraction);
        if (!split.error.empty()) {
            fail_user("'" + name + "': " + split.error);
        }
        std::filesystem::path train_path;
        if (const std::string error = store.write(train_name, split.training, true, &train_path);
            !error.empty()) {
            fail_user(error);
        }
        std::filesystem::permissions(
            train_path, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
            std::filesystem::perm_options::replace, code);
        std::filesystem::create_directories(suite_path.parent_path(), code);
        std::filesystem::path temp = suite_path;
        temp += ".tmp-" + std::to_string(std::random_device{}());
        {
            std::ofstream out{temp, std::ios::binary};
            if (!out) {
                fail_user("could not write " + temp.string());
            }
            std::filesystem::permissions(
                temp, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
                std::filesystem::perm_options::replace, code);
            out << training::protocol_suite_text(split.held);
            out.close();
            if (!out) {
                std::filesystem::remove(temp, code);
                fail_user("could not write " + temp.string());
            }
        }
        std::filesystem::rename(temp, suite_path, code);
        if (code) {
            std::filesystem::remove(temp, code);
            fail_user("could not write " + suite_path.string() + ": " + code.message());
        }
        std::cout << "split '" << name << "': " << split.training_sessions
                  << " session(s) to train on, " << split.held_sessions << " held out ("
                  << split.held.size() << " step(s))\n"
                  << "  " << train_name << "  " << train_path.string() << "\n"
                  << "  " << name << training::kProtocolSuiteSuffix << "  " << suite_path.string()
                  << "\n";
        say_note(
            "datasets",
            "tune a student on it with: " +
                harness::render({.verbs = {"train", "regime", "run"},
                                 .parts = {harness::operand("apogee"),
                                           harness::option_placeholder("--student", "<model dir>"),
                                           harness::option("--dataset", name)}}));
    });

    // ---- consent -----------------------------------------------------------
    // A member's own say over their chats (63g): run as them, through the
    // command door from their own device. Never an entry in the shared
    // config -- a file in their own root.
    auto consent_word = std::make_shared<std::string>();
    CLI::App* consent = cmd->add_subcommand(
        "consent",
        "Let the owner read your chats into a training dataset when they name you, or "
        "stop them (a member's own)");
    consent
        ->add_option("state", *consent_word,
                     "on: the owner may read your chats into a dataset by naming you; off: never")
        ->type_name(words_value(consent_states()))
        ->required();
    consent->callback([consent_word]() {
        if (*consent_word != "on" && *consent_word != "off") {
            fail_user("datasets consent takes on or off (got '" + *consent_word + "')");
        }
        const bool on = *consent_word == "on";
        try {
            set_datasets_consent(on);
        } catch (const std::exception& e) {
            fail_user(e.what());
        }
        std::cout << (on ? "datasets consent: on -- the owner may now read your chats into a "
                           "training dataset when they name you; '" +
                               harness::render(
                                   harness::SuggestedCommand{.verbs = {"datasets", "consent"},
                                                             .parts = {harness::operand("off")}}) +
                               "' withdraws it\n"
                         : std::string{"datasets consent: off -- your chats are not read into "
                                       "any dataset\n"});
    });

    // ---- synth -------------------------------------------------------------
    auto synth_name = std::make_shared<std::string>();
    auto synth_teacher = std::make_shared<std::string>();
    auto synth_kit = std::make_shared<std::string>();
    auto synth_count = std::make_shared<int>(0);
    auto synth_topic = std::make_shared<std::string>();
    auto synth_temperature = std::make_shared<double>(0.0);
    auto synth_max_tokens = std::make_shared<int>(4096);
    auto synth_parallel = std::make_shared<int>(4);
    auto synth_force = std::make_shared<bool>(false);
    CLI::App* synth = cmd->add_subcommand(
        "synth", "Distil a dataset from a teacher model for a training kit's skill");
    synth->add_option("name", *synth_name, "Dataset name")->required();
    synth->add_option("--teacher", *synth_teacher, "The backend that generates the examples")
        ->type_name(kBackendValue)
        ->required();
    synth->add_option("--kit", *synth_kit, "A training kit name or path ('datasets kits')")
        ->type_name(kKitValue)
        ->required();
    synth->add_option("--count", *synth_count, "Examples to generate (default: the kit's)");
    synth->add_option("--topic", *synth_topic, "Extra focus appended to every batch");
    synth->add_option("--temperature", *synth_temperature,
                      "Teacher sampling temperature (default: the kit's)");
    synth->add_option("--max-tokens", *synth_max_tokens, "Teacher per-call token budget");
    synth->add_option("--parallel", *synth_parallel,
                      "Batches in flight for an API teacher (default 4; a local teacher runs one)");
    synth->add_flag("-f,--force", *synth_force, "Overwrite an existing dataset");
    synth->callback([&context, synth_name, synth_teacher, synth_kit, synth_count, synth_topic,
                     synth_temperature, synth_max_tokens, synth_parallel, synth_force]() {
        // The create rule first (CLI-M55's order, CLI-M56's rule): a name
        // some verb would misread is refused before the store, the kit or
        // the teacher is asked, `--force` or not.
        if (const std::string refused = training::dataset_create_error(*synth_name);
            !refused.empty()) {
            fail_user(refused);
        }
        std::filesystem::path config_path;
        const harness::Config config = load_config_strict(context, config_path);
        const training::DatasetStore store{harness::training_datasets_dir()};
        if (!*synth_force && store.exists(*synth_name)) {
            fail_user("dataset already exists: " + store.path_for(*synth_name).string() +
                      " (pass --force to overwrite it)");
        }
        const std::optional<std::filesystem::path> kit_path =
            training::find_kit(harness::training_kits_dir(), *synth_kit);
        if (!kit_path.has_value()) {
            fail_user("no kit named '" + *synth_kit + "' -- '" + harness::printed_program() +
                      " datasets kits' lists them");
        }
        training::Kit kit;
        try {
            kit = training::load_kit(*kit_path);
        } catch (const std::exception& e) {
            fail_user(e.what());
        }
        if (const std::string error = training::validate_kit(kit); !error.empty()) {
            fail_user("kit '" + kit.name + "': " + error);
        }
        const TeacherResolution teacher = resolve_teacher(config, *synth_teacher);
        if (teacher.key.empty()) {
            fail_user(teacher.error);
        }
        const Providers providers{config, config_path};
        const std::vector<std::string> built = providers.harness.provider_names();
        if (std::find(built.begin(), built.end(), teacher.key) == built.end()) {
            fail_user("teacher '" + teacher.key + "' could not be built -- '" +
                      harness::printed_program() + " check' says why");
        }

        training::SynthOptions options;
        options.count = *synth_count;
        options.topic = *synth_topic;
        options.temperature = *synth_temperature;
        options.max_tokens = *synth_max_tokens;
        options.parallel = effective_parallel(teacher, *synth_parallel);
        const bool tty = platform::is_terminal(platform::StandardStream::Err);
        options.on_progress = [tty](int produced, int target) {
            if (tty) {
                std::cerr << "\r[synth] " << produced << "/" << target << " examples" << std::flush;
            }
        };
        std::cerr << "[synth] teacher " << teacher.key << ", kit " << kit.name << ", "
                  << options.parallel << " batch(es) in flight\n";
        const training::SynthResult result =
            training::synthesize(kit, make_teacher(providers.harness, teacher.key), options);
        if (tty) {
            std::cerr << "\n";
        }
        if (result.cancelled) {
            throw CLI::RuntimeError(kCancelled);
        }
        if (!result.error.empty()) {
            fail_user(result.error);
        }
        std::filesystem::path path;
        if (const std::string error = store.write(
                *synth_name, training::example_lines(result.examples), *synth_force, &path);
            !error.empty()) {
            fail_user(error);
        }
        std::cout << path.string() << "\n"
                  << result.examples.size() << " example(s) in " << result.calls
                  << " teacher call(s)";
        if (result.failed_batches > 0) {
            std::cout << ", " << result.failed_batches << " batch(es) skipped";
        }
        if (result.retries > 0) {
            std::cout << ", " << result.retries << " retried";
        }
        std::cout << "\n\nTrain on it with:  " << train_on_command(*synth_name) << "\n";
    });

    // ---- kits --------------------------------------------------------------
    auto kits_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* kits = cmd->add_subcommand("kits", "List the installed training kits");
    add_read_format(kits, kits_format);
    kits->callback([kits_format]() {
        if (*kits_format == ReadFormat::Json) {
            // The body `GET /v1/admin/datasets/kits` serves (37f).
            nlohmann::json data = nlohmann::json::array();
            for (const training::KitSummary& kit :
                 training::list_kits(harness::training_kits_dir())) {
                data.push_back(kit_json(kit));
            }
            write_document(std::cout, nlohmann::json{{"object", "list"}, {"data", data}});
            return;
        }
        std::cout << dataset_kits_text();
    });

    // ---- list / info / delete ---------------------------------------------
    auto list_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* list = cmd->add_subcommand("list", "List the datasets");
    add_read_format(list, list_format);
    list->callback([list_format]() {
        const training::DatasetStore store{harness::training_datasets_dir()};
        const std::vector<training::DatasetInfo> datasets = store.list();
        if (*list_format == ReadFormat::Json) {
            // The body `GET /v1/admin/datasets` serves (37f).
            nlohmann::json data = nlohmann::json::array();
            for (const training::DatasetInfo& info : datasets) {
                data.push_back(dataset_json(info));
            }
            write_document(std::cout, nlohmann::json{{"object", "list"}, {"data", data}});
            return;
        }
        // Staged exports (61a) are not datasets: named apart, in text alone.
        const std::vector<std::string> staged = staged_exports();
        const auto say_staged = [&staged]() {
            if (staged.empty()) {
                return;
            }
            std::cout << "\nstaged for review (not datasets until accepted):\n";
            for (const std::string& name : staged) {
                std::cout << "  " << name << "\n";
            }
        };
        if (datasets.empty()) {
            std::cout << "no datasets under " << store.dir().string() << "\n";
            say_staged();
            return;
        }
        std::size_t width = 4;
        for (const training::DatasetInfo& info : datasets) {
            width = std::max(width, info.name.size());
        }
        std::cout << pad("NAME", width) << "  LINES  SHAPE  SIZE\n";
        for (const training::DatasetInfo& info : datasets) {
            std::cout << pad(info.name, width) << "  " << pad(std::to_string(info.lines), 5) << "  "
                      << pad(info.shape, 5) << "  " << human_size(info.bytes) << "\n";
        }
        say_staged();
    });

    auto info_name = std::make_shared<std::string>();
    auto info_format = std::make_shared<ReadFormat>(ReadFormat::Text);
    CLI::App* info = cmd->add_subcommand("info", "Show one dataset");
    info->add_option("name", *info_name, "Dataset name")->type_name(kDatasetNameValue)->required();
    add_read_format(info, info_format);
    info->callback([info_name, info_format]() {
        // A name, never a path (CLI-M55), said before any file is looked at.
        if (const std::string refused = training::dataset_read_error(*info_name);
            !refused.empty()) {
            fail_user(refused);
        }
        const training::DatasetStore store{harness::training_datasets_dir()};
        const std::optional<training::DatasetInfo> found = store.info(*info_name);
        if (!found.has_value()) {
            fail_user("no dataset named '" + *info_name + "' in " + store.dir().string());
        }
        if (*info_format == ReadFormat::Json) {
            // The body `GET /v1/admin/datasets/{name}` serves (37f).
            write_document(std::cout, dataset_json(*found));
            return;
        }
        std::cout << dataset_info_text(*found);
    });

    auto del_name = std::make_shared<std::string>();
    auto del_yes = std::make_shared<bool>(false);
    CLI::App* remove = cmd->add_subcommand("delete", "Remove a dataset");
    remove->add_option("name", *del_name, "Dataset name")->type_name(kDatasetNameValue)->required();
    remove->add_flag("-y,--yes", *del_yes, "Do not ask for confirmation");
    remove->callback([del_name, del_yes]() {
        if (const std::string refused = training::dataset_read_error(*del_name); !refused.empty()) {
            fail_user(refused);
        }
        const training::DatasetStore store{harness::training_datasets_dir()};
        if (!store.exists(*del_name)) {
            fail_user("no dataset named '" + *del_name + "' in " + store.dir().string());
        }
        std::cout << "will remove:\n  " << store.path_for(*del_name).string() << "\n";
        if (!confirmed(*del_yes, "delete")) {
            return;
        }
        if (const std::string error = store.remove(*del_name); !error.empty()) {
            fail_user(error);
        }
        std::cout << "\nremoved.\n";
    });

    // ---- pull --------------------------------------------------------------
    auto pull_ref = std::make_shared<std::string>();
    CLI::App* pull = cmd->add_subcommand(
        "pull", "Download a Hugging Face dataset's files for 'datasets prepare'");
    pull->add_option("ref", *pull_ref, "owner/name[@revision][:file]")->required();
    // The pull's progress as events, where it landed last (M30).
    auto pull_format = std::make_shared<JobFormat>(JobFormat::Text);
    add_job_format(pull, pull_format, false, "a document naming where the dataset landed last");
    pull->callback([pull_ref, pull_format]() {
        run_dataset_pull(
            DatasetPullRequest{.ref = *pull_ref, .stream = *pull_format == JobFormat::StreamJson});
    });
}

void run_dataset_pull(const DatasetPullRequest& request, const TransportMaker& transport) {
    if (!request.stream) {
        pull_dataset(request, transport);
        return;
    }
    // Open while the pull runs: what it tells, it tells this stream.
    JobStream job{"datasets pull"};
    run_job_body([&]() { pull_dataset(request, transport); });
}

}  // namespace apogee::commands
