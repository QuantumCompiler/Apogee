#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "httpserver/http_types.h"
#include "operations/read_views.h"
#include "secrets/devices.h"
#include "secrets/people.h"

/// The harness plane's gate, and the exchange that admits a device to it
/// (59a).
///
/// **The gate.** Every route on the harness plane -- the `/v1/harness/`
/// prefix, and any route a sibling registers on the plane outside it (59b's
/// `GET /v1/machine`) -- admits a paired device only: `Authorization: Bearer
/// apd_…`, header-only, its hash looked up in the registry in constant time.
/// The mux runs it **before routing** for the prefix, exactly as the admin
/// gate runs for `/v1/admin/`, so an unauthenticated probe gets `401` on
/// every harness path and learns nothing about which exist. A query-string
/// token is never read, so it is refused even when correct; the admin token
/// is not a device's and opens nothing here. The plane always requires a
/// device, on loopback too, so a test and a deployment cross the same gate.
///
/// **The exchange**, `POST /v1/pair`: unauthenticated, the proof in the
/// body, single use, attempt-limited (`secrets::DeviceRegistry::redeem`).
/// The device proves it holds the code `apogee devices pair` printed, bound
/// to the certificate it saw: `proof = HMAC-SHA256(key = verifier, message =
/// pin)`, lower-case hex, where `verifier` is the SHA-256 (lower-case hex) of
/// the code's normal form and `pin` is the server's `sha256//<base64>`. A
/// relay presenting another certificate pins differently, so its proof
/// fails. The token comes back once, in that response's body, and the
/// registry keeps only its hash.
namespace apogee::httpserver {

inline constexpr std::string_view kHarnessPrefix = "/v1/harness";
inline constexpr std::string_view kPairPath = "/v1/pair";

/// Whether `path` is under the harness plane's prefix.
[[nodiscard]] bool is_harness_path(std::string_view path) noexcept;

/// The proof a device sends for `code` (typed, or the QR's secret) against a
/// server pinned `pin` -- what the exchange checks, written once.
[[nodiscard]] std::string pairing_proof(std::string_view code, std::string_view pin);

/// A fresh device token: `apd_` and 64 hex characters from mbedTLS's
/// CTR-DRBG.
[[nodiscard]] std::string mint_device_token();

/// `401` with `WWW-Authenticate: Bearer realm="apogee-harness"`, in the
/// error envelope, saying how a device is paired.
[[nodiscard]] HttpResponse device_unauthorized_response();

/// A device's own view, as the harness plane and the admin plane answer it,
/// and an app's: one builder each, in `operations/read_views` since 62h, so
/// the CLI's documents and these routes cannot differ by a byte.
using operations::app_json;
using operations::device_json;

/// A fresh app token: `apa_` and 64 hex characters (59f).
[[nodiscard]] std::string mint_app_token();

/// A credential resolved to its person (63a): `row` with the person's name
/// and whether anything of theirs is kept filled, and its scope the composed
/// one -- a member's device carries their access, a member's app its scope
/// within that access (`scope::compose`), the owner's rows as they are. A
/// row naming a person `people` does not hold -- a removed person, a
/// hand-edited id, an unreadable registry, or no registry given -- is
/// nullopt: an unknown person fails closed, never read as the owner.
[[nodiscard]] std::optional<secrets::DeviceView> bind_person(secrets::DeviceView row,
                                                             const secrets::PeopleRegistry* people);

class DeviceGate {
public:
    /// `registry` (and `people`, when given) outlive the gate. `pin` is the
    /// server's identity's, or empty when it has none (then no exchange can
    /// be proved). With no `people`, every member's row is refused.
    DeviceGate(secrets::DeviceRegistry& registry, std::string pin,
               const secrets::PeopleRegistry* people = nullptr);

    /// The paired device `request` comes from, resolved to its person
    /// (`bind_person`), or nullopt.
    [[nodiscard]] std::optional<secrets::DeviceView> admit(const HttpRequest& request) const;

    /// `POST /v1/pair`. Body: `{"proof": "<hex>", "name": "…", "kind": "…"}`
    /// -- name and kind optional, offered by the device.
    [[nodiscard]] HttpResponse pair(const HttpRequest& request) const;

    /// `GET /v1/harness/device`: the calling device's own view.
    [[nodiscard]] static HttpResponse own_view(const secrets::DeviceView& device);

    [[nodiscard]] secrets::DeviceRegistry& registry() const noexcept {
        return *registry_;
    }

    [[nodiscard]] const std::string& pin() const noexcept {
        return pin_;
    }

    [[nodiscard]] const secrets::PeopleRegistry* people() const noexcept {
        return people_;
    }

private:
    secrets::DeviceRegistry* registry_;
    std::string pin_;
    const secrets::PeopleRegistry* people_ = nullptr;
};

}  // namespace apogee::httpserver
