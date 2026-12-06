#include "httpserver/caller.h"

namespace apogee::httpserver {

CallerView caller_view(const std::optional<secrets::DeviceView>& credential,
                       std::string_view address) {
    if (!credential.has_value()) {
        return CallerView{.kind = std::string{kCallerAnonymous}, .address = std::string{address}};
    }
    return CallerView{
        .kind = std::string{credential->is_app() ? kCallerApp : kCallerDevice},
        .name = credential->name,
        .address = std::string{address},
    };
}

CallerView admin_caller(std::string_view address) {
    return CallerView{.kind = std::string{kCallerAdmin}, .address = std::string{address}};
}

nlohmann::json caller_json(const CallerView& caller) {
    return nlohmann::json{
        {"kind", caller.kind},
        {"name", caller.name.empty() ? nlohmann::json() : nlohmann::json(caller.name)},
        {"address", caller.address.empty() ? nlohmann::json() : nlohmann::json(caller.address)}};
}

std::string caller_key(const CallerView& caller) {
    if (caller.kind == kCallerAdmin) {
        return std::string{kCallerAdmin};
    }
    if (caller.kind == kCallerAnonymous) {
        return std::string{kCallerAnonymous} + ":" + caller.address;
    }
    return caller.kind + ":" + caller.name;
}

}  // namespace apogee::httpserver
