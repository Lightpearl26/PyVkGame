#include <nanobind/nanobind.h>
#include <nanobind/stl/array.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

#include <algorithm>
#include <cstring>

#include "py_objects.hpp"

namespace pvkpy {

using namespace nb::literals;

namespace {

/// RAII view on any object supporting the buffer protocol (bytes, bytearray, numpy, ...).
class BytesView {
public:
    explicit BytesView(nb::handle obj) {
        if (PyObject_GetBuffer(obj.ptr(), &view_, PyBUF_C_CONTIGUOUS) != 0) throw nb::python_error();
        ok_ = true;
    }
    ~BytesView() {
        if (ok_) PyBuffer_Release(&view_);
    }
    BytesView(const BytesView&) = delete;
    BytesView& operator=(const BytesView&) = delete;
    [[nodiscard]] const std::uint8_t* data() const { return static_cast<const std::uint8_t*>(view_.buf); }
    [[nodiscard]] std::size_t size() const { return static_cast<std::size_t>(view_.len); }

private:
    Py_buffer view_{};
    bool ok_ = false;
};

bool is_scalar(nb::handle v) {
    return PyNumber_Check(v.ptr()) && !PySequence_Check(v.ptr());
}

void flatten(nb::handle v, std::vector<nb::object>& out) {
    if (PyUnicode_Check(v.ptr()) || PyBytes_Check(v.ptr()))
        throw nb::type_error("strings are not valid push constant values");
    if (nb::isinstance<PyTexture>(v) || nb::isinstance<PyBuffer>(v) || nb::isinstance<PyRayScene>(v) ||
        is_scalar(v)) {
        out.push_back(nb::borrow(v));
        return;
    }
    for (nb::handle item : v) flatten(item, out);
}

std::uint64_t to_integer(nb::handle v, const pvk::PushConstantMember& m) {
    if (nb::isinstance<PyTexture>(v)) return nb::cast<PyTexture&>(v).info().index;
    if (nb::isinstance<PyBuffer>(v)) return nb::cast<PyBuffer&>(v).get().address;
    if (nb::isinstance<PyRayScene>(v)) return nb::cast<PyRayScene&>(v).address();
    if (!is_scalar(v)) throw nb::type_error(("'" + m.name + "' expects a number").c_str());
    nb::int_ i(v);  // accepts bool and numpy integers
    if (m.kind == pvk::ScalarKind::Int) return static_cast<std::uint64_t>(nb::cast<std::int64_t>(i));
    return nb::cast<std::uint64_t>(i);
}

void write_member(std::uint8_t* dst, const pvk::PushConstantMember& m, nb::handle value) {
    if (m.kind == pvk::ScalarKind::Struct || m.kind == pvk::ScalarKind::Other) {
        BytesView raw(value);
        if (raw.size() != m.size)
            throw nb::value_error(("'" + m.name + "' needs " + std::to_string(m.size) + " raw bytes").c_str());
        std::memcpy(dst + m.offset, raw.data(), raw.size());
        return;
    }
    if (m.kind == pvk::ScalarKind::Pointer) {
        const std::uint64_t address = to_integer(value, m);
        std::memcpy(dst + m.offset, &address, 8);
        return;
    }
    std::vector<nb::object> items;
    flatten(value, items);
    const std::uint32_t per_element = m.components;  // rows*cols for matrices
    const std::size_t expected = std::size_t(per_element) * m.array_size;
    if (items.size() != expected) {
        throw nb::value_error(("'" + m.name + "' (" + m.type_name +
                               (m.array_size > 1 ? "[" + std::to_string(m.array_size) + "]" : "") +
                               ") needs " + std::to_string(expected) + " value(s), got " +
                               std::to_string(items.size()))
                                  .c_str());
    }
    const std::uint32_t element_stride = m.size / m.array_size;
    const std::uint32_t rows = per_element / m.columns;
    const std::uint32_t column_stride = m.columns > 1 ? element_stride / m.columns : rows * 4;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const std::size_t element = i / per_element;
        const std::size_t k = i % per_element;  // column-major within a matrix
        const std::size_t column = k / rows, row = k % rows;
        std::uint8_t* p = dst + m.offset + element * element_stride + column * column_stride + row * 4;
        if (m.kind == pvk::ScalarKind::Float) {
            const float f = static_cast<float>(nb::cast<double>(nb::float_(items[i])));
            std::memcpy(p, &f, 4);
        } else {
            const auto v = static_cast<std::uint32_t>(to_integer(items[i], m));
            std::memcpy(p, &v, 4);
        }
    }
}

nb::list push_constant_list(const std::vector<pvk::PushConstantMember>& members) {
    nb::list out;
    for (const auto& m : members) {
        nb::dict d;
        d["name"] = m.name;
        d["type"] = m.type_name;
        d["offset"] = m.offset;
        d["size"] = m.size;
        d["array_size"] = m.array_size;
        out.append(d);
    }
    return out;
}

}  // namespace

