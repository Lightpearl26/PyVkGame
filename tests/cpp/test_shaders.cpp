#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <filesystem>
#include <fstream>

#include "core/error.hpp"
#include "embedded/fullscreen_vert.hpp"
#include "pipeline/pipeline.hpp"
#include "resources/image_loader.hpp"
#include "shader/shader.hpp"

using namespace pvk;
using Catch::Matchers::ContainsSubstring;

namespace {

const char* kFragment = R"(
#version 460
#include "pyvkgame.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
layout(push_constant) uniform Push {
    vec4 tint;
    vec2 offset;
    uint texture_index;
    uint sampler_index;
    mat4 transform;
} pc;
void main() {
    out_color = pc.tint * pvk_sample(pc.texture_index, pc.sampler_index, v_uv + pc.offset);
}
)";

std::filesystem::path temp_dir(const char* name) {
    auto dir = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

}  // namespace

TEST_CASE("stage detection from file names") {
    CHECK(stage_from_path("a/b/sprite.vert") == ShaderStage::Vertex);
    CHECK(stage_from_path("fx.frag") == ShaderStage::Fragment);
    CHECK(stage_from_path("sim.comp") == ShaderStage::Compute);
    CHECK(stage_from_path("fx.frag.spv") == ShaderStage::Fragment);
    CHECK_FALSE(stage_from_path("shader.glsl").has_value());
}

TEST_CASE("fnv1a64 is stable") {
    CHECK(fnv1a64("") == 0xcbf29ce484222325ull);
    CHECK(fnv1a64("a") == 0xaf63dc4c8601ec8cull);
    CHECK(fnv1a64("abc") != fnv1a64("abd"));
}

TEST_CASE("GLSL compiles with the built-in include and reflects push constants") {
    ShaderSystem shaders{{}};  // no disk cache
    const ShaderModule m = shaders.compile_source(kFragment, ShaderStage::Fragment, "test.frag");
    CHECK(m.spirv.at(0) == 0x07230203u);
    CHECK(m.reflection.stage == ShaderStage::Fragment);
    CHECK(m.reflection.push_constant_size == 96);

    const auto& pc = m.reflection.push_constants;
    REQUIRE(pc.size() == 5);
    CHECK(pc[0].name == "tint");
    CHECK(pc[0].type_name == "vec4");
    CHECK(pc[1].name == "offset");
    CHECK(pc[1].offset == 16);
    CHECK(pc[2].type_name == "uint");
    CHECK(pc[2].kind == ScalarKind::UInt);
    CHECK(pc[4].type_name == "mat4");
    CHECK(pc[4].components == 16);
    CHECK(pc[4].offset == 32);

    CHECK(check_layout_compatibility(m.reflection).empty());
}

TEST_CASE("compile errors carry the shader name and message") {
    ShaderSystem shaders{{}};
    REQUIRE_THROWS_WITH(
        shaders.compile_source("#version 460\nvoid main() { undefined_thing(); }",
                               ShaderStage::Fragment, "broken.frag"),
        ContainsSubstring("broken.frag") && ContainsSubstring("undefined_thing"));
}

TEST_CASE("defines are applied") {
    ShaderSystem shaders{{}};
    const char* src = R"(
#version 460
layout(location = 0) out vec4 o;
void main() { o = vec4(VALUE); }
)";
    CHECK_THROWS(shaders.compile_source(src, ShaderStage::Fragment, "nodef.frag"));
    CHECK_NOTHROW(shaders.compile_source(src, ShaderStage::Fragment, "def.frag", {{"VALUE", "0.5"}}));
}

TEST_CASE("includes resolve relative to the shader file") {
    const auto dir = temp_dir("pyvkgame_include_test");
    std::filesystem::create_directories(dir / "lib");
    std::ofstream(dir / "lib" / "colors.glsl") << "vec4 red() { return vec4(1, 0, 0, 1); }\n";
    std::ofstream(dir / "main.frag") << "#version 460\n#include \"lib/colors.glsl\"\n"
                                        "layout(location=0) out vec4 o;\nvoid main() { o = red(); }\n";
    ShaderSystem shaders{{}};
    CHECK_NOTHROW(shaders.load_file(dir / "main.frag", std::nullopt));
    std::filesystem::remove_all(dir);
}

