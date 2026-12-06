#pragma once

#include <nlohmann/json.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "cli/command.h"
#include "secrets/devices.h"
#include "secrets/people.h"

/// `apogee people` -- the people the harness server serves (63a): the owner,
/// whoever owns this Mac's account and is never a row, and the members added
/// here by name, each with an access their devices and apps never exceed.
///
/// `people add|access` print the access in plain words before the row is
/// written; `people list|add|rename|remove|access` answer `--json` (as
/// `--output-format json`), the very bodies of the admin plane's
/// `/v1/admin/people` routes, validated by the same functions
/// (`httpserver/admin_people`). Adding a person mints no credential: binding
/// one is `devices pair --for NAME` or `apps pair --for NAME`, on this
/// terminal. It writes `people.json` and opens no socket; standalone Apogee
/// never reads it.
namespace apogee::commands {

/// The person `--for NAME` binds a pairing to, resolved in the registry
/// beside `config_path`: a member's id, or empty for the owner (`owner`, or
/// no `--for`). nullopt with `error` saying why for a name that is no one.
[[nodiscard]] std::optional<std::string> person_for(const std::filesystem::path& config_path,
                                                    std::string_view name, std::string& error);

/// `people list`'s text face: the owner, then each member -- name, preset
/// (`, edited`), whether anything is kept, their devices and apps -- and a
/// line where a preset's expansion today holds more than the row.
[[nodiscard]] std::string render_people(const nlohmann::json& document);

class PeopleCommand final : public Command {
public:
    [[nodiscard]] std::string_view name() const noexcept override;
    [[nodiscard]] std::string_view summary() const noexcept override;
    void bind(CLI::App& root, const RootContext& context) override;
};

}  // namespace apogee::commands
