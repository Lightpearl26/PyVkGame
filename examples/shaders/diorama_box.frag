#version 460
layout(push_constant) uniform P {
    mat4 view_proj;
    vec4 origin;
    vec4 size;
    vec4 color;
} pc;
layout(location = 0) in vec3 v_normal;
layout(location = 0) out vec4 o;

void main() {
    const vec3 sun = normalize(vec3(-0.5, -0.7, 1.0));
    const float light = 0.45 + 0.55 * max(dot(normalize(v_normal), sun), 0.0);
    o = vec4(pc.color.rgb * light, pc.color.a);
}
