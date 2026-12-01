#version 460
#extension GL_GOOGLE_include_directive : require
// ScaleMode.UPSCALE: an edge-adaptive upscaler with sharpening, PyVkGame's own (in the spirit
// of AMD FSR 1's EASU, not its code). For each window pixel: the 4 x 4 canvas texels around
// the source point, the direction and strength of the edge from the 2 x 2 centre, a Lanczos-2
// like kernel narrower across the edge and wider along it, then the result clamped to the
// range of the 2 x 2 centre texels (no halo).
#include "pyvkgame.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
layout(push_constant) uniform Push { uint canvas; uint sampler_index; uint alpha; } pc;

vec3 texel(ivec2 p, ivec2 size) {
    p = clamp(p, ivec2(0), size - 1);
    return texelFetch(sampler2D(pvk_textures[nonuniformEXT(pc.canvas)], pvk_samplers[0]), p, 0).rgb;
}

float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }

// Lanczos-2 approximation of FSR-style upscalers, on the squared distance x (0..4).
float kernel(float x) {
    x = min(x, 4.0);
    float base = (25.0 / 16.0) * (0.4 * x - 1.0) * (0.4 * x - 1.0) - (25.0 / 16.0 - 1.0);
    float window = (0.25 * x - 1.0) * (0.25 * x - 1.0);
    return base * window;
}

void main() {
    const ivec2 size = textureSize(sampler2D(pvk_textures[nonuniformEXT(pc.canvas)], pvk_samplers[0]), 0);
    const vec2 src = v_uv * vec2(size) - 0.5;
    const ivec2 i0 = ivec2(floor(src));
    const vec2 f = src - vec2(i0);

    vec3 c[4][4];
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) c[x][y] = texel(i0 + ivec2(x - 1, y - 1), size);

    // edge from the 2 x 2 centre: gradient = normal to the edge
    const float l00 = luma(c[1][1]), l10 = luma(c[2][1]), l01 = luma(c[1][2]), l11 = luma(c[2][2]);
    vec2 grad = vec2(l10 + l11 - l00 - l01, l01 + l11 - l00 - l10);
    const float strength = clamp(length(grad) * 2.0, 0.0, 1.0);
    const vec2 n = length(grad) > 1e-5 ? normalize(grad) : vec2(1.0, 0.0);
    const vec2 e = vec2(-n.y, n.x);
    const float across = 1.0 + strength;        // narrower across the edge: sharper
    const float along = 1.0 / (1.0 + strength);  // wider along it: smooth edges

    vec3 sum = vec3(0.0);
    float weight = 0.0;
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            const vec2 d = vec2(x - 1, y - 1) - f;
            const float dn = dot(d, n) * across, de = dot(d, e) * along;
            const float w = kernel(dn * dn + de * de);
            sum += c[x][y] * w;
            weight += w;
        }
    }
    vec3 color = sum / max(weight, 1e-5);
    const vec3 lo = min(min(c[1][1], c[2][1]), min(c[1][2], c[2][2]));
    const vec3 hi = max(max(c[1][1], c[2][1]), max(c[1][2], c[2][2]));
    out_color = vec4(clamp(color, lo, hi), 1.0);
}
