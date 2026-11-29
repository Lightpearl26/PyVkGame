#version 460
// 2D lighting with ray-traced shadows (examples/lights2d.py).
// Every pixel of the floor sums the lights it can see: a few rays per light towards points
// of the light's disc give soft shadows. Walls live in a RayScene (pyvkgame.raytracing).
#extension GL_EXT_buffer_reference : require
#include "pyvkgame.glsl"
#include "pyvkgame_rt.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

struct Light {
    vec4 pos_radius;  // x, y, reach, size of the light's disc (soft shadows)
    vec4 color;       // rgb, intensity
};
layout(buffer_reference, std430) readonly buffer Lights { Light l[]; };

layout(push_constant) uniform Params {
    uint64_t scene;
    Lights lights;
    uint light_count;
    uint source;         // filled in: the floor texture
    uint sampler_index;  // filled in
    vec2 resolution;     // filled in: target size = logical pixels
    vec3 ambient;
    uint samples;        // rays per light (1 = hard shadows)
} pc;

const vec2 kDisc[8] = vec2[](vec2(0.0, 0.0), vec2(0.7, 0.1), vec2(-0.5, 0.5), vec2(-0.2, -0.7),
                            vec2(0.4, -0.6), vec2(-0.8, -0.2), vec2(0.2, 0.8), vec2(0.9, -0.3));

void main() {
    const vec2 p = v_uv * pc.resolution;
    const vec3 albedo = pvk_sample(pc.source, pc.sampler_index, v_uv).rgb;
    vec3 light = pc.ambient;
    const uint samples = clamp(pc.samples, 1u, 8u);
    for (uint i = 0u; i < pc.light_count; ++i) {
        const Light L = pc.lights.l[i];
        const float dist = distance(L.pos_radius.xy, p);
        if (dist >= L.pos_radius.z) continue;
        float falloff = 1.0 - dist / L.pos_radius.z;
        falloff *= falloff;
        float seen = 0.0;
        for (uint s = 0u; s < samples; ++s) {
            const vec2 target = L.pos_radius.xy + kDisc[s] * L.pos_radius.w;
            if (pvk_visible_2d(pc.scene, p, target)) seen += 1.0;
        }
        light += L.color.rgb * L.color.a * falloff * (seen / float(samples));
    }
    out_color = vec4(albedo * light, 1.0);
}
