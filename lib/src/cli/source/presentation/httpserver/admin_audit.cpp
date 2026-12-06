#include "httpserver/admin_audit.h"

#include "contracts/config.h"
#include "contracts/layout.h"

namespace apogee::httpserver {

std::filesystem::path audit_directory() {
    if (std::filesystem::path open = audit::directory(); !open.empty()) {
        return open;
    }
    return harness::audit_dir();
}

int configured_keep_days(const std::filesystem::path& config_path) {
    try {
        return harness::load_config(config_path).audit.keep_days;
    } catch (const std::exception&) {
        return harness::kAuditKeepDaysDefault;
    }
}

std::optional<nlohmann::json> audit_document(const std::filesystem::path& dir, int keep_days,
                                             const audit::FilterWords& words,
                                             std::chrono::system_clock::time_point now,
                                             std::string& error) {
    const std::optional<audit::Filter> filter = audit::make_filter(words, now, error);
    if (!filter.has_value()) {
        return std::nullopt;
    }
    return audit::document(audit::read(dir, *filter), keep_days);
}

HttpResponse admin_audit(const HttpRequest& request, const std::filesystem::path& config_path) {
    const audit::FilterWords words{.since = request.query_value("since"),
                                   .until = request.query_value("until"),
                                   .actor = request.query_value("actor"),
                                   .door = request.query_value("door"),
                                   .action = request.query_value("action"),
                                   .target = request.query_value("target"),
                                   .outcome = request.query_value("outcome"),
                                   .limit = request.query_value("limit")};
    std::string error;
    const std::optional<nlohmann::json> document =
        audit_document(audit_directory(), configured_keep_days(config_path), words,
                       std::chrono::system_clock::now(), error);
    if (!document.has_value()) {
        return error_response(400, error);
    }
    return json_response(200, *document);
}

}  // namespace apogee::httpserver
