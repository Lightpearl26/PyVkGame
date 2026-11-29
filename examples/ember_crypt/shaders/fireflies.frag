#version 460
// Ember Crypt: a soft glowing dot, drawn with BlendMode.ADDITIVE.
layout(location = 0) in vec2 v_local;
layout(location = 1) in float v_alpha;
layout(location = 0) out vec4 out_color;

layout(push_constant) uniform Push {
    layout(offset = 32) vec4 color;  // after the vertex shader's 32 bytes
} pc;

void main() {
    const float d = length(v_local);
    const float glow = pow(max(1.0 - d, 0.0), 2.0) * v_alpha;
    out_color = vec4(pc.color.rgb * glow * pc.color.a, glow);
}
