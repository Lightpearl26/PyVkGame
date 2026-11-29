#version 460
// Fullscreen triangle: draw with 3 vertices and no vertex buffer.
// Outputs uv in [0, 1] with (0, 0) at the top-left of the target.
layout(location = 0) out vec2 v_uv;

void main() {
    v_uv = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(v_uv * 2.0 - 1.0, 0.0, 1.0);
}
