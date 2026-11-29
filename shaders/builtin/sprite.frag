#version 460
#extension GL_GOOGLE_include_directive : require
#include "pyvkgame.glsl"
#include "sprite_common.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec2 v_local;
layout(location = 2) in vec4 v_color;
layout(location = 3) flat in uint v_texture;
layout(location = 4) flat in uint v_sampler_shape;
layout(location = 5) flat in vec2 v_size;
layout(location = 6) flat in float v_param;

layout(location = 0) out vec4 out_color;

void main() {
    uint shape = (v_sampler_shape >> 8) & 0xFFu;
    vec4 color = v_color;
    if (shape == SHAPE_TEXTURE) {
        color *= pvk_sample(v_texture, v_sampler_shape & 0xFFu, v_uv);
    } else {
        // Anti-aliased ellipse in the unit square; the ring cuts a hole of `param` pixels.
        vec2 q = v_local * 2.0 - 1.0;
        float d = length(q);
        float aa = max(fwidth(d), 1e-4);
        float alpha = 1.0 - smoothstep(1.0 - aa, 1.0, d);
        if (shape == SHAPE_RING) {
            float inner = max(0.0, 1.0 - 2.0 * v_param / min(v_size.x, v_size.y));
            alpha *= smoothstep(inner - aa, inner, d);
        }
        color.a *= alpha;
    }
    out_color = color;
}
