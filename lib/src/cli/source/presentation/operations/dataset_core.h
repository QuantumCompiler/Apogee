#pragma once

#include <nlohmann/json_fwd.hpp>

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "contracts/config.h"
#include "harness/harness.h"
#include "operations/session_export_core.h"
#include "training/datasets.h"
#include "training/kit.h"
#include "training/synth.h"

/// The dataset cores `datasets create` and its admin twin share -- which is
/// what makes a dataset created over HTTP byte-identical to one created on
/// the command line -- and the teacher a synth runs on (A4: moved out of
/// `cli/datasets`).
namespace apogee::commands {

/// What `datasets create` and its twin do.
struct DatasetCreateRequest {
    std::string name;
    training::CreateSource source = training::CreateSource::Template;
    training::SessionFilter filter;
    /// The member `filter.person` names, as the words name them (63g).
    std::string person_name;
    bool force = false;
    /// Explicit lines override the source (the HTTP body's `lines`).
    std::vector<std::string> lines;
    /// The scrub a `sessions` source's lines go through (61a); unset, the
    /// default config's.
    SessionScrub scrub{};
};

struct DatasetCreateResult {
    std::filesystem::path path;
    int examples = 0;
    /// Sessions that contributed, for the `sessions` source.
    int sessions = 0;
    int skipped = 0;
};

/// Creates the dataset in `store`. Throws std::runtime_error on a refusal:
/// a name the create rule refuses (`training::dataset_create_error`, asked
/// first, CLI-M56), a bad date, an existing dataset without force.
[[nodiscard]] DatasetCreateResult create_dataset(const training::DatasetStore& store,
                                                 const DatasetCreateRequest& request);

/// The persisted sessions as the miner sees them. `keep` owns the loaded
/// sessions for as long as the views are used.
struct LoadedSessions {
    std::vector<training::SessionView> views;
    struct Owned;
    std::shared_ptr<Owned> keep;
};

/// `person`'s sessions (63g): empty for the run's own -- the owner's on a
/// standalone run, refused in a member's run without their consent -- or a
/// member's `p_` id, refused (std::runtime_error, naming `datasets consent`
/// and `name`) unless that member has recorded their consent.
[[nodiscard]] LoadedSessions load_session_views(std::string_view person = {},
                                                std::string_view name = {});

/// Whether the member `person` (a `p_` id) has turned on `datasets consent`:
/// their consent file is there.
[[nodiscard]] bool datasets_consented(std::string_view person);

/// The run's own person turns their consent on (written 0600 in their root)
/// or off (removed). Throws std::runtime_error in the owner's run: the
/// owner's chats are theirs to train on, so there is nothing to consent to.
void set_datasets_consent(bool on);

/// `datasets consent`'s two words, `on` and `off`, for its value set.
[[nodiscard]] std::span<const std::string_view> consent_states() noexcept;

/// Why `name`'s chats are not read: they have not turned on
/// `datasets consent`, and the command they would run to.
[[nodiscard]] std::string consent_refusal(std::string_view name);

/// The teacher `name` resolves to: a configured API-billing or local
/// backend, named explicitly. Empty `key` with `error` set on a refusal --
/// an unknown name, or a vendor-CLI entry (the teacher runs inside Apogee's
/// own loop, and the spend rule is satisfied by the naming itself).
struct TeacherResolution {
    std::string key;
    std::string error;
    /// Whether batches may run in parallel: an API backend yes, a local or
    /// scripted one no (one model, one context).
    bool parallel_safe = false;
};

[[nodiscard]] TeacherResolution resolve_teacher(const harness::Config& config,
                                                std::string_view name);

/// The synth core's generate closure over `harness`: one plain generation
/// call per batch, a side request, the provider's failure reported as
/// retryable and a cancellation as final.
[[nodiscard]] training::GenerateFn make_teacher(const harness::Harness& harness, std::string key);

/// `parallel` clamped to what the teacher allows.
[[nodiscard]] int effective_parallel(const TeacherResolution& teacher, int requested) noexcept;

[[nodiscard]] nlohmann::json dataset_json(const training::DatasetInfo& info);
[[nodiscard]] nlohmann::json kit_json(const training::KitSummary& kit);

}  // namespace apogee::commands
