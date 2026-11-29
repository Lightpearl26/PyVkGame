# Ray queries: 2D lights, shadows and line of sight

On GPUs with `VK_KHR_acceleration_structure` and `VK_KHR_ray_query` (NVIDIA RTX, AMD RDNA2+,
Intel Arc), any fragment or compute shader can cast rays against a scene with `rayQueryEXT`.
PyVkGame exposes **ray queries only** (no ray tracing pipeline, no shader binding table),
which is what 2D lighting, shadows and visibility need.

```python
if renderer.ray_query_supported: ...     # False on GPUs without it, or with PYVKGAME_RAY_QUERY=0
```

Always keep a path without ray queries: the tutorial compiles the same shaders with and
without a `USE_RAY_QUERY` define.

## The 2D world as a 3D scene

Rays travel in 3D. The 2D world is the **z = 0 plane**, and an occluder is a vertical wall
crossing that plane (extruded along z). A ray between two points of the plane hits exactly
the walls that cut the segment between them in 2D.

```python
from pyvkgame.raytracing import translation, wall_boxes, wall_segments

v, i = wall_boxes([(400, 40, 40, 240), (600, 300, 80, 120)])  # rectangles (x, y, w, h)
v, i = wall_segments([(0, 0, 100, 50), (100, 50, 100, 200)])   # segments (x0, y0, x1, y1)
```

Both return `(vertices, indices)`: an `(N, 3)` float32 array and a flat uint32 triangle list,
ready for `create_ray_geometry`. `depth` (default 1.0) is how far the walls extend along z;
it doesn't matter for rays in the plane.

Tips for building occluders from a tilemap:

- Merge runs of solid tiles into rectangles (fewer triangles, faster builds).
- A ray **starting inside** a box hits the box's own walls. Pixels inside a wall are
  therefore always in shadow. For walls whose front face is visible (top-down RPG view),
  make the occluder a thin strip along the top of the tile, so the face itself is lit
  (see `World.wall_rects` in the tutorial).

## Geometry and scenes

```python
walls = renderer.create_ray_geometry(*wall_boxes(rects))     # bottom-level structure
door = renderer.create_ray_geometry(*wall_boxes([(0, 0, 64, 32)]))
scene = renderer.create_ray_scene(max_instances=64)          # top-level structure

scene.set_instances([
    walls,                                   # identity transform
    (door, (door_x, door_y)),                # moved
    (door, (x, y, 0.0), 7),                  # custom index 7 (pvk_trace returns it)
    (door, translation(x, y), 0, 0b10),      # cull mask: only rays with mask & 0b10 see it
])
```

| `create_ray_geometry` parameter | Default | Meaning |
|---------------------------------|---------|---------|
| `vertices` | — | `(N, 3)` float positions. |
| `indices` | `None` | Flat triangle list; `None` = every 3 vertices form a triangle. |
| `opaque` | `True` | Opaque geometry (the only kind the helpers handle). |

Instance tuple: `(geometry, transform[, custom_index[, mask]])`.

| Field | Values | Default |
|-------|--------|---------|
| `transform` | `(x, y)`, `(x, y, z)`, or a 3×4 row-major matrix (numpy or nested lists) | identity |
| `custom_index` | 24-bit int, returned by `pvk_trace` | `0` |
| `mask` | 8-bit int; the instance is tested when `mask & ray_mask != 0` | `0xFF` |

A matrix can scale and rotate: the tutorial sinks a door into the floor by scaling its
occluder's height:

```python
m = translation(x, y + 32 * k)
m[1, 1] = 1.0 - k          # scale y
scene.set_instances([walls, (door, m)])
```

**When things are built.** Geometry is built, and changed scenes are rebuilt, at the start of
the next frame's command buffer, before any draw or dispatch. Every command of a frame sees
the instances set last. Calling `set_instances` every frame is fine for a few dozen
instances (the scene is fully rebuilt; there is no refit).

**Lifetimes.** `geometry.release()` removes its instances from every scene. Scenes and
geometries are freed once the GPU no longer uses them.

## Tracing in shaders

A scene reaches a shader as its device address, in a `uint64_t` push constant. Pass the
`RayScene` object as the value.

```glsl
#version 460
#include "pyvkgame.glsl"
#include "pyvkgame_rt.glsl"       // enables GL_EXT_ray_query and int64 types
layout(push_constant) uniform P { uint64_t scene; vec2 light; /* ... */ } pc;

void main() {
    vec2 p = ...;                                    // this pixel, in world units
    if (pvk_visible_2d(pc.scene, p, pc.light)) ...   // nothing between p and the light
}
```

```python
effect["scene"] = scene      # or push={"scene": scene}
```

| Function | Returns |
|----------|---------|
| `pvk_visible_2d(scene, from, to)` | `true` when no wall cuts the segment. |
| `pvk_visible_2d_masked(scene, from, to, mask)` | Same, only against instances whose mask intersects `mask`. |
| `pvk_occluded(scene, origin, dir, tmin, tmax, mask)` | Any hit between `origin + dir*tmin` and `origin + dir*tmax` (3D). |
| `pvk_trace(scene, origin, dir, tmin, tmax, mask, out custom_index)` | Distance to the closest hit in units of `dir`, or `-1.0`; the hit instance's custom index. |

### Soft shadows

A point light gives hard shadows. Casting several rays towards points spread over the
light's disc, and counting how many arrive, gives soft penumbras:

```glsl
float seen = 0.0;
for (uint s = 0u; s < samples; ++s)
    if (pvk_visible_2d(pc.scene, p, light.xy + kDisc[s] * light_size)) seen += 1.0;
colour += light_colour * falloff * (seen / float(samples));
```

Cost: `pixels × lights in range × samples` rays per frame. Skip lights whose range doesn't
reach the pixel before tracing. For scale: the tutorial game (1280×720 canvas, 24 lights,
4 rays per light) runs at about 1,850 FPS on an RTX 5060 Ti, and about 2,080 FPS with the
shadows compiled out.

### Beyond lighting

- **Fog of war / line of sight** in a compute shader: one invocation per map cell, visible
  from the player? (the tutorial's minimap).
- **AI vision**: a compute pass over the enemies, writing results to a buffer read back with
  `wait_idle()` + `buffer.read()` (costs a sync: do it rarely), or used on the GPU directly.
- **Bullets and lasers**: `pvk_trace` returns the distance to the first wall.

## Limitations

- Triangle geometry only (no AABB/procedural primitives).
- Scenes are rebuilt from scratch when their instances change.
- From GLSL only: Slang and HLSL have no tested way yet to turn a `uint64_t` address into an
  acceleration structure.
- `PYVKGAME_RAY_QUERY=0` turns ray queries off on a capable GPU, to test your fallback.
