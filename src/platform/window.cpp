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
    glfwWindowHint(GLFW_DECORATED, config.decorated ? GLFW_TRUE : GLFW_FALSE);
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
    glfwSetKeyCallback(window_, [](GLFWwindow* w, int key, int scancode, int action, int mods) {
        Event e;
        e.type = action == GLFW_PRESS     ? EventType::KeyDown
                 : action == GLFW_RELEASE ? EventType::KeyUp
                                          : EventType::KeyRepeat;
        e.key = key;
        e.scancode = scancode;
        e.mods = mods;
        static_cast<Window*>(glfwGetWindowUserPointer(w))->dispatch(e);
    });
    glfwSetCharCallback(window_, [](GLFWwindow* w, unsigned int codepoint) {
        Event e;
        e.type = EventType::Text;
        e.text = std::u32string(1, static_cast<char32_t>(codepoint));
        static_cast<Window*>(glfwGetWindowUserPointer(w))->dispatch(e);
    });
    glfwSetMouseButtonCallback(window_, [](GLFWwindow* w, int button, int action, int mods) {
        Window* win = static_cast<Window*>(glfwGetWindowUserPointer(w));
        Event e;
        e.type = action == GLFW_PRESS ? EventType::MouseDown : EventType::MouseUp;
        e.button = button;
        e.mods = mods;
        e.x = win->mouse_.x();
        e.y = win->mouse_.y();
        win->dispatch(e);
    });
    glfwSetCursorPosCallback(window_, [](GLFWwindow* w, double x, double y) {
        Event e;
        e.type = EventType::MouseMove;
        e.x = x;
        e.y = y;
        static_cast<Window*>(glfwGetWindowUserPointer(w))->dispatch(e);
    });
    glfwSetCursorEnterCallback(window_, [](GLFWwindow* w, int entered) {
        static_cast<Window*>(glfwGetWindowUserPointer(w))->mouse_.on_enter(entered == GLFW_TRUE);
    });
    glfwSetScrollCallback(window_, [](GLFWwindow* w, double dx, double dy) {
        Event e;
        e.type = EventType::Scroll;
        e.dx = dx;
        e.dy = dy;
        static_cast<Window*>(glfwGetWindowUserPointer(w))->dispatch(e);
    });
    glfwSetWindowFocusCallback(window_, [](GLFWwindow* w, int focused) {
        Event e;
        e.type = EventType::Focus;
        e.focused = focused == GLFW_TRUE;
        static_cast<Window*>(glfwGetWindowUserPointer(w))->dispatch(e);
    });
    glfwSetWindowCloseCallback(window_, [](GLFWwindow* w) {
        Event e;
        e.type = EventType::Close;
        static_cast<Window*>(glfwGetWindowUserPointer(w))->dispatch(e);
    });
    glfwSetDropCallback(window_, [](GLFWwindow* w, int count, const char** paths) {
        Event e;
        e.type = EventType::Drop;
        for (int i = 0; i < count; ++i) e.paths.emplace_back(paths[i]);
        static_cast<Window*>(glfwGetWindowUserPointer(w))->dispatch(e);
    });
    if (glfwRawMouseMotionSupported() == GLFW_TRUE)
        glfwSetInputMode(window_, GLFW_RAW_MOUSE_MOTION, GLFW_TRUE);  // used when the cursor is disabled
    double mx = 0, my = 0;
    glfwGetCursorPos(window_, &mx, &my);
    mouse_.on_move(mx, my);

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

void Window::poll_events() {
    keyboard_.begin_frame();
    mouse_.begin_frame();
    events_.clear();
    std::vector<Event> injected = std::move(injected_);
    injected_.clear();
    for (const Event& e : injected) dispatch(e);
    glfwPollEvents();
    gamepads_.poll(events_);
}

void Window::dispatch(const Event& e) {
    switch (e.type) {
        case EventType::KeyDown: keyboard_.on_key(e.key, GLFW_PRESS, e.mods); break;
        case EventType::KeyUp: keyboard_.on_key(e.key, GLFW_RELEASE, e.mods); break;
        case EventType::KeyRepeat: keyboard_.on_key(e.key, GLFW_REPEAT, e.mods); break;
        case EventType::Text:
            for (char32_t c : e.text) keyboard_.on_char(c);
            break;
        case EventType::MouseDown: mouse_.on_button(e.button, true); break;
        case EventType::MouseUp: mouse_.on_button(e.button, false); break;
        case EventType::MouseMove: mouse_.on_move(e.x, e.y); break;
        case EventType::Scroll: mouse_.on_scroll(e.dx, e.dy); break;
        case EventType::Focus:
            if (!e.focused) {  // avoid keys stuck "down" after alt-tab
                keyboard_.release_all();
                mouse_.release_all();
            }
            break;
        default: break;
    }
    events_.push_back(e);
}

void Window::inject(const Event& event) {
    switch (event.type) {
        case EventType::KeyDown: case EventType::KeyUp: case EventType::KeyRepeat:
        case EventType::Text: case EventType::MouseDown: case EventType::MouseUp:
        case EventType::MouseMove: case EventType::Scroll: case EventType::Focus:
            injected_.push_back(event);
            break;
        default: throw Error(std::string("Cannot inject '") + event_type_name(event.type) + "' events");
    }
}

bool Window::focused() const { return glfwGetWindowAttrib(window_, GLFW_FOCUSED) == GLFW_TRUE; }

void Window::set_cursor_mode(CursorMode mode) {
    const int value = mode == CursorMode::Normal   ? GLFW_CURSOR_NORMAL
                      : mode == CursorMode::Hidden ? GLFW_CURSOR_HIDDEN
                                                   : GLFW_CURSOR_DISABLED;
    glfwSetInputMode(window_, GLFW_CURSOR, value);
    cursor_mode_ = mode;
}

std::string Window::clipboard() const {
    const char* text = glfwGetClipboardString(window_);
    return text ? text : "";
}

void Window::set_clipboard(const std::string& text) { glfwSetClipboardString(window_, text.c_str()); }

std::string Window::key_name(int key, int scancode) {
    const char* name = glfwGetKeyName(key, scancode);
    return name ? name : "";
}

bool Window::update_gamepad_mappings(const std::string& mappings) {
    return glfwUpdateGamepadMappings(mappings.c_str()) == GLFW_TRUE;
}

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

void Window::on_framebuffer_size(GLFWwindow* window, int width, int height) {
    if (auto* self = static_cast<Window*>(glfwGetWindowUserPointer(window))) {
        self->resized_ = true;
        Event e;
        e.type = EventType::Resize;
        e.x = width;
        e.y = height;
        self->dispatch(e);
    }
}

}  // namespace pvk