std::vector<std::uint8_t> pack_push_constants(const pvk::Pipeline& pipeline, nb::handle value) {
    std::vector<std::uint8_t> out;
    if (value.is_none()) return out;
    if (!nb::isinstance<nb::dict>(value)) {
        BytesView raw(value);
        out.assign(raw.data(), raw.data() + raw.size());
        return out;
    }
    out.assign(pipeline.push_constant_size, 0);
    for (auto [key, item] : nb::cast<nb::dict>(value)) {
        const std::string name = nb::cast<std::string>(key);
        auto it = std::find_if(pipeline.push_constants.begin(), pipeline.push_constants.end(),
                               [&](const pvk::PushConstantMember& m) { return m.name == name; });
        if (it == pipeline.push_constants.end()) {
            std::string known;
            for (const auto& m : pipeline.push_constants) known += (known.empty() ? "" : ", ") + m.name;
            throw nb::key_error(("pipeline '" + pipeline.name + "' has no push constant '" + name +
                                 "' (known: " + (known.empty() ? "none" : known) + ")")
                                    .c_str());
        }
        write_member(out.data(), *it, item);
    }
    return out;
}

void bind_resources(nb::module_& m) {
    nb::enum_<pvk::BlendMode>(m, "BlendMode", "How a pipeline's output combines with the target.")
        .value("NONE", pvk::BlendMode::None)
        .value("ALPHA", pvk::BlendMode::Alpha)
        .value("PREMULTIPLIED", pvk::BlendMode::Premultiplied)
        .value("ADDITIVE", pvk::BlendMode::Additive)
        .value("MULTIPLY", pvk::BlendMode::Multiply);

    nb::enum_<pvk::Topology>(m, "Topology")
        .value("TRIANGLES", pvk::Topology::Triangles)
        .value("TRIANGLE_STRIP", pvk::Topology::TriangleStrip)
        .value("LINES", pvk::Topology::Lines)
        .value("POINTS", pvk::Topology::Points);

    nb::enum_<pvk::CullMode>(m, "CullMode", "Faces a pipeline drops (front = counter-clockwise).")
        .value("NONE", pvk::CullMode::None)
        .value("BACK", pvk::CullMode::Back)
        .value("FRONT", pvk::CullMode::Front);

    nb::enum_<pvk::CompareOp>(m, "CompareOp",
                              "Depth test: a fragment passes when its depth OP the stored depth.")
        .value("LESS", pvk::CompareOp::Less)
        .value("LESS_OR_EQUAL", pvk::CompareOp::LessOrEqual)
        .value("GREATER", pvk::CompareOp::Greater)
        .value("GREATER_OR_EQUAL", pvk::CompareOp::GreaterOrEqual)
        .value("ALWAYS", pvk::CompareOp::Always);

    nb::enum_<pvk::ShaderStage>(m, "ShaderStage")
        .value("VERTEX", pvk::ShaderStage::Vertex)
        .value("FRAGMENT", pvk::ShaderStage::Fragment)
        .value("COMPUTE", pvk::ShaderStage::Compute);

    nb::enum_<pvk::Filter>(m, "Filter").value("NEAREST", pvk::Filter::Nearest).value("LINEAR", pvk::Filter::Linear);
    nb::enum_<pvk::Wrap>(m, "Wrap")
        .value("CLAMP", pvk::Wrap::Clamp)
        .value("REPEAT", pvk::Wrap::Repeat)
        .value("MIRROR", pvk::Wrap::Mirror);
    m.def("sampler_index", &pvk::sampler_index, "filter"_a, "wrap"_a,
          "Index into pvk_samplers[] for a filter/wrap pair (PVK_* constants in GLSL).");
    m.attr("WHITE_TEXTURE") = pvk::ResourceManager::kWhiteTexture;
    m.attr("MISSING_TEXTURE") = pvk::ResourceManager::kMissingTexture;

    nb::class_<PyTexture>(m, "Texture", "A GPU image in the bindless texture table.")
        .def_prop_ro("width", [](const PyTexture& t) { return t.info().width; })
        .def_prop_ro("height", [](const PyTexture& t) { return t.info().height; })
        .def_prop_ro("size", [](const PyTexture& t) {
            return nb::make_tuple(t.info().width, t.info().height);
        })
        .def_prop_ro("index", [](const PyTexture& t) { return t.info().index; },
                     "Position in pvk_textures[] (pass it to shaders).")
        .def_prop_ro("srgb", [](const PyTexture& t) {
            return t.info().format == pvk::TextureFormat::Rgba8Srgb;
        })
        .def_prop_ro("format", [](const PyTexture& t) { return t.info().format; })
        .def_prop_ro("render_target", [](const PyTexture& t) { return t.info().render_target; })
        .def_prop_ro("storage", [](const PyTexture& t) { return t.info().storage; },
                     "Writable from compute shaders as pvk_images[index].")
        .def_prop_ro("valid", [](const PyTexture& t) {
            return t.rm && t.rm->alive() && t.rm->texture_info(t.handle) != nullptr;
        })
        .def(
            "update",
            [](PyTexture& t, nb::handle pixels) {
                const pvk::TextureInfo& info = t.info();
                BytesView raw(pixels);
                const std::size_t needed = std::size_t(info.width) * info.height * 4;
                if (raw.size() != needed) {
                    throw nb::value_error(("update() needs " + std::to_string(needed) +
                                           " bytes of RGBA8 (" + std::to_string(info.width) + "x" +
                                           std::to_string(info.height) + "x4)").c_str());
                }
                t.rm->update_texture(t.handle, raw.data());
            },
            "pixels"_a, "Replace the pixels (RGBA8, same size). Uploaded with the next frame.")
        .def("release", &PyTexture::release,
             "Free the texture now (the GPU copy is destroyed once no frame uses it).")
        .def("__repr__", [](const PyTexture& t) {
            if (!t.rm || !t.rm->alive() || !t.rm->texture_info(t.handle)) return std::string("<Texture (released)>");
            const auto& i = t.info();
            return "<Texture " + std::to_string(i.width) + "x" + std::to_string(i.height) +
                   " index=" + std::to_string(i.index) + (i.format == pvk::TextureFormat::Rgba8Srgb ? " srgb" : " linear") + ">";
        });

    nb::enum_<pvk::MemoryUsage>(m, "BufferMemory",
                                "Where a Buffer lives (Renderer.create_buffer(size, memory)).")
        .value("SHARED", pvk::MemoryUsage::Shared,
               "Host-visible and cached: fast CPU reads and writes, but usually in system RAM, "
               "so the GPU reaches it over PCIe. For small data both sides touch.")
        .value("DYNAMIC", pvk::MemoryUsage::Dynamic,
               "Written by the CPU (sequentially), read fast by the GPU: device-local when the "
               "GPU has resizable BAR. CPU reads are slow. For per-frame data (lights, instances).")
        .value("GPU", pvk::MemoryUsage::GpuOnly,
               "Device-local, not mapped: the fastest for the GPU. Starts zeroed. write() is "
               "staged and applied before the next frame's commands; read() waits for the GPU. "
               "For data the GPU keeps rewriting (particles, simulations, GPU-built sprites).");

    nb::class_<PyBuffer>(m, "Buffer",
                         "GPU storage buffer. Pass it to shaders through a buffer_reference push "
                         "constant (its device address).")
        .def_prop_ro("size", [](const PyBuffer& b) { return b.get().size; })
        .def_prop_ro("address", [](const PyBuffer& b) { return b.get().address; })
        .def_prop_ro("memory", [](const PyBuffer& b) { return b.get().memory; },
                     "The BufferMemory it was created with.")
        .def_prop_ro("mapped", [](const PyBuffer& b) { return b.get().mapped != nullptr; },
                     "The CPU writes and reads it directly (SHARED, DYNAMIC).")
        .def_prop_ro("device_local", [](const PyBuffer& b) { return b.get().device_local; },
                     "The allocation landed in video memory (fast for the GPU).")
        .def(
            "write",
            [](PyBuffer& b, nb::handle data, std::size_t offset) {
                b.get();
                BytesView raw(data);
                if (offset > b.get().size || raw.size() > b.get().size - offset)
                    throw nb::value_error("write() past the end of the buffer");
                b.rm->write_buffer(b.handle, raw.data(), raw.size(), offset);
            },
            "data"_a, "offset"_a = 0,
            "Copy bytes into the buffer. The GPU sees them in frames submitted afterwards. "
            "Mapped buffers are written in place: don't overwrite data that frames in flight "
            "still read. GPU buffers get a staging copy that runs before the next frame.")
        .def(
            "read",
            [](PyBuffer& b, std::int64_t size, std::size_t offset) {
                const pvk::GpuBuffer& buf = b.get();
                const std::size_t n = size < 0 ? buf.size - std::min<std::size_t>(offset, buf.size)
                                               : static_cast<std::size_t>(size);
                if (offset + n > buf.size) throw nb::value_error("read() past the end of the buffer");
                std::string out(n, char{0});
                b.rm->read_buffer(b.handle, out.data(), n, offset);
                return nb::bytes(out.data(), n);
            },
            "size"_a = -1, "offset"_a = 0,
            "Copy bytes out. For mapped buffers, call Renderer.wait_idle() first to see the "
            "GPU's latest writes; GPU buffers wait for the GPU themselves.")
        .def("release", &PyBuffer::release)
        .def("__repr__", [](const PyBuffer& b) {
            if (!b.rm || !b.rm->alive() || !b.rm->buffer(b.handle)) return std::string("<Buffer (released)>");
            const char* kind = b.get().memory == pvk::MemoryUsage::GpuOnly   ? "gpu"
                               : b.get().memory == pvk::MemoryUsage::Dynamic ? "dynamic"
                                                                             : "shared";
            return "<Buffer " + std::to_string(b.get().size) + " bytes " + kind + ">";
        });

    nb::class_<PyShader>(m, "Shader", "A compiled shader module (SPIR-V plus reflection).")
        .def_prop_ro("name", [](const PyShader& s) { return s.module->name; })
        .def_prop_ro("stage", [](const PyShader& s) { return s.module->reflection.stage; })
        .def_prop_ro("from_cache", [](const PyShader& s) { return s.module->from_cache; })
        .def_prop_ro("push_constant_size", [](const PyShader& s) { return s.module->reflection.push_constant_size; })
        .def_prop_ro("push_constants", [](const PyShader& s) { return push_constant_list(s.module->reflection.push_constants); },
                     "List of {name, type, offset, size, array_size}.")
        .def_prop_ro("bindings", [](const PyShader& s) {
            nb::list out;
            for (const auto& b : s.module->reflection.bindings) {
                nb::dict d;
                d["set"] = b.set;
                d["binding"] = b.binding;
                d["type"] = b.type;
                d["count"] = b.count;
                d["name"] = b.name;
                out.append(d);
            }
            return out;
        })
        .def_prop_ro("workgroup_size", [](const PyShader& s) { return s.module->reflection.workgroup_size; })
        .def_prop_ro("spirv", [](const PyShader& s) {
            return nb::bytes(reinterpret_cast<const char*>(s.module->spirv.data()), s.module->spirv.size() * 4);
        })
        .def("__repr__", [](const PyShader& s) {
            return "<Shader '" + s.module->name + "' " + pvk::stage_name(s.module->reflection.stage) + ">";
        });

    nb::class_<PyPipeline>(m, "Pipeline", "A graphics or compute pipeline.")
        .def_prop_ro("name", [](const PyPipeline& p) { return p.get().name; })
        .def_prop_ro("compute", [](const PyPipeline& p) { return p.get().compute; })
        .def_prop_ro("depth", [](const PyPipeline& p) { return p.get().depth_format != VK_FORMAT_UNDEFINED; },
                     "Built with depth_test or depth_write: it draws only into passes with a depth target.")
        .def_prop_ro("push_constant_size", [](const PyPipeline& p) { return p.get().push_constant_size; })
        .def_prop_ro("push_constants", [](const PyPipeline& p) { return push_constant_list(p.get().push_constants); })
        .def_prop_ro("workgroup_size", [](const PyPipeline& p) { return p.get().workgroup_size; })
        .def(
            "pack",
            [](const PyPipeline& p, nb::handle values) {
                const auto bytes = pack_push_constants(p.get(), values);
                return nb::bytes(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            },
            "values"_a, "Pack a dict of push constant values into bytes (what draw() does).")
        .def("release", &PyPipeline::release)
        .def("__repr__", [](const PyPipeline& p) {
            if (!p.rm || !p.rm->alive() || !p.rm->pipeline(p.handle)) return std::string("<Pipeline (released)>");
            return "<Pipeline '" + p.get().name + "'" + (p.get().compute ? " compute" : "") + ">";
        });
}

}  // namespace pvkpy
