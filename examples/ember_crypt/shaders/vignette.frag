#version 460
// Ember Crypt post effect 2 (GLSL version): a breathing vignette and film grain.
// vignette.frag.slang is the same effect in Slang, used when slangc is installed.
#include "pyvkgame.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
layout(push_constant) uniform Push {
    uint source;         // filled in by PyVkGame
    uint sampler_index;  // filled in by PyVkGame
    vec2 resolution;     // filled in by PyVkGame
    float time;          // filled in by PyVkGame
    float strength;      // 0 = off, 1 = default
} pc;

float hash(vec2 p) {
    return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453);
}

void main() {
    vec3 c = pvk_sample(pc.source, pc.sampler_index, v_uv).rgb;
    const float breathe = 0.04 * sin(pc.time * 0.8);
    const float d = length((v_uv - 0.5) * vec2(pc.resolution.x / pc.resolution.y, 1.0));
    c *= mix(1.0, smoothstep(1.3 + breathe, 0.4, d), pc.strength);
    c += (hash(v_uv * pc.resolution + fract(pc.time) * 91.0) - 0.5) * 0.006 * pc.strength;
    out_color = vec4(max(c, 0.0), 1.0);
}
