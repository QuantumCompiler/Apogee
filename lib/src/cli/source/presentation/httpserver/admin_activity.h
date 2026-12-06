#pragma once

#include <nlohmann/json.hpp>

#include "httpserver/activity.h"
#include "httpserver/http_types.h"
#include "httpserver/session.h"
#include "secrets/devices.h"

/// `GET /v1/admin/activity` (62e): who is connected to the running server,
/// from where, doing what, and how much each credential has used since it
/// started -- behind the admin bearer like every `/v1/admin/` route, and
/// read on the server's Mac by `apogee serve activity`, which prints this
/// document as the route returns it.
///
/// One builder makes the document from the table's views, the session
/// store's live list (turns and last active, never a message or a title)
/// and the device registry (whether a row's credential is still paired).
/// Nothing in it can hold what was said: the views it reads have no field
/// for it.
namespace apogee::httpserver {

/// The document: `{"object": "activity", "since", "window_seconds",
/// "rows": [...]}`, rows by key. `devices` null reads every credential as
/// paired.
[[nodiscard]] nlohmann::json activity_document(const ActivityDocument& table,
                                               const secrets::DeviceRegistry* devices,
                                               const SessionStore& sessions);

/// `GET /v1/admin/activity`: `activity_document` over `table`'s snapshot;
/// `501` on a plane with no table.
[[nodiscard]] HttpResponse admin_activity(const ActivityTable* table,
                                          const secrets::DeviceRegistry* devices,
                                          const SessionStore& sessions);

}  // namespace apogee::httpserver
