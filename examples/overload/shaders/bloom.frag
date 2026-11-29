#version 460
// Overload post effect 1: single-pass bloom (bright pass over a 16-tap disc) added on top.
#include "pyvkgame.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
layout(push_constant) uniform Push {
    uint source;
    uint sampler_index;
    vec2 resolution;
    float strength;
    float threshold;
} pc;

void main() {
    const vec3 base = pvk_sample(pc.source, pc.sampler_index, v_uv).rgb;
    vec3 glow = vec3(0.0);
    for (int ring = 1; ring <= 2; ++ring) {
        for (int k = 0; k < 8; ++k) {
            const float a = float(k) * 0.785398 + float(ring) * 0.39;
            const vec2 o = vec2(cos(a), sin(a)) * float(ring) * 7.0 / pc.resolution;
            const vec3 s = pvk_sample(pc.source, pc.sampler_index, v_uv + o).rgb;
            glow += max(s - pc.threshold, 0.0) / float(ring);
        }
    }
    out_color = vec4(base + glow * pc.strength / 12.0, 1.0);
}
