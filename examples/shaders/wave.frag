#version 460
// Animated wave distortion over a texture, with a coloured vignette.
#include "pyvkgame.glsl"

layout(location = 0) in vec2 v_uv;  // from the built-in fullscreen vertex shader
layout(location = 0) out vec4 out_color;

layout(push_constant) uniform Push {
    float time;
    float strength;
    uint texture_index;
    uint sampler_index;
    vec2 resolution;
} pc;

void main() {
    vec2 uv = v_uv;
    uv.x += sin(uv.y * 12.0 + pc.time * 2.0) * 0.02 * pc.strength;
    uv.y += cos(uv.x * 10.0 + pc.time * 1.5) * 0.02 * pc.strength;

    // Keep the texture's aspect ratio and tile it.
    vec2 tex_size = vec2(pvk_texture_size(pc.texture_index));
    vec2 tiles = pc.resolution / tex_size;
    vec4 color = pvk_sample(pc.texture_index, pc.sampler_index, uv * tiles);

    float vignette = smoothstep(0.9, 0.3, length(v_uv - 0.5));
    vec3 tint = 0.5 + 0.5 * cos(pc.time + v_uv.xyx * 3.0 + vec3(0, 2, 4));
    out_color = vec4(color.rgb * mix(vec3(1.0), tint, 0.35) * vignette, 1.0);
}
