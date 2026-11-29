#version 460
#extension GL_GOOGLE_include_directive : require
// Draws the logical canvas into the window viewport (scaling + letterbox via the viewport).
#include "pyvkgame.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
layout(push_constant) uniform Push { uint canvas; uint sampler_index; } pc;

void main() {
    out_color = vec4(pvk_sample(pc.canvas, pc.sampler_index, v_uv).rgb, 1.0);
}
