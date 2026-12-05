#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "httpserver/http_types.h"
#include "secrets/devices.h"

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

/// A device's own view, as the harness plane and the admin plane answer it.
/// An app's row (59f) adds its device and scope, and what it asked for.
[[nodiscard]] nlohmann::json device_json(const secrets::DeviceView& device);

/// An app's view (59f): `device_json` with `object: "app"`.
[[nodiscard]] nlohmann::json app_json(const secrets::DeviceView& app);

/// A fresh app token: `apa_` and 64 hex characters (59f).
[[nodiscard]] std::string mint_app_token();

class DeviceGate {
public:
    /// `registry` outlives the gate. `pin` is the server's identity's, or
    /// empty when it has none (then no exchange can be proved).
    DeviceGate(secrets::DeviceRegistry& registry, std::string pin);

    /// The paired device `request` comes from, or nullopt.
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

private:
    secrets::DeviceRegistry* registry_;
    std::string pin_;
};

}  // namespace apogee::httpserver
