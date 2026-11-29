#include "platform/input.hpp"

#include <volk.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <cmath>

#include "core/error.hpp"

namespace pvk {

const char* event_type_name(EventType type) noexcept {
    switch (type) {
        case EventType::KeyDown: return "key_down";
        case EventType::KeyUp: return "key_up";
        case EventType::KeyRepeat: return "key_repeat";
        case EventType::Text: return "text";
        case EventType::MouseDown: return "mouse_down";
        case EventType::MouseUp: return "mouse_up";
        case EventType::MouseMove: return "mouse_move";
        case EventType::Scroll: return "scroll";
        case EventType::GamepadConnected: return "gamepad_connected";
        case EventType::GamepadDisconnected: return "gamepad_disconnected";
        case EventType::Focus: return "focus";
        case EventType::Resize: return "resize";
        case EventType::Close: return "close";
        case EventType::Drop: return "drop";
    }
    return "unknown";
}

// ---------------------------------------------------------------- keyboard

void Keyboard::begin_frame() noexcept {
    pressed_.reset();
    released_.reset();
    repeated_.reset();
    text_.clear();
}

void Keyboard::on_key(int key, int action, int mods) {
    mods_ = mods;
    if (!valid(key)) return;  // GLFW_KEY_UNKNOWN (-1)
    if (action == GLFW_PRESS) {
        if (!down_[key]) pressed_[key] = true;
        down_[key] = true;
    } else if (action == GLFW_RELEASE) {
        if (down_[key]) released_[key] = true;
        down_[key] = false;
    } else if (action == GLFW_REPEAT) {
        repeated_[key] = true;
        down_[key] = true;
    }
}

void Keyboard::release_all() {
    for (int k = 0; k < kKeyCount; ++k) {
        if (down_[k]) released_[k] = true;
    }
    down_.reset();
    mods_ = 0;
}

std::vector<int> Keyboard::down_keys() const {
    std::vector<int> keys;
    for (int k = 0; k < kKeyCount; ++k)
        if (down_[k]) keys.push_back(k);
    return keys;
}

// ---------------------------------------------------------------- mouse

void Mouse::begin_frame() noexcept {
    pressed_.reset();
    released_.reset();
    dx_ = dy_ = scroll_x_ = scroll_y_ = 0.0;
}

void Mouse::on_button(int button, bool press) {
    if (!valid(button)) return;
    if (press) {
        if (!down_[button]) pressed_[button] = true;
        down_[button] = true;
    } else {
        if (down_[button]) released_[button] = true;
        down_[button] = false;
    }
}

void Mouse::on_move(double x, double y) {
    if (has_position_) {
        dx_ += x - x_;
        dy_ += y - y_;
    }
    x_ = x;
    y_ = y;
    has_position_ = true;
}

void Mouse::release_all() {
    for (int b = 0; b < kMouseButtons; ++b)
        if (down_[b]) released_[b] = true;
    down_.reset();
}

// ---------------------------------------------------------------- gamepads

std::pair<float, float> apply_radial_deadzone(float x, float y, float deadzone) noexcept {
    const float magnitude = std::sqrt(x * x + y * y);
    if (magnitude <= deadzone || deadzone >= 1.0f) return {0.0f, 0.0f};
    const float scaled = std::min(1.0f, (magnitude - deadzone) / (1.0f - deadzone));
    return {x / magnitude * scaled, y / magnitude * scaled};
}

const GamepadState& Gamepads::slot(int index) const {
    if (index < 0 || index >= kGamepadSlots) throw Error("Gamepad index must be 0..15");
    return slots_[static_cast<std::size_t>(index)];
}

std::vector<int> Gamepads::connected() const {
    std::vector<int> out;
    for (int i = 0; i < kGamepadSlots; ++i)
        if (slots_[static_cast<std::size_t>(i)].connected) out.push_back(i);
    return out;
}

void Gamepads::set_virtual(
    int index, const std::optional<std::pair<std::array<bool, kGamepadButtons>,
                                             std::array<float, kGamepadAxes>>>& state) {
    if (index < 0 || index >= kGamepadSlots) throw Error("Gamepad index must be 0..15");
    virtual_[static_cast<std::size_t>(index)] = state;
}

void Gamepads::update_slot(int index, const std::array<bool, kGamepadButtons>& buttons,
                           const std::array<float, kGamepadAxes>& raw) {
    GamepadState& s = slots_[static_cast<std::size_t>(index)];
    for (int b = 0; b < kGamepadButtons; ++b) {
        const bool now = buttons[static_cast<std::size_t>(b)];
        s.pressed[b] = now && !s.down[b];
        s.released[b] = !now && s.down[b];
        s.down[b] = now;
    }
    const auto [lx, ly] = apply_radial_deadzone(raw[0], raw[1], deadzone_);
    const auto [rx, ry] = apply_radial_deadzone(raw[2], raw[3], deadzone_);
    s.axes = {lx, ly, rx, ry, (raw[4] + 1.0f) * 0.5f, (raw[5] + 1.0f) * 0.5f};  // triggers → 0..1
}

void Gamepads::poll(std::vector<Event>& events) {
    for (int i = 0; i < kGamepadSlots; ++i) {
        GamepadState& s = slots_[static_cast<std::size_t>(i)];
        const auto& virt = virtual_[static_cast<std::size_t>(i)];
        std::array<bool, kGamepadButtons> buttons{};
        std::array<float, kGamepadAxes> axes{0, 0, 0, 0, -1, -1};
        bool present = false;
        std::string name, guid;
        if (virt) {
            present = true;
            buttons = virt->first;
            axes = virt->second;
            name = "Virtual gamepad";
            guid = "virtual";
        } else if (glfwJoystickIsGamepad(GLFW_JOYSTICK_1 + i) == GLFW_TRUE) {
            GLFWgamepadstate state{};
            if (glfwGetGamepadState(GLFW_JOYSTICK_1 + i, &state) == GLFW_TRUE) {
                present = true;
                for (int b = 0; b < kGamepadButtons; ++b) buttons[b] = state.buttons[b] == GLFW_PRESS;
                for (int a = 0; a < kGamepadAxes; ++a) axes[a] = state.axes[a];
                const char* n = glfwGetGamepadName(GLFW_JOYSTICK_1 + i);
                const char* g = glfwGetJoystickGUID(GLFW_JOYSTICK_1 + i);
                name = n ? n : "Gamepad";
                guid = g ? g : "";
            }
        }
        if (present && !s.connected) {
            s = GamepadState{};
            s.connected = true;
            s.virtual_pad = bool(virt);
            s.name = name;
            s.guid = guid;
            Event e;
            e.type = EventType::GamepadConnected;
            e.gamepad = i;
            events.push_back(e);
        } else if (!present && s.connected) {
            s = GamepadState{};
            Event e;
            e.type = EventType::GamepadDisconnected;
            e.gamepad = i;
            events.push_back(e);
        }
        if (present) update_slot(i, buttons, axes);
    }
}

}  // namespace pvk
