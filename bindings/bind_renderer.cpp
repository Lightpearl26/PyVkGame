#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/pair.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

#include <cstring>

#include "frame/renderer.hpp"
#include "memory/gpu.hpp"
#include "platform/window.hpp"
#include "py_objects.hpp"
#include "resources/image_loader.hpp"

namespace pvkpy {

using namespace nb::literals;

namespace {

}  // namespace

std::filesystem::path to_path(nb::handle obj) {
    // A narrow std::string would be read in the ANSI code page on Windows: build the path
    // from UTF-8 explicitly.
    const std::string utf8 = nb::cast<std::string>(nb::module_::import_("os").attr("fspath")(obj));
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

namespace {

pvk::Defines to_defines(const std::optional<nb::dict>& defines) {
    pvk::Defines out;
    if (!defines) return out;
    for (auto [key, value] : *defines) {
        out[nb::cast<std::string>(key)] =
            value.is_none() ? std::string() : nb::cast<std::string>(nb::str(value));
    }
    return out;
}

}  // namespace

std::shared_ptr<pvk::ShaderModule> resolve_shader(pvk::Renderer& r, nb::handle obj,
                                                  pvk::ShaderStage expected) {
    if (nb::isinstance<PyShader>(obj)) {
        auto module = nb::cast<PyShader&>(obj).module;
        if (module->reflection.stage != expected) {
            throw pvk::Error(module->name + " is a " + pvk::stage_name(module->reflection.stage) +
                             " shader, expected " + pvk::stage_name(expected));
        }
        return module;
    }
    auto module = r.shaders().load_file(to_path(obj), std::nullopt);
    if (module.reflection.stage != expected) {
        throw pvk::Error(module.name + " is a " + pvk::stage_name(module.reflection.stage) +
                         " shader, expected " + pvk::stage_name(expected));
    }
    return std::make_shared<pvk::ShaderModule>(std::move(module));
}

namespace {

using PixelArray = nb::ndarray<const std::uint8_t, nb::ndim<3>, nb::c_contig, nb::device::cpu>;

PyTexture* make_texture(pvk::Renderer& r, std::uint32_t w, std::uint32_t h, bool srgb,
                        const std::uint8_t* rgba) {
    auto& rm = r.resources();
    const auto format = srgb ? pvk::TextureFormat::Rgba8Srgb : pvk::TextureFormat::Rgba8Unorm;
    return new PyTexture{rm, rm->create_texture(w, h, format, rgba)};
}

nb::object capture_to_numpy(pvk::Capture&& capture) {
    auto* pixels = new std::vector<std::uint8_t>(std::move(capture.rgba));
    nb::capsule owner(pixels, [](void* p) noexcept {
        delete static_cast<std::vector<std::uint8_t>*>(p);
    });
    const std::size_t shape[3] = {capture.height, capture.width, 4};
    return nb::cast(nb::ndarray<nb::numpy, std::uint8_t, nb::ndim<3>>(pixels->data(), 3, shape, owner));
}

}  // namespace

void bind_renderer(nb::module_& m) {
    bind_streamline_types(m);
    auto cls = nb::class_<pvk::Renderer>(m, "Renderer", "Vulkan renderer bound to one window.",
                                         nb::dynamic_attr());
    cls.def(
            "__init__",
            [](pvk::Renderer* self, pvk::Window& window, bool vsync, std::optional<bool> validation,
               std::optional<std::string> device, std::string app_name, nb::object cache_dir,
               std::optional<std::pair<std::uint32_t, std::uint32_t>> logical_size,
               pvk::ScaleMode scale_mode, pvk::Filter scale_filter, bool hot_reload,
               bool streamline, pvk::ReflexMode reflex_mode) {
                pvk::RendererConfig config;
                config.logical_size = logical_size;
                config.scale_mode = scale_mode;
                config.scale_filter = scale_filter;
                config.vsync = vsync;
                config.context.validation = validation;
                config.context.device = std::move(device);
                config.context.app_name = std::move(app_name);
                config.context.streamline = streamline;
                config.reflex_mode = reflex_mode;
                if (!cache_dir.is_none()) config.cache_dir = to_path(cache_dir);
                new (self) pvk::Renderer(window, config);
                self->set_auto_reload(hot_reload);
            },
            "window"_a, "vsync"_a = true, "validation"_a = nb::none(), "device"_a = nb::none(),
            "app_name"_a = "PyVkGame", "cache_dir"_a = nb::none(), "logical_size"_a = nb::none(),
            "scale_mode"_a = pvk::ScaleMode::Fit, "scale_filter"_a = pvk::Filter::Linear,
            "hot_reload"_a = false, "streamline"_a = false,
            "reflex_mode"_a = pvk::ReflexMode::Off, nb::keep_alive<1, 2>(),
            "logical_size: canvas size the game draws in, e.g. (1920, 1080); None follows the "
            "window. cache_dir: shader/pipeline cache folder (None = default, '' = disabled). "
            "streamline: route Vulkan through NVIDIA Streamline for Reflex and DLSS (Windows; "
            "falls back silently to plain Vulkan when unavailable, see streamline_error).")
        // ---- frame loop
        .def("begin_frame", &pvk::Renderer::begin_frame, nb::call_guard<nb::gil_scoped_release>(),
             "Start a frame. Returns False when nothing can be drawn (e.g. minimised window).")
        .def(
            "end_frame",
            [](pvk::Renderer& r, bool capture) -> nb::object {
                if (!r.closed()) prepare_post_effects(r);
                std::optional<pvk::Capture> result;
                {
                    nb::gil_scoped_release release;
                    result = r.end_frame(capture);
                }
                if (!result) return nb::none();
                return capture_to_numpy(std::move(*result));
            },
            "capture"_a = false,
            nb::sig("def end_frame(self, capture: bool = False) -> numpy.typing.NDArray[numpy.uint8] | None"),
            "Submit and present the frame. With capture=True, wait for the GPU and return the "
            "frame as a (height, width, 4) uint8 RGBA numpy array.")
        .def_prop_ro("in_frame", &pvk::Renderer::in_frame)
        .def(
            "draw",
            [](pvk::Renderer& r, const PyPipeline& pipeline, std::uint32_t vertex_count,
               std::uint32_t instance_count, std::uint32_t first_vertex, nb::handle push) {
                const auto bytes = pack_push_constants(pipeline.get(), push);
                r.draw(pipeline.handle, vertex_count, instance_count, first_vertex, bytes);
            },
            "pipeline"_a, "vertex_count"_a = 3, "instance_count"_a = 1, "first_vertex"_a = 0,
            "push"_a = nb::none(),
            "Queue a draw. push: dict of push constant values (by name) or raw bytes.")
        .def(
            "dispatch",
            [](pvk::Renderer& r, const PyPipeline& pipeline, std::uint32_t x, std::uint32_t y,
               std::uint32_t z, nb::handle push) {
                const auto bytes = pack_push_constants(pipeline.get(), push);
                r.dispatch(pipeline.handle, x, y, z, bytes);
            },
            "pipeline"_a, "x"_a, "y"_a = 1, "z"_a = 1, "push"_a = nb::none(),
            "Queue a compute dispatch (workgroup counts). Runs in submission order, between "
             "the draws queued before and after it (barriers are automatic).")
        .def("wait_idle", &pvk::Renderer::wait_idle, nb::call_guard<nb::gil_scoped_release>(),
             "Wait for the GPU to finish all submitted work.")
        // ---- resources
        .def(
            "create_texture",
            [](pvk::Renderer& r, std::optional<PixelArray> pixels, std::uint32_t width,
               std::uint32_t height, bool srgb) {
                if (!pixels) {
                    if (width == 0 || height == 0)
                        throw nb::value_error("pass pixels, or width and height for an empty texture");
                    return make_texture(r, width, height, srgb, nullptr);
                }
                const std::size_t h = pixels->shape(0), w = pixels->shape(1), c = pixels->shape(2);
                if (c == 4) return make_texture(r, std::uint32_t(w), std::uint32_t(h), srgb, pixels->data());
                if (c != 3) throw nb::value_error("pixels must have shape (height, width, 3 or 4)");
                std::vector<std::uint8_t> rgba(w * h * 4, 255);
                for (std::size_t i = 0; i < w * h; ++i) std::memcpy(&rgba[i * 4], pixels->data() + i * 3, 3);
                return make_texture(r, std::uint32_t(w), std::uint32_t(h), srgb, rgba.data());
            },
            "pixels"_a = nb::none(), "width"_a = 0, "height"_a = 0, "srgb"_a = true,
            nb::rv_policy::take_ownership,
            "Create a texture from a (height, width, 3|4) uint8 array, or an empty "
            "(transparent) one of width × height. srgb=False for data textures.")
        .def(
            "load_texture",
            [](pvk::Renderer& r, nb::handle path, bool srgb) {
                const pvk::ImageData img = pvk::load_image(to_path(path));
                return make_texture(r, img.width, img.height, srgb, img.rgba.data());
            },
            "path"_a, "srgb"_a = true, nb::rv_policy::take_ownership,
            "Load PNG/JPEG/BMP/TGA/GIF/PSD/HDR/PNM into a texture.")
        .def(
            "create_buffer",
            [](pvk::Renderer& r, std::size_t size, pvk::MemoryUsage memory) {
                auto& rm = r.resources();
                return new PyBuffer{rm, rm->create_buffer(size, memory)};
            },
            "size"_a, "memory"_a = pvk::MemoryUsage::Shared, nb::rv_policy::take_ownership,
            "Create a GPU storage buffer. memory: BufferMemory.SHARED (default, host-cached), "
            "DYNAMIC (CPU-written, fast GPU reads) or GPU (device-local, fastest for the GPU).")
        // ---- shaders and pipelines
        .def(
            "load_shader",
            [](pvk::Renderer& r, nb::handle path, std::optional<pvk::ShaderStage> stage,
               std::optional<nb::dict> defines) {
                return PyShader{std::make_shared<pvk::ShaderModule>(
                    r.shaders().load_file(to_path(path), stage, to_defines(defines)))};
            },
            "path"_a, "stage"_a = nb::none(), "defines"_a = nb::none(),
            "Load a shader file (.vert/.frag/.comp GLSL or .spv). The stage comes from the "
            "extension unless given.")
        .def(
            "compile_shader",
            [](pvk::Renderer& r, const std::string& source, pvk::ShaderStage stage,
               const std::string& name, std::optional<nb::dict> defines) {
                return PyShader{std::make_shared<pvk::ShaderModule>(
                    r.shaders().compile_source(source, stage, name, to_defines(defines)))};
            },
            "source"_a, "stage"_a, "name"_a = "<source>", "defines"_a = nb::none(),
            "Compile GLSL source code.")
        .def(
            "create_pipeline",
            [](pvk::Renderer& r, nb::handle fragment, nb::handle vertex, pvk::BlendMode blend,
               pvk::Topology topology, std::optional<std::string> name, bool depth_test,
               bool depth_write, pvk::CompareOp depth_compare, pvk::CullMode cull) {
                auto fs = resolve_shader(r, fragment, pvk::ShaderStage::Fragment);
                std::shared_ptr<pvk::ShaderModule> vs;
                if (!vertex.is_none()) vs = resolve_shader(r, vertex, pvk::ShaderStage::Vertex);
                const std::string label = name.value_or(fs->name);
                pvk::PipelineOptions options;
                options.blend = blend;
                options.topology = topology;
                options.depth_test = depth_test;
                options.depth_write = depth_write;
                options.depth_compare = depth_compare;
                options.cull = cull;
                auto& rm = r.resources();
                return new PyPipeline{rm, r.create_pipeline(fs, vs, options, label)};
            },
            "fragment"_a, "vertex"_a = nb::none(), "blend"_a = pvk::BlendMode::Alpha,
            "topology"_a = pvk::Topology::Triangles, "name"_a = nb::none(),
            "depth_test"_a = false, "depth_write"_a = false,
            "depth_compare"_a = pvk::CompareOp::LessOrEqual, "cull"_a = pvk::CullMode::None,
            nb::rv_policy::take_ownership,
            "Build a graphics pipeline that draws into the canvas or a render target. fragment/vertex: Shader objects "
            "or file paths. Without a vertex shader, a fullscreen triangle is used "
            "(draw with vertex_count=3; the fragment shader receives v_uv at location 0). "
            "Pipelines built from files are rebuilt by reload_shaders() when the files change. "
            "depth_test/depth_write: the pipeline draws into targets set with a depth target "
            "(set_target(target, depth=...)) and only there. cull: faces to drop (front faces "
            "are counter-clockwise).")
        .def(
            "create_compute_pipeline",
            [](pvk::Renderer& r, nb::handle shader, std::optional<std::string> name) {
                auto cs = resolve_shader(r, shader, pvk::ShaderStage::Compute);
                auto& rm = r.resources();
                return new PyPipeline{rm, r.create_compute_pipeline(cs, name.value_or(cs->name))};
            },
            "shader"_a, "name"_a = nb::none(), nb::rv_policy::take_ownership)
        .def("reload_shaders", &pvk::Renderer::reload_shaders, nb::call_guard<nb::gil_scoped_release>(),
             "Rebuild pipelines whose shader files or includes changed. Returns how many were "
             "rebuilt; a failed build keeps the previous pipeline (see shader_errors).")
        .def_prop_rw("hot_reload", &pvk::Renderer::auto_reload, &pvk::Renderer::set_auto_reload,
                     "Check shader files for changes every 0.25 s in begin_frame().")
        .def_prop_ro("shader_errors", &pvk::Renderer::shader_errors,
                     "'name: message' for each pipeline whose last reload failed.")
        // ---- state and stats
        .def_prop_rw("vsync", &pvk::Renderer::vsync, &pvk::Renderer::set_vsync)
        .def_prop_ro("swapchain_size",
                     [](const pvk::Renderer& r) {
                         const VkExtent2D e = r.swapchain_extent();
                         return std::make_pair(e.width, e.height);
                     })
        .def_prop_ro("present_mode", [](const pvk::Renderer& r) { return std::string(r.present_mode()); })
        .def_prop_ro("swapchain_image_count", &pvk::Renderer::swapchain_image_count)
        .def_prop_ro("frame_count", &pvk::Renderer::frame_count)
        .def_prop_ro("swapchain_rebuilds", &pvk::Renderer::swapchain_rebuilds)
        .def_prop_ro("device", [](const pvk::Renderer& r) { return r.context().device_info(); },
                     "DeviceInfo of the GPU in use.")
        .def_prop_ro("validation_enabled", [](const pvk::Renderer& r) { return r.context().validation_enabled(); })
        .def_prop_ro("validation_errors", [](const pvk::Renderer& r) { return r.context().validation_stats().errors; })
        .def_prop_ro("validation_warnings", [](const pvk::Renderer& r) { return r.context().validation_stats().warnings; })
        .def_prop_ro("texture_count", [](const pvk::Renderer& r) { return r.resources()->texture_count(); },
                     "Live textures, including the 2 built-in ones.")
        .def_prop_ro("buffer_count", [](const pvk::Renderer& r) { return r.resources()->buffer_count(); })
        .def_prop_ro("pipeline_count", [](const pvk::Renderer& r) { return r.resources()->pipeline_count(); })
        .def_prop_ro("max_textures", [](const pvk::Renderer& r) { return r.resources()->max_textures(); })
        .def_prop_ro("pending_deletions", [](const pvk::Renderer& r) { return r.gpu().pending_deletions(); },
                     "Released resources waiting for the GPU to finish with them.")
        .def_prop_ro("shader_cache_hits", [](const pvk::Renderer& r) { return r.shaders().cache_hits(); })
        .def_prop_ro("shader_compilations", [](const pvk::Renderer& r) { return r.shaders().compilations(); })
        .def_prop_ro("cache_dir", [](const pvk::Renderer& r) { return r.shaders().cache_dir().string(); },
                     "Shader/pipeline cache folder ('' when disabled).")
        .def_prop_ro("closed", &pvk::Renderer::closed)
        .def("close", &pvk::Renderer::close, nb::call_guard<nb::gil_scoped_release>(),
             "Wait for the GPU and release all resources. Safe to call twice.")
        .def("__enter__", [](pvk::Renderer& r) -> pvk::Renderer& { return r; }, nb::rv_policy::reference)
        .def("__exit__", [](pvk::Renderer& r, nb::args) { r.close(); });
    bind_renderer_2d(cls);
    bind_effects(m, cls);
    bind_raytracing(m, cls);
    bind_streamline(m, cls);
}

}  // namespace pvkpy