TEST_CASE("disk cache serves the second compilation") {
    const auto dir = temp_dir("pyvkgame_cache_test");
    {
        ShaderSystem shaders{dir};
        const auto a = shaders.compile_source(kFragment, ShaderStage::Fragment, "a.frag");
        CHECK_FALSE(a.from_cache);
        CHECK(shaders.compilations() == 1);
    }
    ShaderSystem shaders{dir};
    const auto b = shaders.compile_source(kFragment, ShaderStage::Fragment, "b.frag");
    CHECK(b.from_cache);
    CHECK(shaders.cache_hits() == 1);
    CHECK(shaders.compilations() == 0);
    CHECK(b.reflection.push_constant_size == 96);
    std::filesystem::remove_all(dir);
}

TEST_CASE("layout compatibility rejects foreign resources and vertex inputs") {
    ShaderSystem shaders{{}};
    const auto ubo = shaders.compile_source(R"(
#version 460
layout(set = 1, binding = 0) uniform U { vec4 c; } u;
layout(location = 0) out vec4 o;
void main() { o = u.c; }
)", ShaderStage::Fragment, "ubo.frag");
    CHECK_THAT(check_layout_compatibility(ubo.reflection), ContainsSubstring("set 1"));

    const auto attrs = shaders.compile_source(R"(
#version 460
layout(location = 0) in vec2 pos;
void main() { gl_Position = vec4(pos, 0, 1); }
)", ShaderStage::Vertex, "attrs.vert");
    CHECK_THAT(check_layout_compatibility(attrs.reflection), ContainsSubstring("vertex attributes"));
}

TEST_CASE("buffer references in push constants are reflected as pointers") {
    ShaderSystem shaders{{}};
    const auto m = shaders.compile_source(R"(
#version 460
#extension GL_EXT_buffer_reference : require
layout(local_size_x = 64) in;
layout(buffer_reference, std430) buffer Data { uint values[]; };
layout(push_constant) uniform Push { Data data; uint count; } pc;
void main() { if (gl_GlobalInvocationID.x < pc.count) pc.data.values[gl_GlobalInvocationID.x] = 7; }
)", ShaderStage::Compute, "fill.comp");
    REQUIRE(m.reflection.push_constants.size() == 2);
    CHECK(m.reflection.push_constants[0].kind == ScalarKind::Pointer);
    CHECK(m.reflection.push_constants[0].size == 8);
    CHECK(m.reflection.workgroup_size[0] == 64);
    CHECK(check_layout_compatibility(m.reflection).empty());
}

TEST_CASE("embedded fullscreen vertex shader is valid SPIR-V") {
    std::vector<std::uint32_t> words(std::begin(kFullscreenVertSpirv), std::end(kFullscreenVertSpirv));
    const auto r = reflect_spirv(words);
    CHECK(r.stage == ShaderStage::Vertex);
    CHECK(r.vertex_inputs == 0);
    CHECK(check_layout_compatibility(r).empty());
}

TEST_CASE("push constants merge across stages and detect conflicts") {
    ShaderReflection vs, fs;
    vs.push_constants = {{"rect", 0, 16, ScalarKind::Float, 4, 1, 1, "vec4"}};
    fs.push_constants = {{"rect", 0, 16, ScalarKind::Float, 4, 1, 1, "vec4"},
                         {"tex", 16, 4, ScalarKind::UInt, 1, 1, 1, "uint"}};
    const auto merged = merge_push_constants({&vs, &fs});
    REQUIRE(merged.size() == 2);
    CHECK(merged[1].name == "tex");

    fs.push_constants[0].name = "other";
    CHECK_THROWS_AS(merge_push_constants({&vs, &fs}), Error);
}

