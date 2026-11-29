#include <spirv_reflect.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <fstream>
#include <sstream>

#include "core/error.hpp"
#include "embedded/pyvkgame_glsl.hpp"
#include "embedded/pyvkgame_rt_glsl.hpp"
#include "shader/shader.hpp"

namespace pvk {
namespace {

std::string read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw Error("Cannot open shader file: " + path.string());
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::vector<std::uint32_t> words_from_bytes(const std::string& bytes, const std::string& name) {
    if (bytes.size() % 4 != 0 || bytes.size() < 20)
        throw Error("Not a SPIR-V module (bad size): " + name);
    std::vector<std::uint32_t> words(bytes.size() / 4);
    std::memcpy(words.data(), bytes.data(), bytes.size());
    if (words[0] != 0x07230203u) throw Error("Not a SPIR-V module (bad magic): " + name);
    return words;
}

std::string hex64(std::uint64_t v) {
    char buf[17];
    std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(v));
    return buf;
}

const char* descriptor_type_name(SpvReflectDescriptorType t) {
    switch (t) {
        case SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLER: return "sampler";
        case SPV_REFLECT_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER: return "combined_image_sampler";
        case SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLED_IMAGE: return "sampled_image";
        case SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_IMAGE: return "storage_image";
        case SPV_REFLECT_DESCRIPTOR_TYPE_UNIFORM_BUFFER: return "uniform_buffer";
        case SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_BUFFER: return "storage_buffer";
        case SPV_REFLECT_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR: return "acceleration_structure";
        default: return "other";
    }
}

PushConstantMember describe_member(const SpvReflectBlockVariable& var) {
    PushConstantMember m;
    m.name = var.name ? var.name : "";
    m.offset = var.offset;
    m.size = var.size;
    const SpvReflectTypeDescription* type = var.type_description;
    if (type == nullptr) return m;
    const SpvReflectTypeFlags flags = type->type_flags;
    if (flags & SPV_REFLECT_TYPE_FLAG_ARRAY) {
        m.array_size = 1;
        for (std::uint32_t d = 0; d < type->traits.array.dims_count; ++d)
            m.array_size *= type->traits.array.dims[d];
    }
    if (flags & SPV_REFLECT_TYPE_FLAG_REF) {
        m.kind = ScalarKind::Pointer;
        m.type_name = "buffer_reference";
        return m;
    }
    if (flags & SPV_REFLECT_TYPE_FLAG_STRUCT) {
        m.kind = ScalarKind::Struct;
        m.type_name = type->type_name ? type->type_name : "struct";
        return m;
    }
    const bool is_float = flags & SPV_REFLECT_TYPE_FLAG_FLOAT;
    const bool is_int = flags & SPV_REFLECT_TYPE_FLAG_INT;
    const bool is_bool = flags & SPV_REFLECT_TYPE_FLAG_BOOL;
    const bool is_signed = type->traits.numeric.scalar.signedness != 0;
    if (is_int && type->traits.numeric.scalar.width == 64 &&
        !(flags & (SPV_REFLECT_TYPE_FLAG_VECTOR | SPV_REFLECT_TYPE_FLAG_MATRIX)) &&
        m.array_size == 1) {
        // 64-bit scalars carry addresses (ray scenes, raw buffer addresses): packed like
        // buffer references, 8 bytes.
        m.kind = ScalarKind::Pointer;
        m.type_name = is_signed ? "int64_t" : "uint64_t";
        return m;
    }
    m.kind = is_float  ? ScalarKind::Float
             : is_bool ? ScalarKind::Bool
             : is_int  ? (is_signed ? ScalarKind::Int : ScalarKind::UInt)
                       : ScalarKind::Other;
    const char* base = is_float ? "" : is_bool ? "b" : is_signed ? "i" : "u";
    if (flags & SPV_REFLECT_TYPE_FLAG_MATRIX) {
        m.columns = type->traits.numeric.matrix.column_count;
        const std::uint32_t rows = type->traits.numeric.matrix.row_count;
        m.components = m.columns * rows;
        m.type_name = m.columns == rows ? "mat" + std::to_string(m.columns)
                                        : "mat" + std::to_string(m.columns) + "x" +
                                              std::to_string(rows);
    } else if (flags & SPV_REFLECT_TYPE_FLAG_VECTOR) {
        m.components = type->traits.numeric.vector.component_count;
        m.type_name = std::string(base) + "vec" + std::to_string(m.components);
    } else {
        m.type_name = is_float ? "float" : is_bool ? "bool" : is_signed ? "int" : "uint";
    }
    return m;
}

ShaderStage stage_from_reflect(SpvReflectShaderStageFlagBits s) {
    switch (s) {
        case SPV_REFLECT_SHADER_STAGE_VERTEX_BIT: return ShaderStage::Vertex;
        case SPV_REFLECT_SHADER_STAGE_FRAGMENT_BIT: return ShaderStage::Fragment;
        case SPV_REFLECT_SHADER_STAGE_COMPUTE_BIT: return ShaderStage::Compute;
        default: throw Error("Unsupported shader stage in SPIR-V module");
    }
}

}  // namespace

