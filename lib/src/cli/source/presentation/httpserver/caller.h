#pragma once

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <string_view>

#include "secrets/devices.h"

/// Who made a request to `serve` (62e): the credential the gates resolved
/// it to, and the socket's own peer.
///
/// A `CallerView` is a view in the sense of the secrets rule: it has no
/// field that can hold a token, a hash or a pairing code, so nothing that
/// serializes it -- the activity table, an event's `caller`, 62f's audit
/// actor -- can carry one. It is built only from what a gate already
/// decided: 59a's and 59f's resolved credential, or the admin gate's pass.
/// The address is `HttpRequest::remote_address`, never a header a client
/// can set, so behind the operator's own proxy every remote caller shows
/// the proxy's address.
namespace apogee::httpserver {

inline constexpr std::string_view kCallerDevice = "device";
inline constexpr std::string_view kCallerApp = "app";
inline constexpr std::string_view kCallerAdmin = "admin";
inline constexpr std::string_view kCallerAnonymous = "anonymous";

struct CallerView {
    /// `device`, `app`, `admin` or `anonymous`.
    std::string kind{};
    /// The credential's registry name for a device or an app; empty for the
    /// admin token and an anonymous caller.
    std::string name{};
    /// The credential's person (63a): a member's id (`p_…`), or `owner` for
    /// the owner's devices, apps and the admin token; empty for an anonymous
    /// caller.
    std::string person{};
    /// The person's name at that moment; empty when unknown.
    std::string person_name{};
    /// The socket's peer address; empty where the transport gives none.
    std::string address{};

    [[nodiscard]] bool empty() const noexcept {
        return kind.empty();
    }
};

/// The caller a request resolved to on the inference or harness plane: a
/// paired device or app (59a, 59f), else anonymous at `address`.
[[nodiscard]] CallerView caller_view(const std::optional<secrets::DeviceView>& credential,
                                     std::string_view address);

/// The admin token's holder at `address`.
[[nodiscard]] CallerView admin_caller(std::string_view address);

/// `{"kind", "name", "address", "person"}`: `name` null for the admin token
/// and an anonymous caller, `address` null where there is none, `person`
/// `{"id", "name"}` or null for an anonymous caller (63a).
[[nodiscard]] nlohmann::json caller_json(const CallerView& caller);

/// The activity table's row key: `device:<name>`, `app:<name>`, `admin`, or
/// `anonymous:<address>`.
[[nodiscard]] std::string caller_key(const CallerView& caller);

}  // namespace apogee::httpserver
