#pragma once

#include "httpserver/http_types.h"

/// `POST /v1/admin/reload` and `GET /v1/admin/served` (62b): reloading the
/// running server from its config file, and what it serves against what the
/// file holds -- behind the admin bearer like every `/v1/admin/` route.
namespace apogee::httpserver {

class SnapshotHolder;

/// `POST /v1/admin/reload`: 200 with the reload's report; 409
/// `config_refused` when the file would not start the server (the old set
/// keeps serving, and the report rides beside the message); 501 on a plane
/// with no reloading holder. The body may name who asked -- `{"trigger":
/// "cli"}` from a config verb's notice, `"verb"` from `serve reload` -- and
/// otherwise the report says `route`; any other word is a 400.
[[nodiscard]] HttpResponse admin_reload(SnapshotHolder* holder, const HttpRequest& request);

/// `GET /v1/admin/served`: `served_document`; 501 on a plane with no
/// holder.
[[nodiscard]] HttpResponse admin_served(const SnapshotHolder* holder);

}  // namespace apogee::httpserver
