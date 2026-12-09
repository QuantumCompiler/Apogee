#pragma once

#include <nlohmann/json.hpp>

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "training/datasets.h"
#include "training/scrub.h"
#include "training/session_export.h"

namespace apogee::secrets {
class SecretFinder;
}  // namespace apogee::secrets

/// Apogee's own sessions as training data (61a), as the surfaces drive it:
/// the scrub every mining path goes through, the staged store an export
/// lands in, and the review that decides what reaches `training/datasets`.
///
/// **Staged, never trained on.** `datasets export` writes
/// `training/staged/<name>/` -- `steps.jsonl`, `pairs.jsonl` and
/// `review.json`, the folder owner-only -- and nothing lists, trains on or
/// moves it but `datasets review`. Its `--accept` writes `<name>.jsonl`
/// (steps), `<name>-pairs.jsonl` (pairs) and `<name>.from-sessions.json`
/// beside them, then removes the staged folder.
namespace apogee::commands {

/// The scrub every path that reads sessions into a dataset goes through
/// (61a): the known secrets -- the config's keys, the credential store's,
/// the conventional variables' and whatever the surface adds (the admin
/// token) -- found by position, and the home, user and host to rewrite.
struct SessionScrub {
    std::shared_ptr<const secrets::SecretFinder> finder;
    training::ScrubPaths paths;

    /// The finder as the training core asks it: positions only.
    [[nodiscard]] training::FindSecrets find() const;
};

/// The scrub for the config at `config_path` (resolved): an unreadable
/// config still scrubs the store's and the environment's secrets. `also`
/// adds secrets the surface holds (the admin token).
[[nodiscard]] SessionScrub session_scrub(const std::filesystem::path& config_path,
                                         std::span<const std::string> also = {});

/// What `datasets export` asks.
struct SessionExportRequest {
    std::string name;
    training::ExportSelection selection;
    training::ExportShape shape = training::ExportShape::Both;
    SessionScrub scrub;
};

struct SessionExportOutcome {
    std::filesystem::path folder;
    training::ExportResult result;
};

/// Exports and stages. Throws std::runtime_error on a refusal: a name the
/// create rule refuses, a staged export or a dataset already under the name,
/// a selection the export refuses, or nothing to stage.
[[nodiscard]] SessionExportOutcome export_to_staging(const SessionExportRequest& request);

/// One line of a staged export, as review numbers it from 1: the step
/// records first, then the pairs.
struct StagedEntry {
    int number = 0;
    /// `step`, `exchange` (a plain exchange) or `pair`.
    std::string kind;
    std::string line;
    bool dropped = false;
    /// For a step record: the entry `--pair` would pair it with, or 0.
    int pair_with = 0;
};

/// A staged export as review reads it.
struct StagedExport {
    std::string name;
    std::filesystem::path folder;
    std::string created_at;
    std::vector<std::string> chats;
    /// The selection it was made with, as `review.json` records it.
    nlohmann::json selection;
    std::vector<StagedEntry> entries;
    std::map<std::string, int> left_out;
    training::ScrubCounts scrub;

    [[nodiscard]] int kept() const noexcept;
};

/// The staged exports, by name.
[[nodiscard]] std::vector<std::string> staged_exports();

/// `name`'s staged export. Throws std::runtime_error when there is none.
[[nodiscard]] StagedExport read_staged(std::string_view name);

/// Marks `numbers` dropped. Throws std::runtime_error on a number out of
/// range.
void drop_staged(std::string_view name, std::span<const int> numbers);

/// `--pair N`: step `number`'s answer becomes the rejected side of a pair
/// with the step after the person's correction, the step itself dropped.
/// The new pair's number. Throws std::runtime_error when the entry is not a
/// step record or has nothing to pair with.
int pair_staged(std::string_view name, int number);

struct AcceptOutcome {
    /// The datasets written: `<name>` for steps, `<name>-pairs` for pairs.
    std::vector<std::string> datasets;
    int steps = 0;
    int pairs = 0;
};

/// `--accept`: writes what is kept into `training/datasets` -- with
/// `<name>.from-sessions.json` beside each dataset: the chats, the filter,
/// the counts, the scrub's counts, `version` (the binary's) and the time --
/// and removes the staged folder. Throws std::runtime_error when nothing is
/// kept or a dataset is already under either name.
[[nodiscard]] AcceptOutcome accept_staged(std::string_view name, std::string_view version);

/// `--discard`: removes the staged folder. Throws std::runtime_error when
/// there is none.
void discard_staged(std::string_view name);

/// The pairs' dataset name for an export named `name`.
[[nodiscard]] std::string pairs_dataset_name(std::string_view name);

}  // namespace apogee::commands
