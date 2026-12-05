#pragma once

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

/// A JSON Schema check over the subset `machine_schema()` writes (59g):
/// `$ref` into `#/$defs/`, `type` (a name or a list of names), `const`,
/// `required`, `properties` and `items`. Enough to hold a document to its
/// `$defs` entry in a unit test, where no validator library is linked;
/// `cli.machine_schema_conformance` checks the whole schema with a real
/// draft-2020-12 validator when Python has one.
namespace apogee::testing {

namespace detail {

inline bool is_type(const nlohmann::json& value, const std::string& type) {
    if (type == "object") {
        return value.is_object();
    }
    if (type == "array") {
        return value.is_array();
    }
    if (type == "string") {
        return value.is_string();
    }
    if (type == "boolean") {
        return value.is_boolean();
    }
    if (type == "integer") {
        return value.is_number_integer();
    }
    if (type == "number") {
        return value.is_number();
    }
    if (type == "null") {
        return value.is_null();
    }
    return false;
}

inline void violations(const nlohmann::json& root, const nlohmann::json& schema,
                       const nlohmann::json& value, const std::string& where,
                       std::vector<std::string>& out) {
    if (schema.contains("$ref")) {
        const std::string ref = schema.at("$ref").get<std::string>();
        const std::string prefix = "#/$defs/";
        if (!ref.starts_with(prefix) || !root.at("$defs").contains(ref.substr(prefix.size()))) {
            out.push_back(where + ": unresolvable $ref " + ref);
            return;
        }
        violations(root, root.at("$defs").at(ref.substr(prefix.size())), value, where, out);
    }
    if (schema.contains("type")) {
        const nlohmann::json& type = schema.at("type");
        bool matched = false;
        if (type.is_string()) {
            matched = is_type(value, type.get<std::string>());
        } else {
            for (const nlohmann::json& one : type) {
                matched = matched || is_type(value, one.get<std::string>());
            }
        }
        if (!matched) {
            out.push_back(where + ": expected " + type.dump() + ", got " + value.dump());
            return;
        }
    }
    if (schema.contains("const") && schema.at("const") != value) {
        out.push_back(where + ": expected " + schema.at("const").dump());
    }
    if (value.is_object()) {
        if (schema.contains("required")) {
            for (const nlohmann::json& key : schema.at("required")) {
                if (!value.contains(key.get<std::string>())) {
                    out.push_back(where + ": missing " + key.get<std::string>());
                }
            }
        }
        if (schema.contains("properties")) {
            for (const auto& [key, sub] : schema.at("properties").items()) {
                if (value.contains(key)) {
                    violations(root, sub, value.at(key), where + "." + key, out);
                }
            }
        }
    }
    if (value.is_array() && schema.contains("items")) {
        for (std::size_t i = 0; i < value.size(); ++i) {
            violations(root, schema.at("items"), value.at(i), where + "[" + std::to_string(i) + "]",
                       out);
        }
    }
}

}  // namespace detail

/// What keeps `value` from validating against `root`'s `$defs/<def>`, one
/// line each; empty when it validates.
inline std::vector<std::string> schema_violations(const nlohmann::json& root,
                                                  const std::string& def,
                                                  const nlohmann::json& value) {
    std::vector<std::string> out;
    if (!root.contains("$defs") || !root.at("$defs").contains(def)) {
        out.push_back("no $defs/" + def);
        return out;
    }
    detail::violations(root, root.at("$defs").at(def), value, def, out);
    return out;
}

}  // namespace apogee::testing
