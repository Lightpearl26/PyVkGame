// pyvkgame.slang: PyVkGame's bindless resources for Slang (compiled with slangc -target spirv).
// Include it with:  #include "pyvkgame.slang"
// Push constants:   [[vk::push_constant]] ConstantBuffer<Params> pc;  (128 bytes max)
#ifndef PYVKGAME_SLANG
#define PYVKGAME_SLANG

[[vk::binding(0, 0)]] Texture2D pvk_textures[];
[[vk::binding(1, 0)]] SamplerState pvk_samplers[6];
// Unformatted storage images: pyvkgame.compilers passes -default-image-format-unknown.
[[vk::binding(2, 0)]] RWTexture2D<float4> pvk_images[];

static const uint PVK_NEAREST_CLAMP = 0;
static const uint PVK_NEAREST_REPEAT = 1;
static const uint PVK_NEAREST_MIRROR = 2;
static const uint PVK_LINEAR_CLAMP = 3;
static const uint PVK_LINEAR_REPEAT = 4;
static const uint PVK_LINEAR_MIRROR = 5;

static const uint PVK_WHITE_TEXTURE = 0;
static const uint PVK_MISSING_TEXTURE = 1;

float4 pvk_sample(uint tex, uint samp, float2 uv) {
    return pvk_textures[NonUniformResourceIndex(tex)].Sample(pvk_samplers[samp], uv);
}

#endif
