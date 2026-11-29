#version 460
// Overload post effect 2: chromatic aberration (stronger when hit), scanlines, vignette.
#include "pyvkgame.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
layout(push_constant) uniform Push {
    uint source;
    uint sampler_index;
    vec2 resolution;
    float aberration;  // pixels at the edge of the screen
} pc;

void main() {
    const vec2 dir = v_uv - 0.5;
    const vec2 o = dir * pc.aberration / pc.resolution * 2.0;
    vec3 c;
    c.r = pvk_sample(pc.source, pc.sampler_index, v_uv + o).r;
    c.g = pvk_sample(pc.source, pc.sampler_index, v_uv).g;
    c.b = pvk_sample(pc.source, pc.sampler_index, v_uv - o).b;
    c *= 0.94 + 0.06 * sin(v_uv.y * pc.resolution.y * 3.14159);
    c *= smoothstep(1.25, 0.35, length(dir * vec2(1.6, 1.0)));
    out_color = vec4(c, 1.0);
}
