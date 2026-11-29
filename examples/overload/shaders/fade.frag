#version 460
// Overload: trail feedback. Copies the previous trail target, faded and shifted by the
// camera motion, before this frame's bullets are added on top.
#include "pyvkgame.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
layout(push_constant) uniform Push {
    uint source;
    uint sampler_index;
    vec2 resolution;
    float keep;     // 0..1: how much of the previous frame survives
    vec2 offset;    // camera motion since the last frame, in pixels
} pc;

void main() {
    out_color = pvk_sample(pc.source, pc.sampler_index, v_uv + pc.offset / pc.resolution) * pc.keep;
}
