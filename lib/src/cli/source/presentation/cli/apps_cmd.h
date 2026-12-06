#pragma once

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>
#include <vector>

#include "cli/command.h"
#include "contracts/config.h"
#include "scope/scope.h"
#include "secrets/devices.h"
#include "secrets/people.h"

/// `apogee apps` -- the apps paired with the harness server, each held to a
/// scope the person approves (59f).
///
/// An app pairs the way a device does (59a's code and exchange) into the
/// same registry, as a row of kind `app`, with the device it runs on and its
/// scope. `apps pair` says the scope in plain words before the code, on the
/// server's own terminal, where the person approves it; it writes the
/// registry and opens no socket. `apps list`, `apps scope` and `apps revoke`
/// are the admin plane's `GET /v1/admin/apps`, `POST /v1/admin/apps/scope`
/// and `POST /v1/admin/apps/revoke`, views only. Since 62h `apps rename OLD
/// NEW` is `POST /v1/admin/apps/rename`, `apps list --output-format json`
/// (`operations::apps_document`, the route's body) says what each app asked
/// for beside what was approved, with the app-kind pending rows, and every
/// verb that prints a document takes `--output-format json`. Standalone
/// Apogee never reads any of it.
namespace apogee::commands {

/// What an app's scope is approved against beyond the config: the network
/// door's command families and the recipe book -- the one context `apps`
/// and the admin plane both hand `scope::scope_refusal_on_approve`.
[[nodiscard]] scope::ApproveContext approve_context(const harness::Config& config);

/// Whether `words` name a command family the network door classifies:
/// a row's words, or the first words of one.
[[nodiscard]] bool is_command_family(std::string_view words);

/// A scope as `--allow` items, `backend:mock tools:read …`; `none` when
/// empty.
[[nodiscard]] std::string scope_items(const secrets::AppScope& scope);

/// `apps list`'s text face. With `people` (63a), each app's person, and
/// the parts of its scope beyond its person's access.
[[nodiscard]] std::string render_app_list(const std::vector<secrets::DeviceView>& apps,
                                          const harness::Config& config,
                                          const secrets::PeopleRegistry* people = nullptr);

class AppsCommand final : public Command {
public:
    [[nodiscard]] std::string_view name() const noexcept override;
    [[nodiscard]] std::string_view summary() const noexcept override;
    void bind(CLI::App& root, const RootContext& context) override;
};

}  // namespace apogee::commands
