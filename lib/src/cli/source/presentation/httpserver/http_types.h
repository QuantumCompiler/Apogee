#pragma once

#include <nlohmann/json.hpp>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "secrets/devices.h"

/// The transport-neutral request and response every handler speaks.
///
/// Everything under `httpserver/` except `serve.cpp` works in these terms, and
/// that split is load-bearing twice over. It is what makes the server
/// **testable without a socket**: the conformance suite hands a handler an
/// `HttpRequest` and reads the `HttpResponse` back, so a streaming turn can be
/// asserted frame by frame with no port, no thread pool and no timing. And it
/// is what keeps `listen()`/`accept()` in exactly one translation unit, which
/// the no-listen symbol check allow-lists by name -- every other file in this
/// package is as socket-free as the rest of the library.
namespace apogee::httpserver {

class ActivityEntry;
class RequestAudit;

struct HttpRequest {
    /// Upper-case, as received: `GET`, `POST`, `DELETE`.
    std::string method;
    /// The path alone; the query string is parsed into `query`.
    std::string path;
    std::map<std::string, std::string> query;
    /// Header names are lower-cased on the way in, so lookups need not guess.
    std::map<std::string, std::string> headers;
    std::string body;
    std::string remote_address;
    /// Who presented an Apogee token (59f): a paired device or app, as the
    /// mux's gate resolved it, or nullopt for an anonymous caller. Set by
    /// the mux alone, never read off the wire.
    std::optional<secrets::DeviceView> caller{};
    /// The activity table's entry for this request (62e), set by the mux
    /// alone when a table is mounted; null otherwise. A handler reports its
    /// backend, session, turn and tools to it, and a streamed body holds it.
    std::shared_ptr<ActivityEntry> activity{};
    /// The audit's entry for this request (62f), set by the mux alone: a
    /// route names what it acted on, and the handler what it served.
    std::shared_ptr<RequestAudit> audit{};

    [[nodiscard]] bool has_query(std::string_view key) const;
    /// The query value, or empty when absent.
    [[nodiscard]] std::string query_value(std::string_view key) const;
    /// A header by case-insensitive name, or empty when absent.
    [[nodiscard]] std::string header(std::string_view name) const;
};

/// Writes one piece of a streamed body. Returns false once the client is gone,
/// which is the handler's cue to stop generating.
using WriteFn = std::function<bool(std::string_view)>;

/// Produces a streamed body by calling `write` as pieces become available, and
/// returns when the stream is complete. The transport runs it on whatever
/// thread serves the connection; a test runs it inline and collects.
using StreamBody = std::function<void(const WriteFn& write)>;

struct HttpResponse {
    int status = 200;
    std::string content_type = "application/json";
    std::map<std::string, std::string> headers;
    std::string body;
    /// When set, the body is produced by streaming and `body` is ignored.
    StreamBody stream;

    [[nodiscard]] bool streamed() const noexcept {
        return static_cast<bool>(stream);
    }
};

/// The `type` a served error carries. OpenAI's vocabulary where it has a word,
/// Apogee's where it does not.
inline constexpr std::string_view kInvalidRequestError = "invalid_request_error";
inline constexpr std::string_view kNotFoundError = "not_found_error";
inline constexpr std::string_view kSessionNotFound = "session_not_found";
inline constexpr std::string_view kBackendUnavailable = "backend_unavailable";
/// A model call turned away by its lane's bound, or by memory that did not
/// come free in time (59c): `503`, try again.
inline constexpr std::string_view kServerBusy = "server_busy";
inline constexpr std::string_view kServerError = "server_error";
/// A member's metered call past their allowance (63c): `429`, with
/// `Retry-After` set to the seconds until the period resets.
inline constexpr std::string_view kAllowanceExhausted = "allowance_exhausted";

/// Whether `host` -- a bind host or a peer address -- can only be this machine:
/// `127.x.x.x`, `::1` (bracketed or not), `localhost`, and since 62g the
/// IPv4-mapped `::ffff:127.x.x.x` a dual-stack socket reports for a local
/// caller. Fail-closed: anything unrecognisable is not loopback.
[[nodiscard]] bool is_loopback_host(std::string_view host);

[[nodiscard]] HttpResponse json_response(int status, const nlohmann::json& body);

/// The OpenAI error envelope: `{"error":{"message":…,"type":…}}`. Every error
/// this server returns -- a bad body, an unknown model, a vanished session, a
/// provider failure -- takes this shape, because a stock client library
/// already knows how to read it and turn it into a typed exception.
[[nodiscard]] nlohmann::json error_body(std::string_view message, std::string_view type);

[[nodiscard]] HttpResponse error_response(int status, std::string_view message,
                                          std::string_view type = kInvalidRequestError);

/// A problem with a request, thrown from deep inside a handler and answered
/// in the OpenAI error shape at the top. Public so a route that borrows
/// another handler's resolution -- the admin plane asking the inference
/// plane which backends it serves -- can catch what it throws.
struct HttpError {
    int status = 400;
    std::string message;
    std::string type{kInvalidRequestError};
    /// Extra fields beside `message` and `type` -- the session id on a 404.
    nlohmann::json extra = nlohmann::json::object();
    /// Response headers beside the body -- `Retry-After` on a `429` (63c).
    std::map<std::string, std::string> headers{};
};

/// The error envelope for `error`, extras included.
[[nodiscard]] nlohmann::json error_json(const HttpError& error);

/// `error` as a response.
[[nodiscard]] HttpResponse to_response(const HttpError& error);

/// The `429 allowance_exhausted` a door answers for `error`: its words, the
/// backend and the reset day beside them, and `Retry-After`.
[[nodiscard]] HttpError allowance_error(std::string_view message, std::string_view backend,
                                        long long retry_after_seconds, std::string_view resets_on);

}  // namespace apogee::httpserver
