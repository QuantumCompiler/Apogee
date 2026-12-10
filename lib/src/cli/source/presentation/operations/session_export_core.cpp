#include "operations/session_export_core.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <utility>

#include "contracts/config.h"
#include "contracts/config_edit.h"
#include "contracts/errors.h"
#include "contracts/layout.h"
#include "contracts/suggested_command.h"
#include "operations/dataset_core.h"
#include "platform/network.h"
#include "platform/platform.h"
#include "secrets/resolve.h"
#include "secrets/store.h"

namespace apogee::commands {
namespace {

constexpr std::string_view kSteps = "steps.jsonl";
constexpr std::string_view kPairs = "pairs.jsonl";
constexpr std::string_view kReview = "review.json";

std::string utc_now() {
    const std::time_t as_time =
        std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &as_time);
#else
    gmtime_r(&as_time, &utc);
#endif
    std::ostringstream out;
    out << std::put_time(&utc, "%Y-%m-%dT%H:%M:%SZ");
    return out.str();
}

std::string review_command(std::string_view name, std::string_view flag = {}) {
    harness::SuggestedCommand command{.verbs = {"datasets", "review"},
                                      .parts = {harness::operand(name)}};
    if (!flag.empty()) {
        command.parts.push_back(harness::option(flag));
    }
    return harness::render(command);
}

std::filesystem::path folder_for(std::string_view name) {
    return harness::training_staged_dir() / std::string{name};
}

std::vector<std::string> read_lines(const std::filesystem::path& path) {
    std::vector<std::string> lines;
    std::ifstream file{path, std::ios::binary};
    for (std::string line; std::getline(file, line);) {
        if (!line.empty()) {
            lines.push_back(std::move(line));
        }
    }
    return lines;
}

std::string joined(const std::vector<std::string>& lines) {
    std::string out;
    for (const std::string& line : lines) {
        out += line;
        out += '\n';
    }
    return out;
}

nlohmann::json counts_json(const training::ScrubCounts& counts) {
    return {{"secret", counts.secret},
            {"pattern", counts.pattern},
            {"path", counts.path},
            {"withheld", counts.withheld},
            {"unrewritten", counts.unrewritten}};
}

training::ScrubCounts counts_from(const nlohmann::json& json) {
    training::ScrubCounts counts;
    counts.secret = json.value("secret", 0);
    counts.pattern = json.value("pattern", 0);
    counts.path = json.value("path", 0);
    counts.withheld = json.value("withheld", 0);
    counts.unrewritten = json.value("unrewritten", std::vector<std::string>{});
    return counts;
}

/// The name an export is staged under: the create rule's, so the datasets
/// it becomes are names every verb reads.
void check_name(std::string_view name) {
    if (const std::string refused = training::dataset_create_error(name); !refused.empty()) {
        throw std::runtime_error(refused);
    }
    if (const std::string refused = training::dataset_create_error(pairs_dataset_name(name));
        !refused.empty()) {
        throw std::runtime_error(refused);
    }
}

/// The review file, read whole; throws naming the export when it is gone.
nlohmann::json read_review(std::string_view name) {
    check_name(name);
    const std::filesystem::path path = folder_for(name) / kReview;
    std::ifstream file{path, std::ios::binary};
    if (!file) {
        throw std::runtime_error("no staged export named '" + std::string{name} + "'");
    }
    nlohmann::json review = nlohmann::json::parse(file, nullptr, false);
    if (review.is_discarded() || !review.is_object()) {
        throw std::runtime_error("the staged export '" + std::string{name} +
                                 "' cannot be read -- discard it with " +
                                 review_command(name, "--discard"));
    }
    return review;
}

void write_review(std::string_view name, const nlohmann::json& review) {
    harness::write_file_atomically(folder_for(name) / kReview, review.dump(2) + "\n",
                                   /*private_mode=*/true);
}

/// The selection an export was made with: the filter typed again is the
/// same collection.
nlohmann::json selection_json(const SessionExportRequest& request) {
    const training::ExportSelection& selection = request.selection;
    nlohmann::json out{
        {"shape", training::export_shape_names()[static_cast<std::size_t>(request.shape)]}};
    if (!selection.chats.empty()) {
        out["chats"] = selection.chats;
    }
    for (const auto& [key, value] :
         {std::pair{"backend", &selection.filter.backend},
          std::pair{"since", &selection.filter.since}, std::pair{"until", &selection.filter.until},
          std::pair{"task", &selection.task}}) {
        if (!value->empty()) {
            out[key] = *value;
        }
    }
    if (selection.all) {
        out["all"] = true;
    }
    return out;
}

}  // namespace

