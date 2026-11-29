// Ember Crypt post effect 2 (Slang version): same as vignette.frag.
// Loaded when pyvkgame.compilers.enable(renderer) finds slangc (Vulkan SDK or PATH).
#include "pyvkgame.slang"

struct Params {
    uint source;         // filled in by PyVkGame
    uint sampler_index;  // filled in by PyVkGame
    float2 resolution;   // filled in by PyVkGame
    float time;          // filled in by PyVkGame
    float strength;      // 0 = off, 1 = default
};
[[vk::push_constant]] ConstantBuffer<Params> pc;

float hash(float2 p) {
    return frac(sin(dot(p, float2(12.9898, 78.233))) * 43758.5453);
}

[shader("fragment")]
float4 main([[vk::location(0)]] float2 uv : TEXCOORD0) : SV_Target0 {
    float3 c = pvk_sample(pc.source, pc.sampler_index, uv).rgb;
    float breathe = 0.04 * sin(pc.time * 0.8);
    float d = length((uv - 0.5) * float2(pc.resolution.x / pc.resolution.y, 1.0));
    c *= lerp(1.0, smoothstep(1.3 + breathe, 0.4, d), pc.strength);
    c += (hash(uv * pc.resolution + frac(pc.time) * 91.0) - 0.5) * 0.006 * pc.strength;
    return float4(max(c, 0.0), 1.0);
}
