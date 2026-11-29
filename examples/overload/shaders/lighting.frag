#version 460
// Overload: lights the scene render target. With USE_RAY_QUERY every light casts hard
// shadows from the enemies and the debris (one ray per light and pixel, RayScene).
// The "lights" and "occluders" stress ladders push this shader and the scene rebuild.
#extension GL_EXT_buffer_reference : require
#include "pyvkgame.glsl"
#ifdef USE_RAY_QUERY
#include "pyvkgame_rt.glsl"
#endif

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

struct Light {
    vec4 pos_radius;  // x, y, reach, unused
    vec4 color;       // rgb, intensity
};
layout(buffer_reference, std430) readonly buffer Lights { Light l[]; };

layout(push_constant) uniform Params {
#ifdef USE_RAY_QUERY
    uint64_t scene;
#endif
    Lights lights;
    uint light_count;
    uint shadows;        // 0 = no shadow rays
    uint source;         // filled in by PyVkGame
    uint sampler_index;  // filled in by PyVkGame
    vec2 resolution;     // filled in by PyVkGame
    vec2 camera;
    vec4 ambient;
} pc;

void main() {
    const vec2 world = v_uv * pc.resolution + pc.camera;
    const vec4 albedo = pvk_sample(pc.source, pc.sampler_index, v_uv);
    vec3 light = pc.ambient.rgb;
    for (uint i = 0u; i < pc.light_count; ++i) {
        const Light L = pc.lights.l[i];
        const float dist = distance(L.pos_radius.xy, world);
        if (dist >= L.pos_radius.z) continue;
        float falloff = 1.0 - dist / L.pos_radius.z;
        falloff *= falloff;
#ifdef USE_RAY_QUERY
        if (pc.shadows != 0u && !pvk_visible_2d(pc.scene, world, L.pos_radius.xy)) continue;
#endif
        light += L.color.rgb * L.color.a * falloff;
    }
    out_color = vec4(albedo.rgb * light, 1.0);
}
