#include <nanobind/nanobind.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/string_view.h>

#include "core/error.hpp"
#include "core/version.hpp"
#include "core/vulkan_probe.hpp"
#include "py_objects.hpp"

namespace nb = nanobind;
using namespace nb::literals;

NB_MODULE(_core, m) {
    m.doc() = "PyVkGame native core";

    nb::exception<pvk::Error>(m, "PyVkGameError", PyExc_RuntimeError);

    m.def("version", &pvk::version, "Version of the native core.");
    m.def("build_type", &pvk::build_type, "'Debug' or 'Release'.");
    m.def("format_version", &pvk::format_version, "packed"_a,
          "Format a packed Vulkan version as 'major.minor.patch'.");

    pvkpy::bind_core(m);
    pvkpy::bind_resources(m);
    pvkpy::bind_2d(m);
    pvkpy::bind_renderer(m);
    pvkpy::bind_color_helpers(m);
}
