// M5 bindings: effects and post-processing, storage textures and compute helpers,
// debug labels, external shader compilers.
#include <nanobind/nanobind.h>
#include <nanobind/stl/array.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "frame/renderer.hpp"
#include "py_objects.hpp"
#include "shader/shader.hpp"

namespace pvkpy {

using namespace nb::literals;

namespace {

/// A fullscreen effect: a pipeline plus its parameter values.
struct PyEffect {
    nb::object pipeline_object;  ///< the Python Pipeline (shared ownership)
    nb::dict params;
    pvk::Filter filter = pvk::Filter::Linear;
    PyPipeline& pipeline() const { return nb::cast<PyPipeline&>(pipeline_object); }
};

/// Holds a Python callable; acquires the GIL to call or release it (the renderer may call
/// it from begin_frame(), which runs without the GIL).
struct PyCallable {
    nb::object fn;
    ~PyCallable() {
        nb::gil_scoped_acquire gil;
        fn.reset();
    }
};

struct LabelScope {
    pvk::Renderer* renderer;
    std::string name;
};

std::vector<std::uint8_t> pack_effect(const PyEffect& e) {
    return pack_push_constants(e.pipeline().get(), e.params);
}

}  // namespace

/// Called by end_frame() with the GIL held: pack the post chain stored on the Python object.
void prepare_post_effects(pvk::Renderer& r) {
    nb::object self = nb::find(&r);
    std::vector<pvk::PostEffect> chain;
    if (self.is_valid() && nb::hasattr(self, "_post_effects")) {
        // Explicit object → list cast: MSVC rejects converting the attribute accessor directly.
        const nb::object stored = self.attr("_post_effects");
        const nb::list effects = nb::cast<nb::list>(stored);
        for (nb::handle item : effects) {
            const PyEffect& e = nb::cast<const PyEffect&>(item);
            chain.push_back({e.pipeline().handle, pack_effect(e), e.filter});
        }
    }
    r.set_post_effects(std::move(chain));
}

void bind_effects(nb::module_& m, nb::class_<pvk::Renderer>& cls) {
    nb::enum_<pvk::TextureFormat>(m, "TextureFormat")
        .value("RGBA8_SRGB", pvk::TextureFormat::Rgba8Srgb)
        .value("RGBA8", pvk::TextureFormat::Rgba8Unorm)
        .value("RGBA16F", pvk::TextureFormat::Rgba16Float)
        .value("RGBA32F", pvk::TextureFormat::Rgba32Float)
        .value("R32F", pvk::TextureFormat::R32Float);

    nb::class_<PyEffect>(m, "Effect",
                         "A fullscreen fragment shader with parameters. Members named source, "
                         "sampler_index, source_size, resolution, time and frame are filled in "
                         "automatically; set the others with effect['name'] = value.")
        .def_prop_ro("pipeline", [](PyEffect& e) { return e.pipeline_object; })
        .def_prop_ro("params", [](PyEffect& e) { return e.params; })
        .def_rw("filter", &PyEffect::filter, "How the effect samples its source.")
        .def_prop_ro("push_constants", [](PyEffect& e) -> nb::object {
            return e.pipeline_object.attr("push_constants");
        })
        .def("__getitem__", [](PyEffect& e, const std::string& k) -> nb::object { return e.params[k.c_str()]; },
             nb::sig("def __getitem__(self, name: str, /) -> typing.Any"))
        .def("__setitem__", [](PyEffect& e, const std::string& k, nb::handle v) {
            const auto& members = e.pipeline().get().push_constants;
            if (std::none_of(members.begin(), members.end(), [&](const auto& m) { return m.name == k; })) {
                throw nb::key_error(("effect has no parameter '" + k + "'").c_str());
            }
            e.params[k.c_str()] = v;
        })
        .def("__repr__", [](PyEffect& e) { return "<Effect '" + e.pipeline().get().name + "'>"; });

    nb::class_<LabelScope>(m, "DebugGroup", "Context manager returned by Renderer.debug_group().")
        .def("__enter__", [](LabelScope& s) { s.renderer->push_label(s.name); })
        .def("__exit__", [](LabelScope& s, nb::args) { s.renderer->pop_label(); });

    cls.def(
           "create_storage_texture",
           [](pvk::Renderer& r, std::uint32_t width, std::uint32_t height, pvk::TextureFormat format) {
               auto& rm = r.resources();
               return new PyTexture{rm, rm->create_storage_texture(width, height, format)};
           },
           "width"_a, "height"_a, "format"_a = pvk::TextureFormat::Rgba16Float,
           nb::rv_policy::take_ownership,
           "A texture compute shaders write with imageStore(pvk_images[index], ...) and anything "
           "can sample. Starts cleared to zero.")
        .def_prop_ro("storage_textures_supported",
                     [](const pvk::Renderer& r) { return r.resources()->storage_supported(); })
        .def(
            "dispatch_for",
            [](pvk::Renderer& r, const PyPipeline& pipeline, std::uint32_t width,
               std::uint32_t height, std::uint32_t depth, nb::handle push) {
                const auto& p = pipeline.get();
                auto groups = [](std::uint32_t n, std::uint32_t size) {
                    return size == 0 ? 1u : (n + size - 1) / size;
                };
                const auto bytes = pack_push_constants(p, push);
                r.dispatch(pipeline.handle, groups(width, p.workgroup_size[0]),
                           groups(height, p.workgroup_size[1]), groups(depth, p.workgroup_size[2]),
                           bytes);
            },
            "pipeline"_a, "width"_a, "height"_a = 1, "depth"_a = 1, "push"_a = nb::none(),
            "Dispatch enough workgroups to cover width × height × depth invocations.")
        .def(
            "load_effect",
            [](pvk::Renderer& r, nb::handle fragment, pvk::BlendMode blend, pvk::Filter filter,
               std::optional<std::string> name) {
                auto fs = resolve_shader(r, fragment, pvk::ShaderStage::Fragment);
                auto& rm = r.resources();
                const pvk::Handle h =
                    r.create_pipeline(fs, nullptr, blend, pvk::Topology::Triangles, name.value_or(fs->name));
                nb::object pipeline = nb::cast(new PyPipeline{rm, h}, nb::rv_policy::take_ownership);
                return PyEffect{std::move(pipeline), nb::dict(), filter};
            },
            "fragment"_a, "blend"_a = pvk::BlendMode::None, "filter"_a = pvk::Filter::Linear,
            "name"_a = nb::none(),
            "Build a fullscreen effect from a fragment shader (file path or Shader). It gets "
            "v_uv at location 0. File-based effects follow hot reload.")
        .def(
            "apply",
            [](pvk::Renderer& r, PyEffect& effect, const PyTexture& source, std::optional<nb::dict> params) {
                nb::dict merged;
                for (auto [k, v] : effect.params) merged[k] = v;
                if (params) for (auto [k, v] : *params) merged[k] = v;
                PyPipeline& pipeline = effect.pipeline();
                const auto bytes = pack_push_constants(pipeline.get(), merged);
                r.apply_effect(pipeline.handle, source.handle, bytes, effect.filter);
            },
            "effect"_a, "source"_a, "params"_a = nb::none(),
            "Draw `effect` over the whole current target, reading `source` (a texture or render "
            "target other than the current target). params override effect.params for this call.")
        .def_prop_rw(
            "post_effects",
            [](nb::handle self) -> nb::list {
                if (!nb::hasattr(self, "_post_effects")) return nb::list();
                const nb::object stored = self.attr("_post_effects");
                return nb::cast<nb::list>(stored);
            },
            [](nb::handle self, nb::handle effects) {
                nb::list chain;
                if (!effects.is_none()) {
                    for (nb::handle e : effects) {
                        if (!nb::isinstance<PyEffect>(e)) throw nb::type_error("post_effects takes Effect objects");
                        chain.append(e);
                    }
                }
                nb::setattr(self, "_post_effects", chain);
            },
            nb::for_setter("effects"_a.none()),
            "Effects applied to the canvas, in order, before it is shown. Their parameters "
            "are read at every end_frame().")
        .def(
            "debug_group",
            [](pvk::Renderer& r, std::string name) { return LabelScope{&r, std::move(name)}; },
            "name"_a, nb::keep_alive<0, 1>(),
            "Context manager labelling the GPU work inside it (RenderDoc, Nsight, validation).")
        .def_prop_ro("time", &pvk::Renderer::time, "Seconds since the renderer was created.")
        .def(
            "register_compiler",
            [](pvk::Renderer& r, const std::string& extension, nb::object compile) {
                auto holder = std::make_shared<PyCallable>(PyCallable{std::move(compile)});
                r.shaders().register_compiler(
                    extension, [holder](const std::filesystem::path& path, pvk::ShaderStage stage,
                                        const pvk::Defines& defines) {
                        nb::gil_scoped_acquire gil;
                        nb::dict d;
                        for (const auto& [k, v] : defines) d[k.c_str()] = v;
                        nb::object result;
                        try {
                            result = holder->fn(path.string(), stage, d);
                        } catch (nb::python_error& e) {
                            throw pvk::Error(e.what());
                        }
                        nb::bytes data = nb::cast<nb::bytes>(result);
                        if (data.size() % 4 != 0) throw pvk::Error("compiler returned invalid SPIR-V");
                        std::vector<std::uint32_t> words(data.size() / 4);
                        std::memcpy(words.data(), data.c_str(), data.size());
                        return words;
                    });
            },
            "extension"_a, "compile"_a,
            "Compile files with this extension through compile(path, stage, defines) -> SPIR-V "
            "bytes (see pyvkgame.compilers for Slang and HLSL).")
        .def("unregister_compiler",
             [](pvk::Renderer& r, const std::string& ext) { r.shaders().unregister_compiler(ext); },
             "extension"_a)
        .def_prop_ro("compiler_extensions",
                     [](const pvk::Renderer& r) { return r.shaders().registered_extensions(); });
}

}  // namespace pvkpy
