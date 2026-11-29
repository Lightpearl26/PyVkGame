#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <vulkan/vulkan_core.h>

#include "platform/input.hpp"

struct GLFWwindow;
struct GLFWmonitor;

namespace pvk {

enum class WindowMode : std::uint8_t {
    Windowed,    ///< Decorated window of the configured size.
    Borderless,  ///< Fullscreen at the desktop resolution, no video mode change.
    Fullscreen,  ///< Exclusive fullscreen (video mode change to width × height when possible).
};

enum class CursorMode : std::uint8_t {
    Normal,    ///< visible, free
    Hidden,    ///< invisible over the window
    Disabled,  ///< hidden and captured: unlimited relative motion (mouse-look)
};

struct WindowConfig {
    std::string title = "PyVkGame";
    int width = 1280;
    int height = 720;
    WindowMode mode = WindowMode::Windowed;
    bool resizable = true;
    bool visible = true;
    bool decorated = true;  ///< title bar and borders (Windows also imposes a minimum width)
};

/// A GLFW window. Owns GLFW initialisation (reference counted across windows).
class Window {
public:
    explicit Window(const WindowConfig& config);
    ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    [[nodiscard]] bool should_close() const;
    void request_close(bool value = true);
    /// Start a new input frame: clear per-frame edges and events, process OS events and
    /// injected events, then read gamepads.
    void poll_events();

    // ---- input ----------------------------------------------------------------
    [[nodiscard]] const Keyboard& keyboard() const noexcept { return keyboard_; }
    [[nodiscard]] const Mouse& mouse() const noexcept { return mouse_; }
    [[nodiscard]] Gamepads& gamepads() noexcept { return gamepads_; }
    [[nodiscard]] const std::vector<Event>& events() const noexcept { return events_; }
    [[nodiscard]] bool focused() const;
    [[nodiscard]] CursorMode cursor_mode() const noexcept { return cursor_mode_; }
    void set_cursor_mode(CursorMode mode);
    [[nodiscard]] std::string clipboard() const;
    void set_clipboard(const std::string& text);
    /// Queue a synthetic event, applied at the next poll_events() as if the OS sent it.
    /// Supported: KeyDown/KeyUp/KeyRepeat, Text, MouseDown/MouseUp/MouseMove, Scroll, Focus.
    void inject(const Event& event);
    /// Layout-aware name of a key ("a", "é", ...), or empty when it has none.
    static std::string key_name(int key, int scancode = 0);
    /// Add SDL_GameControllerDB-format mappings. Returns false on a parse error.
    static bool update_gamepad_mappings(const std::string& mappings);

    [[nodiscard]] std::pair<int, int> size() const;              ///< Screen coordinates.
    [[nodiscard]] std::pair<int, int> framebuffer_size() const;  ///< Pixels.
    [[nodiscard]] std::pair<float, float> content_scale() const;
    [[nodiscard]] bool minimized() const;

    [[nodiscard]] WindowMode mode() const noexcept { return mode_; }
    void set_mode(WindowMode mode);

    [[nodiscard]] const std::string& title() const noexcept { return title_; }
    void set_title(const std::string& title);

    void show();
    void hide();

    /// Raw GLFW key state (GLFW key codes). Full input arrives in milestone M4.
    [[nodiscard]] bool is_key_down(int key) const;

    /// True once after the framebuffer changed size (consumed by the renderer).
    bool consume_resized() noexcept { return std::exchange(resized_, false); }

    /// Create a VkSurfaceKHR for this window on `instance`.
    [[nodiscard]] VkSurfaceKHR create_surface(VkInstance instance) const;

    [[nodiscard]] GLFWwindow* handle() const noexcept { return window_; }

    /// Instance extensions GLFW needs for surface creation.
    static std::vector<const char*> required_instance_extensions();

private:
    static void on_framebuffer_size(GLFWwindow* window, int width, int height);
    void dispatch(const Event& event);
    GLFWmonitor* current_monitor() const;

    GLFWwindow* window_ = nullptr;
    std::string title_;
    WindowMode mode_ = WindowMode::Windowed;
    int fullscreen_width_ = 0;
    int fullscreen_height_ = 0;
    // Windowed placement, restored when leaving fullscreen.
    int windowed_x_ = 0, windowed_y_ = 0, windowed_w_ = 0, windowed_h_ = 0;
    bool resized_ = false;
    Keyboard keyboard_;
    Mouse mouse_;
    Gamepads gamepads_;
    std::vector<Event> events_;
    std::vector<Event> injected_;
    CursorMode cursor_mode_ = CursorMode::Normal;
};

}  // namespace pvk
