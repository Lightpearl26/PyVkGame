#version 460
// Colour grading: saturation, contrast and a warm/cool tint. Edit while the demo runs.
#include "pyvkgame.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
layout(push_constant) uniform Push {
    uint source;         // filled in by PyVkGame
    uint sampler_index;  // filled in by PyVkGame
    float saturation;
    float contrast;
    vec4 tint;
} pc;

void main() {
    vec3 c = pvk_sample(pc.source, pc.sampler_index, v_uv).rgb;
    float luma = dot(c, vec3(0.2126, 0.7152, 0.0722));
    c = mix(vec3(luma), c, pc.saturation);
    c = (c - 0.18) * pc.contrast + 0.18;
    out_color = vec4(max(c, 0.0) * pc.tint.rgb, 1.0);
}
