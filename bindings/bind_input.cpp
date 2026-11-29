// Input bindings: events, keyboard, mouse, gamepads, injection.
#include <nanobind/nanobind.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/pair.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

#include "platform/window.hpp"
#include "py_objects.hpp"
#include "render2d/font.hpp"

namespace pvkpy {

using namespace nb::literals;

namespace {

enum class MouseButton : int { Left = 0, Right = 1, Middle = 2, Button4 = 3, Button5 = 4, Button6 = 5, Button7 = 6, Button8 = 7 };
enum class GamepadButton : int {
    A = 0, B, X, Y, LeftBumper, RightBumper, Back, Start, Guide, LeftThumb, RightThumb,
    DpadUp, DpadRight, DpadDown, DpadLeft
};
enum class GamepadAxis : int { LeftX = 0, LeftY, RightX, RightY, LeftTrigger, RightTrigger };

/// A live view of one gamepad slot of a window.
struct GamepadView {
    pvk::Window* window;
    int index;
    nb::object owner;  ///< keeps the Python Window alive while the view exists
    const pvk::GamepadState& state() const { return window->gamepads().slot(index); }
};

int checked_button(int b) {
    if (b < 0 || b >= pvk::kGamepadButtons) throw nb::index_error("gamepad button must be 0..14");
    return b;
}
int checked_axis(int a) {
    if (a < 0 || a >= pvk::kGamepadAxes) throw nb::index_error("gamepad axis must be 0..5");
    return a;
}

}  // namespace

void bind_input(nb::module_& m, nb::class_<pvk::Window>& window) {
    nb::enum_<pvk::EventType>(m, "EventType")
        .value("KEY_DOWN", pvk::EventType::KeyDown)
        .value("KEY_UP", pvk::EventType::KeyUp)
        .value("KEY_REPEAT", pvk::EventType::KeyRepeat)
        .value("TEXT", pvk::EventType::Text)
        .value("MOUSE_DOWN", pvk::EventType::MouseDown)
        .value("MOUSE_UP", pvk::EventType::MouseUp)
        .value("MOUSE_MOVE", pvk::EventType::MouseMove)
        .value("SCROLL", pvk::EventType::Scroll)
        .value("GAMEPAD_CONNECTED", pvk::EventType::GamepadConnected)
        .value("GAMEPAD_DISCONNECTED", pvk::EventType::GamepadDisconnected)
        .value("FOCUS", pvk::EventType::Focus)
        .value("RESIZE", pvk::EventType::Resize)
        .value("CLOSE", pvk::EventType::Close)
        .value("DROP", pvk::EventType::Drop);

    nb::enum_<MouseButton>(m, "MouseButton", nb::is_arithmetic())
        .value("LEFT", MouseButton::Left)
        .value("RIGHT", MouseButton::Right)
        .value("MIDDLE", MouseButton::Middle)
        .value("BUTTON_4", MouseButton::Button4)
        .value("BUTTON_5", MouseButton::Button5)
        .value("BUTTON_6", MouseButton::Button6)
        .value("BUTTON_7", MouseButton::Button7)
        .value("BUTTON_8", MouseButton::Button8);

    nb::enum_<GamepadButton>(m, "GamepadButton", nb::is_arithmetic(),
                             "Standard layout (Xbox names; A = bottom face button).")
        .value("A", GamepadButton::A)
        .value("B", GamepadButton::B)
        .value("X", GamepadButton::X)
        .value("Y", GamepadButton::Y)
        .value("LEFT_BUMPER", GamepadButton::LeftBumper)
        .value("RIGHT_BUMPER", GamepadButton::RightBumper)
        .value("BACK", GamepadButton::Back)
        .value("START", GamepadButton::Start)
        .value("GUIDE", GamepadButton::Guide)
        .value("LEFT_THUMB", GamepadButton::LeftThumb)
        .value("RIGHT_THUMB", GamepadButton::RightThumb)
        .value("DPAD_UP", GamepadButton::DpadUp)
        .value("DPAD_RIGHT", GamepadButton::DpadRight)
        .value("DPAD_DOWN", GamepadButton::DpadDown)
        .value("DPAD_LEFT", GamepadButton::DpadLeft);

    nb::enum_<GamepadAxis>(m, "GamepadAxis", nb::is_arithmetic(),
                           "Sticks are -1..1 (y down is positive), triggers 0..1.")
        .value("LEFT_X", GamepadAxis::LeftX)
        .value("LEFT_Y", GamepadAxis::LeftY)
        .value("RIGHT_X", GamepadAxis::RightX)
        .value("RIGHT_Y", GamepadAxis::RightY)
        .value("LEFT_TRIGGER", GamepadAxis::LeftTrigger)
        .value("RIGHT_TRIGGER", GamepadAxis::RightTrigger);

    nb::enum_<pvk::CursorMode>(m, "CursorMode")
        .value("NORMAL", pvk::CursorMode::Normal)
        .value("HIDDEN", pvk::CursorMode::Hidden)
        .value("DISABLED", pvk::CursorMode::Disabled, "Hidden and captured (relative motion).");

    m.attr("MOD_SHIFT") = 0x01;
    m.attr("MOD_CONTROL") = 0x02;
    m.attr("MOD_ALT") = 0x04;
    m.attr("MOD_SUPER") = 0x08;
    m.attr("MOD_CAPS_LOCK") = 0x10;
    m.attr("MOD_NUM_LOCK") = 0x20;

    nb::class_<pvk::Event>(m, "Event", "An input or window event (Window.events).")
        .def_ro("type", &pvk::Event::type)
        .def_ro("key", &pvk::Event::key)
        .def_ro("scancode", &pvk::Event::scancode)
        .def_ro("mods", &pvk::Event::mods)
        .def_ro("button", &pvk::Event::button)
        .def_ro("gamepad", &pvk::Event::gamepad)
        .def_ro("x", &pvk::Event::x)
        .def_ro("y", &pvk::Event::y)
        .def_ro("dx", &pvk::Event::dx)
        .def_ro("dy", &pvk::Event::dy)
        .def_prop_ro("text", [](const pvk::Event& e) { return encode_utf8(e.text); })
        .def_ro("focused", &pvk::Event::focused)
        .def_ro("paths", &pvk::Event::paths)
        .def("__repr__", [](const pvk::Event& e) {
            std::string r = std::string("<Event ") + pvk::event_type_name(e.type);
            switch (e.type) {
                case pvk::EventType::KeyDown: case pvk::EventType::KeyUp: case pvk::EventType::KeyRepeat:
                    r += " key=" + std::to_string(e.key); break;
                case pvk::EventType::Text: r += " text=" + encode_utf8(e.text); break;
                case pvk::EventType::MouseDown: case pvk::EventType::MouseUp:
                    r += " button=" + std::to_string(e.button); break;
                case pvk::EventType::GamepadConnected: case pvk::EventType::GamepadDisconnected:
                    r += " gamepad=" + std::to_string(e.gamepad); break;
                default: break;
            }
            return r + ">";
        });

    nb::class_<pvk::Keyboard>(m, "Keyboard", "Keyboard state for the current frame (Window.keyboard).")
        .def("down", &pvk::Keyboard::down, "key"_a, "Held now.")
        .def("pressed", &pvk::Keyboard::pressed, "key"_a, "Went down this frame.")
        .def("released", &pvk::Keyboard::released, "key"_a, "Went up this frame.")
        .def("repeated", &pvk::Keyboard::repeated, "key"_a, "Pressed this frame or auto-repeated by the OS.")
        .def_prop_ro("mods", &pvk::Keyboard::mods)
        .def_prop_ro("text", [](const pvk::Keyboard& k) { return encode_utf8(k.text()); },
                     "Characters typed this frame (layout and dead keys applied).")
        .def_prop_ro("down_keys", &pvk::Keyboard::down_keys);

    nb::class_<pvk::Mouse>(m, "MouseState", "Mouse state for the current frame (Window.mouse). Window coordinates.")
        .def("down", &pvk::Mouse::down, "button"_a)
        .def("pressed", &pvk::Mouse::pressed, "button"_a)
        .def("released", &pvk::Mouse::released, "button"_a)
        .def_prop_ro("position", [](const pvk::Mouse& mo) { return std::make_pair(mo.x(), mo.y()); })
        .def_prop_ro("x", &pvk::Mouse::x)
        .def_prop_ro("y", &pvk::Mouse::y)
        .def_prop_ro("delta", [](const pvk::Mouse& mo) { return std::make_pair(mo.dx(), mo.dy()); })
        .def_prop_ro("scroll", [](const pvk::Mouse& mo) { return std::make_pair(mo.scroll_x(), mo.scroll_y()); })
        .def_prop_ro("inside", &pvk::Mouse::inside);

    nb::class_<GamepadView>(m, "Gamepad", "A gamepad slot (Window.gamepad(i)). Standard mapping.")
        .def_prop_ro("index", [](const GamepadView& g) { return g.index; })
        .def_prop_ro("connected", [](const GamepadView& g) { return g.state().connected; })
        .def_prop_ro("name", [](const GamepadView& g) { return g.state().name; })
        .def_prop_ro("guid", [](const GamepadView& g) { return g.state().guid; })
        .def_prop_ro("virtual", [](const GamepadView& g) { return g.state().virtual_pad; })
        .def("down", [](const GamepadView& g, int b) { return g.state().down[checked_button(b)]; }, "button"_a)
        .def("pressed", [](const GamepadView& g, int b) { return g.state().pressed[checked_button(b)]; }, "button"_a)
        .def("released", [](const GamepadView& g, int b) { return g.state().released[checked_button(b)]; }, "button"_a)
        .def("axis", [](const GamepadView& g, int a) { return g.state().axes[checked_axis(a)]; }, "axis"_a)
        .def_prop_ro("left_stick", [](const GamepadView& g) { return std::make_pair(g.state().axes[0], g.state().axes[1]); })
        .def_prop_ro("right_stick", [](const GamepadView& g) { return std::make_pair(g.state().axes[2], g.state().axes[3]); })
        .def("__repr__", [](const GamepadView& g) {
            const auto& s = g.state();
            return "<Gamepad " + std::to_string(g.index) + (s.connected ? " '" + s.name + "'" : " (disconnected)") + ">";
        });

    window
        .def_prop_ro("keyboard", [](pvk::Window& w) -> const pvk::Keyboard& { return w.keyboard(); },
                     nb::rv_policy::reference_internal)
        .def_prop_ro("mouse", [](pvk::Window& w) -> const pvk::Mouse& { return w.mouse(); },
                     nb::rv_policy::reference_internal)
        .def_prop_ro("events", [](pvk::Window& w) { return w.events(); },
                     "Events of the current frame, in order (filled by poll_events()).")
        .def("gamepad", [](pvk::Window& w, int index) {
                 if (index < 0 || index >= pvk::kGamepadSlots) throw nb::index_error("gamepad index must be 0..15");
                 return GamepadView{&w, index, nb::find(&w)};
             }, "index"_a = 0)
        .def_prop_ro("gamepads", [](pvk::Window& w) {
                 std::vector<GamepadView> out;
                 for (int i : w.gamepads().connected()) out.push_back({&w, i, nb::find(&w)});
                 return out;
             }, "Connected gamepads.")
        .def_prop_rw("gamepad_deadzone", [](pvk::Window& w) { return w.gamepads().deadzone(); },
                     [](pvk::Window& w, float d) { w.gamepads().set_deadzone(d); })
        .def_prop_ro("focused", &pvk::Window::focused)
        .def_prop_rw("cursor_mode", &pvk::Window::cursor_mode, &pvk::Window::set_cursor_mode)
        .def_prop_rw("clipboard", &pvk::Window::clipboard, &pvk::Window::set_clipboard)
        // ---- injection (tests, automation, replays)
        .def("inject_key", [](pvk::Window& w, int key, bool down, bool repeat, int mods) {
                 pvk::Event e;
                 e.type = repeat ? pvk::EventType::KeyRepeat : down ? pvk::EventType::KeyDown : pvk::EventType::KeyUp;
                 e.key = key;
                 e.mods = mods;
                 w.inject(e);
             }, "key"_a, "down"_a = true, "repeat"_a = false, "mods"_a = 0,
             "Queue a key event for the next poll_events() (tests and automation).")
        .def("inject_text", [](pvk::Window& w, const std::string& text) {
                 pvk::Event e;
                 e.type = pvk::EventType::Text;
                 e.text = pvk::decode_utf8(text);
                 w.inject(e);
             }, "text"_a)
        .def("inject_mouse_button", [](pvk::Window& w, int button, bool down) {
                 pvk::Event e;
                 e.type = down ? pvk::EventType::MouseDown : pvk::EventType::MouseUp;
                 e.button = button;
                 w.inject(e);
             }, "button"_a, "down"_a = true)
        .def("inject_mouse_move", [](pvk::Window& w, double x, double y) {
                 pvk::Event e;
                 e.type = pvk::EventType::MouseMove;
                 e.x = x;
                 e.y = y;
                 w.inject(e);
             }, "x"_a, "y"_a)
        .def("inject_scroll", [](pvk::Window& w, double dx, double dy) {
                 pvk::Event e;
                 e.type = pvk::EventType::Scroll;
                 e.dx = dx;
                 e.dy = dy;
                 w.inject(e);
             }, "dx"_a, "dy"_a)
        .def("inject_focus", [](pvk::Window& w, bool focused) {
                 pvk::Event e;
                 e.type = pvk::EventType::Focus;
                 e.focused = focused;
                 w.inject(e);
             }, "focused"_a)
        .def("set_virtual_gamepad",
             [](pvk::Window& w, int index, std::vector<int> buttons, std::vector<float> axes) {
                 std::array<bool, pvk::kGamepadButtons> b{};
                 for (int x : buttons) b[checked_button(x)] = true;
                 std::array<float, pvk::kGamepadAxes> a{0, 0, 0, 0, -1, -1};
                 if (axes.size() > a.size()) throw nb::value_error("at most 6 axes");
                 for (std::size_t i = 0; i < axes.size(); ++i) a[i] = axes[i];
                 // Triggers are given 0..1 like they are read back; convert to GLFW's -1..1.
                 if (axes.size() > 4) a[4] = axes[4] * 2.0f - 1.0f;
                 if (axes.size() > 5) a[5] = axes[5] * 2.0f - 1.0f;
                 w.gamepads().set_virtual(index, std::make_pair(b, a));
             },
             "index"_a, "buttons"_a = std::vector<int>{}, "axes"_a = std::vector<float>{},
             "Drive gamepad slot `index` from code (tests, automation, on-screen pads): buttons "
             "held and axes (sticks -1..1, triggers 0..1). Applied at the next poll_events().")
        .def("clear_virtual_gamepad", [](pvk::Window& w, int index) { w.gamepads().set_virtual(index, std::nullopt); },
             "index"_a);

    m.def("key_name", &pvk::Window::key_name, "key"_a, "scancode"_a = 0,
          "Layout-aware printable name of a key ('a', 'é', ...), '' when it has none. Needs a Window.");
    m.def("update_gamepad_mappings", &pvk::Window::update_gamepad_mappings, "mappings"_a,
          "Add gamepad mappings in SDL_GameControllerDB format. Needs a Window.");
}

}  // namespace pvkpy
