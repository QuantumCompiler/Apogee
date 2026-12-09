#pragma once

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "secrets/app_scope.h"

/// The people registry (63a): the members of the household or small team a
/// server serves, each with the access their devices and apps never exceed.
///
/// A `0600` JSON file beside the config and the device registry
/// (`people.json`), written only through `harness::write_file_atomically(…,
/// /*private_mode=*/true)` while holding an advisory lock beside it
/// (`people.json.lock`). It holds no secret, but it is personal metadata
/// about other people, so it is private. It is read fresh whenever the file
/// changed (its time and size), so a running `serve` applies a change at
/// the next request.
///
/// **The owner is never a row.** Whoever owns the server Mac's account --
/// any process that can read this `0600` file -- is the owner. A device or
/// app row with no `person` is the owner's; one naming a person this
/// registry does not hold is refused (an unknown person fails closed).
///
/// Nothing reads it but `people`, the `devices`/`apps` pairing verbs, `check`
/// and `serve`: chat, complete and the rest of standalone Apogee never need
/// it, and it does not exist until the first `people add`.
///
/// **Lock order:** `people` before `devices`, always -- `remove` holds this
/// registry's lock while its cascade revokes the person's rows.
namespace apogee::secrets {

inline constexpr std::string_view kPeopleFileName = "people.json";
/// 2 since 63c: a file of an earlier version was written before `shell` was a
/// tool class of its own, so an access naming `write` there is read as
/// `write` plus `shell` (ADR 0006: nothing narrows behind anyone's back).
inline constexpr int kPeopleVersion = 2;
/// The word for the owner: a name no member may take, and the person every
/// record of the owner's names (an id never `p_`-prefixed).
inline constexpr std::string_view kOwnerWord = "owner";
/// How the owner is shown until `people rename owner NAME`.
inline constexpr std::string_view kOwnerShown = "Owner";
/// The longest person name, in bytes, cut on a character boundary.
inline constexpr std::size_t kPersonNameLimit = 64;
/// A person id's prefix: `p_` and 16 hex characters.
inline constexpr std::string_view kPersonIdPrefix = "p_";

/// The presets an access starts from (63a), written out when applied.
inline constexpr std::string_view kPresetFull = "full";
inline constexpr std::string_view kPresetFamily = "family";
inline constexpr std::string_view kPresetLimited = "limited";

/// The preset words, in the order help lists them.
[[nodiscard]] const std::vector<std::string>& preset_names();

/// One member. Holds no secret: its view may travel wherever a device's does.
struct Person {
    /// `p_` and 16 random hex characters, never reused.
    std::string id{};
    std::string name{};
    /// `full`, `family` or `limited`: what the access was written out from.
    std::string preset{};
    /// True once the access differs from the preset it came from.
    bool edited = false;
    /// What this person's devices and apps may use, in 59f's shape.
    AppScope access{};
    /// Whether anything of theirs is kept: false for Limited (a guest).
    bool keeps = true;
    /// RFC 3339 UTC.
    std::string added_at{};
    /// The cloud grant, its limit and the files root (63c).
    Allowance allowance{};
    /// The period (`day:2026-12-06`, `week:2026-11-30`, `month:2026-12-01`)
    /// in which the 80% notice was last said, so it is said once a period.
    std::string notified{};
    /// True when `shell` in the access came from a `write` stored before
    /// 63c split the two (`people list` says so, so the owner can remove it).
    bool shell_from_write = false;
};

/// What a people write came to.
enum class PeopleOutcome {
    Done,
    /// The written value already stood: nothing written.
    Unchanged,
    /// No member is named so.
    NotFound,
    /// The new name is empty once mended, or `owner`.
    Invalid,
    /// Another member (or the owner's stored name) holds the name.
    Taken,
};

struct PeopleResult {
    PeopleOutcome outcome = PeopleOutcome::NotFound;
    /// The member as it now stands (empty id for the owner).
    Person person{};
    /// A rename's former name.
    std::string from{};
    /// Who holds the name asked for, on `Taken`.
    std::string holder{};
};

/// One write to the registry, told to the observer (the audit, wired by the
/// composition roots so `secrets/` never links it): `added`, `renamed`,
/// `access changed`, `removed`, the person's id and the names it touched.
struct PeopleChange {
    std::string act{};
    std::string id{};
    std::vector<std::string> names{};
};

using PeopleObserver = std::function<void(const PeopleChange&)>;

/// Sets the process's one observer (empty clears it); returns the one it
/// replaced. Called under the registry's lock: it must not call back in.
PeopleObserver set_people_observer(PeopleObserver observer);

/// `<dir of config_path>/people.json`.
[[nodiscard]] std::filesystem::path people_path(const std::filesystem::path& config_path);

/// A person's name as stored: mended to UTF-8, control characters dropped,
/// trimmed, cut to `kPersonNameLimit` bytes on a character boundary; empty
/// when nothing is left.
[[nodiscard]] std::string clean_person_name(std::string_view name);

/// Whether `word` names the owner (`owner`, case ignored).
[[nodiscard]] bool is_owner_word(std::string_view word);

class PeopleRegistry {
public:
    using Clock = std::function<std::chrono::system_clock::time_point()>;

