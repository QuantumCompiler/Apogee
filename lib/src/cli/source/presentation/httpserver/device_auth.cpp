#include "httpserver/device_auth.h"

#include <nlohmann/json.hpp>

#include <cctype>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <utility>

#include "contracts/suggested_command.h"
#include "httpserver/admin_auth.h"
#include "scope/scope.h"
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

namespace {

std::string mint_token(std::string_view prefix) {
    const std::string bytes = tls::random_bytes(32);
    std::ostringstream out;
    out << prefix << std::hex << std::setfill('0');
    for (const char byte : bytes) {
        out << std::setw(2) << static_cast<unsigned>(static_cast<unsigned char>(byte));
    }
    return out.str();
}

}  // namespace

std::string mint_device_token() {
    return mint_token(secrets::kDeviceTokenPrefix);
}

std::string mint_app_token() {
    return mint_token(secrets::kAppTokenPrefix);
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

std::optional<secrets::DeviceView> bind_person(secrets::DeviceView row,
                                               const secrets::PeopleRegistry* people) {
    if (row.person.empty()) {
        // The owner's: as 59a and 59f left it, no narrowing.
        row.person_name =
            people == nullptr ? std::string{secrets::kOwnerShown} : people->owner_name();
        return row;
    }
    const std::optional<secrets::Person> person =
        people == nullptr ? std::nullopt : people->by_id(row.person);
    if (!person.has_value()) {
        return std::nullopt;  // an unknown person fails closed
    }
    row.person_name = person->name;
    row.keeps = person->keeps;
    row.allowance = person->allowance;
    // What the person may route to (63c): their access and their cloud
    // grant's metered backends, which the meter holds to the limit.
    const secrets::AppScope usable = scope::usable_access(person->access, person->allowance);
    row.scope =
        row.is_app() ? scope::compose(usable, row.scope.value_or(secrets::AppScope{})) : usable;
    return row;
}

DeviceGate::DeviceGate(secrets::DeviceRegistry& registry, std::string pin,
                       const secrets::PeopleRegistry* people)
    : registry_{&registry}, pin_{std::move(pin)}, people_{people} {}

std::optional<secrets::DeviceView> DeviceGate::admit(const HttpRequest& request) const {
    // Header-only: the query is never read, so a token there opens nothing.
    const std::string token = bearer_of(request);
    if (token.empty()) {
        return std::nullopt;
    }
    std::optional<secrets::DeviceView> row = registry_->authenticate(token);
    if (!row.has_value()) {
        return std::nullopt;
    }
    return bind_person(std::move(*row), people_);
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
    secrets::RedeemOffer offer{.name = text_field(body, "name"), .kind = text_field(body, "kind")};
    // An app may say what it would like (59f): recorded beside the scope the
    // person approved, never applied.
    if (const auto asked = body.find("requested_scope");
        asked != body.end() && asked->is_object()) {
        offer.requested = secrets::app_scope_from_json(*asked);
    }
    secrets::RedeemResult result;
    try {
        result = registry_->redeem(
            [&](std::string_view verifier) {
                return constant_time_equal(tls::hmac_sha256_hex(verifier, pin_), proof);
            },
            offer, [](bool app) { return app ? mint_app_token() : mint_device_token(); });
    } catch (const std::runtime_error& e) {
        return error_response(500, e.what(), kServerError);
    }
    if (!result.paired) {
        return error_response(401, "pairing refused: " + result.refusal, kAuthenticationError);
    }
    nlohmann::json out = device_json(result.device);
    out["object"] = result.device.is_app() ? "app.pairing" : "device.pairing";
    // The one time the token is said: this response, to the caller that
    // proved the code. Only its hash is kept.
    out["token"] = result.token;
    out["pin"] = pin_;
    HttpResponse response = json_response(200, out);
    response.headers["Cache-Control"] = "no-store";
    return response;
}

HttpResponse DeviceGate::own_view(const secrets::DeviceView& device) {
    nlohmann::json out = device_json(device);
    // A member's credential (63a), additive: what the person's access lets
    // it use (an app's `scope` is already composed within it), and whether
    // anything of theirs is kept.
    if (!device.person.empty()) {
        if (!device.is_app()) {
            out["access"] = secrets::app_scope_to_json(device.scope.value_or(secrets::AppScope{}));
        }
        out["keeps"] = device.keeps;
    }
    return json_response(200, out);
}

}  // namespace apogee::httpserver