const char* stage_name(ShaderStage stage) noexcept {
    switch (stage) {
        case ShaderStage::Vertex: return "vertex";
        case ShaderStage::Fragment: return "fragment";
        case ShaderStage::Compute: return "compute";
    }
    return "unknown";
}

std::optional<ShaderStage> stage_from_path(const std::filesystem::path& path) {
    std::filesystem::path p = path;
    if (p.extension() == ".spv" || p.extension() == ".glsl") p = p.stem();  // x.frag.spv
    const std::string ext = p.extension().string();
    if (ext == ".vert" || ext == ".vs") return ShaderStage::Vertex;
    if (ext == ".frag" || ext == ".fs") return ShaderStage::Fragment;
    if (ext == ".comp" || ext == ".cs") return ShaderStage::Compute;
    return std::nullopt;
}

std::uint64_t fnv1a64(std::string_view data, std::uint64_t seed) noexcept {
    std::uint64_t h = seed;
    for (unsigned char c : data) {
        h ^= c;
        h *= 0x100000001b3ull;
    }
    return h;
}

const std::map<std::string, std::string>& builtin_includes() {
    static const std::map<std::string, std::string> files = {
        {"pyvkgame.glsl", kPyvkgameGlsl},
        {"pyvkgame_rt.glsl", kPyvkgameRtGlsl},
    };
    return files;
}

ShaderReflection reflect_spirv(const std::vector<std::uint32_t>& spirv) {
    SpvReflectShaderModule module;
    if (spvReflectCreateShaderModule(spirv.size() * 4, spirv.data(), &module) !=
        SPV_REFLECT_RESULT_SUCCESS) {
        throw Error("SPIR-V reflection failed (invalid module?)");
    }
    struct Guard {
        SpvReflectShaderModule* m;
        ~Guard() { spvReflectDestroyShaderModule(m); }
    } guard{&module};

    ShaderReflection r;
    r.stage = stage_from_reflect(module.shader_stage);
    r.entry_point = module.entry_point_name ? module.entry_point_name : "main";

    std::uint32_t count = 0;
    spvReflectEnumeratePushConstantBlocks(&module, &count, nullptr);
    std::vector<SpvReflectBlockVariable*> blocks(count);
    spvReflectEnumeratePushConstantBlocks(&module, &count, blocks.data());
    for (const SpvReflectBlockVariable* block : blocks) {
        r.push_constant_size = std::max(r.push_constant_size, block->offset + block->size);
        for (std::uint32_t i = 0; i < block->member_count; ++i)
            r.push_constants.push_back(describe_member(block->members[i]));
    }

    spvReflectEnumerateDescriptorBindings(&module, &count, nullptr);
    std::vector<SpvReflectDescriptorBinding*> bindings(count);
    spvReflectEnumerateDescriptorBindings(&module, &count, bindings.data());
    for (const SpvReflectDescriptorBinding* b : bindings) {
        r.bindings.push_back({b->set, b->binding, descriptor_type_name(b->descriptor_type),
                              b->count, b->name ? b->name : ""});
    }

    if (r.stage == ShaderStage::Vertex) {
        spvReflectEnumerateInputVariables(&module, &count, nullptr);
        std::vector<SpvReflectInterfaceVariable*> inputs(count);
        spvReflectEnumerateInputVariables(&module, &count, inputs.data());
        for (const SpvReflectInterfaceVariable* v : inputs) {
            if (!(v->decoration_flags & SPV_REFLECT_DECORATION_BUILT_IN)) ++r.vertex_inputs;
        }
    }
    if (r.stage == ShaderStage::Compute && module.entry_point_count > 0) {
        const auto& ls = module.entry_points[0].local_size;
        r.workgroup_size = {ls.x, ls.y, ls.z};
    }
    return r;
}

