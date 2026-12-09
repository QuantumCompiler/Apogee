#include "httpserver/admin_usage.h"

#include <string>

#include "contracts/config.h"
#include "contracts/layout.h"
#include "operations/usage_view.h"
#include "secrets/people.h"
#include "usage/ledger.h"

namespace apogee::httpserver {
namespace {

constexpr std::string_view kForbidden = "forbidden";

std::string currency_of(const std::filesystem::path& config_path) {
    try {
        return harness::load_config(config_path).usage.currency;
    } catch (const std::exception&) {
        return harness::UsageConfig{}.currency;
    }
}

operations::UsageQuery query_of(const HttpRequest& request) {
    operations::UsageQuery query;
    if (std::string person = request.query_value("person"); !person.empty()) {
        query.person = std::move(person);
    }
    if (std::string period = request.query_value("period"); !period.empty()) {
        query.period = std::move(period);
    }
    query.since = request.query_value("since");
    query.by = request.query_value("by");
    return query;
}

HttpResponse answer(const operations::UsageQuery& query, const std::filesystem::path& config_path) {
    const usage::Ledger ledger{harness::usage_dir()};
    const secrets::PeopleRegistry people{secrets::people_path(config_path)};
    std::string error;
    const nlohmann::json document =
        operations::usage_document(ledger, people, query, currency_of(config_path), error);
    if (!error.empty()) {
        return error_response(
            query.person != "all" && error.starts_with("no person") ? 404 : 400, error,
            error.starts_with("no person") ? kNotFoundError : kInvalidRequestError);
    }
    return json_response(200, document);
}

}  // namespace

HttpResponse admin_usage(const HttpRequest& request, const std::filesystem::path& config_path) {
    return answer(query_of(request), config_path);
}

HttpResponse harness_usage(const HttpRequest& request, const secrets::DeviceView& caller,
                           const std::filesystem::path& config_path) {
    operations::UsageQuery query = query_of(request);
    // Their own row alone: the owner's devices read the owner's, a
    // member's theirs. Naming anyone else is refused, never answered.
    const secrets::PeopleRegistry people{secrets::people_path(config_path)};
    std::string own = std::string{secrets::kOwnerWord};
    if (!caller.person.empty()) {
        own.clear();
        for (const secrets::Person& person : people.list()) {
            if (person.id == caller.person) {
                own = person.name;
            }
        }
        if (own.empty()) {
            return error_response(403, "this credential's person is not on this server",
                                  kForbidden);
        }
    }
    const std::string asked = request.query_value("person");
    if (!asked.empty()) {
        const bool self =
            caller.person.empty()
                ? secrets::is_owner_word(asked) ||
                      secrets::clean_person_name(asked) == people.owner_name()
                : people.by_name(asked).has_value() && people.by_name(asked)->id == caller.person;
        if (!self) {
            return error_response(403,
                                  "a paired caller reads its own person's usage alone -- the "
                                  "owner reads everyone's with 'usage --person all' on the "
                                  "server",
                                  kForbidden);
        }
    }
    query.person = own;
    return answer(query, config_path);
}

}  // namespace apogee::httpserver
