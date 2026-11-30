#include "platform/network.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <string>

/// This machine's addresses as `devices pair` offers them (59a): written the
/// way RFC 5952 writes them, loopback and link-local never among them.
TEST_CASE("addresses are written in their canonical forms", "[platform][network]") {
    const std::array<std::uint8_t, 4> v4{192, 168, 1, 20};
    CHECK(apogee::platform::format_ipv4(v4) == "192.168.1.20");

    std::array<std::uint8_t, 16> v6{};
    v6[0] = 0x20;
    v6[1] = 0x01;
    v6[2] = 0x0d;
    v6[3] = 0xb8;
    v6[15] = 0x01;
    CHECK(apogee::platform::format_ipv6(v6) == "2001:db8::1");

    std::array<std::uint8_t, 16> zero{};
    CHECK(apogee::platform::format_ipv6(zero) == "::");

    // One zero group is not compressed; the first of two equal runs is.
    std::array<std::uint8_t, 16> mixed{0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0};
    CHECK(apogee::platform::format_ipv6(mixed) == "2001:db8:0:1::1:0");
    std::array<std::uint8_t, 16> tie{0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 1};
    CHECK(apogee::platform::format_ipv6(tie) == "1::1:0:0:1:1");
}

TEST_CASE("no offered address is loopback or link-local", "[platform][network]") {
    for (const std::string& address : apogee::platform::local_addresses()) {
        CAPTURE(address);
        CHECK_FALSE(address.starts_with("127."));
        CHECK(address != "::1");
        CHECK_FALSE(address.starts_with("fe80:"));
        CHECK_FALSE(address.starts_with("169.254."));
    }
}
