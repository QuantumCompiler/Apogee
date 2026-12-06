#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "agent/tool.h"
#include "audit/audit.h"
#include "httpserver/caller.h"

/// One served request's audit entry (62f), opened by the mux.
///
/// The mux decides whether a request is an act the audit records -- a
/// write on the admin plane, a refusal by any gate, a request on the
/// inference, harness or command plane -- and opens a `RequestAudit` with
/// its actor (the caller the gates resolved, by `CallerView`, and the
/// socket's peer), its door and its action (the method and route pattern,
/// never the query string). What the route learns as it runs reaches it the
/// way 62e's activity entry hears it -- the backend served, the session, the
/// usage, the status -- and a config change the route makes is absorbed into
/// it, so one request is one entry. It is written when the last holder lets
/// go: the mux for a plain response, the stream's body for a streamed one.
///
/// It carries names alone, as `audit::AuditEntry` does: a refusal by its
/// error's type, never its message.
namespace apogee::httpserver {

class RequestAudit {
public:
    /// `record` false keeps the entry as a sink for the route's config
    /// changes and permission decisions, and writes nothing of its own (an
    /// admin read).
    RequestAudit(audit::AuditEntry base, bool record);
    ~RequestAudit();
    RequestAudit(const RequestAudit&) = delete;
    RequestAudit& operator=(const RequestAudit&) = delete;
    RequestAudit(RequestAudit&&) = delete;
    RequestAudit& operator=(RequestAudit&&) = delete;

    void backend(std::string_view name);
    void session(std::string_view id);
    void tokens(std::int64_t prompt, std::int64_t completion, bool estimated);
    /// The response's status; the outcome is decided from it at the end
    /// unless the stream failed or was cancelled meanwhile.
    void status(int code);
    /// The error's type, read from the response's envelope.
    void reason(std::string_view type);
    void failed();
    void cancelled();
    /// A gate refused the request (`401`, `403`): it is recorded whatever
    /// its method, and with `peer` given (a `401`) its actor is `unknown` at
    /// that peer -- a credential the gate did not admit names nobody.
    void refused_by_gate(std::string_view peer);
    /// A name the route acted on beyond its `{id}`: the command door's
    /// classified verb words.
    void target(std::string_view name);
    /// A config change the route made: its key paths join the target and
    /// its allow-listed values the detail. The request is then recorded,
    /// whatever its method.
    void absorb(const audit::AuditEntry& change);

    /// The scope a recording made beneath this request reads.
    [[nodiscard]] audit::Scope scope(const std::shared_ptr<RequestAudit>& self) const;

    /// The entry as it stands (a test's read).
    [[nodiscard]] audit::AuditEntry entry() const;

    /// The actor and door, for an entry of its own made beneath it (a
    /// permission decision).
    [[nodiscard]] audit::Actor actor() const;
    [[nodiscard]] std::string door() const;

private:
    mutable std::mutex mutex_;
    audit::AuditEntry entry_;
    bool record_ = false;
    bool failed_ = false;
    bool cancelled_ = false;
};

/// The audit's actor for a caller the gates resolved: its kind and name, its
/// device for an app, and the socket's peer.
[[nodiscard]] audit::Actor actor_of(const CallerView& caller, std::string_view app_device = {});

/// `checker` with each decision on a served request recorded (62f): the
/// tool, `allow` or `deny`, and the authority -- `config` for a level or
/// host the config sets, `nobody` for an ask with no one to answer it --
/// never the target, the detail or a host. Null `request` records nothing.
[[nodiscard]] agent::PermissionChecker audited_permission(agent::PermissionChecker checker,
                                                          std::shared_ptr<RequestAudit> request);

}  // namespace apogee::httpserver
