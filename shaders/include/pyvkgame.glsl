// pyvkgame.glsl: resources shared by every PyVkGame shader.
// Include it with:  #include "pyvkgame.glsl"
#ifndef PYVKGAME_GLSL
#define PYVKGAME_GLSL

#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_shader_image_load_formatted : require

// Every texture lives in one bindless array; pick one by index (Texture.index in Python).
layout(set = 0, binding = 0) uniform texture2D pvk_textures[];
// Fixed samplers: filter × wrap.
layout(set = 0, binding = 1) uniform sampler pvk_samplers[6];
// Storage textures (Renderer.create_storage_texture) for imageLoad/imageStore in compute
// shaders, at the same index as in pvk_textures[]. Use nonuniformEXT() for varying indices.
layout(set = 0, binding = 2) uniform image2D pvk_images[];

#define PVK_NEAREST_CLAMP  0u
#define PVK_NEAREST_REPEAT 1u
#define PVK_NEAREST_MIRROR 2u
#define PVK_LINEAR_CLAMP   3u
#define PVK_LINEAR_REPEAT  4u
#define PVK_LINEAR_MIRROR  5u

#define PVK_WHITE_TEXTURE   0u
#define PVK_MISSING_TEXTURE 1u

vec4 pvk_sample(uint tex, uint samp, vec2 uv) {
    return texture(sampler2D(pvk_textures[nonuniformEXT(tex)], pvk_samplers[samp]), uv);
}

ivec2 pvk_texture_size(uint tex) {
    return textureSize(sampler2D(pvk_textures[nonuniformEXT(tex)], pvk_samplers[0]), 0);
}

#endif