std::string check_layout_compatibility(const ShaderReflection& r) {
    if (r.push_constant_size > 128) {
        return "push constants use " + std::to_string(r.push_constant_size) +
               " bytes; the limit is 128";
    }
    for (const auto& b : r.bindings) {
        const bool textures = b.set == 0 && b.binding == 0 && b.type == "sampled_image";
        const bool samplers = b.set == 0 && b.binding == 1 && b.type == "sampler";
        const bool images = b.set == 0 && b.binding == 2 && b.type == "storage_image";
        if (!textures && !samplers && !images) {
            return "resource '" + b.name + "' (set " + std::to_string(b.set) + ", binding " +
                   std::to_string(b.binding) + ", " + b.type +
                   ") is not part of the PyVkGame layout. Use #include \"pyvkgame.glsl\" for "
                   "textures/samplers/storage images, buffer references (push constants) "
                   "for buffers and a uint64_t push constant for ray scenes";
        }
    }
    if (r.vertex_inputs > 0) {
        return "vertex attributes are not supported: fetch vertex data in the shader "
               "(gl_VertexIndex, buffer references)";
    }
    return {};
}

// ---- ShaderSystem ----------------------------------------------------------------

std::filesystem::path ShaderSystem::default_cache_dir() {
    if (const char* env = std::getenv("PYVKGAME_CACHE_DIR")) return env;
#ifdef _WIN32
    if (const char* local = std::getenv("LOCALAPPDATA"))
        return std::filesystem::path(local) / "pyvkgame" / "cache";
#else
    if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg && *xdg)
        return std::filesystem::path(xdg) / "pyvkgame";
    if (const char* home = std::getenv("HOME")) return std::filesystem::path(home) / ".cache" / "pyvkgame";
#endif
    return {};
}

ShaderSystem::ShaderSystem(std::filesystem::path cache_dir)
    : cache_dir_(std::move(cache_dir)), glslang_(make_glslang_compiler()) {}

ShaderSystem::~ShaderSystem() = default;

void ShaderSystem::register_compiler(const std::string& extension, ExternalCompileFn compile) {
    if (extension.empty() || extension[0] != '.') throw Error("Extensions start with a dot, e.g. '.slang'");
    external_[extension] = std::move(compile);
}

void ShaderSystem::unregister_compiler(const std::string& extension) { external_.erase(extension); }

std::vector<std::string> ShaderSystem::registered_extensions() const {
    std::vector<std::string> out;
    for (const auto& [ext, fn] : external_) out.push_back(ext);
    return out;
}

