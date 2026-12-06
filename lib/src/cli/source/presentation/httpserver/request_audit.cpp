#include "httpserver/request_audit.h"

#include <algorithm>
#include <utility>

namespace apogee::httpserver {

RequestAudit::RequestAudit(audit::AuditEntry base, bool record)
    : entry_{std::move(base)}, record_{record} {}

RequestAudit::~RequestAudit() {
    try {
        audit::AuditEntry entry;
        {
            const std::lock_guard lock{mutex_};
            if (!record_) {
                return;
            }
            entry = entry_;
            const int code = entry.status.value_or(0);
            if (cancelled_) {
                entry.outcome = std::string{audit::kError};
                entry.reason = "cancelled";
            } else if (failed_) {
                entry.outcome = std::string{audit::kError};
                if (entry.reason.empty()) {
                    entry.reason = "server_error";
                }
            } else if (code == 401 || code == 403) {
                entry.outcome = std::string{audit::kRefused};
            } else if (code >= 400) {
                entry.outcome = std::string{audit::kError};
            } else {
                entry.outcome = std::string{audit::kOk};
            }
        }
        audit::record(std::move(entry));
    } catch (...) {  // NOLINT(bugprone-empty-catch): recording never fails the request
    }
}

void RequestAudit::backend(std::string_view name) {
    const std::lock_guard lock{mutex_};
    entry_.backend = name;
}

void RequestAudit::session(std::string_view id) {
    const std::lock_guard lock{mutex_};
    entry_.session = id;
}

void RequestAudit::tokens(std::int64_t prompt, std::int64_t completion, bool estimated) {
    const std::lock_guard lock{mutex_};
    audit::Tokens& tokens = entry_.tokens.has_value() ? *entry_.tokens : entry_.tokens.emplace();
    tokens.prompt += prompt;
    tokens.completion += completion;
    tokens.estimated = tokens.estimated || estimated;
}

void RequestAudit::status(int code) {
    const std::lock_guard lock{mutex_};
    entry_.status = code;
}

void RequestAudit::reason(std::string_view type) {
    const std::lock_guard lock{mutex_};
    entry_.reason = type;
}

void RequestAudit::failed() {
    const std::lock_guard lock{mutex_};
    failed_ = true;
}

void RequestAudit::cancelled() {
    const std::lock_guard lock{mutex_};
    cancelled_ = true;
}

void RequestAudit::refused_by_gate(std::string_view peer) {
    const std::lock_guard lock{mutex_};
    record_ = true;
    if (!peer.empty()) {
        entry_.actor =
            audit::Actor{.kind = std::string{audit::kUnknown}, .peer = std::string{peer}};
    }
}

void RequestAudit::target(std::string_view name) {
    const std::lock_guard lock{mutex_};
    if (!name.empty() && std::ranges::find(entry_.target, name) == entry_.target.end()) {
        entry_.target.emplace_back(name);
    }
}

void RequestAudit::absorb(const audit::AuditEntry& change) {
    const std::lock_guard lock{mutex_};
    for (const std::string& path : change.target) {
        if (std::ranges::find(entry_.target, path) == entry_.target.end()) {
            entry_.target.push_back(path);
        }
    }
    for (const auto& [key, value] : change.detail) {
        entry_.detail[key] = value;
    }
    if (change.outcome == audit::kError && entry_.reason.empty()) {
        entry_.reason = change.reason;
    }
    record_ = true;
}

audit::Scope RequestAudit::scope(const std::shared_ptr<RequestAudit>& self) const {
    const std::lock_guard lock{mutex_};
    return audit::Scope{.actor = entry_.actor,
                        .door = entry_.door,
                        .action = entry_.action,
                        .absorb = [self](const audit::AuditEntry& change) {
                            if (self != nullptr) {
                                self->absorb(change);
                            }
                        }};
}

audit::AuditEntry RequestAudit::entry() const {
    const std::lock_guard lock{mutex_};
    return entry_;
}

audit::Actor RequestAudit::actor() const {
    const std::lock_guard lock{mutex_};
    return entry_.actor;
}

std::string RequestAudit::door() const {
    const std::lock_guard lock{mutex_};
    return entry_.door;
}

audit::Actor actor_of(const CallerView& caller, std::string_view app_device) {
    audit::Actor actor;
    actor.kind = caller.kind.empty() ? std::string{audit::kAnonymous} : caller.kind;
    actor.name = caller.name;
    if (caller.kind == kCallerApp) {
        actor.device = app_device;
    }
    actor.peer = caller.address;
    actor.person = caller.person;
    actor.person_name = caller.person_name;
    return actor;
}

agent::PermissionChecker audited_permission(agent::PermissionChecker checker,
                                            std::shared_ptr<RequestAudit> request) {
    if (request == nullptr) {
        return checker;
    }
    // No checker is an ask, as dispatch reads one: still a decision, and
    // still recorded.
    return [checker = std::move(checker),
            request = std::move(request)](const agent::GateRequest& gate) {
        const agent::Permission decided = checker ? checker(gate) : agent::Permission::Ask;
        audit::AuditEntry entry;
        entry.actor = request->actor();
        entry.door = request->door();
        entry.action = "permission";
        entry.target = {std::string{gate.tool}};
        // An ask on a served request has no one to answer it: it denies.
        entry.detail["decision"] = decided == agent::Permission::Allow ? "allow" : "deny";
        entry.detail["authority"] = decided == agent::Permission::Ask ? "nobody" : "config";
        entry.outcome = decided == agent::Permission::Allow ? std::string{audit::kOk}
                                                            : std::string{audit::kRefused};
        entry.reason = decided == agent::Permission::Allow ? std::string{} : "permission_denied";
        audit::record(std::move(entry));
        return decided;
    };
}

}  // namespace apogee::httpserver
