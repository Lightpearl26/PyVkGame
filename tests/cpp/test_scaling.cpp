#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "render2d/scaling.hpp"

using namespace pvk;
using Catch::Approx;

TEST_CASE("fit keeps the aspect ratio and centres the canvas") {
    // 1920x1080 canvas in a 1280x800 window: width-limited, bars top and bottom.
    const Viewport v = compute_viewport(1920, 1080, 1280, 800, ScaleMode::Fit);
    CHECK(v.width == 1280);
    CHECK(v.height == 720);
    CHECK(v.x == 0);
    CHECK(v.y == 40);
    CHECK(v.scale_x == Approx(2.0f / 3.0f));

    // Same size: identity.
    const Viewport same = compute_viewport(1920, 1080, 1920, 1080, ScaleMode::Fit);
    CHECK(same.width == 1920);
    CHECK(same.x == 0);
    CHECK(same.scale_x == Approx(1.0f));

    // Ultra-wide: bars left and right.
    const Viewport wide = compute_viewport(1920, 1080, 3440, 1440, ScaleMode::Fit);
    CHECK(wide.height == 1440);
    CHECK(wide.width == 2560);
    CHECK(wide.x == 440);
}

TEST_CASE("integer uses whole-number scales when possible") {
    const Viewport v = compute_viewport(480, 270, 1920, 1200, ScaleMode::Integer);
    CHECK(v.width == 1920);
    CHECK(v.height == 1080);
    CHECK(v.scale_x == Approx(4.0f));
    CHECK(v.y == 60);

    const Viewport v2 = compute_viewport(480, 270, 1700, 1000, ScaleMode::Integer);
    CHECK(v2.scale_x == Approx(3.0f));  // 3.54 → 3
    CHECK(v2.width == 1440);

    // Smaller than the canvas: falls back to fit instead of scale 0.
    const Viewport small = compute_viewport(1920, 1080, 1280, 720, ScaleMode::Integer);
    CHECK(small.width == 1280);
    CHECK(small.height == 720);
}

TEST_CASE("stretch fills the window") {
    const Viewport v = compute_viewport(1920, 1080, 1280, 1024, ScaleMode::Stretch);
    CHECK(v.width == 1280);
    CHECK(v.height == 1024);
    CHECK(v.x == 0);
    CHECK(v.scale_y == Approx(1024.0f / 1080.0f));
}

TEST_CASE("framebuffer positions map back to logical coordinates") {
    const Viewport v = compute_viewport(1920, 1080, 1280, 800, ScaleMode::Fit);
    auto [x, y] = framebuffer_to_logical(v, 640.0f, 400.0f);  // window centre
    CHECK(x == Approx(960.0f));
    CHECK(y == Approx(540.0f));
    auto [bx, by] = framebuffer_to_logical(v, 0.0f, 20.0f);  // inside the top bar
    CHECK(bx == Approx(0.0f));
    CHECK(by < 0.0f);
}

TEST_CASE("degenerate sizes give an empty viewport") {
    CHECK(compute_viewport(0, 1080, 1280, 720, ScaleMode::Fit).width == 0);
    CHECK(compute_viewport(1920, 1080, 0, 0, ScaleMode::Fit).width == 0);
}
