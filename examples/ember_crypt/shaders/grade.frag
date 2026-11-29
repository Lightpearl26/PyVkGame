#version 460
// Ember Crypt post effect 1: colour grading (saturation, contrast, warm tint) and a warm
// flash when a crystal is picked up. Edit and save while the game runs: it hot-reloads.
#include "pyvkgame.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
layout(push_constant) uniform Push {
    uint source;         // filled in by PyVkGame
    uint sampler_index;  // filled in by PyVkGame
    float saturation;
    float contrast;
    vec4 tint;
    float flash;         // 0..1: white-gold flash when a crystal is picked up
} pc;

void main() {
    vec3 c = pvk_sample(pc.source, pc.sampler_index, v_uv).rgb;
    const float luma = dot(c, vec3(0.2126, 0.7152, 0.0722));
    c = mix(vec3(luma), c, pc.saturation);
    c = (c - 0.18) * pc.contrast + 0.18;
    c = max(c, 0.0) * pc.tint.rgb;
    c = mix(c, vec3(1.0, 0.85, 0.55), pc.flash * 0.35);
    out_color = vec4(c, 1.0);
}
