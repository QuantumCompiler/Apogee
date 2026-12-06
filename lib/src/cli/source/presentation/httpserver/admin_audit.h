#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>

#include "audit/audit.h"
#include "httpserver/http_types.h"

/// `GET /v1/admin/audit` (62f): the audit log read on the admin plane, the
/// twin of `apogee audit list --output-format json` -- the same filters as
/// query parameters (`since`, `until`, `actor`, `door`, `action`, `target`,
/// `outcome`, `limit`), answering the same document from the one builder
/// here, which the verb calls too.
///
/// Reading the audit is not itself recorded (reads are not acts). The route
/// sits behind the admin token like every `/v1/admin/` row; who else may
/// read it is 62g's and 63a's to decide.
namespace apogee::httpserver {

/// The audit directory a run reads: the open recorder's, else the install's.
[[nodiscard]] std::filesystem::path audit_directory();

/// `audit.keep_days` from the config at `config_path`, or the default when
/// it does not load.
[[nodiscard]] int configured_keep_days(const std::filesystem::path& config_path);

/// The document for `words` over `dir`, or nullopt with `error` naming the
/// filter word that is not one.
[[nodiscard]] std::optional<nlohmann::json> audit_document(
    const std::filesystem::path& dir, int keep_days, const audit::FilterWords& words,
    std::chrono::system_clock::time_point now, std::string& error);

/// `GET /v1/admin/audit`: `400` naming a bad filter.
[[nodiscard]] HttpResponse admin_audit(const HttpRequest& request,
                                       const std::filesystem::path& config_path);

}  // namespace apogee::httpserver
