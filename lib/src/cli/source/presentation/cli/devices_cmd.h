#pragma once

#include <nlohmann/json.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "cli/command.h"
#include "contracts/config.h"
#include "secrets/devices.h"
#include "tls/identity.h"

/// `apogee devices` -- the person's paired devices (59a).
///
/// `devices pair` begins a pairing: a code, valid ten minutes and used once,
/// plus a QR code carrying a longer secret in its place, with the addresses,
/// port and pin a device needs. It writes the registry and, the first time,
/// the self-signed TLS identity; it opens no socket, and the server need not
/// be running -- the code waits in the registry. A pairing code is never
/// minted over HTTP: it is said here, on the server's own terminal, or to a
/// local front end over pipes (`--json`). `devices list` and `devices
/// revoke` are the admin plane's `GET /v1/admin/devices` and `POST
/// /v1/admin/devices/revoke`, views only. `devices admin NAME on|off` (62g)
/// marks a device as one that may administer the server through the command
/// door: made here alone, never over HTTP or through a door, like a pairing
/// code.
namespace apogee::commands {

/// What `devices pair` offers a device.
struct PairingOffer {
    /// The typed code, `XXXXX-XXXXX` (Crockford base32, about 50 bits).
    std::string code{};
    /// The QR code's secret in the code's place: 26 characters, 130 bits.
    std::string secret{};
    std::vector<std::string> addresses{};
    int port = 8080;
    std::string pin{};
    /// The operator's name for the device, or empty.
    std::string name{};
    std::string expires_at{};
};

/// `count` characters of Crockford base32 from mbedTLS's generator.
[[nodiscard]] std::string random_crockford(std::size_t count);

/// A fresh offer's code and secret: `XXXXX-XXXXX` and 26 characters.
[[nodiscard]] std::string new_pairing_code();
[[nodiscard]] std::string new_pairing_secret();

/// The QR code's payload: compact JSON, `{"apogee_pair":1,"addresses":[…],
/// "port":N,"pin":"sha256//…","secret":"…"}`.
[[nodiscard]] std::string qr_payload(const PairingOffer& offer);

/// `text` as a QR code in Unicode half blocks, two rows a line, light
/// modules drawn and a quiet zone of two around it.
[[nodiscard]] std::string render_qr(std::string_view text);

/// `devices pair`'s text face; the QR code drawn when `draw_qr`.
[[nodiscard]] std::string render_pairing(const PairingOffer& offer, bool draw_qr);

/// `devices pair --json`: the offer, its QR payload among it.
[[nodiscard]] nlohmann::json pairing_document(const PairingOffer& offer);

/// `devices admin NAME on|off`'s text face (62g): what the device may now do,
/// or no longer do, and the line that undoes it.
[[nodiscard]] std::string render_admin_mark(const secrets::AdminMark& mark, bool on);

/// `devices list`'s text face.
[[nodiscard]] std::string render_device_list(const std::vector<secrets::DeviceView>& devices);

/// `devices list --json`, the body `GET /v1/admin/devices` serves.
[[nodiscard]] nlohmann::json devices_document(const std::vector<secrets::DeviceView>& devices);

/// The pair the person supplies -- the flags, else the config's
/// `serve.tls_cert`/`serve.tls_key` -- or nullopt for the self-signed one.
/// Throws std::invalid_argument when only one of the two is given.
struct SuppliedTls {
    std::filesystem::path certificate{};
    std::filesystem::path key{};
};

[[nodiscard]] std::optional<SuppliedTls> supplied_tls(const harness::Config& config,
                                                      std::string_view flag_certificate,
                                                      std::string_view flag_key);

/// The identity a pairing binds to and a TLS serve presents: the supplied
/// pair, else the self-signed one beside the config -- made when absent if
/// `create`, else nullopt. Throws tls::TlsError.
[[nodiscard]] std::optional<tls::Identity> server_identity(
    const std::filesystem::path& config_path, const std::optional<SuppliedTls>& supplied,
    bool create);

class DevicesCommand final : public Command {
public:
    [[nodiscard]] std::string_view name() const noexcept override;
    [[nodiscard]] std::string_view summary() const noexcept override;
    void bind(CLI::App& root, const RootContext& context) override;
};

}  // namespace apogee::commands
