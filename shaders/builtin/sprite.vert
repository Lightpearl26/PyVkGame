#version 460
#extension GL_GOOGLE_include_directive : require
#include "sprite_common.glsl"

layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec2 v_local;
layout(location = 2) out vec4 v_color;
layout(location = 3) flat out uint v_texture;
layout(location = 4) flat out uint v_sampler_shape;
layout(location = 5) flat out vec2 v_size;
layout(location = 6) flat out float v_param;

const vec2 CORNERS[6] = vec2[](vec2(0, 0), vec2(1, 0), vec2(0, 1),
                               vec2(1, 0), vec2(1, 1), vec2(0, 1));

vec3 srgb_to_linear(vec3 c) {
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), greaterThan(c, vec3(0.04045)));
}

void main() {
    Sprite s = pc.sprite_buffer.sprites[gl_InstanceIndex];
    vec2 corner = CORNERS[gl_VertexIndex];

    vec2 local = (corner - s.origin) * s.size;
    float c = cos(s.rotation), sn = sin(s.rotation);
    vec2 world = s.pos + vec2(local.x * c - local.y * sn, local.x * sn + local.y * c);

    // Camera: scroll by camera_pos, then zoom/rotate around the target centre.
    vec2 centre = pc.target_size * 0.5;
    vec2 p = world - pc.camera_pos - centre;
    float cc = cos(-pc.camera_rotation), cs = sin(-pc.camera_rotation);
    p = vec2(p.x * cc - p.y * cs, p.x * cs + p.y * cc) * pc.camera_zoom + centre;

    gl_Position = vec4(p / pc.target_size * 2.0 - 1.0, 0.0, 1.0);
    v_uv = mix(s.uv.xy, s.uv.zw, corner);
    v_local = corner;
    vec4 tint = unpackUnorm4x8(s.color);
    v_color = vec4(srgb_to_linear(tint.rgb), tint.a);
    v_texture = s.texture_index;
    v_sampler_shape = s.sampler_shape;
    v_size = s.size;
    v_param = s.param;
}
