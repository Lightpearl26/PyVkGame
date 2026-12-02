#include <nanobind/nanobind.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/pair.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

#include <array>
#include <filesystem>
#include <string>
#include <vector>

#include "py_objects.hpp"
#include "streamline/streamline.hpp"

namespace pvkpy {

using namespace nb::literals;

namespace {

nb::dict latency_dict(const pvk::LatencyReport& r) {
    nb::dict d;
    d["available"] = r.available;
    d["frame_id"] = r.frame_id;
    d["simulation_ms"] = r.simulation_ms;
    d["render_submit_ms"] = r.render_submit_ms;
    d["present_ms"] = r.present_ms;
    d["driver_ms"] = r.driver_ms;
    d["os_queue_ms"] = r.os_queue_ms;
    d["gpu_render_ms"] = r.gpu_render_ms;
    d["gpu_frame_ms"] = r.gpu_frame_ms;
    d["total_ms"] = r.total_ms;
    return d;
}

}  // namespace

void bind_streamline_types(nb::module_& m) {
    nb::enum_<pvk::ReflexMode>(m, "ReflexMode", "NVIDIA Reflex low-latency mode.")
        .value("OFF", pvk::ReflexMode::Off, "Latency markers only.")
        .value("LOW_LATENCY", pvk::ReflexMode::LowLatency,
               "Sleep the CPU so frames don't queue in front of the GPU.")
        .value("BOOST", pvk::ReflexMode::Boost,
               "LOW_LATENCY + keep GPU clocks up when the CPU is the bottleneck.");

    nb::enum_<pvk::DlssQuality>(m, "DlssQuality", "DLSS Super Resolution mode.")
        .value("ULTRA_PERFORMANCE", pvk::DlssQuality::UltraPerformance, "3× upscale.")
        .value("PERFORMANCE", pvk::DlssQuality::Performance, "2× upscale.")
        .value("BALANCED", pvk::DlssQuality::Balanced, "About 1.72× upscale.")
        .value("QUALITY", pvk::DlssQuality::Quality, "1.5× upscale.")
        .value("DLAA", pvk::DlssQuality::Dlaa, "No upscale: anti-aliasing only.");
}

void bind_streamline(nb::module_& m, nb::class_<pvk::Renderer>& cls) {

    m.def(
        "streamline_info",
        [] {
            const pvk::StreamlineRuntimeInfo info = pvk::streamline_runtime_info();
            nb::dict d;
            d["compiled"] = info.compiled;
            d["sdk_version"] = info.sdk_version;
            d["runtime_dir"] = info.runtime_dir;
            nb::dict files;
            for (const auto& [name, present] : info.files) files[name.c_str()] = present;
            d["files"] = files;
            d["core"] = info.core;
            d["reflex"] = info.reflex;
            d["dlss"] = info.dlss;
            return d;
        },
        "What the Streamline module can find, without loading any DLL: compiled (built with "
        "the SDK), sdk_version, runtime_dir, files (DLL name → present), and core/reflex/dlss "
        "(the DLLs each part needs are all there).");
    m.def(
        "set_streamline_search_paths",
        [](const std::vector<std::string>& paths) {
            std::vector<std::filesystem::path> out;
            for (const auto& p : paths) out.emplace_back(std::u8string(p.begin(), p.end()));
            pvk::streamline_set_search_paths(std::move(out));
        },
        "paths"_a);
    m.def("dlss_scale_factor", &pvk::dlss_scale_factor, "quality"_a,
          "Output/input scale of a DLSS mode (DLAA = 1).");
    m.def("dlss_quality_for_ratio", &pvk::dlss_quality_for_ratio, "ratio"_a,
          "The DLSS mode whose scale is closest to output/input.");

    cls.def_prop_ro("streamline_active", &pvk::Renderer::streamline_active,
                    "Vulkan goes through NVIDIA Streamline (Renderer(streamline=True) and the "
                    "runtime was found).")
        .def_prop_ro("streamline_error", &pvk::Renderer::streamline_error,
                     "Why Streamline, Reflex or DLSS is unavailable ('' when all work).")
        .def("begin_simulation", &pvk::Renderer::begin_simulation,
             nb::call_guard<nb::gil_scoped_release>(),
             "Start the frame's game logic (Reflex sleep + simulation marker). Call it before "
             "polling input and updating; begin_frame() calls it if you did not. No-op without "
             "Streamline.")
        .def_prop_ro("reflex_available", &pvk::Renderer::reflex_available)
        .def_prop_ro("reflex_low_latency_available", &pvk::Renderer::reflex_low_latency_available,
                     "The driver reports Reflex low-latency mode as usable.")
        .def_prop_rw("reflex_mode", &pvk::Renderer::reflex_mode, &pvk::Renderer::set_reflex_mode)
        .def_prop_rw("reflex_frame_limit_us", &pvk::Renderer::reflex_frame_limit_us,
                     &pvk::Renderer::set_reflex_frame_limit_us,
                     "Reflex frame limiter, microseconds per frame (0 = off).")
        .def(
            "latency_report",
            [](const pvk::Renderer& r) { return latency_dict(r.latency_report()); },
            "Latest Reflex latency report in milliseconds: simulation_ms, render_submit_ms, "
            "present_ms, driver_ms, os_queue_ms, gpu_render_ms, gpu_frame_ms, total_ms "
            "(available=False until Reflex has data).")
        .def_prop_ro("dlss_available", &pvk::Renderer::dlss_available,
                     "DLSS Super Resolution can run (Streamline + RTX GPU + DLLs).")
        .def_prop_ro("dlss_active", &pvk::Renderer::dlss_active,
                     "DLSS upscaled the last presented frame.")
        .def_prop_ro("dlss_quality", &pvk::Renderer::dlss_quality,
                     "Mode chosen for the canvas/window ratio (None when DLSS is not in use).")
        .def_prop_ro("dlss_status", &pvk::Renderer::dlss_status,
                     "Why DLSS did not run on the last frame ('' when it did).")
        .def("dlss_render_size", &pvk::Renderer::dlss_render_size, "quality"_a,
             "Canvas size DLSS recommends for `quality` at the current window size.")
        .def("dlss_reset", &pvk::Renderer::dlss_reset,
             "Drop the DLSS history on the next frame (scene cut, teleport).")
        .def_prop_rw("motion_camera", &pvk::Renderer::motion_camera,
                     &pvk::Renderer::set_motion_camera, nb::arg("camera").none(),
                     "Camera used for DLSS motion vectors. None: the camera that drew the most "
                     "sprites on the canvas this frame.")
        .def_prop_rw(
            "motion_view_proj",
            [](const pvk::Renderer& r) -> nb::object {
                const auto m = r.motion_view_proj();
                if (!m) return nb::none();
                nb::object np = nb::module_::import_("numpy");
                nb::list values;
                for (float v : *m) values.append(v);
                return np.attr("array")(values, "float32").attr("reshape")(4, 4);
            },
            [](pvk::Renderer& r, nb::handle value) {
                if (value.is_none()) {
                    r.set_motion_view_proj(std::nullopt);
                    return;
                }
                nb::object np = nb::module_::import_("numpy");
                nb::object arr = np.attr("asarray")(value, "float64");
                const auto size = nb::cast<std::size_t>(arr.attr("size"));
                const auto ndim = nb::cast<std::size_t>(arr.attr("ndim"));
                if (size != 16 || (ndim != 1 && ndim != 2))
                    throw nb::value_error("motion_view_proj must be a 4x4 matrix (or 16 values)");
                if (ndim == 2 && nb::cast<std::size_t>(arr.attr("shape")[0]) != 4)
                    throw nb::value_error("motion_view_proj must be a 4x4 matrix (or 16 values)");
                const nb::object flat_obj = arr.attr("ravel")().attr("tolist")();
                const nb::list flat = nb::cast<nb::list>(flat_obj);
                std::array<float, 16> m{};
                for (std::size_t i = 0; i < 16; ++i) m[i] = nb::cast<float>(flat[i]);
                r.set_motion_view_proj(m);
            },
            nb::arg("value").none(),
            "3D view-projection for DLSS motion vectors, as a 4x4 matrix with clip = M @ "
            "(x, y, z, 1) and depth 0..1 (row-major numpy convention). Set it every frame "
            "with motion_depth: each pixel is reprojected with its depth. None: the 2D camera.")
        .def_prop_rw(
            "motion_depth",
            [](pvk::Renderer& r) -> nb::object {
                nb::object self = nb::find(&r);
                if (r.motion_depth().is_null() || !nb::hasattr(self, "_motion_depth"))
                    return nb::none();
                return self.attr("_motion_depth");
            },
            [](pvk::Renderer& r, nb::handle value) {
                pvk::Handle handle;
                if (!value.is_none()) {
                    PyTexture& t = nb::cast<PyTexture&>(value);
                    (void)t.info();
                    handle = t.handle;
                }
                r.set_motion_depth(handle);
                nb::find(&r).attr("_motion_depth") = value.is_none() ? nb::none() : nb::borrow(value);
            },
            nb::arg("value").none(),
            "Depth target the scene was drawn with (the canvas size), read with "
            "motion_view_proj for DLSS motion vectors.")
        .def(
            "set_motion_sprites",
            [](pvk::Renderer& r, nb::handle buffer, std::uint32_t count) {
                nb::object self = nb::find(&r);
                if (buffer.is_none()) {
                    r.set_motion_sprites(0, 0);
                    self.attr("_motion_sprites") = nb::none();
                    return;
                }
                PyBuffer& b = nb::cast<PyBuffer&>(buffer);
                const auto& info = b.get();
                if (std::uint64_t(count) * 32u > info.size)
                    throw nb::value_error("set_motion_sprites: count records of 32 bytes do not fit "
                                          "in the buffer");
                r.set_motion_sprites(info.address, count);
                self.attr("_motion_sprites") = nb::make_tuple(nb::borrow(buffer), count);
            },
            "buffer"_a.none(), "count"_a = 0,
            "Moving sprites for DLSS 3D motion vectors: `count` records of 8 float32 in `buffer`: "
            "x0, y0, x1, y1 (canvas pixels), depth (NDC, the farthest of the sprite), unused, mx, my "
            "(previous - current position, pixels). A pixel in a rectangle and not farther than its "
            "sprite moves with it. Set it every frame; None removes them.")
        .def_prop_ro(
            "motion_sprites",
            [](pvk::Renderer& r) -> nb::object {
                nb::object self = nb::find(&r);
                if (r.motion_sprite_count() == 0 || !nb::hasattr(self, "_motion_sprites"))
                    return nb::none();
                return self.attr("_motion_sprites");
            },
            "(buffer, count) given to set_motion_sprites(), or None.")
        .def_prop_ro("dlss_motion_source",
                     [](const pvk::Renderer& r) { return std::string(r.dlss_motion_source()); },
                     "What the last DLSS motion vectors came from: 'camera' or 'view_proj'.");
}

}  // namespace pvkpy
