#include <nanobind/nanobind.h>
#include <nanobind/stl/pair.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/string_view.h>
#include <nanobind/stl/vector.h>

#include "core/vulkan_probe.hpp"
#include "platform/window.hpp"
#include "py_objects.hpp"

namespace pvkpy {

using namespace nb::literals;

namespace {

void bind_probe(nb::module_& m) {
    nb::class_<pvk::DeviceInfo>(m, "DeviceInfo", "Capabilities of one Vulkan physical device.")
        .def_ro("name", &pvk::DeviceInfo::name)
        .def_ro("type", &pvk::DeviceInfo::type)
        .def_ro("vendor_id", &pvk::DeviceInfo::vendor_id)
        .def_ro("device_id", &pvk::DeviceInfo::device_id)
        .def_ro("api_version", &pvk::DeviceInfo::api_version)
        .def_ro("driver_name", &pvk::DeviceInfo::driver_name)
        .def_ro("driver_info", &pvk::DeviceInfo::driver_info)
        .def_ro("dynamic_rendering", &pvk::DeviceInfo::dynamic_rendering)
        .def_ro("synchronization2", &pvk::DeviceInfo::synchronization2)
        .def_ro("descriptor_indexing", &pvk::DeviceInfo::descriptor_indexing)
        .def_ro("buffer_device_address", &pvk::DeviceInfo::buffer_device_address)
        .def_ro("timeline_semaphore", &pvk::DeviceInfo::timeline_semaphore)
        .def_ro("ray_tracing_pipeline", &pvk::DeviceInfo::ray_tracing_pipeline)
        .def_ro("acceleration_structure", &pvk::DeviceInfo::acceleration_structure)
        .def_ro("ray_query", &pvk::DeviceInfo::ray_query)
        .def("meets_baseline", &pvk::DeviceInfo::meets_baseline)
        .def("missing_baseline", &pvk::DeviceInfo::missing_baseline)
        .def("__repr__", [](const pvk::DeviceInfo& d) {
            return "<DeviceInfo '" + d.name + "' (" + d.type + ", Vulkan " +
                   pvk::format_version(d.api_version) + ")>";
        });

    nb::class_<pvk::ProbeResult>(m, "ProbeResult", "Result of probe_vulkan().")
        .def_ro("loader_available", &pvk::ProbeResult::loader_available)
        .def_ro("error", &pvk::ProbeResult::error)
        .def_ro("instance_version", &pvk::ProbeResult::instance_version)
        .def_ro("validation_layer_available", &pvk::ProbeResult::validation_layer_available)
        .def_ro("devices", &pvk::ProbeResult::devices);

    m.def("probe_vulkan", &pvk::probe_vulkan,
          "Report the Vulkan loader and every physical device. Never raises.");
}

void bind_window(nb::module_& m) {
    nb::enum_<pvk::WindowMode>(m, "WindowMode", "How the window occupies the screen.")
        .value("WINDOWED", pvk::WindowMode::Windowed, "Decorated window.")
        .value("BORDERLESS", pvk::WindowMode::Borderless,
               "Fullscreen at the desktop resolution (no video mode change).")
        .value("FULLSCREEN", pvk::WindowMode::Fullscreen, "Exclusive fullscreen.");

    auto window = nb::class_<pvk::Window>(m, "Window", "A desktop window that a Renderer can draw into.");
    window.def(
            "__init__",
            [](pvk::Window* self, std::string title, int width, int height, pvk::WindowMode mode,
               bool resizable, bool visible, bool decorated) {
                pvk::WindowConfig config;
                config.title = std::move(title);
                config.width = width;
                config.height = height;
                config.mode = mode;
                config.resizable = resizable;
                config.visible = visible;
                config.decorated = decorated;
                new (self) pvk::Window(config);
            },
            "title"_a = "PyVkGame", "width"_a = 1280, "height"_a = 720,
            "mode"_a = pvk::WindowMode::Windowed, "resizable"_a = true, "visible"_a = true,
            "decorated"_a = true)
        .def_prop_ro("should_close", &pvk::Window::should_close,
                     "True once the user asked to close the window (or close() was called).")
        .def("close", [](pvk::Window& w) { w.request_close(true); },
             "Ask the window to close: should_close becomes True.")
        .def("cancel_close", [](pvk::Window& w) { w.request_close(false); },
             "Clear a close request (e.g. to show a 'quit?' dialog instead).")
        .def("poll_events", &pvk::Window::poll_events,
             nb::call_guard<nb::gil_scoped_release>(),
             "Start a new input frame: process OS events (keyboard, mouse, window) and read "
             "gamepads. Call once per frame.")
        .def_prop_ro("size", &pvk::Window::size, "Window size in screen coordinates.")
        .def_prop_ro("framebuffer_size", &pvk::Window::framebuffer_size,
                     "Drawable size in pixels.")
        .def_prop_ro("content_scale", &pvk::Window::content_scale, "OS DPI scale factors.")
        .def_prop_ro("minimized", &pvk::Window::minimized)
        .def_prop_rw("mode", &pvk::Window::mode, &pvk::Window::set_mode)
        .def_prop_rw("title", &pvk::Window::title, &pvk::Window::set_title)
        .def("show", &pvk::Window::show)
        .def("hide", &pvk::Window::hide)
        .def("is_key_down", &pvk::Window::is_key_down, "key"_a,
             "Raw key state, using the codes in pyvkgame.keys (same as keyboard.down).");
    bind_input(m, window);
}

}  // namespace

void bind_core(nb::module_& m) {
    bind_probe(m);
    bind_window(m);
}

}  // namespace pvkpy
