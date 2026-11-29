#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pvk {

enum class ShaderStage : std::uint8_t { Vertex, Fragment, Compute };

const char* stage_name(ShaderStage stage) noexcept;
/// Stage from a file extension: .vert, .frag, .comp (also accepts .vs/.fs/.cs).
std::optional<ShaderStage> stage_from_path(const std::filesystem::path& path);

// ---- reflection ----------------------------------------------------------------

enum class ScalarKind : std::uint8_t { Float, Int, UInt, Bool, Pointer, Struct, Other };

struct PushConstantMember {
    std::string name;
    std::uint32_t offset = 0;
    std::uint32_t size = 0;
    ScalarKind kind = ScalarKind::Other;
    std::uint32_t components = 1;  ///< vector size (1 for scalars), or rows × columns for matrices
    std::uint32_t columns = 1;     ///< > 1 for matrices
    std::uint32_t array_size = 1;  ///< 1 when not an array
    std::string type_name;         ///< e.g. "vec2", "uint", "mat4", "buffer_reference"
};

struct DescriptorBindingInfo {
    std::uint32_t set = 0;
    std::uint32_t binding = 0;
    std::string type;  ///< "sampled_image", "sampler", "storage_buffer", ...
    std::uint32_t count = 1;
    std::string name;
};

struct ShaderReflection {
    ShaderStage stage = ShaderStage::Vertex;
    std::string entry_point = "main";
    std::uint32_t push_constant_size = 0;
    std::vector<PushConstantMember> push_constants;
    std::vector<DescriptorBindingInfo> bindings;
    std::uint32_t vertex_inputs = 0;  ///< user vertex attributes (must be 0: vertex pulling)
    std::array<std::uint32_t, 3> workgroup_size{1, 1, 1};
};

/// Reflect a SPIR-V module (throws on invalid SPIR-V).
ShaderReflection reflect_spirv(const std::vector<std::uint32_t>& spirv);

/// Check that a module fits PyVkGame's global pipeline layout. Returns an error message,
/// or an empty string when compatible.
std::string check_layout_compatibility(const ShaderReflection& reflection);

// ---- compiled module -----------------------------------------------------------

using Defines = std::map<std::string, std::string>;

struct ShaderModule {
    std::string name;  ///< file path or user label, for messages
    std::vector<std::uint32_t> spirv;
    ShaderReflection reflection;
    bool from_cache = false;
    // Where it came from, for hot reload (empty source_path: not reloadable).
    std::filesystem::path source_path;
    std::optional<ShaderStage> forced_stage;
    Defines defines;
    std::vector<std::filesystem::path> dependencies;  ///< the file and everything it includes
};

/// External front end: compile `path` for `stage` with `defines` and return SPIR-V words.
/// Throws pvk::Error with the compiler's messages on failure.
using ExternalCompileFn = std::function<std::vector<std::uint32_t>(
    const std::filesystem::path& path, ShaderStage stage, const Defines& defines)>;

/// A front end turning shader source into SPIR-V (glslang built in; Slang/DXC in M5).
class ShaderCompiler {
public:
    virtual ~ShaderCompiler() = default;
    [[nodiscard]] virtual std::string name() const = 0;
    /// Text identifying compiler + settings, part of the cache key.
    [[nodiscard]] virtual std::string version_tag() const = 0;
    /// Expand includes/defines. Its output is hashed for the cache key. Included files are
    /// appended to `dependencies` when given.
    virtual std::string preprocess(const std::string& source, ShaderStage stage,
                                   const std::string& name, const std::filesystem::path& dir,
                                   const Defines& defines,
                                   std::vector<std::filesystem::path>* dependencies = nullptr) = 0;
    virtual std::vector<std::uint32_t> compile(const std::string& source, ShaderStage stage,
                                               const std::string& name,
                                               const std::filesystem::path& dir,
                                               const Defines& defines) = 0;
};

std::unique_ptr<ShaderCompiler> make_glslang_compiler();

/// Picks a compiler by extension, caches SPIR-V on disk and reflects every module.
class ShaderSystem {
public:
    /// `cache_dir` empty → no disk cache.
    explicit ShaderSystem(std::filesystem::path cache_dir);
    ~ShaderSystem();

    ShaderModule load_file(const std::filesystem::path& path, std::optional<ShaderStage> stage,
                           const Defines& defines = {});
    ShaderModule compile_source(const std::string& source, ShaderStage stage,
                                const std::string& name = "<source>",
                                const Defines& defines = {});
    ShaderModule from_spirv(std::vector<std::uint32_t> spirv, const std::string& name);

    /// Handle files with `extension` (e.g. ".slang") through an external compiler.
    /// Results are not cached on disk; only the file itself is watched for hot reload.
    void register_compiler(const std::string& extension, ExternalCompileFn compile);
    void unregister_compiler(const std::string& extension);
    [[nodiscard]] std::vector<std::string> registered_extensions() const;

    [[nodiscard]] const std::filesystem::path& cache_dir() const noexcept { return cache_dir_; }
    [[nodiscard]] std::uint32_t cache_hits() const noexcept { return cache_hits_; }
    [[nodiscard]] std::uint32_t compilations() const noexcept { return compilations_; }

    /// Default cache location: PYVKGAME_CACHE_DIR, else the user cache dir + "/pyvkgame".
    static std::filesystem::path default_cache_dir();

private:
    ShaderModule compile_with(ShaderCompiler& compiler, const std::string& source,
                              ShaderStage stage, const std::string& name,
                              const std::filesystem::path& dir, const Defines& defines);

    std::filesystem::path cache_dir_;
    std::unique_ptr<ShaderCompiler> glslang_;
    std::map<std::string, ExternalCompileFn> external_;
    std::uint32_t cache_hits_ = 0;
    std::uint32_t compilations_ = 0;
};

/// 64-bit FNV-1a, used for cache keys.
std::uint64_t fnv1a64(std::string_view data, std::uint64_t seed = 0xcbf29ce484222325ull) noexcept;

/// Built-in include files (e.g. "pyvkgame.glsl"), available to every shader.
const std::map<std::string, std::string>& builtin_includes();

}  // namespace pvk