training::FindSecrets SessionScrub::find() const {
    if (finder == nullptr) {
        return {};
    }
    return [held = finder](std::string_view text) {
        std::vector<std::pair<std::size_t, std::size_t>> spans;
        for (const secrets::SecretSpan& span : held->find(text)) {
            spans.emplace_back(span.at, span.length);
        }
        return spans;
    };
}

SessionScrub session_scrub(const std::filesystem::path& config_path,
                           std::span<const std::string> also) {
    harness::Config config;
    try {
        config = harness::load_config(config_path);
    } catch (const harness::ConfigError&) {  // NOLINT(bugprone-empty-catch): see below
        // An unreadable config holds no key this run can name; the store's
        // and the environment's are still scrubbed.
    }
    const secrets::CredentialStore store{secrets::credentials_path(config_path)};
    SessionScrub scrub;
    scrub.finder = std::make_shared<const secrets::SecretFinder>(
        secrets::known_secrets(config, &store, secrets::EnvSnapshot::process(), also));
    scrub.paths.home = platform::home_directory().value_or(std::string{});
    scrub.paths.user = platform::current_user().name;
    scrub.paths.host = platform::host_name();
    return scrub;
}

std::string pairs_dataset_name(std::string_view name) {
    return std::string{name} + "-pairs";
}

int StagedExport::kept() const noexcept {
    return static_cast<int>(
        std::ranges::count_if(entries, [](const StagedEntry& entry) { return !entry.dropped; }));
}

SessionExportOutcome export_to_staging(const SessionExportRequest& request) {
    check_name(request.name);
    const std::filesystem::path folder = folder_for(request.name);
    std::error_code code;
    if (std::filesystem::exists(folder, code)) {
        throw std::runtime_error("an export named '" + request.name +
                                 "' is already staged -- finish it with " +
                                 review_command(request.name) + ", or drop it with " +
                                 review_command(request.name, "--discard"));
    }
    const training::DatasetStore store{harness::training_datasets_dir()};
    for (const std::string& dataset : {request.name, pairs_dataset_name(request.name)}) {
        if (store.exists(dataset)) {
            throw std::runtime_error("a dataset named '" + dataset +
                                     "' already exists -- name the export something else");
        }
    }
    const LoadedSessions loaded = load_session_views();
    SessionExportOutcome outcome;
    outcome.result = training::export_sessions(loaded.views, request.selection, request.shape,
                                               request.scrub.find(), request.scrub.paths);
    if (!outcome.result.error.empty()) {
        throw std::runtime_error(outcome.result.error);
    }
    if (outcome.result.steps.empty() && outcome.result.pairs.empty()) {
        throw std::runtime_error(
            "nothing to export: the chats named hold no step, exchange or "
            "pair to learn from -- nothing was staged");
    }
    std::string error;
    if (!platform::create_private_directories(harness::training_staged_dir(), error)) {
        throw std::runtime_error(error);
    }
    bool exists = false;
    if (!platform::create_private_directory(folder, exists)) {
        throw std::runtime_error(exists
                                     ? "an export named '" + request.name + "' is already staged"
                                     : "could not create the staged export '" + request.name + "'");
    }
    harness::write_file_atomically(folder / kSteps, joined(outcome.result.steps), true);
    harness::write_file_atomically(folder / kPairs, joined(outcome.result.pairs), true);
    nlohmann::json pair_with = nlohmann::json::array();
    for (const std::optional<std::size_t>& with : outcome.result.pair_with) {
        pair_with.push_back(with.has_value() ? nlohmann::json(*with) : nlohmann::json());
    }
    std::vector<std::string> kinds;
    for (const std::string& line : outcome.result.steps) {
        const nlohmann::json parsed = nlohmann::json::parse(line, nullptr, false);
        kinds.emplace_back(parsed.is_object() && parsed.contains("apogee") ? "step" : "exchange");
    }
    const nlohmann::json review{{"name", request.name},
                                {"created_at", utc_now()},
                                {"selection", selection_json(request)},
                                {"chats", outcome.result.chats},
                                {"kinds", kinds},
                                {"pair_with", std::move(pair_with)},
                                {"dropped", nlohmann::json::array()},
                                {"left_out", outcome.result.left_out},
                                {"scrub", counts_json(outcome.result.scrub)}};
    write_review(request.name, review);
    outcome.folder = folder;
    return outcome;
}

