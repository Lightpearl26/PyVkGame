#include <catch2/catch_test_macros.hpp>

#include "core/version.hpp"

TEST_CASE("version string is the project version") {
    CHECK(pvk::version() == PYVKGAME_VERSION);
    CHECK_FALSE(pvk::version().empty());
}

TEST_CASE("build type is Debug or Release") {
    const auto bt = pvk::build_type();
    CHECK((bt == "Debug" || bt == "Release"));
}
