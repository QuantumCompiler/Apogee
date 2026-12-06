#include "cli/devices_cmd.h"

#include <CLI/CLI.hpp>

#include <algorithm>
#include <array>
#include <iostream>
#include <memory>
#include <qrcodegen.hpp>
#include <sstream>
#include <stdexcept>

#include "cli/helpers.h"
#include "cli/notes.h"
#include "contracts/config_edit.h"
#include "contracts/paths.h"
#include "contracts/suggested_command.h"
#include "httpserver/device_auth.h"
#include "machine/json_reporter.h"
#include "platform/network.h"
#include "platform/platform.h"

namespace apogee::commands {
namespace {

constexpr std::string_view kVerb = "devices";
constexpr std::string_view kCrockford = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
constexpr std::size_t kCodeLength = 10;
constexpr std::size_t kSecretLength = 26;
constexpr int kQuietZone = 2;
/// What `devices admin` takes (62g): on, then off.
constexpr std::array<std::string_view, 2> kAdminStates{"on", "off"};

[[noreturn]] void fail(const std::string& message) {
    say_note(kVerb, message);
    throw CLI::RuntimeError(kUserError);
}

std::filesystem::path config_path_for(const RootContext& context) {
    try {
        return harness::resolve_config_path(context.config_path);
    } catch (const std::exception& e) {
        fail(e.what());
    }
}

/// The config, or an empty one when there is none to read: a registry and
/// an identity stand beside the config's path whether or not it loads.
harness::Config config_or_empty(const std::filesystem::path& config_path) {
    try {
        return harness::load_config(config_path);
    } catch (const harness::ConfigError& e) {
        say_note(kVerb, e.what());
    }
    return {};
}

std::string pair_command() {
    return harness::render(harness::SuggestedCommand{.verbs = {"devices", "pair"}});
}

std::string column(std::string text, std::size_t width) {
    if (text.size() < width) {
        text.append(width - text.size(), ' ');
    }
    return text;
}

}  // namespace

std::string random_crockford(std::size_t count) {
    const std::string bytes = tls::random_bytes(count);
    std::string out;
    out.reserve(count);
    // 256 is a multiple of 32, so the low five bits of a byte are uniform.
    for (const char byte : bytes) {
        out += kCrockford[static_cast<unsigned char>(byte) & 0x1FU];
    }
    return out;
}

std::string new_pairing_code() {
    const std::string raw = random_crockford(kCodeLength);
    return raw.substr(0, kCodeLength / 2) + "-" + raw.substr(kCodeLength / 2);
}

std::string new_pairing_secret() {
    return random_crockford(kSecretLength);
}

std::string qr_payload(const PairingOffer& offer) {
    const nlohmann::json payload{{"apogee_pair", 1},
                                 {"addresses", offer.addresses},
                                 {"port", offer.port},
                                 {"pin", offer.pin},
                                 {"secret", offer.secret}};
    return payload.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

std::string render_qr(std::string_view text) {
    const qrcodegen::QrCode code =
        qrcodegen::QrCode::encodeText(std::string{text}.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
    const int size = code.getSize();
    // Light where there is no module, quiet zone included -- what a camera
    // reads on a dark terminal, as `qrencode -t UTF8` draws it.
    const auto light = [&](int x, int y) {
        if (x < 0 || y < 0 || x >= size || y >= size) {
            return true;
        }
        return !code.getModule(x, y);
    };
    std::string out;
    for (int y = -kQuietZone; y < size + kQuietZone; y += 2) {
        for (int x = -kQuietZone; x < size + kQuietZone; ++x) {
            const bool top = light(x, y);
            const bool bottom = y + 1 < size + kQuietZone ? light(x, y + 1) : false;
            if (top && bottom) {
                out += "█";
            } else if (top) {
                out += "▀";
            } else if (bottom) {
                out += "▄";
            } else {
                out += ' ';
            }
        }
        out += '\n';
    }
    return out;
}

std::string render_pairing(const PairingOffer& offer, bool draw_qr) {
    std::ostringstream out;
    out << "Pair a device with this server:\n\n";
    out << "  code     " << offer.code << "   (valid " << secrets::kPairingLifetime.count()
        << " minutes, one use)\n";
    out << "  address  " << (offer.addresses.empty() ? std::string{"none found -- give --address HOST"} : [&] {
        std::string joined;
        for (const std::string& address : offer.addresses) {
            joined += (joined.empty() ? "" : ", ") + address;
        }
        return joined;
    }()) << "\n";
    out << "  port     " << offer.port << "\n";
    out << "  pin      " << offer.pin << "\n";
    if (!offer.name.empty()) {
        out << "  name     " << offer.name << "\n";
    }
    if (draw_qr) {
        out << "\n" << render_qr(qr_payload(offer));
    }
    out << "\nOn the device, scan the code or type the address, port and code; when typed, "
           "check that the pin the device shows begins "
        << offer.pin.substr(0, std::min<std::size_t>(offer.pin.size(), 20)) << ".\n";
    return out.str();
}

nlohmann::json pairing_document(const PairingOffer& offer) {
    return {{"object", "device.pairing_offer"},
            {"code", offer.code},
            {"secret", offer.secret},
            {"addresses", offer.addresses},
            {"port", offer.port},
            {"pin", offer.pin},
            {"name", offer.name},
            {"expires_at", offer.expires_at},
            {"qr_payload", qr_payload(offer)}};
}

std::string render_device_list(const std::vector<secrets::DeviceView>& devices) {
    if (devices.empty()) {
        return "no paired devices -- '" + pair_command() + "' pairs one\n";
    }
    std::size_t name_width = 4;
    std::size_t kind_width = 4;
    for (const secrets::DeviceView& device : devices) {
        name_width = std::max(name_width, device.name.size());
        kind_width = std::max(kind_width, device.kind.size());
    }
    std::ostringstream out;
    out << column("NAME", name_width + 2) << column("KIND", kind_width + 2) << column("PAIRED", 22)
        << column("LAST SEEN", 22) << "ADMIN\n";
    for (const secrets::DeviceView& device : devices) {
        // The owner's mark (62g): an app has none to have.
        const std::string admin = device.is_app() ? "-" : (device.admin ? "yes" : "no");
        out << column(device.name, name_width + 2) << column(device.kind, kind_width + 2)
            << column(device.paired_at, 22) << column(device.last_seen, 22) << admin << "\n";
    }
    return out.str();
}

nlohmann::json devices_document(const std::vector<secrets::DeviceView>& devices) {
    nlohmann::json data = nlohmann::json::array();
    for (const secrets::DeviceView& device : devices) {
        data.push_back(httpserver::device_json(device));
    }
    return {{"object", "list"}, {"data", data}};
}

std::optional<SuppliedTls> supplied_tls(const harness::Config& config,
                                        std::string_view flag_certificate,
                                        std::string_view flag_key) {
    std::string certificate{flag_certificate};
    std::string key{flag_key};
    std::string where = "--tls-cert and --tls-key";
    if (certificate.empty() && key.empty()) {
        certificate = harness::expand_env(config.serve.tls_cert);
        key = harness::expand_env(config.serve.tls_key);
        where = "serve.tls_cert and serve.tls_key";
    }
    if (certificate.empty() && key.empty()) {
        return std::nullopt;
    }
    if (certificate.empty() || key.empty()) {
        throw std::invalid_argument(where + " go together -- give both, or neither");
    }
    return SuppliedTls{.certificate = certificate, .key = key};
}

std::optional<tls::Identity> server_identity(const std::filesystem::path& config_path,
                                             const std::optional<SuppliedTls>& supplied,
                                             bool create) {
    if (supplied.has_value()) {
        return tls::load_supplied(supplied->certificate, supplied->key);
    }
    if (create) {
        return tls::load_or_create_self_signed(config_path, platform::host_name());
    }
    return tls::load_self_signed(config_path);
}

std::string_view DevicesCommand::name() const noexcept {
    return "devices";
}

std::string_view DevicesCommand::summary() const noexcept {
    return "Pair, list, mark and revoke the devices the server admits";
}

std::string render_admin_mark(const secrets::AdminMark& mark, bool on) {
    const std::string& name = mark.device.name;
    const auto line = [&](bool to) {
        return harness::render(harness::SuggestedCommand{
            .verbs = {"devices", "admin", name, to ? std::string{"on"} : std::string{"off"}}});
    };
    std::ostringstream out;
    if (on) {
        out << (mark.changed ? "marked " + name : name + " is already marked")
            << ": it may now administer this server through the command door -- its settings, "
               "keys, MCP servers and providers, the paired devices and apps, and the owner's "
               "view of the server and its audit\n";
        out << "'" << line(false) << "' undoes it\n";
    } else {
        out << (mark.changed ? "unmarked " + name : name + " is not marked")
            << ": it may no longer administer this server -- from its next request, its "
               "administering commands are refused\n";
        out << "'" << line(true) << "' marks it again\n";
    }
    return out.str();
}

void DevicesCommand::bind(CLI::App& root, const RootContext& context) {
    CLI::App* cmd = root.add_subcommand(std::string{name()}, std::string{summary()});
    cmd->require_subcommand(1);

    // --- pair --------------------------------------------------------------
    struct PairFlags {
        std::string name;
        std::vector<std::string> addresses;
        int port = 8080;
        bool no_qr = false;
        bool json = false;
        bool print_token = false;
        std::string tls_cert;
        std::string tls_key;
    };

    auto pair_flags = std::make_shared<PairFlags>();
    CLI::App* pair = cmd->add_subcommand(
        "pair",
        "Begin pairing a device: print a one-time code, a QR code, the addresses, port and pin");
    pair->add_option("--name", pair_flags->name,
                     "The device's name, as list and revoke take it (default: the name the "
                     "device offers)");
    pair->add_option("--address", pair_flags->addresses,
                     "An address the device reaches this server at, in place of this machine's "
                     "own (a VPN name, a proxy); repeatable")
        ->type_name("HOST");
    pair->add_option("--port", pair_flags->port,
                     "The port serve listens on (default 8080, serve's own)");
    pair->add_flag("--no-qr", pair_flags->no_qr, "Print the code and the address lines only");
    pair->add_flag("--json", pair_flags->json,
                   "Print the offer as JSON, for a local front end over pipes");
    pair->add_flag("--print-token", pair_flags->print_token,
                   "Pair a script on this terminal: store a device under --name and print its "
                   "token once, with no code");
    pair->add_option("--tls-cert", pair_flags->tls_cert,
                     "The certificate serve presents, when not its self-signed one (with "
                     "--tls-key)")
        ->type_name(kPathValue);
    pair->add_option("--tls-key", pair_flags->tls_key,
                     "That certificate's private key, readable by its owner alone")
        ->type_name(kPathValue);
    pair->callback([&context, pair_flags]() {
        const std::filesystem::path config_path = config_path_for(context);
        secrets::DeviceRegistry registry{secrets::devices_path(config_path)};
        if (pair_flags->print_token) {
            if (pair_flags->name.empty()) {
                fail(
                    "--print-token needs --name: the token is the device's, and revoke takes "
                    "the name");
            }
            const std::string token = httpserver::mint_device_token();
            secrets::DeviceView device;
            try {
                device = registry.add(pair_flags->name, "script", token);
            } catch (const std::runtime_error& e) {
                fail(e.what());
            }
            say_note(kVerb, "paired '" + device.name +
                                "': its token follows, said once -- the server keeps only its "
                                "hash");
            std::cout << token << "\n";
            return;
        }
        if (pair_flags->port < 1 || pair_flags->port > 65535) {
            fail("--port must be between 1 and 65535");
        }
        const harness::Config config = config_or_empty(config_path);
        std::optional<tls::Identity> identity;
        try {
            identity = server_identity(
                config_path, supplied_tls(config, pair_flags->tls_cert, pair_flags->tls_key),
                /*create=*/true);
        } catch (const std::exception& e) {
            fail(e.what());
        }
        if (identity->generated) {
            say_note(kVerb, "made this server's TLS identity in " +
                                tls::tls_dir(config_path).string() +
                                " -- serve presents it, and devices pin it");
        }

        PairingOffer offer;
        offer.code = new_pairing_code();
        offer.secret = new_pairing_secret();
        offer.addresses =
            pair_flags->addresses.empty() ? platform::local_addresses() : pair_flags->addresses;
        offer.port = pair_flags->port;
        offer.pin = identity->pin;
        offer.name = secrets::clean_device_name(pair_flags->name);
        try {
            registry.begin_pairing(offer.code, offer.secret, offer.name);
        } catch (const std::runtime_error& e) {
            fail(e.what());
        }
        if (const std::optional<secrets::PendingView> pending = registry.pending()) {
            offer.expires_at = pending->expires_at;
        }
        if (pair_flags->json) {
            write_document(std::cout, pairing_document(offer));
            return;
        }
        const bool draw_qr =
            !pair_flags->no_qr && platform::is_terminal(platform::StandardStream::Out);
        std::cout << render_pairing(offer, draw_qr);
    });

    // --- list --------------------------------------------------------------
    auto list_json = std::make_shared<bool>(false);
    CLI::App* list =
        cmd->add_subcommand("list", "Show the paired devices: name, kind, paired, last seen");
    list->add_flag("--json", *list_json, "Print the list as JSON, as GET /v1/admin/devices does");
    list->callback([&context, list_json]() {
        const secrets::DeviceRegistry registry{secrets::devices_path(config_path_for(context))};
        const std::vector<secrets::DeviceView> devices = registry.list();
        if (const std::string warning = registry.warning(); !warning.empty()) {
            say_note(kVerb, warning);
        }
        if (*list_json) {
            write_document(std::cout, devices_document(devices));
            return;
        }
        std::cout << render_device_list(devices);
    });

    // --- admin (62g) ---------------------------------------------------------
    struct AdminFlags {
        std::string name;
        std::string state;
        bool json = false;
    };

    auto admin_flags = std::make_shared<AdminFlags>();
    CLI::App* admin = cmd->add_subcommand(
        "admin",
        "Mark (on) or unmark (off) a paired device as one that may administer this server "
        "through the command door; made here, at the server's Mac, never through a door");
    admin
        ->add_option("name", admin_flags->name,
                     "The device's name, as list shows it (case ignored)")
        ->type_name(kPairedDeviceValue)
        ->required();
    admin->add_option("state", admin_flags->state, "on marks it, off unmarks it")
        ->type_name(words_value(kAdminStates))
        ->required();
    admin->add_flag("--json", admin_flags->json,
                    "Print the device as JSON, as devices list --json does, with whether it "
                    "changed");
    admin->callback([&context, admin_flags]() {
        if (std::ranges::find(kAdminStates, admin_flags->state) == kAdminStates.end()) {
            fail("'" + admin_flags->state + "' is not on or off");
        }
        const bool on = admin_flags->state == kAdminStates.front();
        secrets::DeviceRegistry registry{secrets::devices_path(config_path_for(context))};
        const std::string wanted = secrets::clean_device_name(admin_flags->name);
        secrets::AdminMark mark;
        try {
            mark = registry.set_admin(wanted, on);
        } catch (const std::runtime_error& e) {
            fail(e.what());
        }
        if (!mark.found) {
            fail("no paired device named '" + wanted + "' -- '" +
                 harness::render(harness::SuggestedCommand{.verbs = {"devices", "list"}}) +
                 "' shows them");
        }
        if (mark.app) {
            fail("'" + mark.device.name +
                 "' is an app, and an app is never admin-capable: it is held to the scope '" +
                 harness::render(
                     harness::SuggestedCommand{.verbs = {"apps", "scope", mark.device.name}}) +
                 "' sets");
        }
        if (admin_flags->json) {
            nlohmann::json document = httpserver::device_json(mark.device);
            document["changed"] = mark.changed;
            write_document(std::cout, document);
            return;
        }
        std::cout << render_admin_mark(mark, on);
    });

    // --- revoke ------------------------------------------------------------
    auto revoke_name = std::make_shared<std::string>();
    CLI::App* revoke = cmd->add_subcommand(
        "revoke", "Revoke a paired device: its token opens nothing from its next request");
    revoke->add_option("name", *revoke_name, "The device's name, as list shows it (case ignored)")
        ->type_name(kDeviceValue)
        ->required();
    revoke->callback([&context, revoke_name]() {
        secrets::DeviceRegistry registry{secrets::devices_path(config_path_for(context))};
        const std::string wanted = secrets::clean_device_name(*revoke_name);
        secrets::RevokeResult revoked;
        try {
            revoked = registry.revoke_named(wanted);
        } catch (const std::runtime_error& e) {
            fail(e.what());
        }
        if (!revoked.removed) {
            fail("no paired device named '" + wanted + "' -- '" +
                 harness::render(harness::SuggestedCommand{.verbs = {"devices", "list"}}) +
                 "' shows them");
        }
        std::cout << "revoked " << wanted << " -- its token opens nothing from its next request\n";
        // A device takes the apps recorded on it (59f), and says which.
        if (!revoked.apps.empty()) {
            std::string named;
            for (const std::string& app : revoked.apps) {
                named += (named.empty() ? "" : ", ") + app;
            }
            std::cout << "revoked with it, the apps on " << wanted << ": " << named << "\n";
        }
    });
}

}  // namespace apogee::commands
