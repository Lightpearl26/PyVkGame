#version 460
// Ember Crypt: lights the scene (drawn into a render target) as a fullscreen effect.
//
// Built twice from the same file, with or without the USE_RAY_QUERY define:
//   * with it (GPUs with ray queries), every light casts soft shadows: a few rays from the
//     pixel towards points of the light's disc, tested against the walls' RayScene;
//   * without it, lights simply fade with distance (no shadows).
#extension GL_EXT_buffer_reference : require
#include "pyvkgame.glsl"
#ifdef USE_RAY_QUERY
#include "pyvkgame_rt.glsl"
#endif

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

struct Light {
    vec4 pos_radius;  // world x, y, reach, size of the light's disc (soft shadows)
    vec4 color;       // rgb, intensity
};
layout(buffer_reference, std430) readonly buffer Lights { Light l[]; };

layout(push_constant) uniform Params {
#ifdef USE_RAY_QUERY
    uint64_t scene;      // a RayScene (packed as its device address)
#endif
    Lights lights;       // a Buffer (packed as its device address)
    uint light_count;
    uint source;         // filled in by PyVkGame: the scene render target
    uint sampler_index;  // filled in by PyVkGame
    vec2 resolution;     // filled in by PyVkGame: target size in pixels
    vec2 camera;         // Camera.x, Camera.y
    float zoom;          // Camera.zoom
    uint samples;        // rays per light (1 = hard shadows)
    vec4 ambient;        // rgb ambient light
} pc;

const vec2 kDisc[8] = vec2[](vec2(0.0, 0.0), vec2(0.7, 0.1), vec2(-0.5, 0.5), vec2(-0.2, -0.7),
                            vec2(0.4, -0.6), vec2(-0.8, -0.2), vec2(0.2, 0.8), vec2(0.9, -0.3));

void main() {
    // Screen pixel → world position: the inverse of the sprite camera
    // (screen = (world - camera - centre) * zoom + centre).
    const vec2 centre = pc.resolution * 0.5;
    const vec2 world = (v_uv * pc.resolution - centre) / pc.zoom + centre + pc.camera;

    const vec3 albedo = pvk_sample(pc.source, pc.sampler_index, v_uv).rgb;
    vec3 light = pc.ambient.rgb;
    const uint samples = clamp(pc.samples, 1u, 8u);
    for (uint i = 0u; i < pc.light_count; ++i) {
        const Light L = pc.lights.l[i];
        const float dist = distance(L.pos_radius.xy, world);
        if (dist >= L.pos_radius.z) continue;
        float falloff = 1.0 - dist / L.pos_radius.z;
        falloff *= falloff;
#ifdef USE_RAY_QUERY
        float seen = 0.0;
        for (uint s = 0u; s < samples; ++s) {
            const vec2 target = L.pos_radius.xy + kDisc[s] * L.pos_radius.w;
            if (pvk_visible_2d(pc.scene, world, target)) seen += 1.0;
        }
        falloff *= seen / float(samples);
#endif
        light += L.color.rgb * L.color.a * falloff;
    }
    out_color = vec4(albedo * light, 1.0);
}
