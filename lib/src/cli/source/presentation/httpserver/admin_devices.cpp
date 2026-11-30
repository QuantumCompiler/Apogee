#include "httpserver/admin_devices.h"

#include <nlohmann/json.hpp>

#include <stdexcept>
#include <string>

#include "httpserver/device_auth.h"

namespace apogee::httpserver {

HttpResponse admin_list_devices(const secrets::DeviceRegistry& registry) {
    nlohmann::json data = nlohmann::json::array();
    for (const secrets::DeviceView& device : registry.list()) {
        data.push_back(device_json(device));
    }
    nlohmann::json body{{"object", "list"}, {"data", data}};
    if (const std::string warning = registry.warning(); !warning.empty()) {
        body["warning"] = warning;
    }
    return json_response(200, body);
}

HttpResponse admin_revoke_device(secrets::DeviceRegistry& registry, const HttpRequest& request) {
    const nlohmann::json body = nlohmann::json::parse(request.body, nullptr, false);
    const auto name = body.is_object() ? body.find("name") : body.end();
    if (body.is_discarded() || !body.is_object() || name == body.end() || !name->is_string() ||
        name->get<std::string>().empty()) {
        return error_response(400, "the body must name the device: {\"name\": \"…\"}");
    }
    const std::string wanted = secrets::clean_device_name(name->get<std::string>());
    bool removed = false;
    try {
        removed = registry.revoke(wanted);
    } catch (const std::runtime_error& e) {
        return error_response(500, e.what(), kServerError);
    }
    if (!removed) {
        return error_response(404, "no paired device named '" + wanted + "'", kNotFoundError);
    }
    return json_response(200, {{"object", "device.revoked"}, {"name", wanted}});
}

}  // namespace apogee::httpserver
