#pragma once

#include <filesystem>

#include "httpserver/http_types.h"
#include "secrets/devices.h"

/// The usage routes (63c): what each person a server serves used, the
/// usage document `apogee usage --output-format json` prints
/// (`operations::usage_document`).
///
/// `GET /v1/admin/usage[?person=&period=&since=&by=]` is the owner's, every
/// person's row. `GET /v1/harness/usage[?period=&since=&by=]` is a paired
/// caller's own row alone: a member reads only their own usage, and asking
/// for anyone else's is refused (`403`).
namespace apogee::httpserver {

[[nodiscard]] HttpResponse admin_usage(const HttpRequest& request,
                                       const std::filesystem::path& config_path);

[[nodiscard]] HttpResponse harness_usage(const HttpRequest& request,
                                         const secrets::DeviceView& caller,
                                         const std::filesystem::path& config_path);

}  // namespace apogee::httpserver