    /// `clock` stands in for the system clock in tests.
    explicit PeopleRegistry(std::filesystem::path path, Clock clock = {});

    /// Every member, in the order added. A file that cannot be read holds
    /// none (and every member's row then fails closed).
    [[nodiscard]] std::vector<Person> list() const;

    /// The member whose id is `id` exactly, or nullopt.
    [[nodiscard]] std::optional<Person> by_id(std::string_view id) const;

    /// The member named `name` (case ignored, mended first), or nullopt.
    [[nodiscard]] std::optional<Person> by_name(std::string_view name) const;

    /// The owner's name: the one `rename owner NAME` stored, else `Owner`.
    [[nodiscard]] std::string owner_name() const;

    /// Whether the file exists, and whether it read cleanly.
    [[nodiscard]] bool exists() const;
    [[nodiscard]] bool ok() const;
    /// Why the last read treated the registry as empty, or empty.
    [[nodiscard]] std::string warning() const;

    /// Adds a member named `name` (mended, unique ignoring case, never
    /// `owner`) with `access` written out from `preset`. Throws
    /// std::runtime_error naming the reason, or when the file cannot be read
    /// (never overwritten), locked or written.
    /// `edited` says the access already differs from the preset's expansion.
    Person add(std::string_view name, std::string_view preset, const AppScope& access, bool keeps,
               bool edited = false);

    /// Renames the member `from` to `to`, keeping the id -- or, when `from`
    /// is `owner`, stores the owner's name. Throws as `add` does on I/O.
    PeopleResult rename(std::string_view from, std::string_view to);

    /// Replaces the member `name`'s access whole, recording `preset` (empty:
    /// keep the row's), whether it is now `edited`, and `keeps`.
    PeopleResult set_access(std::string_view name, std::string_view preset, const AppScope& access,
                            bool edited, bool keeps);

    /// Replaces the member `name`'s allowance whole (63c): the cloud grant,
    /// its limit and the files root. `Unchanged` when it already stood.
    PeopleResult set_allowance(std::string_view name, const Allowance& allowance);

    /// Records that member `id`'s 80% notice was said in `period`. False
    /// when it already was (so exactly one caller says it) or no such member.
    bool mark_notified(std::string_view id, std::string_view period);

    /// Removes the member `name`. `cascade` runs under this registry's lock,
    /// before the row goes, with the member as it stood -- the device
    /// registry's revocation (people, then devices: the one lock order). Its
    /// id is kept as retired, never minted again.
    PeopleResult remove(std::string_view name, const std::function<void(const Person&)>& cascade);

    [[nodiscard]] const std::filesystem::path& path() const noexcept {
        return path_;
    }

    PeopleRegistry(const PeopleRegistry&) = delete;
    PeopleRegistry& operator=(const PeopleRegistry&) = delete;
    PeopleRegistry(PeopleRegistry&&) = delete;
    PeopleRegistry& operator=(PeopleRegistry&&) = delete;
    ~PeopleRegistry();

    struct State;

private:
    [[nodiscard]] std::chrono::system_clock::time_point now() const;
    /// The file as it is now, re-read when it changed. Caller holds mutex_.
    const State& current() const;
    template <typename Change>
    auto mutate(Change&& change);

    std::filesystem::path path_;
    Clock clock_;
    mutable std::mutex mutex_;
    mutable std::unique_ptr<State> state_;
};

}  // namespace apogee::secrets
