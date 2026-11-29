// pyvkgame.hlsl: PyVkGame's bindless resources for HLSL (compiled with dxc -spirv).
// Include it with:  #include "pyvkgame.hlsl"
// Push constants:   [[vk::push_constant]] struct Params { ... } pc;  (128 bytes max)
#ifndef PYVKGAME_HLSL
#define PYVKGAME_HLSL

[[vk::binding(0, 0)]] Texture2D pvk_textures[];
[[vk::binding(1, 0)]] SamplerState pvk_samplers[6];
[[vk::binding(2, 0)]] [[vk::image_format("unknown")]] RWTexture2D<float4> pvk_images[];

#define PVK_NEAREST_CLAMP  0
#define PVK_NEAREST_REPEAT 1
#define PVK_NEAREST_MIRROR 2
#define PVK_LINEAR_CLAMP   3
#define PVK_LINEAR_REPEAT  4
#define PVK_LINEAR_MIRROR  5

#define PVK_WHITE_TEXTURE   0
#define PVK_MISSING_TEXTURE 1

float4 pvk_sample(uint tex, uint samp, float2 uv) {
    return pvk_textures[NonUniformResourceIndex(tex)].Sample(pvk_samplers[samp], uv);
}

#endif
