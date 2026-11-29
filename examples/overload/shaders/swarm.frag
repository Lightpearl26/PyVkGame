#version 460
// Overload: a soft additive dot.
layout(location = 0) in vec2 v_local;
layout(location = 1) in vec4 v_color;
layout(location = 0) out vec4 out_color;

void main() {
    const float glow = max(1.0 - dot(v_local, v_local), 0.0);
    out_color = vec4(v_color.rgb * glow * v_color.a * 2.0, glow * v_color.a);
}
