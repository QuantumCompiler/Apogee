#include "httpserver/served.h"

#include <chrono>
#include <exception>
#include <set>
#include <utility>

#include "contracts/config_edit.h"
#include "contracts/sha256.h"
#include "events/bus.h"
#include "harness/roles.h"
#include "logger/operational.h"
#include "operations/read_views.h"
#include "platform/platform.h"

namespace apogee::httpserver {
namespace {

constexpr std::string_view kTlsWhy =
    "the listener's TLS identity is read when serve starts -- stop and start serve";
constexpr std::string_view kListenerWhy =
    "the listener is set up when serve starts -- stop and start serve";
constexpr std::string_view kServeWhy =
    "serve reads how clients connect when it starts -- stop and start serve";

/// Whether the settable table marks `field` as shaping the listener (62c).
bool listener_field(std::string_view field) {
    for (const harness::SettableScalar& scalar : harness::settable_scalars()) {
        if (scalar.key == field) {
            return scalar.listener;
        }
    }
    return false;
}

std::string now_utc() {
    return platform::utc_time(std::chrono::system_clock::now(), "%Y-%m-%dT%H:%M:%SZ");
}

bool starts_with(std::string_view text, std::string_view prefix) {
    return text.substr(0, prefix.size()) == prefix;
}

bool ends_with(std::string_view text, std::string_view suffix) {
    return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}

std::string_view standing_word(FieldStanding standing) {
    switch (standing) {
        case FieldStanding::Restart:
            return "restart";
        case FieldStanding::HeldByFlag:
            return "held_by_flag";
        case FieldStanding::Applied:
            break;
    }
    return "unapplied";
}

nlohmann::json change_values(const harness::FieldChange& change, const char* from_key,
                             const char* to_key) {
    nlohmann::json out{{"field", change.field}, {from_key, change.from}, {to_key, change.to}};
    if (change.redacted) {
        out["redacted"] = true;
    }
    return out;
}

}  // namespace

std::vector<FieldState> classify(const std::vector<harness::FieldChange>& changes,
                                 const HeldFlags& held) {
    std::vector<FieldState> out;
    out.reserve(changes.size());
    for (const harness::FieldChange& change : changes) {
        FieldState state{.change = change};
        const std::string& field = change.field;
        if (field == "serve.tls_cert" || field == "serve.tls_key") {
            if (held.tls_files) {
                state.standing = FieldStanding::HeldByFlag;
                state.flag = field == "serve.tls_cert" ? "--tls-cert" : "--tls-key";
            } else {
                state.standing = FieldStanding::Restart;
                state.why = std::string{kTlsWhy};
            }
        } else if (starts_with(field, "serve.")) {
            // How clients connect (62c): read once, as serve starts.
            if (const auto flag = held.serve.find(field); flag != held.serve.end()) {
                state.standing = FieldStanding::HeldByFlag;
                state.flag = flag->second;
            } else {
                state.standing = FieldStanding::Restart;
                state.why = std::string{listener_field(field) ? kListenerWhy : kServeWhy};
            }
        } else if (field == "models.default" && held.model) {
            state.standing = FieldStanding::HeldByFlag;
            state.flag = "-m";
        } else if (field == "auto_rag" && held.rag) {
            state.standing = FieldStanding::HeldByFlag;
            state.flag = "--rag";
        } else if (held.ignore_timeout && starts_with(field, "backends.") &&
                   ends_with(field, ".idle_unload_seconds")) {
            state.standing = FieldStanding::HeldByFlag;
            state.flag = "--ignore-timeout";
        }
        out.push_back(std::move(state));
    }
    return out;
}

bool ReloadReport::any(FieldStanding standing) const noexcept {
    for (const FieldState& state : fields) {
        if (state.standing == standing) {
            return true;
        }
    }
    return false;
}

nlohmann::json to_json(const ReloadReport& report) {
    nlohmann::json applied = nlohmann::json::array();
    nlohmann::json restart = nlohmann::json::array();
    nlohmann::json held = nlohmann::json::array();
    for (const FieldState& state : report.fields) {
        switch (state.standing) {
            case FieldStanding::Applied:
                applied.push_back(change_values(state.change, "from", "to"));
                break;
            case FieldStanding::Restart: {
                nlohmann::json entry = change_values(state.change, "served", "on_disk");
                entry["why"] = state.why;
                restart.push_back(std::move(entry));
                break;
            }
            case FieldStanding::HeldByFlag:
                held.push_back({{"field", state.change.field}, {"flag", state.flag}});
                break;
        }
    }
    return nlohmann::json{
        {"reloaded", report.reloaded},
        {"trigger", report.trigger},
        {"at", report.at},
        {"applied", std::move(applied)},
        {"needs_restart", std::move(restart)},
        {"held_by_flag", std::move(held)},
        {"refused",
         report.refused.has_value() ? nlohmann::json{{"why", *report.refused}} : nlohmann::json()}};
}

nlohmann::json field_names(const ReloadReport& report) {
    nlohmann::json applied = nlohmann::json::array();
    nlohmann::json restart = nlohmann::json::array();
    nlohmann::json held = nlohmann::json::array();
    for (const FieldState& state : report.fields) {
        (state.standing == FieldStanding::Applied   ? applied
         : state.standing == FieldStanding::Restart ? restart
                                                    : held)
            .push_back(state.change.field);
    }
    return nlohmann::json{{"trigger", report.trigger},
                          {"applied", std::move(applied)},
                          {"needs_restart", std::move(restart)},
                          {"held_by_flag", std::move(held)},
                          {"refused", report.refused.has_value()}};
}

nlohmann::json served_view(const ServedSnapshot& snapshot) {
    const harness::Config& config =
        snapshot.engine != nullptr ? snapshot.engine->config() : snapshot.file;
    nlohmann::json backends = nlohmann::json::array();
    for (const std::string& name : snapshot.options.served) {
        nlohmann::json entry{{"name", name}, {"default", name == snapshot.options.default_backend}};
        if (const harness::BackendConfig* backend = config.find_backend(name)) {
            entry["type"] = std::string{harness::to_string(backend->type)};
            entry["model"] = !backend->model.empty() ? backend->model : backend->model_path;
            entry["api_key_set"] = !backend->api_key.empty();
        }
        backends.push_back(std::move(entry));
    }
    nlohmann::json levels = nlohmann::json::object();
    for (const auto& [tool, level] : config.permissions.levels) {
        levels[tool] = std::string{harness::to_string(level)};
    }
    nlohmann::json mcp = nlohmann::json::array();
    for (const ServedMcpServer& server : snapshot.mcp) {
        nlohmann::json entry{{"name", server.name},
                             {"enabled", server.enabled},
                             {"connected", server.connected},
                             {"tools", server.tools}};
        if (!server.error.empty()) {
            entry["error"] = server.error;
        }
        mcp.push_back(std::move(entry));
    }
    nlohmann::json unavailable = nlohmann::json::object();
    for (const auto& [name, reason] : snapshot.options.unavailable) {
        unavailable[name] = reason;
    }
    return nlohmann::json{
        {"snapshot", snapshot.id},
        {"backends", std::move(backends)},
        {"default", snapshot.options.default_backend},
        {"unavailable", std::move(unavailable)},
        {"roles",
         {{"default_embedding", operations::role_view(config, harness::ModelRole::Embedding)},
          {"default_extraction", operations::role_view(config, harness::ModelRole::Extraction)},
          {"default_vision", operations::role_view(config, harness::ModelRole::Vision)},
          {"default_transcription",
           operations::role_view(config, harness::ModelRole::Transcription)},
          {"default_utility", operations::role_view(config, harness::ModelRole::Utility)}}},
        {"suite", config.models.default_suite},
        {"permissions", std::move(levels)},
        {"allowed_hosts", config.tools.allowed_hosts},
        {"mcp_servers", std::move(mcp)},
        {"tools", snapshot.tools != nullptr ? snapshot.tools->size() : std::size_t{0}},
        {"rag", snapshot.options.rag_collection},
        {"flags", snapshot.flags}};
}

std::string_view DriftEntry::status() const noexcept {
    return standing_word(state.standing);
}

nlohmann::json to_json(const DriftEntry& entry) {
    nlohmann::json out = change_values(entry.state.change, "served", "on_disk");
    out["status"] = std::string{entry.status()};
    if (!entry.state.why.empty()) {
        out["why"] = entry.state.why;
    }
    if (!entry.state.flag.empty()) {
        out["flag"] = entry.state.flag;
    }
    return out;
}

SnapshotHolder::SnapshotHolder(std::shared_ptr<const ServedSnapshot> initial)
    : current_{std::move(initial)} {
    if (current_ != nullptr) {
        startup_file_ = current_->file;
    }
}

SnapshotHolder::SnapshotHolder(std::shared_ptr<const ServedSnapshot> initial,
                               std::filesystem::path config_path, Builder build, HeldFlags held)
    : current_{std::move(initial)},
      config_path_{std::move(config_path)},
      build_{std::move(build)},
      held_{held} {
    if (current_ != nullptr) {
        startup_file_ = current_->file;
    }
}

std::shared_ptr<const ServedSnapshot> SnapshotHolder::current() const {
    const std::lock_guard lock{mutex_};
    return current_;
}

std::optional<ReloadReport> SnapshotHolder::last() const {
    const std::lock_guard lock{mutex_};
    return last_;
}

void SnapshotHolder::on_reloaded(std::function<void(const ReloadReport&)> listener) {
    const std::lock_guard lock{mutex_};
    listener_ = std::move(listener);
}

ReloadReport SnapshotHolder::reload(std::string_view trigger) {
    const std::uint64_t ticket = ++asked_;
    std::unique_lock reloading{reload_mutex_};
    if (started_ >= ticket) {
        // A reload that started after this one was asked read the file as
        // it was then, this caller's write included: its report is ours.
        const std::lock_guard lock{mutex_};
        if (last_.has_value()) {
            return *last_;
        }
    }
    started_ = asked_.load();

    ReloadReport report;
    report.trigger = std::string{trigger};
    report.at = now_utc();
    const std::shared_ptr<const ServedSnapshot> previous = current();
    if (!build_ || previous == nullptr) {
        report.refused = "this server does not reload";
    } else {
        try {
            // Read as startup reads it, through the same loader.
            const harness::Config file = harness::load_config(config_path_);
            std::shared_ptr<const ServedSnapshot> next = build_(file, previous);
            if (next == nullptr) {
                throw ReloadRefused("the server could not be built from this file");
            }
            std::vector<harness::FieldChange> changes = harness::diff_configs(previous->file, file);
            // A field only a restart applies is measured from startup: a
            // reload never applies one, so it stays owed until a restart.
            for (const harness::FieldChange& owed : harness::diff_configs(startup_file_, file)) {
                if (owed.field.starts_with("serve.")) {
                    bool listed = false;
                    for (const harness::FieldChange& change : changes) {
                        listed = listed || change.field == owed.field;
                    }
                    if (!listed) {
                        changes.push_back(owed);
                    }
                }
            }
            report.fields = classify(changes, held_);
            report.reloaded = true;
            const std::lock_guard lock{mutex_};
            current_ = std::move(next);
        } catch (const std::exception& e) {
            report.reloaded = false;
            report.fields.clear();
            report.refused = e.what();
        }
    }

    std::function<void(const ReloadReport&)> listener;
    {
        const std::lock_guard lock{mutex_};
        last_ = report;
        listener = listener_;
    }
    // Names only, never a value: the bus and the log are read by more than
    // the owner.
    events::emit("server.reloaded", field_names(report));
    const nlohmann::json names = field_names(report);
    logger::log(report.refused.has_value() ? logger::Level::Warn : logger::Level::Info, "serve",
                report.refused.has_value()
                    ? "reload (" + report.trigger + ") refused: " + *report.refused
                    : "reloaded (" + report.trigger + "): applied " + names["applied"].dump() +
                          ", needs restart " + names["needs_restart"].dump() + ", held by flags " +
                          names["held_by_flag"].dump());
    if (listener) {
        listener(report);
    }
    return report;
}

std::vector<DriftEntry> SnapshotHolder::drift_against(const harness::Config& file) const {
    const std::shared_ptr<const ServedSnapshot> served = current();
    std::vector<DriftEntry> out;
    if (served == nullptr) {
        return out;
    }
    std::set<std::string, std::less<>> seen;
    for (FieldState& state : classify(harness::diff_configs(served->file, file), held_)) {
        seen.insert(state.change.field);
        out.push_back(DriftEntry{.state = std::move(state)});
    }
    for (FieldState& state : classify(harness::diff_configs(startup_file_, file), held_)) {
        // A field only a restart applies, or one a flag holds, is measured
        // from startup too: a reload never moves either, so the file's
        // value stays apart from what is served until a restart.
        if (state.standing != FieldStanding::Applied && !seen.contains(state.change.field)) {
            out.push_back(DriftEntry{.state = std::move(state)});
        }
    }
    return out;
}

std::vector<DriftEntry> SnapshotHolder::drift(std::string* error) const {
    if (config_path_.empty()) {
        return {};
    }
    try {
        return drift_against(harness::load_config(config_path_));
    } catch (const std::exception& e) {
        if (error != nullptr) {
            *error = e.what();
        }
        return {};
    }
}

nlohmann::json served_document(const SnapshotHolder& holder) {
    const std::shared_ptr<const ServedSnapshot> snapshot = holder.current();
    std::string error;
    nlohmann::json drift = nlohmann::json::array();
    for (const DriftEntry& entry : holder.drift(&error)) {
        drift.push_back(to_json(entry));
    }
    nlohmann::json out{{"object", "served"},
                       {"served", snapshot != nullptr ? served_view(*snapshot) : nlohmann::json()},
                       {"matches_file", error.empty() && drift.empty()},
                       {"drift", std::move(drift)}};
    if (!error.empty()) {
        out["file_error"] = error;
    }
    if (const std::optional<ReloadReport> last = holder.last()) {
        out["last_reload"] = to_json(*last);
    }
    return out;
}

std::string snapshot_id(std::string_view text) {
    return models::sha256_hex(text).substr(0, 16);
}

}  // namespace apogee::httpserver
