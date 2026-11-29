#version 460
// Overload: a nearly free fullscreen pass. Chaining many of them measures the fixed cost
// of one post effect (barriers, a fullscreen draw, one read and one write of the canvas).
#include "pyvkgame.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
layout(push_constant) uniform Push {
    uint source;
    uint sampler_index;
    float gain;
} pc;

void main() {
    out_color = vec4(pvk_sample(pc.source, pc.sampler_index, v_uv).rgb * pc.gain, 1.0);
}
