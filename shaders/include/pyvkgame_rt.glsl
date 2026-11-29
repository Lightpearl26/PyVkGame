// pyvkgame_rt.glsl: ray queries against a RayScene (Renderer.create_ray_scene).
// Include it with:  #include "pyvkgame_rt.glsl"
//
// A scene reaches the shader as its device address in a uint64_t push constant:
//
//     layout(push_constant) uniform Params { uint64_t scene; vec2 light; } pc;
//     ...
//     if (pvk_visible_2d(pc.scene, pixel, pc.light)) colour += light_colour;
//
// Needs a device with ray queries (Renderer.ray_query_supported).
#ifndef PYVKGAME_RT_GLSL
#define PYVKGAME_RT_GLSL

#extension GL_EXT_ray_query : require
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require

// Any hit between origin and origin + dir * tmax? (dir need not be normalised; tmax is in
// units of dir). Opaque geometry only: candidates are accepted as they come.
bool pvk_occluded(uint64_t scene, vec3 origin, vec3 dir, float tmin, float tmax, uint mask) {
    rayQueryEXT q;
    rayQueryInitializeEXT(q, accelerationStructureEXT(scene),
                          gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT, mask & 0xFFu,
                          origin, tmin, dir, tmax);
    while (rayQueryProceedEXT(q)) {
    }
    return rayQueryGetIntersectionTypeEXT(q, true) != gl_RayQueryCommittedIntersectionNoneEXT;
}

// Distance (in units of dir) to the closest hit, or -1.0 when nothing is hit before tmax.
// The instance's custom index goes to `custom_index` (0 when nothing is hit).
float pvk_trace(uint64_t scene, vec3 origin, vec3 dir, float tmin, float tmax, uint mask,
                out uint custom_index) {
    rayQueryEXT q;
    rayQueryInitializeEXT(q, accelerationStructureEXT(scene), gl_RayFlagsOpaqueEXT, mask & 0xFFu,
                          origin, tmin, dir, tmax);
    while (rayQueryProceedEXT(q)) {
    }
    custom_index = 0u;
    if (rayQueryGetIntersectionTypeEXT(q, true) == gl_RayQueryCommittedIntersectionNoneEXT)
        return -1.0;
    custom_index = uint(rayQueryGetIntersectionInstanceCustomIndexEXT(q, true));
    return rayQueryGetIntersectionTEXT(q, true);
}

// 2D helpers: the world is the z = 0 plane; occluders are geometry that crosses it (for
// example walls extruded along z, see pyvkgame.raytracing.wall_boxes).

// True when nothing blocks the straight line between two points of the plane.
bool pvk_visible_2d(uint64_t scene, vec2 from, vec2 to) {
    const vec2 d = to - from;
    if (dot(d, d) < 1e-8) return true;
    return !pvk_occluded(scene, vec3(from, 0.0), vec3(d, 0.0), 1e-4, 1.0, 0xFFu);
}

// Same, with a cull mask (an instance is tested when instance.mask & mask != 0).
bool pvk_visible_2d_masked(uint64_t scene, vec2 from, vec2 to, uint mask) {
    const vec2 d = to - from;
    if (dot(d, d) < 1e-8) return true;
    return !pvk_occluded(scene, vec3(from, 0.0), vec3(d, 0.0), 1e-4, 1.0, mask);
}

#endif