std::vector<std::string> staged_exports() {
    std::vector<std::string> names;
    std::error_code code;
    for (std::filesystem::directory_iterator it{harness::training_staged_dir(), code}, end;
         !code && it != end; it.increment(code)) {
        if (it->is_directory(code) && std::filesystem::exists(it->path() / kReview, code)) {
            names.push_back(it->path().filename().string());
        }
    }
    std::ranges::sort(names);
    return names;
}

StagedExport read_staged(std::string_view name) {
    const nlohmann::json review = read_review(name);
    StagedExport staged;
    staged.name = std::string{name};
    staged.folder = folder_for(name);
    staged.created_at = review.value("created_at", std::string{});
    staged.chats = review.value("chats", std::vector<std::string>{});
    staged.selection = review.value("selection", nlohmann::json::object());
    staged.left_out = review.value("left_out", std::map<std::string, int>{});
    staged.scrub = counts_from(review.value("scrub", nlohmann::json::object()));
    const auto kinds = review.value("kinds", std::vector<std::string>{});
    const nlohmann::json pair_with = review.value("pair_with", nlohmann::json::array());
    const auto dropped = review.value("dropped", std::vector<int>{});
    const std::vector<std::string> steps = read_lines(staged.folder / kSteps);
    const std::vector<std::string> pairs = read_lines(staged.folder / kPairs);
    int number = 0;
    for (std::size_t i = 0; i < steps.size(); ++i) {
        StagedEntry& entry = staged.entries.emplace_back();
        entry.number = ++number;
        entry.kind = i < kinds.size() ? kinds[i] : "step";
        entry.line = steps[i];
        if (i < pair_with.size() && pair_with[i].is_number_unsigned()) {
            entry.pair_with = static_cast<int>(pair_with[i].get<std::size_t>()) + 1;
        }
    }
    for (const std::string& line : pairs) {
        StagedEntry& entry = staged.entries.emplace_back();
        entry.number = ++number;
        entry.kind = "pair";
        entry.line = line;
    }
    for (const int gone : dropped) {
        if (gone >= 1 && gone <= number) {
            staged.entries[static_cast<std::size_t>(gone - 1)].dropped = true;
        }
    }
    return staged;
}

void drop_staged(std::string_view name, std::span<const int> numbers) {
    const StagedExport staged = read_staged(name);
    nlohmann::json review = read_review(name);
    auto dropped = review.value("dropped", std::vector<int>{});
    for (const int number : numbers) {
        if (number < 1 || std::cmp_greater(number, staged.entries.size())) {
            throw std::runtime_error("no entry " + std::to_string(number) + " in '" +
                                     std::string{name} + "' -- it has " +
                                     std::to_string(staged.entries.size()));
        }
        if (std::ranges::find(dropped, number) == dropped.end()) {
            dropped.push_back(number);
        }
    }
    std::ranges::sort(dropped);
    review["dropped"] = dropped;
    write_review(name, review);
}

