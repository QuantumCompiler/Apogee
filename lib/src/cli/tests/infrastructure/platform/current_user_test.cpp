#include <catch2/catch_test_macros.hpp>

#include <string>

#include "platform/platform.h"

#if !defined(_WIN32)
#include <unistd.h>
#endif

TEST_CASE("current_user names the account this process runs as", "[platform][62f]") {
    const apogee::platform::OsUser user = apogee::platform::current_user();
    CHECK_FALSE(user.name.empty());
#if defined(_WIN32)
    CHECK(user.id.empty());
#else
    // The id is the effective one. The name is the password database's, or
    // `unknown` in a container whose uid has no entry -- never empty.
    CHECK(user.id == std::to_string(::geteuid()));
#endif
}
