#include <nanobind/nanobind.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/pair.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/string_view.h>
#include <nanobind/stl/vector.h>

#include "core/error.hpp"
#include "core/version.hpp"
#include "core/vulkan_probe.hpp"
#include "frame/renderer.hpp"
#include "platform/window.hpp"

namespace nb = nanobind;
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

    nb::class_<pvk::Window>(m, "Window", "A desktop window that a Renderer can draw into.")
        .def(
            "__init__",
            [](pvk::Window* self, std::string title, int width, int height, pvk::WindowMode mode,
               bool resizable, bool visible) {
                pvk::WindowConfig config;
                config.title = std::move(title);
                config.width = width;
                config.height = height;
                config.mode = mode;
                config.resizable = resizable;
                config.visible = visible;
                new (self) pvk::Window(config);
            },
            "title"_a = "PyVkGame", "width"_a = 1280, "height"_a = 720,
            "mode"_a = pvk::WindowMode::Windowed, "resizable"_a = true, "visible"_a = true)
        .def_prop_ro("should_close", &pvk::Window::should_close,
                     "True once the user asked to close the window (or close() was called).")
        .def("close", [](pvk::Window& w) { w.request_close(true); },
             "Ask the window to close: should_close becomes True.")
        .def("poll_events", &pvk::Window::poll_events,
             nb::call_guard<nb::gil_scoped_release>(), "Process pending OS events.")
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
             "Raw key state, using the codes in pyvkgame.keys.");
}

void bind_renderer(nb::module_& m) {
    nb::class_<pvk::Renderer>(m, "Renderer", "Vulkan renderer bound to one window.")
        .def(
            "__init__",
            [](pvk::Renderer* self, pvk::Window& window, bool vsync, std::optional<bool> validation,
               std::optional<std::string> device, std::string app_name) {
                pvk::RendererConfig config;
                config.vsync = vsync;
                config.context.validation = validation;
                config.context.device = std::move(device);
                config.context.app_name = std::move(app_name);
                new (self) pvk::Renderer(window, config);
            },
            "window"_a, "vsync"_a = true, "validation"_a = nb::none(), "device"_a = nb::none(),
            "app_name"_a = "PyVkGame", nb::keep_alive<1, 2>())
        .def("begin_frame", &pvk::Renderer::begin_frame, nb::call_guard<nb::gil_scoped_release>(),
             "Start a frame. Returns False when nothing can be drawn (e.g. minimised window).")
        .def("end_frame", &pvk::Renderer::end_frame, nb::call_guard<nb::gil_scoped_release>(),
             "Submit and present the frame started by begin_frame().")
        .def_prop_ro("in_frame", &pvk::Renderer::in_frame)
        .def_prop_rw(
            "clear_color",
            [](const pvk::Renderer& r) {
                const pvk::Color c = r.clear_color();
                return nb::make_tuple(c.r, c.g, c.b, c.a);
            },
            [](pvk::Renderer& r, nb::sequence value) {
                const std::size_t n = nb::len(value);
                if (n != 3 && n != 4) throw nb::value_error("clear_color needs 3 or 4 components");
                pvk::Color c;
                c.r = nb::cast<float>(value[0]);
                c.g = nb::cast<float>(value[1]);
                c.b = nb::cast<float>(value[2]);
                c.a = n == 4 ? nb::cast<float>(value[3]) : 1.0f;
                r.set_clear_color(c);
            },
            "Background colour as (r, g, b[, a]) floats in [0, 1], in sRGB.")
        .def_prop_rw("vsync", &pvk::Renderer::vsync, &pvk::Renderer::set_vsync)
        .def_prop_ro("swapchain_size",
                     [](const pvk::Renderer& r) {
                         const VkExtent2D e = r.swapchain_extent();
                         return std::make_pair(e.width, e.height);
                     })
        .def_prop_ro("present_mode",
                     [](const pvk::Renderer& r) { return std::string(r.present_mode()); })
        .def_prop_ro("swapchain_image_count", &pvk::Renderer::swapchain_image_count)
        .def_prop_ro("frame_count", &pvk::Renderer::frame_count)
        .def_prop_ro("swapchain_rebuilds", &pvk::Renderer::swapchain_rebuilds)
        .def_prop_ro("device",
                     [](const pvk::Renderer& r) { return r.context().device_info(); },
                     "DeviceInfo of the GPU in use.")
        .def_prop_ro("validation_enabled",
                     [](const pvk::Renderer& r) { return r.context().validation_enabled(); })
        .def_prop_ro("validation_errors",
                     [](const pvk::Renderer& r) { return r.context().validation_stats().errors; })
        .def_prop_ro("validation_warnings",
                     [](const pvk::Renderer& r) { return r.context().validation_stats().warnings; })
        .def("close", &pvk::Renderer::close, nb::call_guard<nb::gil_scoped_release>(),
             "Wait for the GPU and release all resources. Safe to call twice.")
        .def("__enter__", [](pvk::Renderer& r) -> pvk::Renderer& { return r; },
             nb::rv_policy::reference)
        .def("__exit__", [](pvk::Renderer& r, nb::args) { r.close(); });
}

}  // namespace

NB_MODULE(_core, m) {
    m.doc() = "PyVkGame native core";

    nb::exception<pvk::Error>(m, "PyVkGameError", PyExc_RuntimeError);

    m.def("version", &pvk::version, "Version of the native core.");
    m.def("build_type", &pvk::build_type, "'Debug' or 'Release'.");
    m.def("format_version", &pvk::format_version, "packed"_a,
          "Format a packed Vulkan version as 'major.minor.patch'.");

    bind_probe(m);
    bind_window(m);
    bind_renderer(m);
}
