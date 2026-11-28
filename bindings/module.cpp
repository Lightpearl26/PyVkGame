#include <nanobind/nanobind.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/string_view.h>
#include <nanobind/stl/vector.h>

#include "core/version.hpp"
#include "core/vulkan_probe.hpp"

namespace nb = nanobind;
using namespace nb::literals;

NB_MODULE(_core, m) {
    m.doc() = "PyVkGame native core";

    m.def("version", &pvk::version, "Version of the native core.");
    m.def("build_type", &pvk::build_type, "'Debug' or 'Release'.");
    m.def("format_version", &pvk::format_version, "packed"_a,
          "Format a packed Vulkan version as 'major.minor.patch'.");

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