TEST_CASE("images decode to RGBA8") {
    // 2×1 uncompressed 24-bit TGA: one red pixel, one blue pixel (stored BGR).
    const std::uint8_t tga[] = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 1, 0, 24, 0x20,
                                0, 0, 255, 255, 0, 0};
    const ImageData img = decode_image(tga, sizeof tga);
    CHECK(img.width == 2);
    CHECK(img.height == 1);
    REQUIRE(img.rgba.size() == 8);
    CHECK(img.rgba[0] == 255);  // red
    CHECK(img.rgba[2] == 0);
    CHECK(img.rgba[3] == 255);  // alpha added
    CHECK(img.rgba[6] == 255);  // blue
    CHECK_THROWS_AS(decode_image(tga, 4), Error);
}

TEST_CASE("error line numbers match the source file") {
    ShaderSystem shaders{{}};
    // The bad call is on line 4 of the source.
    REQUIRE_THROWS_WITH(shaders.compile_source("#version 460\n\nlayout(location=0) out vec4 o;\n"
                                               "void main() { o = nope(); }\n",
                                               ShaderStage::Fragment, "lines.frag", {{"X", "1"}}),
                        ContainsSubstring("0:4:"));
}

TEST_CASE("load_file records the file and its includes for hot reload") {
    const auto dir = temp_dir("pyvkgame_deps_test");
    std::ofstream(dir / "common.glsl") << "vec4 base() { return vec4(1); }\n";
    std::ofstream(dir / "fx.frag") << "#version 460\n#include \"common.glsl\"\n#include \"pyvkgame.glsl\"\n"
                                      "layout(location=0) out vec4 o;\nvoid main() { o = base(); }\n";
    for (int pass = 0; pass < 2; ++pass) {  // second pass hits the disk cache: deps still known
        ShaderSystem shaders{dir / "cache"};
        const ShaderModule m = shaders.load_file(dir / "fx.frag", std::nullopt, {{"X", "1"}});
        REQUIRE(m.dependencies.size() == 2);  // built-in includes are not files
        CHECK(m.dependencies[0].filename() == "fx.frag");
        CHECK(m.dependencies[1].filename() == "common.glsl");
        CHECK(m.source_path.filename() == "fx.frag");
        CHECK(m.defines.at("X") == "1");
        CHECK(m.from_cache == (pass == 1));
    }
    std::filesystem::remove_all(dir);
}

TEST_CASE("external compilers are picked by extension") {
    const auto dir = temp_dir("pyvkgame_external_test");
    std::ofstream(dir / "fx.frag.slang") << "anything";
    ShaderSystem shaders{{}};
    CHECK_THROWS_WITH(shaders.load_file(dir / "fx.frag.slang", std::nullopt),
                      ContainsSubstring("slangc"));
    const ShaderModule glsl = shaders.compile_source(
        "#version 460\nlayout(location=0) out vec4 o;\nvoid main() { o = vec4(1); }",
        ShaderStage::Fragment, "plain.frag");
    ShaderStage seen = ShaderStage::Vertex;
    shaders.register_compiler(".slang", [&](const std::filesystem::path& path, ShaderStage stage,
                                            const Defines&) {
        CHECK(path.filename() == "fx.frag.slang");
        seen = stage;
        return glsl.spirv;
    });
    const ShaderModule m = shaders.load_file(dir / "fx.frag.slang", std::nullopt);
    CHECK(seen == ShaderStage::Fragment);  // from the .frag in the name
    CHECK(m.reflection.stage == ShaderStage::Fragment);
    CHECK(m.dependencies.size() == 1);
    CHECK(shaders.registered_extensions() == std::vector<std::string>{".slang"});
    CHECK_THROWS_AS(shaders.register_compiler("slang", nullptr), Error);
    std::filesystem::remove_all(dir);
}

TEST_CASE("storage images in set 0 binding 2 fit the layout") {
    ShaderSystem shaders{{}};
    const auto m = shaders.compile_source(R"(
#version 460
#include "pyvkgame.glsl"
layout(local_size_x = 8, local_size_y = 8) in;
layout(push_constant) uniform P { uint dst; } pc;
void main() { imageStore(pvk_images[pc.dst], ivec2(gl_GlobalInvocationID.xy), vec4(1)); }
)", ShaderStage::Compute, "write.comp");
    CHECK(check_layout_compatibility(m.reflection).empty());
    bool found = false;
    for (const auto& b : m.reflection.bindings) found |= (b.binding == 2 && b.type == "storage_image");
    CHECK(found);
}
