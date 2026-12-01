#version 460
// A box built from gl_VertexIndex (36 vertices, no vertex buffer): the unit cube scaled by
// pc.size and moved to pc.origin, then projected by the camera matrix.
layout(push_constant) uniform P {
    mat4 view_proj;
    vec4 origin;  // xyz: lowest corner (world units, z up)
    vec4 size;    // xyz: extent
    vec4 color;
} pc;
layout(location = 0) out vec3 v_normal;

// Four corners per face, counter-clockwise seen from outside (back faces are culled).
const vec3 kCorners[24] = vec3[](
    vec3(0, 0, 0), vec3(1, 0, 0), vec3(1, 0, 1), vec3(0, 0, 1),   // -y (front)
    vec3(1, 1, 0), vec3(0, 1, 0), vec3(0, 1, 1), vec3(1, 1, 1),   // +y (back)
    vec3(0, 1, 0), vec3(0, 0, 0), vec3(0, 0, 1), vec3(0, 1, 1),   // -x
    vec3(1, 0, 0), vec3(1, 1, 0), vec3(1, 1, 1), vec3(1, 0, 1),   // +x
    vec3(0, 0, 1), vec3(1, 0, 1), vec3(1, 1, 1), vec3(0, 1, 1),   // +z (top)
    vec3(0, 1, 0), vec3(1, 1, 0), vec3(1, 0, 0), vec3(0, 0, 0));  // -z (bottom)
const vec3 kNormals[6] = vec3[](vec3(0, -1, 0), vec3(0, 1, 0), vec3(-1, 0, 0),
                                vec3(1, 0, 0), vec3(0, 0, 1), vec3(0, 0, -1));
const int kTriangle[6] = int[](0, 1, 2, 0, 2, 3);

void main() {
    const int face = gl_VertexIndex / 6;
    const vec3 corner = kCorners[face * 4 + kTriangle[gl_VertexIndex % 6]];
    v_normal = kNormals[face];
    gl_Position = pc.view_proj * vec4(pc.origin.xyz + corner * pc.size.xyz, 1.0);
}
