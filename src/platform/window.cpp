#include "platform/window.hpp"

#include <volk.h>  // must precede GLFW so glfwCreateWindowSurface is declared
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <cstdlib>
#include <string_view>

#include "core/error.hpp"
#include "core/vulkan_probe.hpp"

namespace pvk {
namespace {

int g_glfw_users = 0;

void glfw_error_callback(int code, const char* description) {
    (void)code;
    (void)description;  // errors surface as failed calls; kept quiet on purpose
}

/// Initialise GLFW for the first window. Honours PYVKGAME_GLFW_PLATFORM=x11|wayland|win32.
void acquire_glfw() {
    if (g_glfw_users++ > 0) return;
    if (!load_vulkan_loader()) {
        --g_glfw_users;
        throw Error("Vulkan loader not found (is a Vulkan driver installed?)");
    }
    glfwSetErrorCallback(glfw_error_callback);
    glfwInitVulkanLoader(vkGetInstanceProcAddr);
    if (const char* platform = std::getenv("PYVKGAME_GLFW_PLATFORM")) {
        const std::string_view p = platform;
        if (p == "x11") glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_X11);
        else if (p == "wayland") glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_WAYLAND);
        else if (p == "win32") glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_WIN32);
    }
    if (glfwInit() != GLFW_TRUE) {
        --g_glfw_users;
        const char* message = nullptr;
        glfwGetError(&message);
        throw Error(std::string("GLFW initialisation failed: ") + (message ? message : "unknown"));
    }
    if (glfwVulkanSupported() != GLFW_TRUE) {
        glfwTerminate();
        --g_glfw_users;
        throw Error("GLFW reports that Vulkan is not supported on this system");
    }
}

void release_glfw() {
    if (--g_glfw_users == 0) glfwTerminate();
}

}  // namespace

Window::Window(const WindowConfig& config) : title_(config.title) {
    acquire_glfw();

    glfwDefaultWindowHints();
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_RESIZABLE, config.resizable ? GLFW_TRUE : GLFW_FALSE);
    glfwWindowHint(GLFW_VISIBLE, config.visible ? GLFW_TRUE : GLFW_FALSE);
    glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_FALSE);

    window_ = glfwCreateWindow(config.width, config.height, title_.c_str(), nullptr, nullptr);
    if (window_ == nullptr) {
        release_glfw();
        const char* message = nullptr;
        glfwGetError(&message);
        throw Error(std::string("Window creation failed: ") + (message ? message : "unknown"));
    }
    glfwSetWindowUserPointer(window_, this);
    glfwSetFramebufferSizeCallback(window_, &Window::on_framebuffer_size);

    windowed_w_ = config.width;
    windowed_h_ = config.height;
    fullscreen_width_ = config.width;
    fullscreen_height_ = config.height;
    if (config.mode != WindowMode::Windowed) set_mode(config.mode);
}

Window::~Window() {
    if (window_ != nullptr) {
        glfwDestroyWindow(window_);
        window_ = nullptr;
        release_glfw();
    }
}

bool Window::should_close() const { return glfwWindowShouldClose(window_) == GLFW_TRUE; }

void Window::request_close(bool value) {
    glfwSetWindowShouldClose(window_, value ? GLFW_TRUE : GLFW_FALSE);
}

void Window::poll_events() { glfwPollEvents(); }

std::pair<int, int> Window::size() const {
    int w = 0, h = 0;
    glfwGetWindowSize(window_, &w, &h);
    return {w, h};
}

std::pair<int, int> Window::framebuffer_size() const {
    int w = 0, h = 0;
    glfwGetFramebufferSize(window_, &w, &h);
    return {w, h};
}

std::pair<float, float> Window::content_scale() const {
    float x = 1.0f, y = 1.0f;
    glfwGetWindowContentScale(window_, &x, &y);
    return {x, y};
}

bool Window::minimized() const {
    const auto [w, h] = framebuffer_size();
    return w == 0 || h == 0 || glfwGetWindowAttrib(window_, GLFW_ICONIFIED) == GLFW_TRUE;
}

GLFWmonitor* Window::current_monitor() const {
    if (GLFWmonitor* m = glfwGetWindowMonitor(window_)) return m;
    // Pick the monitor that contains the window centre (X11/Win32); fall back to primary.
    int count = 0;
    GLFWmonitor** monitors = glfwGetMonitors(&count);
    int wx = 0, wy = 0, ww = 0, wh = 0;
    glfwGetWindowPos(window_, &wx, &wy);
    glfwGetWindowSize(window_, &ww, &wh);
    const int cx = wx + ww / 2, cy = wy + wh / 2;
    for (int i = 0; i < count; ++i) {
        int mx = 0, my = 0;
        glfwGetMonitorPos(monitors[i], &mx, &my);
        const GLFWvidmode* vm = glfwGetVideoMode(monitors[i]);
        if (vm && cx >= mx && cx < mx + vm->width && cy >= my && cy < my + vm->height)
            return monitors[i];
    }
    return glfwGetPrimaryMonitor();
}

void Window::set_mode(WindowMode mode) {
    if (mode == mode_) return;
    if (mode_ == WindowMode::Windowed) {
        glfwGetWindowPos(window_, &windowed_x_, &windowed_y_);
        glfwGetWindowSize(window_, &windowed_w_, &windowed_h_);
    }

    if (mode == WindowMode::Windowed) {
        glfwSetWindowMonitor(window_, nullptr, windowed_x_, windowed_y_, windowed_w_, windowed_h_,
                             GLFW_DONT_CARE);
    } else {
        GLFWmonitor* monitor = current_monitor();
        if (monitor == nullptr) throw Error("No monitor available for fullscreen");
        const GLFWvidmode* desktop = glfwGetVideoMode(monitor);
        if (mode == WindowMode::Borderless) {
            // Requesting the current desktop mode gives "windowed fullscreen" in GLFW.
            glfwSetWindowMonitor(window_, monitor, 0, 0, desktop->width, desktop->height,
                                 desktop->refreshRate);
        } else {
            glfwSetWindowMonitor(window_, monitor, 0, 0, fullscreen_width_, fullscreen_height_,
                                 GLFW_DONT_CARE);
        }
    }
    mode_ = mode;
    resized_ = true;
}

void Window::set_title(const std::string& title) {
    title_ = title;
    glfwSetWindowTitle(window_, title_.c_str());
}

void Window::show() { glfwShowWindow(window_); }
void Window::hide() { glfwHideWindow(window_); }

bool Window::is_key_down(int key) const {
    if (key < GLFW_KEY_SPACE || key > GLFW_KEY_LAST) return false;
    return glfwGetKey(window_, key) == GLFW_PRESS;
}

VkSurfaceKHR Window::create_surface(VkInstance instance) const {
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    check(glfwCreateWindowSurface(instance, window_, nullptr, &surface), "glfwCreateWindowSurface");
    return surface;
}

std::vector<const char*> Window::required_instance_extensions() {
    std::uint32_t count = 0;
    const char** names = glfwGetRequiredInstanceExtensions(&count);
    if (names == nullptr) throw Error("GLFW could not list the Vulkan instance extensions");
    return {names, names + count};
}

void Window::on_framebuffer_size(GLFWwindow* window, int, int) {
    if (auto* self = static_cast<Window*>(glfwGetWindowUserPointer(window))) self->resized_ = true;
}

}  // namespace pvk
