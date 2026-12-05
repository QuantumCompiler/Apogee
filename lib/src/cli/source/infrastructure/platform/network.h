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

}  // namespace apogee::platform
