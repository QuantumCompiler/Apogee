#include "httpserver/device_auth.h"

#include <nlohmann/json.hpp>

#include <cctype>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <utility>

#include "contracts/suggested_command.h"
#include "httpserver/admin_auth.h"
#include "tls/identity.h"

namespace apogee::httpserver {
namespace {

constexpr std::string_view kAuthenticationError = "authentication_error";
constexpr std::size_t kProofHexLength = 64;

std::string lower(std::string_view text) {
    std::string out{text};
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

std::string text_field(const nlohmann::json& body, std::string_view key) {
    const auto it = body.find(key);
    return it != body.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

}  // namespace

bool is_harness_path(std::string_view path) noexcept {
    return path == kHarnessPrefix || path.starts_with("/v1/harness/");
}

std::string pairing_proof(std::string_view code, std::string_view pin) {
    return tls::hmac_sha256_hex(secrets::pairing_verifier(code), pin);
}

std::string mint_device_token() {
    const std::string bytes = tls::random_bytes(32);
    std::ostringstream out;
    out << secrets::kDeviceTokenPrefix << std::hex << std::setfill('0');
    for (const char byte : bytes) {
        out << std::setw(2) << static_cast<unsigned>(static_cast<unsigned char>(byte));
    }
    return out.str();
}

HttpResponse device_unauthorized_response() {
    HttpResponse response = error_response(
        401,
        "a paired device is required -- send Authorization: Bearer <device token>; pair one with "
        "'" +
            harness::printed_program() + " devices pair' on the server",
        kAuthenticationError);
    response.headers["WWW-Authenticate"] = "Bearer realm=\"apogee-harness\"";
    return response;
}

nlohmann::json device_json(const secrets::DeviceView& device) {
    return {{"object", "device"},
            {"name", device.name},
            {"kind", device.kind},
            {"paired_at", device.paired_at},
            {"last_seen", device.last_seen}};
}

DeviceGate::DeviceGate(secrets::DeviceRegistry& registry, std::string pin)
    : registry_{&registry}, pin_{std::move(pin)} {}

std::optional<secrets::DeviceView> DeviceGate::admit(const HttpRequest& request) const {
    // Header-only: the query is never read, so a token there opens nothing.
    const std::string token = bearer_of(request);
    if (token.empty()) {
        return std::nullopt;
    }
    return registry_->authenticate(token);
}

HttpResponse DeviceGate::pair(const HttpRequest& request) const {
    const nlohmann::json body = nlohmann::json::parse(request.body, nullptr, false);
    if (body.is_discarded() || !body.is_object()) {
        return error_response(400, "the body must be a JSON object: {\"proof\": \"<hex>\"}");
    }
    const std::string proof = lower(text_field(body, "proof"));
    if (proof.size() != kProofHexLength) {
        return error_response(400,
                              "'proof' must be 64 hex characters: HMAC-SHA256 of the pin under "
                              "the code's verifier");
    }
    if (pin_.empty()) {
        return error_response(409, "this server has no TLS identity to bind a pairing to -- run '" +
                                       harness::printed_program() +
                                       " devices pair' on the server, which makes one");
    }
    const std::string token = mint_device_token();
    secrets::RedeemResult result;
    try {
        result = registry_->redeem(
            [&](std::string_view verifier) {
                return constant_time_equal(tls::hmac_sha256_hex(verifier, pin_), proof);
            },
            text_field(body, "name"), text_field(body, "kind"), token);
    } catch (const std::runtime_error& e) {
        return error_response(500, e.what(), kServerError);
    }
    if (!result.paired) {
        return error_response(401, "pairing refused: " + result.refusal, kAuthenticationError);
    }
    nlohmann::json out = device_json(result.device);
    out["object"] = "device.pairing";
    // The one time the token is said: this response, to the caller that
    // proved the code. Only its hash is kept.
    out["token"] = token;
    out["pin"] = pin_;
    HttpResponse response = json_response(200, out);
    response.headers["Cache-Control"] = "no-store";
    return response;
}

HttpResponse DeviceGate::own_view(const secrets::DeviceView& device) {
    return json_response(200, device_json(device));
}

}  // namespace apogee::httpserver
