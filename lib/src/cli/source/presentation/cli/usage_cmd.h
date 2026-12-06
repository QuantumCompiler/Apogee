#pragma once

#include <iosfwd>
#include <string>
#include <string_view>

#include "cli/command.h"
#include "cli/helpers.h"
#include "operations/usage_view.h"

/// `apogee usage` (63c): what each person this server serves used -- requests,
/// model calls, tokens and estimated cost, by backend and by credential --
/// read from the usage ledger `serve` writes, with each member's limit,
/// what is left and the refusals. `--output-format json` prints the document
/// `GET /v1/admin/usage` answers.
///
/// It reads the files beside the config; it needs no server, opens no socket
/// and writes nothing. A member's process (a child of `serve` run for them)
/// reads their own row alone: naming anyone else is refused.
namespace apogee::commands {

/// The verb's body: the document for `query` over the install's ledger,
/// printed in `format` to `out`. 0, or 1 with the reason on stderr.
[[nodiscard]] int run_usage(const std::filesystem::path& config_path,
                            const operations::UsageQuery& query, ReadFormat format,
                            std::ostream& out);

/// `apogee usage`.
class UsageCommand final : public Command {
public:
    [[nodiscard]] std::string_view name() const noexcept override;
    [[nodiscard]] std::string_view summary() const noexcept override;
    void bind(CLI::App& root, const RootContext& context) override;
};

}  // namespace apogee::commands
