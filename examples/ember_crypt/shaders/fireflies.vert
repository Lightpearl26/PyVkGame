#version 460
// Ember Crypt: draws each firefly as a camera-aware quad. There are no vertex attributes:
// the vertex shader reads the particle buffer with gl_InstanceIndex and builds the two
// triangles of the quad from gl_VertexIndex (draw(vertex_count=6, instance_count=N)).
#extension GL_EXT_buffer_reference : require

struct Particle {
    vec4 pos_vel;
    vec4 info;  // home x, home y, phase, size
};
layout(buffer_reference, std430) readonly buffer Particles { Particle p[]; };

layout(push_constant) uniform Push {
    Particles particles;
    vec2 camera;      // Camera.x, Camera.y
    vec2 resolution;  // target size in pixels
    float zoom;
    float time;
} pc;

layout(location = 0) out vec2 v_local;  // -1..1 inside the quad
layout(location = 1) out float v_alpha;

const vec2 kCorners[6] = vec2[](vec2(-1, -1), vec2(1, -1), vec2(1, 1),
                                vec2(-1, -1), vec2(1, 1), vec2(-1, 1));

void main() {
    const Particle q = pc.particles.p[gl_InstanceIndex];
    const vec2 corner = kCorners[gl_VertexIndex];
    const vec2 centre = pc.resolution * 0.5;
    // Same camera as the sprites: screen = (world - camera - centre) * zoom + centre.
    const vec2 screen = (q.pos_vel.xy + corner * q.info.w - pc.camera - centre) * pc.zoom + centre;
    gl_Position = vec4(screen / pc.resolution * 2.0 - 1.0, 0.0, 1.0);
    v_local = corner;
    v_alpha = 0.55 + 0.45 * sin(pc.time * 3.0 + q.info.z * 6.283);  // twinkle
}
