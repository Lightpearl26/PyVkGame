// Shared by sprite.vert and sprite.frag. Must match pvk::SpriteInstance (64 bytes, std430).
#extension GL_EXT_buffer_reference : require

struct Sprite {
    vec2 pos;            // world position of the pivot
    vec2 size;           // pixels
    vec4 uv;             // u0, v0, u1, v1 (normalised; swapped for flips)
    vec2 origin;         // pivot inside the sprite, 0..1
    float rotation;      // radians, clockwise on screen (y down)
    uint color;          // RGBA8, sRGB, packed little-endian (r in the low byte)
    uint texture_index;
    uint sampler_shape;  // bits 0-7 sampler, bits 8-15 shape (0 texture, 1 ellipse, 2 ring)
    float param;         // ring thickness in pixels
    float reserved;
};

layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer SpriteBuffer {
    Sprite sprites[];
};

layout(push_constant, std430) uniform SpritePush {
    SpriteBuffer sprite_buffer;
    vec2 target_size;
    vec2 camera_pos;
    float camera_zoom;
    float camera_rotation;
} pc;

#define SHAPE_TEXTURE 0u
#define SHAPE_ELLIPSE 1u
#define SHAPE_RING    2u
