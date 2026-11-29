#version 460
// Overload: one camera-aware quad per particle, built from gl_VertexIndex (6 vertices).
#extension GL_EXT_buffer_reference : require

struct Particle {
    vec4 pos_vel;
    vec4 info;  // life left, max life, packed colour, size
};
layout(buffer_reference, std430) readonly buffer Particles { Particle p[]; };

layout(push_constant) uniform Push {
    Particles particles;
    vec2 camera;
    vec2 resolution;
} pc;

layout(location = 0) out vec2 v_local;
layout(location = 1) out vec4 v_color;

const vec2 kCorners[6] = vec2[](vec2(-1, -1), vec2(1, -1), vec2(1, 1),
                                vec2(-1, -1), vec2(1, 1), vec2(-1, 1));

void main() {
    const Particle q = pc.particles.p[gl_InstanceIndex];
    if (q.info.x <= 0.0) {  // dead: a degenerate triangle outside the clip volume
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        v_local = vec2(0.0);
        v_color = vec4(0.0);
        return;
    }
    const vec2 corner = kCorners[gl_VertexIndex];
    const float k = clamp(q.info.x / max(q.info.y, 1e-4), 0.0, 1.0);
    const vec2 screen = q.pos_vel.xy + corner * q.info.w * (0.5 + 0.5 * k) - pc.camera;
    gl_Position = vec4(screen / pc.resolution * 2.0 - 1.0, 0.0, 1.0);
    v_local = corner;
    v_color = unpackUnorm4x8(floatBitsToUint(q.info.z));
    v_color.a *= k;
}
