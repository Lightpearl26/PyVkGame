#version 460
// CRT look: barrel curvature, scanlines, chromatic aberration, vignette.
#include "pyvkgame.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
layout(push_constant) uniform Push {
    uint source;       // filled in
    uint sampler_index;
    vec2 resolution;   // filled in: target size
    float time;        // filled in: seconds
    float strength;    // set from Python
} pc;

void main() {
    vec2 uv = v_uv * 2.0 - 1.0;
    uv *= 1.0 + pc.strength * 0.08 * dot(uv.yx, uv.yx);  // barrel distortion
    uv = uv * 0.5 + 0.5;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {
        out_color = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    float shift = pc.strength * 1.5 / pc.resolution.x;
    vec3 c = vec3(pvk_sample(pc.source, pc.sampler_index, uv + vec2(shift, 0)).r,
                  pvk_sample(pc.source, pc.sampler_index, uv).g,
                  pvk_sample(pc.source, pc.sampler_index, uv - vec2(shift, 0)).b);
    float scan = 0.85 + 0.15 * sin(uv.y * pc.resolution.y * 3.14159 + pc.time * 4.0);
    float vignette = smoothstep(1.2, 0.4, length(v_uv - 0.5) * 1.6);
    out_color = vec4(c * mix(1.0, scan * vignette, pc.strength), 1.0);
}
