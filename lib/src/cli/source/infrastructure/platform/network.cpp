#include "platform/network.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
// After winsock2.h: the adapter walk.
#include <iphlpapi.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace apogee::platform {
namespace {

bool ipv4_reachable(const std::array<std::uint8_t, 4>& bytes) noexcept {
    // Loopback (127/8), link-local (169.254/16) and the unspecified address
    // are no address another device reaches this one at.
    if (bytes[0] == 127 || bytes[0] == 0) {
        return false;
    }
    return !(bytes[0] == 169 && bytes[1] == 254);
}

bool ipv6_reachable(const std::array<std::uint8_t, 16>& bytes) noexcept {
    const bool all_zero =
        std::all_of(bytes.begin(), bytes.begin() + 15, [](std::uint8_t byte) { return byte == 0; });
    if (all_zero && (bytes[15] == 0 || bytes[15] == 1)) {
        return false;  // :: and ::1
    }
    // fe80::/10, link-local: it needs a zone to mean anything.
    return !(bytes[0] == 0xfe && (bytes[1] & 0xc0) == 0x80);
}

void add_unique(std::vector<std::string>& out, std::string address) {
    if (std::find(out.begin(), out.end(), address) == out.end()) {
        out.push_back(std::move(address));
    }
}

}  // namespace

std::string format_ipv4(std::span<const std::uint8_t, 4> bytes) {
    std::string out;
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        out += i == 0 ? "" : ".";
        out += std::to_string(static_cast<unsigned>(bytes[i]));
    }
    return out;
}

std::string format_ipv6(std::span<const std::uint8_t, 16> bytes) {
    std::array<unsigned, 8> groups{};
    for (std::size_t i = 0; i < groups.size(); ++i) {
        groups[i] = (static_cast<unsigned>(bytes[2 * i]) << 8U) | bytes[(2 * i) + 1];
    }
    // The longest run of zero groups, two or more, the first on a tie.
    std::size_t best_start = groups.size();
    std::size_t best_length = 0;
    for (std::size_t i = 0; i < groups.size();) {
        if (groups[i] != 0) {
            ++i;
            continue;
        }
        std::size_t end = i;
        while (end < groups.size() && groups[end] == 0) {
            ++end;
        }
        if (end - i > best_length) {
            best_start = i;
            best_length = end - i;
        }
        i = end;
    }
    if (best_length < 2) {
        best_start = groups.size();
    }
    std::string out;
    for (std::size_t i = 0; i < groups.size(); ++i) {
        if (i == best_start) {
            out += "::";
            i += best_length - 1;
            continue;
        }
        if (!out.empty() && out.back() != ':') {
            out += ':';
        }
        std::array<char, 8> hex{};
        (void)std::snprintf(hex.data(), hex.size(), "%x", groups[i]);
        out += hex.data();
    }
    return out;
}

#if defined(_WIN32)

std::vector<std::string> local_addresses() {
    std::vector<std::string> ipv4;
    std::vector<std::string> ipv6;
    ULONG size = 16 * 1024;
    std::vector<unsigned char> buffer;
    ULONG result = ERROR_BUFFER_OVERFLOW;
    for (int attempt = 0; attempt < 3 && result == ERROR_BUFFER_OVERFLOW; ++attempt) {
        buffer.assign(size, 0);
        result = GetAdaptersAddresses(
            AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
            nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
    }
    if (result != NO_ERROR) {
        return {};
    }
    for (auto* adapter = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()); adapter != nullptr;
         adapter = adapter->Next) {
        if (adapter->OperStatus != IfOperStatusUp || adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
            continue;
        }
        for (IP_ADAPTER_UNICAST_ADDRESS* unicast = adapter->FirstUnicastAddress; unicast != nullptr;
             unicast = unicast->Next) {
            const sockaddr* address = unicast->Address.lpSockaddr;
            if (address == nullptr) {
                continue;
            }
            if (address->sa_family == AF_INET) {
                const auto* in = reinterpret_cast<const sockaddr_in*>(address);
                std::array<std::uint8_t, 4> bytes{};
                std::copy_n(reinterpret_cast<const std::uint8_t*>(&in->sin_addr), 4, bytes.begin());
                if (ipv4_reachable(bytes)) {
                    add_unique(ipv4, format_ipv4(bytes));
                }
            } else if (address->sa_family == AF_INET6) {
                const auto* in6 = reinterpret_cast<const sockaddr_in6*>(address);
                std::array<std::uint8_t, 16> bytes{};
                std::copy_n(reinterpret_cast<const std::uint8_t*>(&in6->sin6_addr), 16,
                            bytes.begin());
                if (ipv6_reachable(bytes)) {
                    add_unique(ipv6, format_ipv6(bytes));
                }
            }
        }
    }
    ipv4.insert(ipv4.end(), ipv6.begin(), ipv6.end());
    return ipv4;
}

std::string host_name() {
    std::array<char, 256> name{};
    DWORD length = static_cast<DWORD>(name.size());
    if (GetComputerNameExA(ComputerNameDnsHostname, name.data(), &length) == 0) {
        return {};
    }
    return std::string{name.data(), length};
}

#else

std::vector<std::string> local_addresses() {
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) {
        return {};
    }
    std::vector<std::string> ipv4;
    std::vector<std::string> ipv6;
    for (const ifaddrs* entry = list; entry != nullptr; entry = entry->ifa_next) {
        if (entry->ifa_addr == nullptr || (entry->ifa_flags & IFF_UP) == 0U ||
            (entry->ifa_flags & IFF_LOOPBACK) != 0U) {
            continue;
        }
        if (entry->ifa_addr->sa_family == AF_INET) {
            sockaddr_in in{};
            std::copy_n(reinterpret_cast<const unsigned char*>(entry->ifa_addr), sizeof in,
                        reinterpret_cast<unsigned char*>(&in));
            std::array<std::uint8_t, 4> bytes{};
            std::copy_n(reinterpret_cast<const std::uint8_t*>(&in.sin_addr), 4, bytes.begin());
            if (ipv4_reachable(bytes)) {
                add_unique(ipv4, format_ipv4(bytes));
            }
        } else if (entry->ifa_addr->sa_family == AF_INET6) {
            sockaddr_in6 in6{};
            std::copy_n(reinterpret_cast<const unsigned char*>(entry->ifa_addr), sizeof in6,
                        reinterpret_cast<unsigned char*>(&in6));
            std::array<std::uint8_t, 16> bytes{};
            std::copy_n(reinterpret_cast<const std::uint8_t*>(&in6.sin6_addr), 16, bytes.begin());
            if (ipv6_reachable(bytes)) {
                add_unique(ipv6, format_ipv6(bytes));
            }
        }
    }
    freeifaddrs(list);
    ipv4.insert(ipv4.end(), ipv6.begin(), ipv6.end());
    return ipv4;
}

std::string host_name() {
    std::array<char, 256> name{};
    if (gethostname(name.data(), name.size() - 1) != 0) {
        return {};
    }
    return std::string{name.data()};
}

#endif

bool set_exclusive_address(std::intptr_t socket) noexcept {
    int on = 1;
#if defined(_WIN32)
    return setsockopt(static_cast<SOCKET>(socket), SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                      reinterpret_cast<const char*>(&on), sizeof(on)) == 0;
#else
    return setsockopt(static_cast<int>(socket), SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) == 0;
#endif
}

bool last_error_address_in_use() noexcept {
#if defined(_WIN32)
    return WSAGetLastError() == WSAEADDRINUSE;
#else
    return errno == EADDRINUSE;
#endif
}

}  // namespace apogee::platform
