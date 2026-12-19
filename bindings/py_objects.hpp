#pragma once

#include <nanobind/nanobind.h>

#include <filesystem>
#include <memory>
#include <string>

#include "frame/renderer.hpp"
#include "platform/window.hpp"
#include "raytracing/ray_tracing.hpp"

#include "core/error.hpp"
#include "resources/resources.hpp"
#include "shader/shader.hpp"

namespace pvkpy {

namespace nb = nanobind;

/// Python-side handle objects. They share ownership of the ResourceManager, so they stay
/// safe after Renderer.close(): every method then raises instead of touching freed memory.
struct PyTexture {
    std::shared_ptr<pvk::ResourceManager> rm;
    pvk::Handle handle;
    PyTexture(std::shared_ptr<pvk::ResourceManager> r, pvk::Handle h) : rm(std::move(r)), handle(h) {}
    // Owning handles: never copied (a copy's destructor would release the resource).
    PyTexture(const PyTexture&) = delete;
    PyTexture& operator=(const PyTexture&) = delete;
    PyTexture(PyTexture&& o) noexcept : rm(std::move(o.rm)), handle(o.handle) {}
    ~PyTexture() { release(); }
    void release() {
        if (rm) rm->destroy_texture(handle);
        rm.reset();
    }
    const pvk::TextureInfo& info() const {
        if (!rm || !rm->alive()) throw pvk::Error("Texture was released (or its renderer closed)");
        const pvk::TextureInfo* i = rm->texture_info(handle);
        if (i == nullptr) throw pvk::Error("Texture was released");
        return *i;
    }
};

struct PyBuffer {
    std::shared_ptr<pvk::ResourceManager> rm;
    pvk::Handle handle;
    PyBuffer(std::shared_ptr<pvk::ResourceManager> r, pvk::Handle h) : rm(std::move(r)), handle(h) {}
    // Owning handles: never copied (a copy's destructor would release the resource).
    PyBuffer(const PyBuffer&) = delete;
    PyBuffer& operator=(const PyBuffer&) = delete;
    PyBuffer(PyBuffer&& o) noexcept : rm(std::move(o.rm)), handle(o.handle) {}
    ~PyBuffer() { release(); }
    void release() {
        if (rm) rm->destroy_buffer(handle);
        rm.reset();
    }
    const pvk::GpuBuffer& get() const {
        if (!rm || !rm->alive()) throw pvk::Error("Buffer was released (or its renderer closed)");
        const pvk::GpuBuffer* b = rm->buffer(handle);
        if (b == nullptr) throw pvk::Error("Buffer was released");
        return *b;
    }
};

struct PyPipeline {
    std::shared_ptr<pvk::ResourceManager> rm;
    pvk::Handle handle;
    PyPipeline(std::shared_ptr<pvk::ResourceManager> r, pvk::Handle h) : rm(std::move(r)), handle(h) {}
    // Owning handles: never copied (a copy's destructor would release the resource).
    PyPipeline(const PyPipeline&) = delete;
    PyPipeline& operator=(const PyPipeline&) = delete;
    PyPipeline(PyPipeline&& o) noexcept : rm(std::move(o.rm)), handle(o.handle) {}
    ~PyPipeline() { release(); }
    void release() {
        if (rm) rm->destroy_pipeline(handle);
        rm.reset();
    }
    const pvk::Pipeline& get() const {
        if (!rm || !rm->alive()) throw pvk::Error("Pipeline was released (or its renderer closed)");
        const pvk::Pipeline* p = rm->pipeline(handle);
        if (p == nullptr) throw pvk::Error("Pipeline was released");
        return *p;
    }
};

/// Bottom-level acceleration structure (triangles), placed in scenes by instances.
struct PyRayGeometry {
    std::shared_ptr<pvk::RayTracing> rt;
    pvk::Handle handle;
    PyRayGeometry(std::shared_ptr<pvk::RayTracing> r, pvk::Handle h) : rt(std::move(r)), handle(h) {}
    PyRayGeometry(const PyRayGeometry&) = delete;
    PyRayGeometry& operator=(const PyRayGeometry&) = delete;
    ~PyRayGeometry() { release(); }
    void release() {
        if (rt) rt->destroy_geometry(handle);
        rt.reset();
    }
    pvk::RayTracing& get() const {
        if (!rt || !rt->alive()) throw pvk::Error("RayGeometry was released (or its renderer closed)");
        if (!rt->geometry_alive(handle)) throw pvk::Error("RayGeometry was released");
        return *rt;
    }
};

/// Top-level acceleration structure; shaders reach it through its address (uint64_t).
struct PyRayScene {
    std::shared_ptr<pvk::RayTracing> rt;
    pvk::Handle handle;
    PyRayScene(std::shared_ptr<pvk::RayTracing> r, pvk::Handle h) : rt(std::move(r)), handle(h) {}
    PyRayScene(const PyRayScene&) = delete;
    PyRayScene& operator=(const PyRayScene&) = delete;
    ~PyRayScene() { release(); }
    void release() {
        if (rt) rt->destroy_scene(handle);
        rt.reset();
    }
    pvk::RayTracing& get() const {
        if (!rt || !rt->alive()) throw pvk::Error("RayScene was released (or its renderer closed)");
        return *rt;
    }
    [[nodiscard]] std::uint64_t address() const { return get().scene_address(handle); }
};

struct PyShader {
    std::shared_ptr<pvk::ShaderModule> module;
};

/// Pack push constants: raw bytes-like objects are copied; dicts are packed by member name
/// using the pipeline's reflection.
void bind_renderer_2d(nb::class_<pvk::Renderer>& cls);
void bind_effects(nb::module_& m, nb::class_<pvk::Renderer>& cls);
void bind_raytracing(nb::module_& m, nb::class_<pvk::Renderer>& cls);
void bind_streamline(nb::module_& m, nb::class_<pvk::Renderer>& cls);
/// Enums used as Renderer() defaults: registered before the Renderer class.
void bind_streamline_types(nb::module_& m);
void prepare_post_effects(pvk::Renderer& r);
std::shared_ptr<pvk::ShaderModule> resolve_shader(pvk::Renderer& r, nb::handle obj,
                                                  pvk::ShaderStage expected);
/// A file system path from a Python str or os.PathLike, decoded as UTF-8 (Windows too).
std::filesystem::path to_path(nb::handle obj);

std::vector<std::uint8_t> pack_push_constants(const pvk::Pipeline& pipeline, nb::handle value);

inline std::string encode_utf8(const std::u32string& s) {
    std::string out;
    for (char32_t c : s) {
        if (c < 0x80) {
            out += char(c);
        } else if (c < 0x800) {
            out += char(0xC0 | (c >> 6));
            out += char(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += char(0xE0 | (c >> 12));
            out += char(0x80 | ((c >> 6) & 0x3F));
            out += char(0x80 | (c & 0x3F));
        } else {
            out += char(0xF0 | (c >> 18));
            out += char(0x80 | ((c >> 12) & 0x3F));
            out += char(0x80 | ((c >> 6) & 0x3F));
            out += char(0x80 | (c & 0x3F));
        }
    }
    return out;
}

void bind_core(nb::module_& m);
void bind_input(nb::module_& m, nb::class_<pvk::Window>& window);
void bind_resources(nb::module_& m);
void bind_renderer(nb::module_& m);
void bind_2d(nb::module_& m);
void bind_color_helpers(nb::module_& m);

}  // namespace pvkpy
