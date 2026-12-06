#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <iosfwd>
#include <string>
#include <string_view>

#include "audit/audit.h"
#include "cli/command.h"
#include "cli/helpers.h"

/// `apogee audit list` (62f): who changed, approved or used what, read from
/// the install's audit log -- newest first, 200 by default -- with the
/// filters `GET /v1/admin/audit` takes as query parameters, and
/// `--output-format json` printing the very document that route answers.
///
/// It reads the files beside the config; it needs no server, opens no
/// socket and writes nothing (reading the audit is not an act). What it
/// shows is metadata, never contents: actors, peers, doors, actions, names
/// and outcomes. Whoever controls the server's Mac can still read its disk.
namespace apogee::commands {

/// The text form: a line per entry, newest first -- time, actor, door,
/// action, target and outcome -- or a line saying the log holds nothing.
[[nodiscard]] std::string render_audit(const nlohmann::json& document);

/// The verb's body: the document read from `dir` under `words`, printed in
/// `format` to `out`; notes (a bad filter, lines skipped, a cut list) on
/// stderr. 0, or 1 naming a filter word that is not one.
[[nodiscard]] int run_audit_list(const std::filesystem::path& dir, int keep_days,
                                 const audit::FilterWords& words, ReadFormat format,
                                 std::chrono::system_clock::time_point now, std::ostream& out);

/// `apogee audit`.
class AuditCommand final : public Command {
public:
    [[nodiscard]] std::string_view name() const noexcept override;
    [[nodiscard]] std::string_view summary() const noexcept override;
    void bind(CLI::App& root, const RootContext& context) override;
};

}  // namespace apogee::commands