ShaderModule ShaderSystem::load_file(const std::filesystem::path& path,
                                     std::optional<ShaderStage> stage, const Defines& defines) {
    const std::filesystem::path absolute = std::filesystem::absolute(path).lexically_normal();
    const std::string ext = path.extension().string();
    ShaderModule module;
    if (ext == ".spv") {
        module = from_spirv(words_from_bytes(read_file(path), path.string()), path.string());
    } else if (auto it = external_.find(ext); it != external_.end()) {
        // Stage from the name (x.frag.slang / x.ps.hlsl) or the caller.
        std::optional<ShaderStage> resolved = stage ? stage : stage_from_path(path.stem());
        if (!resolved) {
            const std::string stem = path.stem().extension().string();
            if (stem == ".ps" || stem == ".pixel") resolved = ShaderStage::Fragment;
            else if (stem == ".vs") resolved = ShaderStage::Vertex;
            else if (stem == ".cs") resolved = ShaderStage::Compute;
        }
        if (!resolved) {
            throw Error("Cannot tell the shader stage of " + path.string() +
                        " (name it x.frag" + ext + " / x.vert" + ext + " / x.comp" + ext +
                        ", or pass stage=...)");
        }
        if (!std::filesystem::exists(path)) throw Error("Cannot open shader file: " + path.string());
        module = from_spirv(it->second(absolute, *resolved, defines), path.string());
        if (module.reflection.stage != *resolved) throw Error("Stage mismatch for " + path.string());
        ++compilations_;
    } else if (ext == ".hlsl" || ext == ".slang") {
        throw Error("No compiler for '" + ext + "' files: install " +
                    (ext == ".slang" ? std::string("slangc") : std::string("dxc")) +
                    " (Vulkan SDK) and call pyvkgame.compilers.enable(renderer), or set "
                    "PYVKGAME_SLANGC / PYVKGAME_DXC: " + path.string());
    } else {
        const auto resolved = stage ? stage : stage_from_path(path);
        if (!resolved) {
            throw Error("Cannot tell the shader stage of " + path.string() +
                        " (use .vert/.frag/.comp or pass stage=...)");
        }
        const std::string source = read_file(path);
        module = compile_with(*glslang_, source, *resolved, path.string(), absolute.parent_path(),
                              defines);
    }
    module.source_path = absolute;
    module.forced_stage = stage;
    module.defines = defines;
    module.dependencies.insert(module.dependencies.begin(), absolute);
    return module;
}

ShaderModule ShaderSystem::compile_source(const std::string& source, ShaderStage stage,
                                          const std::string& name, const Defines& defines) {
    return compile_with(*glslang_, source, stage, name, std::filesystem::current_path(), defines);
}

ShaderModule ShaderSystem::from_spirv(std::vector<std::uint32_t> spirv, const std::string& name) {
    if (spirv.size() < 5 || spirv[0] != 0x07230203u) throw Error("Not a SPIR-V module: " + name);
    ShaderModule m;
    m.name = name;
    m.reflection = reflect_spirv(spirv);
    m.spirv = std::move(spirv);
    return m;
}

ShaderModule ShaderSystem::compile_with(ShaderCompiler& compiler, const std::string& source,
                                        ShaderStage stage, const std::string& name,
                                        const std::filesystem::path& dir, const Defines& defines) {
    std::vector<std::filesystem::path> includes;
    const std::string pre = compiler.preprocess(source, stage, name, dir, defines, &includes);
    std::string key_text = compiler.version_tag();
    key_text += '\0';
    key_text += stage_name(stage);
    key_text += '\0';
    key_text += pre;
    const std::filesystem::path cache_file =
        cache_dir_.empty() ? std::filesystem::path{}
                           : cache_dir_ / "shaders" / (hex64(fnv1a64(key_text)) + ".spv");

    ShaderModule module;
    module.name = name;
    if (!cache_file.empty()) {
        std::error_code ec;
        if (std::filesystem::exists(cache_file, ec)) {
            try {
                module.spirv = words_from_bytes(read_file(cache_file), cache_file.string());
                module.from_cache = true;
                ++cache_hits_;
            } catch (const Error&) {
                module.spirv.clear();  // corrupt entry: recompile and overwrite
            }
        }
    }
    if (module.spirv.empty()) {
        module.spirv = compiler.compile(source, stage, name, dir, defines);
        ++compilations_;
        if (!cache_file.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(cache_file.parent_path(), ec);
            const auto tmp = cache_file.string() + ".tmp";
            {
                std::ofstream out(tmp, std::ios::binary);
                out.write(reinterpret_cast<const char*>(module.spirv.data()),
                          static_cast<std::streamsize>(module.spirv.size() * 4));
            }
            std::filesystem::rename(tmp, cache_file, ec);  // cache is best-effort
        }
    }
    module.reflection = reflect_spirv(module.spirv);
    if (module.reflection.stage != stage) throw Error("Stage mismatch for " + name);
    module.dependencies = std::move(includes);
    return module;
}

}  // namespace pvk
