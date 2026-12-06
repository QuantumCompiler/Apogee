#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

/// A person's standing answers (63d): the tools and websites they answered
/// `always` for, kept as theirs -- never the shared config.
///
/// One `0600` JSON file per person: a member's in their own folder,
/// `people/<person-id>/grants.json` (63g's `0700` per-person folder), the
/// owner's -- who has none -- at `<config dir>/grants/owner.json`. Written
/// only through `harness::write_file_atomically(…, /*private_mode=*/true)`,
/// the folder made `0700` first, while holding an advisory lock beside it
/// (`grants.json.lock`, `owner.json.lock`). Read fresh whenever the file changed (its time
/// and size), so an `always` given in one session reaches the person's next
/// gate check in any other process. A file that is not the expected JSON
/// reads as holding nothing, with a warning, and is never overwritten.
///
/// A grant only answers an `ask` in advance for its person: the gate puts it
/// after every no (the config's `deny`, a session's `/deny`, plan mode) and
/// after the config's own `allow`. It never offers a tool the person's
/// access does not offer. The file holds tools and canonical hosts, and
/// when each was granted -- never a target, a path or a command.
///
/// Nothing reads a grants file on a standalone run: only a served child
/// (its person's), `serve`'s handler (a member's) and `people grants`.
namespace apogee::secrets {

inline constexpr std::string_view kGrantsDirName = "grants";
inline constexpr std::string_view kGrantsFileName = "grants.json";
inline constexpr int kGrantsVersion = 1;

/// One standing answer.
struct Grant {
    /// A gated tool's name, or a website's canonical host.
    std::string name{};
    /// RFC 3339 UTC.
    std::string granted_at{};
};

/// What one person answered `always` for.
struct PersonGrants {
    std::vector<Grant> tools{};
    std::vector<Grant> hosts{};

    [[nodiscard]] bool empty() const noexcept {
        return tools.empty() && hosts.empty();
    }

    [[nodiscard]] bool has_tool(std::string_view tool) const;
    /// `host` is compared canonically (`contracts/host.h`), exactly.
    [[nodiscard]] bool has_host(std::string_view host) const;
};

/// `<dir of config_path>/grants`: where the owner's grants are kept.
[[nodiscard]] std::filesystem::path grants_dir(const std::filesystem::path& config_path);

/// The owner's (`owner`): `<grants_dir>/owner.json`. A member's:
/// `<home>/people/<person>/grants.json`, `<home>` being the config folder's
/// parent (`<home>/config/config.json`), as 63g's `person_home` lays it out.
/// Empty for an id that could be a path (a separator, `..`, empty), so no
/// caller can write outside the folder.
[[nodiscard]] std::filesystem::path grants_path(const std::filesystem::path& config_path,
                                                std::string_view person);

/// What `forget` came to.
enum class ForgetOutcome : std::uint8_t {
    Forgotten,
    /// Nothing of that name was granted.
    NotFound,
};

class GrantsStore {
public:
    explicit GrantsStore(std::filesystem::path path);

    /// The grants as the file holds them now (empty when there is none, or
    /// it cannot be read).
    [[nodiscard]] PersonGrants load() const;

    /// Whether the file exists, read cleanly, and why not.
    [[nodiscard]] bool exists() const;
    [[nodiscard]] bool ok() const;
    [[nodiscard]] std::string warning() const;

    /// Adds a tool or a website (canonicalised); false when it already stood.
    /// Throws std::runtime_error naming the reason when the file cannot be
    /// read (never overwritten), locked or written, or a host is not one.
    bool add_tool(std::string_view tool);
    bool add_host(std::string_view host);

    /// Forgets the tool or website `name` (a host compared canonically).
    ForgetOutcome forget(std::string_view name);

    /// Forgets everything: the file removed. How many were forgotten.
    std::size_t forget_all();

    [[nodiscard]] const std::filesystem::path& path() const noexcept {
        return path_;
    }

    GrantsStore(const GrantsStore&) = delete;
    GrantsStore& operator=(const GrantsStore&) = delete;
    GrantsStore(GrantsStore&&) = delete;
    GrantsStore& operator=(GrantsStore&&) = delete;
    ~GrantsStore();

    struct State;

private:
    const State& current() const;
    template <typename Change>
    auto mutate(Change&& change);

    std::filesystem::path path_;
    mutable std::mutex mutex_;
    mutable std::unique_ptr<State> state_;
};

/// Removes person `person`'s grants file (and its lock), as `people remove`
/// does (63a's cascade; 63g's removal of their folder takes it too). Never
/// throws.
void remove_person_grants(const std::filesystem::path& config_path,
                          std::string_view person) noexcept;

}  // namespace apogee::secrets
