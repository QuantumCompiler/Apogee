#pragma once

#include "httpserver/http_types.h"
#include "secrets/devices.h"

/// The device slice of the control plane (59a): the `devices list` and
/// `devices revoke` twins, behind the admin bearer like every `/v1/admin/`
/// route.
///
/// Views only: a listing carries each device's name, kind and times, and no
/// token or hash -- `secrets::DeviceView` has no field for either. A name
/// travels in the body, never the path, so no request log line carries one.
/// A pairing code is never minted over HTTP: it appears only on the server's
/// own terminal (`apogee devices pair`).
namespace apogee::httpserver {

/// `GET /v1/admin/devices`.
[[nodiscard]] HttpResponse admin_list_devices(const secrets::DeviceRegistry& registry);

/// `POST /v1/admin/devices/revoke`. Body: `{"name": "…"}` (case ignored).
/// `404` for a name no device has.
[[nodiscard]] HttpResponse admin_revoke_device(secrets::DeviceRegistry& registry,
                                               const HttpRequest& request);

}  // namespace apogee::httpserver
