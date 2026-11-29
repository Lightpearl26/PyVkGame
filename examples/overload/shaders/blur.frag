#version 460
// Overload: a 9-tap separable blur, used for the trail glow and by the "targets" ladder
// (render-target ping-pong passes).
#include "pyvkgame.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
layout(push_constant) uniform Push {
    uint source;
    uint sampler_index;
    vec2 resolution;
    vec2 direction;  // (1, 0) or (0, 1), in pixels
} pc;

void main() {
    const vec2 px = pc.direction / pc.resolution;
    vec4 c = pvk_sample(pc.source, pc.sampler_index, v_uv) * 0.2270270270;
    c += pvk_sample(pc.source, pc.sampler_index, v_uv + px * 1.3846153846) * 0.3162162162;
    c += pvk_sample(pc.source, pc.sampler_index, v_uv - px * 1.3846153846) * 0.3162162162;
    c += pvk_sample(pc.source, pc.sampler_index, v_uv + px * 3.2307692308) * 0.0702702703;
    c += pvk_sample(pc.source, pc.sampler_index, v_uv - px * 3.2307692308) * 0.0702702703;
    out_color = c;
}
