#version 460
#extension GL_GOOGLE_include_directive : require
// Draws the logical canvas into the window viewport (scaling + letterbox via the viewport).
#include "pyvkgame.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
// alpha != 0: keep the texel's alpha (the UI layer, drawn with alpha blending).
layout(push_constant) uniform Push { uint canvas; uint sampler_index; uint alpha; } pc;

void main() {
    const vec4 c = pvk_sample(pc.canvas, pc.sampler_index, v_uv);
    out_color = pc.alpha != 0u ? c : vec4(c.rgb, 1.0);
}
