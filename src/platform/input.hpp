#pragma once

#include <array>
#include <bitset>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pvk {

enum class EventType : std::uint8_t {
    KeyDown, KeyUp, KeyRepeat,
    Text,
    MouseDown, MouseUp, MouseMove, Scroll,
    GamepadConnected, GamepadDisconnected,
    Focus, Resize, Close, Drop,
};

const char* event_type_name(EventType type) noexcept;

/// One input or window event, in the order the OS delivered it.
struct Event {
    EventType type = EventType::KeyDown;
    int key = 0;        ///< GLFW key code (keys.*)
    int scancode = 0;
    int mods = 0;       ///< MOD_SHIFT | MOD_CONTROL | MOD_ALT | MOD_SUPER ...
    int button = 0;     ///< mouse button
    int gamepad = -1;   ///< gamepad slot
    double x = 0, y = 0;    ///< mouse position (window coordinates) / new size for Resize
    double dx = 0, dy = 0;  ///< movement or scroll offset
    std::u32string text;    ///< Text: the typed characters
    bool focused = false;   ///< Focus
    std::vector<std::string> paths;  ///< Drop
};

constexpr int kKeyCount = 349;  // GLFW_KEY_LAST + 1
constexpr int kMouseButtons = 8;
constexpr int kGamepadSlots = 16;
constexpr int kGamepadButtons = 15;
constexpr int kGamepadAxes = 6;

/// Keyboard state with per-frame edges. A press and release inside one frame still
/// reports pressed() and released() for that frame.
class Keyboard {
public:
    [[nodiscard]] bool down(int key) const noexcept { return valid(key) && down_[key]; }
    [[nodiscard]] bool pressed(int key) const noexcept { return valid(key) && pressed_[key]; }
    [[nodiscard]] bool released(int key) const noexcept { return valid(key) && released_[key]; }
    /// Pressed this frame, or auto-repeated by the OS while held.
    [[nodiscard]] bool repeated(int key) const noexcept {
        return valid(key) && (pressed_[key] || repeated_[key]);
    }
    [[nodiscard]] int mods() const noexcept { return mods_; }
    [[nodiscard]] const std::u32string& text() const noexcept { return text_; }
    [[nodiscard]] std::vector<int> down_keys() const;

    void begin_frame() noexcept;
    void on_key(int key, int action, int mods);
    void on_char(char32_t codepoint) { text_.push_back(codepoint); }
    void release_all();  ///< focus lost: every held key goes up

private:
    static bool valid(int key) noexcept { return key >= 0 && key < kKeyCount; }
    std::bitset<kKeyCount> down_, pressed_, released_, repeated_;
    int mods_ = 0;
    std::u32string text_;
};

class Mouse {
public:
    [[nodiscard]] bool down(int b) const noexcept { return valid(b) && down_[b]; }
    [[nodiscard]] bool pressed(int b) const noexcept { return valid(b) && pressed_[b]; }
    [[nodiscard]] bool released(int b) const noexcept { return valid(b) && released_[b]; }
    [[nodiscard]] double x() const noexcept { return x_; }
    [[nodiscard]] double y() const noexcept { return y_; }
    [[nodiscard]] double dx() const noexcept { return dx_; }  ///< movement this frame
    [[nodiscard]] double dy() const noexcept { return dy_; }
    [[nodiscard]] double scroll_x() const noexcept { return scroll_x_; }
    [[nodiscard]] double scroll_y() const noexcept { return scroll_y_; }
    [[nodiscard]] bool inside() const noexcept { return inside_; }

    void begin_frame() noexcept;
    void on_button(int button, bool press);
    void on_move(double x, double y);
    void on_scroll(double dx, double dy) { scroll_x_ += dx; scroll_y_ += dy; }
    void on_enter(bool inside) { inside_ = inside; }
    void release_all();

private:
    static bool valid(int b) noexcept { return b >= 0 && b < kMouseButtons; }
    std::bitset<kMouseButtons> down_, pressed_, released_;
    double x_ = 0, y_ = 0, dx_ = 0, dy_ = 0, scroll_x_ = 0, scroll_y_ = 0;
    bool has_position_ = false, inside_ = false;
};

/// Apply a radial dead zone to a stick and rescale so the output still reaches 1.
std::pair<float, float> apply_radial_deadzone(float x, float y, float deadzone) noexcept;

struct GamepadState {
    bool connected = false;
    bool virtual_pad = false;  ///< driven by inject_gamepad() (tests, automation)
    std::string name;
    std::string guid;
    std::array<bool, kGamepadButtons> down{}, pressed{}, released{};
    std::array<float, kGamepadAxes> axes{};  ///< sticks -1..1 (dead zone applied), triggers 0..1
};

/// Standard-mapped gamepads (GLFW gamepad mappings, i.e. SDL's database).
class Gamepads {
public:
    [[nodiscard]] const GamepadState& slot(int index) const;
    [[nodiscard]] std::vector<int> connected() const;
    [[nodiscard]] float deadzone() const noexcept { return deadzone_; }
    void set_deadzone(float d) noexcept { deadzone_ = d; }

    /// Read every slot; emits connection events. Call once per frame.
    void poll(std::vector<Event>& events);
    /// Replace a slot's state with a virtual pad (buttons pressed, raw axes), or clear it.
    void set_virtual(int index, const std::optional<std::pair<std::array<bool, kGamepadButtons>,
                                                             std::array<float, kGamepadAxes>>>& state);

private:
    void update_slot(int index, const std::array<bool, kGamepadButtons>& buttons,
                     const std::array<float, kGamepadAxes>& raw_axes);
    std::array<GamepadState, kGamepadSlots> slots_{};
    std::array<std::optional<std::pair<std::array<bool, kGamepadButtons>, std::array<float, kGamepadAxes>>>,
               kGamepadSlots>
        virtual_{};
    float deadzone_ = 0.15f;
};

}  // namespace pvk
