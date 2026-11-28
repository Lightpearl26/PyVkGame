#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <vulkan/vulkan_core.h>

struct GLFWwindow;
struct GLFWmonitor;

namespace pvk {

enum class WindowMode : std::uint8_t {
    Windowed,    ///< Decorated window of the configured size.
    Borderless,  ///< Fullscreen at the desktop resolution, no video mode change.
    Fullscreen,  ///< Exclusive fullscreen (video mode change to width × height when possible).
};

struct WindowConfig {
    std::string title = "PyVkGame";
    int width = 1280;
    int height = 720;
    WindowMode mode = WindowMode::Windowed;
    bool resizable = true;
    bool visible = true;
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
    void poll_events();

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
    GLFWmonitor* current_monitor() const;

    GLFWwindow* window_ = nullptr;
    std::string title_;
    WindowMode mode_ = WindowMode::Windowed;
    int fullscreen_width_ = 0;
    int fullscreen_height_ = 0;
    // Windowed placement, restored when leaving fullscreen.
    int windowed_x_ = 0, windowed_y_ = 0, windowed_w_ = 0, windowed_h_ = 0;
    bool resized_ = false;
};

}  // namespace pvk
