#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

/// This machine's own network names (59a): the addresses a paired device
/// can reach it at, and the name its self-signed certificate carries.
///
/// Read-only OS calls -- `getifaddrs`, or `GetAdaptersAddresses` on Windows,
/// and the host name -- that open no socket of any kind: `devices pair` is an
/// ordinary command, and only `serve` owns a port.
namespace apogee::platform {

/// Every non-loopback, non-link-local address of an interface that is up,
/// IPv4 first and then IPv6, each written as `inet_ntop` writes it (an IPv6
/// address without brackets), deduplicated, in the OS's order. Empty when
/// the OS says nothing.
[[nodiscard]] std::vector<std::string> local_addresses();

/// This machine's host name as the OS reports it, or empty.
[[nodiscard]] std::string host_name();

/// An IPv4 address's four bytes, dotted.
[[nodiscard]] std::string format_ipv4(std::span<const std::uint8_t, 4> bytes);

/// An IPv6 address's sixteen bytes, RFC 5952's form: lower-case hex, leading
/// zeros dropped, the longest run of two or more zero groups (the first, on
/// a tie) written `::`.
[[nodiscard]] std::string format_ipv6(std::span<const std::uint8_t, 16> bytes);

/// Marks the listening socket `socket` (a POSIX descriptor, or a Windows
/// `SOCKET`) so a second listener on its address and port fails to bind
/// instead of sharing it (62d): `SO_REUSEADDR` alone on POSIX -- a restart
/// still rebinds past TIME_WAIT, but no `SO_REUSEPORT` -- and
/// `SO_EXCLUSIVEADDRUSE` on Windows, where `SO_REUSEADDR` would let another
/// process take the port. False when the OS refused the option. Called only
/// by `serve`'s listener, before it binds.
bool set_exclusive_address(std::intptr_t socket) noexcept;

/// Whether the last socket call on this thread failed because the address
/// is already in use (`EADDRINUSE`, `WSAEADDRINUSE`).
[[nodiscard]] bool last_error_address_in_use() noexcept;

}  // namespace apogee::platform
