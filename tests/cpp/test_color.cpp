#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "frame/renderer.hpp"

TEST_CASE("sRGB to linear conversion") {
    using Catch::Approx;
    CHECK(pvk::srgb_to_linear(0.0f) == Approx(0.0f));
    CHECK(pvk::srgb_to_linear(1.0f) == Approx(1.0f));
    CHECK(pvk::srgb_to_linear(0.5f) == Approx(0.21404f).epsilon(1e-3));
    CHECK(pvk::srgb_to_linear(0.04f) == Approx(0.04f / 12.92f));
}
