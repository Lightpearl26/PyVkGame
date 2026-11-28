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

std::string to_path(nb::handle obj) {
    return nb::cast<std::string>(nb::module_::import_("os").attr("fspath")(obj));
}

pvk::Defines to_defines(const std::optional<nb::dict>& defines) {
    pvk::Defines out;
    if (!defines) return out;
    for (auto [key, value] : *defines) {
        out[nb::cast<std::string>(key)] =
            value.is_none() ? std::string() : nb::cast<std::string>(nb::str(value));
    }
    return out;
}

std::shared_ptr<pvk::ShaderModule> resolve_shader(pvk::Renderer& r, nb::handle obj,
                                                  pvk::ShaderStage expected) {
    if (nb::isinstance<PyShader>(obj)) return nb::cast<PyShader&>(obj).module;
    auto module = r.shaders().load_file(to_path(obj), std::nullopt);
    if (module.reflection.stage != expected) {
        throw pvk::Error(module.name + " is a " + pvk::stage_name(module.reflection.stage) +
                         " shader, expected " + pvk::stage_name(expected));
    }
    return std::make_shared<pvk::ShaderModule>(std::move(module));
}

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
    nb::class_<pvk::Renderer>(m, "Renderer", "Vulkan renderer bound to one window.")
        .def(
            "__init__",
            [](pvk::Renderer* self, pvk::Window& window, bool vsync, std::optional<bool> validation,
               std::optional<std::string> device, std::string app_name, nb::object cache_dir) {
                pvk::RendererConfig config;
                config.vsync = vsync;
                config.context.validation = validation;
                config.context.device = std::move(device);
                config.context.app_name = std::move(app_name);
                if (!cache_dir.is_none()) config.cache_dir = std::filesystem::path(to_path(cache_dir));
                new (self) pvk::Renderer(window, config);
            },
            "window"_a, "vsync"_a = true, "validation"_a = nb::none(), "device"_a = nb::none(),
            "app_name"_a = "PyVkGame", "cache_dir"_a = nb::none(), nb::keep_alive<1, 2>(),
            "cache_dir: shader/pipeline cache folder (None = default, '' = disabled).")
        // ---- frame loop
        .def("begin_frame", &pvk::Renderer::begin_frame, nb::call_guard<nb::gil_scoped_release>(),
             "Start a frame. Returns False when nothing can be drawn (e.g. minimised window).")
        .def(
            "end_frame",
            [](pvk::Renderer& r, bool capture) -> nb::object {
                std::optional<pvk::Capture> result;
                {
                    nb::gil_scoped_release release;
                    result = r.end_frame(capture);
                }
                if (!result) return nb::none();
                return capture_to_numpy(std::move(*result));
            },
            "capture"_a = false,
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
            "Queue a compute dispatch (workgroup counts). Runs before this frame's draws.")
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
            [](pvk::Renderer& r, std::size_t size) {
                auto& rm = r.resources();
                return new PyBuffer{rm, rm->create_buffer(size)};
            },
            "size"_a, nb::rv_policy::take_ownership, "Create a host-mapped GPU storage buffer.")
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
               pvk::Topology topology, std::optional<std::string> name) {
                auto fs = resolve_shader(r, fragment, pvk::ShaderStage::Fragment);
                std::shared_ptr<pvk::ShaderModule> vs_owned;
                const pvk::ShaderModule* vs = nullptr;
                if (vertex.is_none()) {
                    vs = &r.fullscreen_vertex_shader();
                } else {
                    vs_owned = resolve_shader(r, vertex, pvk::ShaderStage::Vertex);
                    vs = vs_owned.get();
                }
                pvk::GraphicsPipelineDesc desc;
                desc.vertex = vs;
                desc.fragment = fs.get();
                desc.color_format = r.swapchain_format();
                desc.blend = blend;
                desc.topology = topology;
                auto& rm = r.resources();
                return new PyPipeline{rm, rm->create_graphics_pipeline(desc, name.value_or(fs->name))};
            },
            "fragment"_a, "vertex"_a = nb::none(), "blend"_a = pvk::BlendMode::Alpha,
            "topology"_a = pvk::Topology::Triangles, "name"_a = nb::none(),
            nb::rv_policy::take_ownership,
            "Build a graphics pipeline drawing into the window. fragment/vertex: Shader objects "
            "or file paths. Without a vertex shader, a fullscreen triangle is used "
            "(draw with vertex_count=3; the fragment shader receives v_uv at location 0).")
        .def(
            "create_compute_pipeline",
            [](pvk::Renderer& r, nb::handle shader, std::optional<std::string> name) {
                auto cs = resolve_shader(r, shader, pvk::ShaderStage::Compute);
                auto& rm = r.resources();
                return new PyPipeline{rm, rm->create_compute_pipeline(*cs, name.value_or(cs->name))};
            },
            "shader"_a, "name"_a = nb::none(), nb::rv_policy::take_ownership)
        // ---- state and stats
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
}

}  // namespace pvkpy
