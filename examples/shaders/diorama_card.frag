#version 460
#include "pyvkgame.glsl"
layout(push_constant) uniform P {
    mat4 view_proj;
    vec4 base;
    float height;
    uint texture_index;
    uint sampler_index;
} pc;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o;

void main() {
    const vec4 texel = pvk_sample(pc.texture_index, pc.sampler_index, v_uv);
    if (texel.a < 0.5) discard;  // cut-out: transparent texels write no depth
    o = vec4(texel.rgb, 1.0);
}
