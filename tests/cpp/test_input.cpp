#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

#include "platform/input.hpp"

using namespace pvk;
using Catch::Approx;

constexpr int PRESS = 1, RELEASE = 0, REPEAT = 2;  // GLFW action values

TEST_CASE("keyboard edges last one frame") {
    Keyboard k;
    k.begin_frame();
    k.on_key(65, PRESS, 0);
    CHECK(k.down(65));
    CHECK(k.pressed(65));
    CHECK_FALSE(k.released(65));

    k.begin_frame();
    CHECK(k.down(65));
    CHECK_FALSE(k.pressed(65));
    k.on_key(65, REPEAT, 0);
    CHECK(k.repeated(65));
    CHECK_FALSE(k.pressed(65));

    k.begin_frame();
    k.on_key(65, RELEASE, 0);
    CHECK_FALSE(k.down(65));
    CHECK(k.released(65));
}

TEST_CASE("a tap within one frame is not lost") {
    Keyboard k;
    k.begin_frame();
    k.on_key(32, PRESS, 0);
    k.on_key(32, RELEASE, 0);
    CHECK(k.pressed(32));
    CHECK(k.released(32));
    CHECK_FALSE(k.down(32));
}

TEST_CASE("invalid keys are ignored and focus loss releases everything") {
    Keyboard k;
    k.begin_frame();
    k.on_key(-1, PRESS, 0);  // GLFW_KEY_UNKNOWN
    CHECK_FALSE(k.down(-1));
    CHECK_FALSE(k.down(10000));
    k.on_key(87, PRESS, 0);
    k.begin_frame();
    k.release_all();
    CHECK_FALSE(k.down(87));
    CHECK(k.released(87));
}

TEST_CASE("text input accumulates per frame") {
    Keyboard k;
    k.begin_frame();
    k.on_char(U'é');
    k.on_char(U't');
    CHECK(k.text() == U"ét");
    k.begin_frame();
    CHECK(k.text().empty());
}

TEST_CASE("mouse movement and scroll are per frame") {
    Mouse m;
    m.on_move(10, 10);  // first position: no delta
    m.begin_frame();
    m.on_move(15, 7);
    m.on_move(20, 5);
    m.on_scroll(0, 1);
    m.on_scroll(0, 2);
    CHECK(m.dx() == Approx(10));
    CHECK(m.dy() == Approx(-5));
    CHECK(m.scroll_y() == Approx(3));
    m.begin_frame();
    CHECK(m.dx() == Approx(0));
    CHECK(m.x() == Approx(20));
    m.on_button(0, true);
    CHECK(m.pressed(0));
    CHECK(m.down(0));
}

TEST_CASE("radial dead zone") {
    auto [x0, y0] = apply_radial_deadzone(0.1f, 0.05f, 0.15f);
    CHECK(x0 == 0.0f);
    CHECK(y0 == 0.0f);
    auto [x1, y1] = apply_radial_deadzone(1.0f, 0.0f, 0.15f);
    CHECK(x1 == Approx(1.0f));
    CHECK(y1 == Approx(0.0f));
    auto [x2, y2] = apply_radial_deadzone(0.575f, 0.0f, 0.15f);
    CHECK(x2 == Approx(0.5f));
    // Direction is preserved on diagonals.
    auto [x3, y3] = apply_radial_deadzone(0.6f, 0.6f, 0.15f);
    CHECK(x3 == Approx(y3));
    CHECK(std::sqrt(x3 * x3 + y3 * y3) <= 1.0f);
}

TEST_CASE("virtual gamepads connect, report edges and disconnect") {
    Gamepads pads;
    std::vector<Event> events;
    std::array<bool, kGamepadButtons> buttons{};
    std::array<float, kGamepadAxes> axes{1.0f, 0.0f, 0.0f, 0.0f, 1.0f, -1.0f};
    buttons[0] = true;  // A
    pads.set_virtual(3, std::make_pair(buttons, axes));
    pads.poll(events);
    REQUIRE(events.size() == 1);
    CHECK(events[0].type == EventType::GamepadConnected);
    CHECK(events[0].gamepad == 3);
    const GamepadState& s = pads.slot(3);
    CHECK(s.connected);
    CHECK(s.pressed[0]);
    CHECK(s.axes[0] == Approx(1.0f));
    CHECK(s.axes[4] == Approx(1.0f));  // trigger fully pressed
    CHECK(s.axes[5] == Approx(0.0f));  // trigger at rest
    CHECK(pads.connected() == std::vector<int>{3});

    events.clear();
    pads.poll(events);
    CHECK(events.empty());
    CHECK(pads.slot(3).down[0]);
    CHECK_FALSE(pads.slot(3).pressed[0]);

    pads.set_virtual(3, std::nullopt);
    pads.poll(events);
    REQUIRE(events.size() == 1);
    CHECK(events[0].type == EventType::GamepadDisconnected);
    CHECK_FALSE(pads.slot(3).connected);
}
