#pragma once

#include <nanobind/nanobind.h>

#include <memory>
#include <string>

#include "frame/renderer.hpp"
#include "platform/window.hpp"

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

struct PyShader {
    std::shared_ptr<pvk::ShaderModule> module;
};

/// Pack push constants: raw bytes-like objects are copied; dicts are packed by member name
/// using the pipeline's reflection.
void bind_renderer_2d(nb::class_<pvk::Renderer>& cls);
void bind_effects(nb::module_& m, nb::class_<pvk::Renderer>& cls);
void prepare_post_effects(pvk::Renderer& r);
std::shared_ptr<pvk::ShaderModule> resolve_shader(pvk::Renderer& r, nb::handle obj,
                                                  pvk::ShaderStage expected);
std::string to_path(nb::handle obj);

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
