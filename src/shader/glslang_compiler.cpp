// GLSL → SPIR-V through glslang's C interface.
#include <glslang/Include/glslang_c_interface.h>
#include <glslang/Public/resource_limits_c.h>

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>

#include "core/error.hpp"
#include "shader/shader.hpp"

namespace pvk {
namespace {

std::once_flag g_glslang_init;

glslang_stage_t to_glslang(ShaderStage stage) {
    switch (stage) {
        case ShaderStage::Vertex: return GLSLANG_STAGE_VERTEX;
        case ShaderStage::Fragment: return GLSLANG_STAGE_FRAGMENT;
        case ShaderStage::Compute: return GLSLANG_STAGE_COMPUTE;
    }
    return GLSLANG_STAGE_VERTEX;
}

/// Resolves #include "x" relative to the including file, then the root directory, then
/// the built-in includes.
struct IncludeContext {
    std::filesystem::path root_dir;
    std::vector<std::string> errors;
    std::vector<std::filesystem::path> included;  ///< resolved files (built-ins excluded)
};

glsl_include_result_t* make_result(std::string name, std::string data) {
    auto* result = new glsl_include_result_t{};
    char* n = static_cast<char*>(std::malloc(name.size() + 1));
    std::memcpy(n, name.c_str(), name.size() + 1);
    char* d = static_cast<char*>(std::malloc(data.size() + 1));
    std::memcpy(d, data.c_str(), data.size() + 1);
    result->header_name = n;
    result->header_data = d;
    result->header_length = data.size();
    return result;
}

std::optional<std::string> read_text(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

glsl_include_result_t* include_callback(void* ctx, const char* header, const char* includer,
                                        std::size_t) {
    auto* context = static_cast<IncludeContext*>(ctx);
    std::vector<std::filesystem::path> candidates;
    if (includer != nullptr && includer[0] != '\0' && std::strncmp(includer, "<", 1) != 0) {
        candidates.push_back(std::filesystem::path(includer).parent_path() / header);
    }
    if (!context->root_dir.empty()) candidates.push_back(context->root_dir / header);
    for (const auto& candidate : candidates) {
        if (auto text = read_text(candidate)) {
            const auto resolved = std::filesystem::absolute(candidate).lexically_normal();
            context->included.push_back(resolved);
            return make_result(resolved.string(), *text);
        }
    }
    const auto& builtins = builtin_includes();
    if (auto it = builtins.find(header); it != builtins.end()) {
        return make_result("<pyvkgame>/" + it->first, it->second);
    }
    context->errors.push_back(std::string("cannot find include \"") + header + "\"");
    return nullptr;  // glslang reports the failure at the directive
}

int free_include(void*, glsl_include_result_t* result) {
    if (result != nullptr) {
        std::free(const_cast<char*>(result->header_name));
        std::free(const_cast<char*>(result->header_data));
        delete result;
    }
    return 0;
}

/// Insert the include extension and the defines right after the #version line, followed by
/// a #line directive so error messages keep the file's line numbers.
std::string inject_header(const std::string& source, const Defines& defines) {
    std::string header = "#extension GL_GOOGLE_include_directive : require\n";
    for (const auto& [key, value] : defines) {
        header += "#define " + key + (value.empty() ? "" : " " + value) + "\n";
    }
    std::size_t line_start = 0;
    int line = 1;
    while (line_start < source.size()) {
        std::size_t end = source.find('\n', line_start);
        if (end == std::string::npos) end = source.size();
        const std::size_t first = source.find_first_not_of(" \t\r", line_start);
        if (first != std::string::npos && first < end &&
            source.compare(first, 8, "#version") == 0) {
            return source.substr(0, end) + "\n" + header + "#line " + std::to_string(line + 1) +
                   "\n" + (end < source.size() ? source.substr(end + 1) : std::string{});
        }
        line_start = end + 1;
        ++line;
    }
    // No #version: glslang defaults to 460; keep line numbers with #line 1.
    return "#version 460\n" + header + "#line 1\n" + source;
}

struct ShaderDeleter {
    void operator()(glslang_shader_t* s) const { glslang_shader_delete(s); }
};
struct ProgramDeleter {
    void operator()(glslang_program_t* p) const { glslang_program_delete(p); }
};

class GlslangCompiler final : public ShaderCompiler {
public:
    GlslangCompiler() {
        std::call_once(g_glslang_init, [] { glslang_initialize_process(); });
    }

    std::string name() const override { return "glslang"; }
    std::string version_tag() const override { return "glslang-15.2.0/vulkan1.3/spirv1.6"; }

    std::string preprocess(const std::string& source, ShaderStage stage, const std::string& label,
                           const std::filesystem::path& dir, const Defines& defines,
                           std::vector<std::filesystem::path>* dependencies) override {
        IncludeContext ctx{dir, {}, {}};
        const std::string text = inject_header(source, defines);
        auto shader = create(text, stage, ctx);
        if (!glslang_shader_preprocess(shader.get(), &input_)) {
            throw Error(format_error("preprocessing", label, shader.get(), ctx));
        }
        if (dependencies)
            dependencies->insert(dependencies->end(), ctx.included.begin(), ctx.included.end());
        return glslang_shader_get_preprocessed_code(shader.get());
    }

    std::vector<std::uint32_t> compile(const std::string& source, ShaderStage stage,
                                       const std::string& label, const std::filesystem::path& dir,
                                       const Defines& defines) override {
        IncludeContext ctx{dir, {}, {}};
        const std::string text = inject_header(source, defines);
        auto shader = create(text, stage, ctx);
        if (!glslang_shader_preprocess(shader.get(), &input_)) {
            throw Error(format_error("preprocessing", label, shader.get(), ctx));
        }
        if (!glslang_shader_parse(shader.get(), &input_)) {
            throw Error(format_error("compiling", label, shader.get(), ctx));
        }
        std::unique_ptr<glslang_program_t, ProgramDeleter> program(glslang_program_create());
        glslang_program_add_shader(program.get(), shader.get());
        const int messages = GLSLANG_MSG_SPV_RULES_BIT | GLSLANG_MSG_VULKAN_RULES_BIT;
        if (!glslang_program_link(program.get(), messages)) {
            throw Error("Shader linking failed for " + label + ":\n" +
                        glslang_program_get_info_log(program.get()));
        }
        glslang_spv_options_t options{};
        options.validate = true;
        glslang_program_SPIRV_generate_with_options(program.get(), to_glslang(stage), &options);
        const std::size_t words = glslang_program_SPIRV_get_size(program.get());
        std::vector<std::uint32_t> spirv(words);
        glslang_program_SPIRV_get(program.get(), spirv.data());
        if (const char* msg = glslang_program_SPIRV_get_messages(program.get()); msg && *msg) {
            throw Error("SPIR-V generation failed for " + label + ":\n" + msg);
        }
        return spirv;
    }

private:
    std::unique_ptr<glslang_shader_t, ShaderDeleter> create(const std::string& source,
                                                            ShaderStage stage, IncludeContext& ctx) {
        input_ = {};
        input_.language = GLSLANG_SOURCE_GLSL;
        input_.stage = to_glslang(stage);
        input_.client = GLSLANG_CLIENT_VULKAN;
        input_.client_version = GLSLANG_TARGET_VULKAN_1_3;
        input_.target_language = GLSLANG_TARGET_SPV;
        input_.target_language_version = GLSLANG_TARGET_SPV_1_6;
        input_.code = source.c_str();
        input_.default_version = 460;
        input_.default_profile = GLSLANG_NO_PROFILE;
        input_.messages = static_cast<glslang_messages_t>(GLSLANG_MSG_SPV_RULES_BIT |
                                                          GLSLANG_MSG_VULKAN_RULES_BIT);
        input_.resource = glslang_default_resource();
        input_.callbacks.include_local = &include_callback;
        input_.callbacks.include_system = [](void* ctx, const char* header, const char* includer,
                                             std::size_t depth) {
            return include_callback(ctx, header, includer, depth);
        };
        input_.callbacks.free_include_result = &free_include;
        input_.callbacks_ctx = &ctx;
        return std::unique_ptr<glslang_shader_t, ShaderDeleter>(glslang_shader_create(&input_));
    }

    static std::string format_error(const char* what, const std::string& label,
                                    glslang_shader_t* shader, const IncludeContext& ctx) {
        std::string message = std::string("Shader ") + what + " failed for " + label + ":\n" +
                              glslang_shader_get_info_log(shader);
        for (const auto& e : ctx.errors) message += "\n" + e;
        return message;
    }

    glslang_input_t input_{};
};

}  // namespace

std::unique_ptr<ShaderCompiler> make_glslang_compiler() {
    return std::make_unique<GlslangCompiler>();
}

}  // namespace pvk
