#version 460
// A standing card: an upright quad facing the camera (-y), its bottom edge centred on
// pc.base.xyz, pc.base.w wide and pc.height tall.
layout(push_constant) uniform P {
    mat4 view_proj;
    vec4 base;
    float height;
    uint texture_index;
    uint sampler_index;
} pc;
layout(location = 0) out vec2 v_uv;

const vec2 kCorners[6] = vec2[](vec2(0, 0), vec2(1, 0), vec2(1, 1),
                                vec2(0, 0), vec2(1, 1), vec2(0, 1));

void main() {
    const vec2 c = kCorners[gl_VertexIndex];
    v_uv = vec2(c.x, 1.0 - c.y);
    const vec3 p = pc.base.xyz + vec3((c.x - 0.5) * pc.base.w, 0.0, c.y * pc.height);
    gl_Position = pc.view_proj * vec4(p, 1.0);
}
