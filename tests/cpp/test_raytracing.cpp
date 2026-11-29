#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstring>

#include "core/error.hpp"
#include "raytracing/ray_tracing.hpp"
#include "shader/shader.hpp"

using namespace pvk;
using Catch::Matchers::ContainsSubstring;

TEST_CASE("align_up rounds to power-of-two multiples") {
    CHECK(align_up(0, 128) == 0);
    CHECK(align_up(1, 128) == 128);
    CHECK(align_up(128, 128) == 128);
    CHECK(align_up(129, 256) == 256);
    CHECK(align_up(77, 1) == 77);
    CHECK(align_up(77, 0) == 77);
}

TEST_CASE("ray instances pack into the Vulkan instance layout") {
    static_assert(sizeof(VkAccelerationStructureInstanceKHR) == 64);
    RayInstance i;
    i.transform = {1, 0, 0, 10, 0, 1, 0, 20, 0, 0, 1, 30};
    i.custom_index = 0xABCDEF;
    i.mask = 0x0F;
    const VkAccelerationStructureInstanceKHR out = pack_instance(i, 0x1234567890ull);
    CHECK(out.transform.matrix[0][3] == 10.0f);
    CHECK(out.transform.matrix[1][3] == 20.0f);
    CHECK(out.transform.matrix[2][3] == 30.0f);
    CHECK(out.transform.matrix[2][2] == 1.0f);
    CHECK(out.instanceCustomIndex == 0xABCDEFu);
    CHECK(out.mask == 0x0Fu);
    CHECK(out.instanceShaderBindingTableRecordOffset == 0u);
    CHECK(out.flags == 0u);
    CHECK(out.accelerationStructureReference == 0x1234567890ull);

    const RayInstance defaults;
    const auto d = pack_instance(defaults, 1);
    CHECK(std::memcmp(&d.transform, kIdentityTransform.data(), sizeof(d.transform)) == 0);
    CHECK(d.mask == 0xFFu);

    i.custom_index = 1u << 24;
    CHECK_THROWS_WITH(pack_instance(i, 1), ContainsSubstring("24 bits"));
}

TEST_CASE("ray query shaders compile and reflect a uint64_t scene push constant") {
    ShaderSystem shaders{{}};
    const ShaderModule m = shaders.compile_source(R"(
#version 460
#include "pyvkgame.glsl"
#include "pyvkgame_rt.glsl"
layout(local_size_x = 8, local_size_y = 8) in;
layout(push_constant) uniform P { uint64_t scene; vec2 light; uint dst; } pc;
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    bool lit = pvk_visible_2d(pc.scene, vec2(p), pc.light);
    imageStore(pvk_images[pc.dst], p, vec4(lit ? 1.0 : 0.0));
}
)",
                                                  ShaderStage::Compute, "shadow.comp");
    const auto& pc = m.reflection.push_constants;
    REQUIRE(pc.size() == 3);
    CHECK(pc[0].name == "scene");
    CHECK(pc[0].type_name == "uint64_t");
    CHECK(pc[0].kind == ScalarKind::Pointer);
    CHECK(pc[0].size == 8);
    CHECK(pc[1].offset == 8);
    CHECK(check_layout_compatibility(m.reflection).empty());
}
