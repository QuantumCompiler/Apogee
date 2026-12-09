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
/// code. Since 62h `devices pending [cancel ID|--all]` lists and withdraws
/// the codes still waiting (`GET /v1/admin/pairings`, `DELETE
/// /v1/admin/pairings[/{id}]`), `devices rename OLD NEW` renames a device
/// (`POST /v1/admin/devices/rename`), and every verb that prints a document
/// takes `--output-format json`, its route's very body.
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
    /// The pending row the offer waits as (62h): its id, state and times.
    std::optional<secrets::PendingView> pending{};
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

/// `devices pair`'s text face; the QR code drawn when `draw_qr` (and a
/// secret was minted), and since 62h a last line naming the cancel.
[[nodiscard]] std::string render_pairing(const PairingOffer& offer, bool draw_qr);

/// `devices pair --output-format json` (and 59a's `--json`): the offer -- the
/// code, the addresses, port and pin -- and since 62h `pending` (the row's
/// view), `expires`, and `qr_payload`, the exact string the terminal's QR
/// encodes (`qr_payload` above, one function); with no secret minted
/// (`--no-qr`), `secret` and `qr_payload` are null. The code and the secret
/// appear here, on the minting `pair`'s stdout, and nowhere else.
[[nodiscard]] nlohmann::json pairing_document(const PairingOffer& offer);

/// `devices pending`'s text face (62h): each row kept, its id, kind, name,
/// state and expiry -- never a code.
[[nodiscard]] std::string render_pairings(const std::vector<secrets::PendingView>& pairings);

/// `devices list`'s block after the paired rows (62h): the codes still
/// waiting, by id; empty when none.
[[nodiscard]] std::string render_waiting(const std::vector<secrets::PendingView>& pairings);

/// `devices admin NAME on|off`'s text face (62g): what the device may now do,
/// or no longer do, and the line that undoes it.
[[nodiscard]] std::string render_admin_mark(const secrets::AdminMark& mark, bool on);

/// `devices list`'s text face.
[[nodiscard]] std::string render_device_list(const std::vector<secrets::DeviceView>& devices);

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
