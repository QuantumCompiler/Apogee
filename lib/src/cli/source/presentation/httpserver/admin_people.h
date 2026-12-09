#pragma once

#include <nlohmann/json.hpp>

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "contracts/config.h"
#include "httpserver/http_types.h"
#include "operations/suites.h"
#include "scope/scope.h"
#include "secrets/devices.h"
#include "secrets/people.h"

/// The people slice (63a): who is a member of the household or small team
/// this server serves, and the access each member's devices and apps never
/// exceed -- one set of functions, so `apogee people` and the admin plane's
/// `/v1/admin/people` validate alike.
///
/// Adding a person mints nothing: no credential is created over HTTP or by
/// these functions. Binding one is `devices pair --for` or `apps pair --for`,
/// on the server's own terminal (59a). The routes reach the admin plane alone,
/// which answers this Mac only (62g).
namespace apogee::httpserver {

/// What a people change is checked against: the config as it is on disk, the
/// provider's own word on which backends cost, the recipes Full covers, what
/// approval reads beyond the config. (A member's file tools act in their own
/// files root, which the plain words name: 63c.)
struct PeopleContext {
    const harness::Config* config = nullptr;
    scope::MeteredCheck metered{};
    std::vector<std::string> recipes{};
    scope::ApproveContext approve{};
};

/// The context both surfaces build (63a): `config` (which must outlive it),
/// metered answered by `probe` (unknown read as metered), the recipe book's
/// names, and `approve` with its config set.
[[nodiscard]] PeopleContext people_context(const harness::Config& config,
                                           const commands::MeteredProbe& probe,
                                           scope::ApproveContext approve);

/// What one people verb came to: `status` 200 with the person's view in
/// `body`, or the refusal's status, `error` and `type`. `words` is the access
/// in plain words, `revoked` what a removal took.
struct PeopleAct {
    int status = 200;
    nlohmann::json body{};
    std::string error{};
    std::string type{};
    std::string words{};
    std::vector<std::string> revoked{};
    secrets::Person person{};
};

/// The sentence `people add` prints once (the user's call, 2026-11-14): the
/// owner never sees a member's chats here, and whoever controls this Mac can
/// still read its disk.
[[nodiscard]] std::string your_disk_sentence(std::string_view person);

/// `preset` expanded against `context` (`scope::preset_access`).
[[nodiscard]] secrets::AppScope expand_preset(std::string_view preset,
                                              const PeopleContext& context);

/// `people add NAME [--preset P] [--allow …] [--deny …]`: the preset (Family
/// when empty) expanded, the items applied, the access checked
/// (`scope::access_refusal`), then the row written. `400` for a bad item, an
/// unknown preset, a refused access or the owner's word; `409` for a name
/// taken. `before_write`, when set, is told the access in plain words and
/// the name once all of that passed, before the row is written (the CLI
/// prints them there).
///
/// `dry_run` (63h): every check runs, `before_write` is not called and
/// nothing is written -- the body is the person the write would add, with
/// `id`, `added_at`, `files_root` and `notes_root` null (no id is minted),
/// `words` (their files root said as "their own files folder"), `disk` and
/// `dry_run: true`.
[[nodiscard]] PeopleAct add_person(
    secrets::PeopleRegistry& people, const PeopleContext& context, std::string_view name,
    std::string_view preset, const std::vector<std::string>& allow,
    const std::vector<std::string>& deny,
    const std::function<void(const std::string& words, const std::string& name)>& before_write = {},
    bool dry_run = false);

/// `people rename NAME NEW` (`owner` names the owner): the id kept, so every
/// binding is kept. `404`, `400` (invalid) or `409` (taken).
[[nodiscard]] PeopleAct rename_person(secrets::PeopleRegistry& people, std::string_view from,
                                      std::string_view to);

/// What `people access` changes of a member's allowance (63c): backends
/// added to the cloud grant, the limit (`tokens:N/PERIOD`, `cost:N/PERIOD`),
/// the grant taken away whole, the files root (a folder, or `default`).
struct AllowanceEdit {
    std::vector<std::string> cloud{};
    std::string limit{};
    bool no_cloud = false;
    std::string files_root{};

    [[nodiscard]] bool any() const noexcept {
        return !cloud.empty() || !limit.empty() || no_cloud || !files_root.empty();
    }
};

/// `people access NAME [--preset P] [--allow …] [--deny …]`: a preset given
/// replaces the access whole with its expansion, then the items apply; the
/// result is checked as `add`'s is, and recorded as edited when it differs
/// from its preset's expansion. The allowance edit (63c) is checked
/// (`scope::allowance_refusal`, `scope::files_root_refusal`) before either
/// is written, and its plain words join the access's. With nothing to
/// change, the person's view.
///
/// `dry_run` (63h): every check runs and nothing is written or halted --
/// the body is the person as the write would leave them, `words`, `changed`
/// (whether the write would change anything) and `dry_run: true`.
[[nodiscard]] PeopleAct change_access(secrets::PeopleRegistry& people, const PeopleContext& context,
                                      std::string_view name, std::string_view preset,
                                      const std::vector<std::string>& allow,
                                      const std::vector<std::string>& deny,
                                      const AllowanceEdit& allowance = {}, bool dry_run = false);

/// The devices and apps `people remove NAME` would revoke, by name, devices
/// first; empty for an unknown name.
[[nodiscard]] std::vector<std::string> bound_rows(const secrets::PeopleRegistry& people,
                                                  const secrets::DeviceRegistry& devices,
                                                  std::string_view name);

/// `people remove NAME`: the person's devices, apps and waiting pairing
/// revoked and the row removed in one operation, under both locks (people,
/// then devices). `404` for an unknown name; the owner is never removed.
[[nodiscard]] PeopleAct remove_person(secrets::PeopleRegistry& people,
                                      secrets::DeviceRegistry& devices, std::string_view name);

/// `GET /v1/admin/people`: `operations::people_document`, the very body
/// `people list --output-format json` prints.
[[nodiscard]] HttpResponse admin_list_people(const secrets::PeopleRegistry& people,
                                             const secrets::DeviceRegistry& devices,
                                             const PeopleContext& context);

/// `POST /v1/admin/people`: `{"name", "preset"?, "allow"?, "deny"?,
/// "dry_run"?}` -- `dry_run` (63h) a boolean: the preview, nothing written.
[[nodiscard]] HttpResponse admin_add_person(secrets::PeopleRegistry& people,
                                            const PeopleContext& context,
                                            const HttpRequest& request);

/// `PATCH /v1/admin/people/{id}`: `{"name"?: NEW, "preset"?, "allow"?,
/// "deny"?, "cloud"?: [...], "limit"?, "no_cloud"?, "files_root"?, "dry_run"?}` -- a rename and
/// an access change, each validated as the CLI's; `dry_run` (63h) previews the access change
/// alone, writing nothing, and is refused `400` beside a rename.
[[nodiscard]] HttpResponse admin_patch_person(secrets::PeopleRegistry& people,
                                              const PeopleContext& context, std::string_view name,
                                              const HttpRequest& request);

/// `DELETE /v1/admin/people/{id}`: the removal, naming what it revoked.
[[nodiscard]] HttpResponse admin_delete_person(secrets::PeopleRegistry& people,
                                               secrets::DeviceRegistry& devices,
                                               std::string_view name);

}  // namespace apogee::httpserver