int pair_staged(std::string_view name, int number) {
    const StagedExport staged = read_staged(name);
    if (number < 1 || std::cmp_greater(number, staged.entries.size())) {
        throw std::runtime_error("no entry " + std::to_string(number) + " in '" +
                                 std::string{name} + "'");
    }
    const StagedEntry& entry = staged.entries[static_cast<std::size_t>(number - 1)];
    if (entry.kind != "step") {
        throw std::runtime_error("entry " + std::to_string(number) +
                                 " is not a step record, so it cannot be paired");
    }
    if (entry.pair_with == 0) {
        throw std::runtime_error("entry " + std::to_string(number) +
                                 " has no step after a correction of yours to pair it with");
    }
    const std::string line = training::pair_from_steps(
        entry.line, staged.entries[static_cast<std::size_t>(entry.pair_with - 1)].line);
    if (line.empty()) {
        throw std::runtime_error("entry " + std::to_string(number) + " cannot be paired");
    }
    std::vector<std::string> pairs = read_lines(staged.folder / kPairs);
    pairs.push_back(line);
    harness::write_file_atomically(staged.folder / kPairs, joined(pairs), true);
    const int made = static_cast<int>(staged.entries.size()) + 1;
    drop_staged(name, std::span<const int>{&number, 1});
    return made;
}

AcceptOutcome accept_staged(std::string_view name, std::string_view version) {
    const StagedExport staged = read_staged(name);
    std::vector<std::string> steps;
    std::vector<std::string> pairs;
    for (const StagedEntry& entry : staged.entries) {
        if (!entry.dropped) {
            (entry.kind == "pair" ? pairs : steps).push_back(entry.line);
        }
    }
    if (steps.empty() && pairs.empty()) {
        throw std::runtime_error("every entry of '" + std::string{name} +
                                 "' is dropped, so there is nothing to accept -- drop the export "
                                 "with " +
                                 review_command(name, "--discard"));
    }
    const training::DatasetStore store{harness::training_datasets_dir()};
    const std::string steps_name{name};
    const std::string pairs_name = pairs_dataset_name(name);
    for (const auto& [dataset, lines] :
         {std::pair{steps_name, &steps}, std::pair{pairs_name, &pairs}}) {
        if (!lines->empty() && store.exists(dataset)) {
            throw std::runtime_error("a dataset named '" + dataset +
                                     "' already exists -- nothing was accepted");
        }
    }
    AcceptOutcome outcome;
    outcome.steps = static_cast<int>(steps.size());
    outcome.pairs = static_cast<int>(pairs.size());
    if (!steps.empty()) {
        if (const std::string error = store.write(steps_name, steps, false); !error.empty()) {
            throw std::runtime_error(error);
        }
        outcome.datasets.push_back(steps_name);
    }
    if (!pairs.empty()) {
        if (const std::string error = store.write(pairs_name, pairs, false); !error.empty()) {
            throw std::runtime_error(error);
        }
        outcome.datasets.push_back(pairs_name);
    }
    const nlohmann::json provenance{
        {"source", "sessions"},
        {"exported_at", staged.created_at},
        {"accepted_at", utc_now()},
        {"version", std::string{version}},
        {"chats", staged.chats},
        {"selection", staged.selection},
        {"datasets", outcome.datasets},
        {"steps", outcome.steps},
        {"pairs", outcome.pairs},
        {"dropped", static_cast<int>(staged.entries.size()) - staged.kept()},
        {"left_out", staged.left_out},
        {"scrub", counts_json(staged.scrub)}};
    for (const std::string& dataset : outcome.datasets) {
        harness::write_file_atomically(
            store.dir() / (dataset + std::string{training::kFromSessionsSuffix}),
            provenance.dump(2) + "\n", true);
    }
    std::error_code code;
    std::filesystem::remove_all(staged.folder, code);
    return outcome;
}

void discard_staged(std::string_view name) {
    (void)read_review(name);
    std::error_code code;
    std::filesystem::remove_all(folder_for(name), code);
    if (code) {
        throw std::runtime_error("could not discard '" + std::string{name} +
                                 "': " + code.message());
    }
}

}  // namespace apogee::commands
