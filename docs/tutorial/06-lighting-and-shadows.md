# 6. Render targets, lighting and ray-traced shadows

**Introduces:** `create_render_target`, `set_target`, `clear`, `load_shader` with `defines`,
`load_effect`, effect parameters, `apply`, `Buffer` with `buffer_reference`, one buffer per
frame in flight, `sprite_blend = ADDITIVE`, ray queries (`create_ray_geometry`,
`create_ray_scene`, instances with matrices), a fallback without ray queries.

## The idea

The crypt is lit per pixel:

1. The world (tiles, crystals, spirit, hero) is drawn **unlit** into a render target, the
   *scene* (chapter 3, `draw_scene`).
2. A fullscreen **effect** reads the scene and writes it to the canvas, multiplied by the
   light reaching each pixel. With ray queries, walls between a pixel and a light block it,
   with soft edges.
3. Things that emit light (flames, glows, fireflies) are drawn on the canvas **after**
   lighting, so they stay bright.
4. The UI comes last, unlit.

```
draw_scene ─▶ [scene target] ─apply(lighting)─▶ [canvas] ◀─ flames, glows (additive), fireflies
                                                          ◀─ UI
```

## A render target for the scene

```python
        self.scene_target = r.create_render_target(*CANVAS)
```

```python
        r.set_target(self.scene_target)
        r.clear((0, 0, 0, 1))
        r.camera = self.camera
        ...   # tiles and entities
        r.camera = None
        r.set_target(None)  # back to the canvas
```

- `create_render_target(w, h)` makes a texture you can draw into. It has the canvas's format
  (RGBA8 sRGB), so the same sprites and pipelines work on both.
- `set_target(t)` redirects everything drawn next; `set_target(None)` returns to the canvas.
- A target **keeps** its content between frames. This one is redrawn entirely every frame,
  so it's cleared first. (The minimap in chapter 7 is drawn once and kept.)
- PyVkGame inserts the barriers between "drawn into" and "read from" for you.

## The lighting shader

[`shaders/lighting.frag`](../../examples/ember_crypt/shaders/lighting.frag) is an effect:
a fragment shader run over the whole target, receiving `v_uv` (0..1).

```glsl
#extension GL_EXT_buffer_reference : require
#include "pyvkgame.glsl"
#ifdef USE_RAY_QUERY
#include "pyvkgame_rt.glsl"
#endif

struct Light {
    vec4 pos_radius;  // world x, y, reach, size of the light's disc (soft shadows)
    vec4 color;       // rgb, intensity
};
layout(buffer_reference, std430) readonly buffer Lights { Light l[]; };

layout(push_constant) uniform Params {
#ifdef USE_RAY_QUERY
    uint64_t scene;      // a RayScene (packed as its device address)
#endif
    Lights lights;       // a Buffer (packed as its device address)
    uint light_count;
    uint source;         // filled in by PyVkGame: the scene render target
    uint sampler_index;  // filled in by PyVkGame
    vec2 resolution;     // filled in by PyVkGame: target size in pixels
    vec2 camera;         // Camera.x, Camera.y
    float zoom;          // Camera.zoom
    uint samples;        // rays per light (1 = hard shadows)
    vec4 ambient;        // rgb ambient light
} pc;
```

The push constants mix three kinds of members:

| Members | Filled by |
|---------|-----------|
| `source`, `sampler_index`, `resolution` | PyVkGame, automatically (also `source_size`, `time`, `frame` when declared). |
| `ambient`, `samples` | `effect["name"] = value`, kept until changed. |
| `lights`, `light_count`, `camera`, `zoom`, `scene` | The `params` dict of each `apply()` call. |

The shader converts each pixel back to world coordinates (the inverse of the sprite camera,
chapter 3), then sums the lights:

```glsl
    const vec2 centre = pc.resolution * 0.5;
    const vec2 world = (v_uv * pc.resolution - centre) / pc.zoom + centre + pc.camera;

    const vec3 albedo = pvk_sample(pc.source, pc.sampler_index, v_uv).rgb;
    vec3 light = pc.ambient.rgb;
    for (uint i = 0u; i < pc.light_count; ++i) {
        const Light L = pc.lights.l[i];
        const float dist = distance(L.pos_radius.xy, world);
        if (dist >= L.pos_radius.z) continue;           // out of reach: no ray cast
        float falloff = 1.0 - dist / L.pos_radius.z;
        falloff *= falloff;
#ifdef USE_RAY_QUERY
        float seen = 0.0;
        for (uint s = 0u; s < samples; ++s) {
            const vec2 target = L.pos_radius.xy + kDisc[s] * L.pos_radius.w;
            if (pvk_visible_2d(pc.scene, world, target)) seen += 1.0;
        }
        falloff *= seen / float(samples);               // soft shadow
#endif
        light += L.color.rgb * L.color.a * falloff;
    }
    out_color = vec4(albedo * light, 1.0);
```

## Two variants from one file: `defines`

Not every GPU has ray queries. The same file is compiled with or without the shadow code
([`lighting.py`](../../examples/ember_crypt/lighting.py)):

```python
class Lighting:
    def __init__(self, renderer: pv.Renderer, world: World, *, ray_queries: bool = True):
        self.renderer = renderer
        self.world = world
        self.ray_queries = ray_queries and renderer.ray_query_supported
        defines = {"USE_RAY_QUERY": "1"} if self.ray_queries else {}
        # load_shader() keeps the file name and the defines, so hot reload rebuilds the
        # effect with the same defines when lighting.frag changes.
        shader = renderer.load_shader(SHADERS / "lighting.frag", defines=defines)
        self.effect = renderer.load_effect(shader, name="lighting")
        self.effect["ambient"] = (0.22, 0.2, 0.28, 0.0)
        self.effect["samples"] = 4
```

- `renderer.ray_query_supported` is `False` on GPUs without ray queries, and when
  `PYVKGAME_RAY_QUERY=0` is set. `--no-ray-queries` forces the fallback too.
- `load_shader(path, defines={...})` adds `#define USE_RAY_QUERY 1` before compiling. The
  disk cache keys on the preprocessed source, so both variants are cached separately.
- `load_effect(shader_or_path, blend=NONE, filter=LINEAR, name=None)` builds the effect.
  `blend=NONE` (the default) means the effect **replaces** the target's pixels, which is what
  we want: the lit scene covers the whole canvas.

## Lights in a buffer, one per frame in flight

Up to 32 lights are packed with a numpy dtype matching the GLSL `struct Light` (two `vec4`,
std430):

```python
MAX_LIGHTS = 32
LIGHT_DTYPE = np.dtype([("pos_radius", np.float32, 4), ("color", np.float32, 4)])
FRAMES_IN_FLIGHT = 2

        self.buffers = [
            renderer.create_buffer(
                MAX_LIGHTS * LIGHT_DTYPE.itemsize, memory=pv.BufferMemory.DYNAMIC
            )
            for _ in range(FRAMES_IN_FLIGHT)
        ]
        self.lights = np.zeros(MAX_LIGHTS, LIGHT_DTYPE)
```

`BufferMemory.DYNAMIC` suits data the CPU rewrites every frame and every pixel reads: the
CPU writes it sequentially, and it sits in video memory when the GPU has resizable BAR. (The
default, `SHARED`, is cached system RAM: better for data the CPU reads back.)

Why two buffers? The CPU prepares frame N+1 while the GPU may still be running frame N. If
both used one buffer, writing frame N+1's lights could change the lights of a frame being
drawn. Alternating with `renderer.frame_count % 2` gives each frame in flight its own copy:

```python
    def apply(self, source: pv.Texture, camera: pv.Camera, shadow_rays: int) -> None:
        """Draw ``source`` lit into the current target (the canvas)."""
        buffer = self.buffers[self.renderer.frame_count % FRAMES_IN_FLIGHT]
        buffer.write(self.lights[: max(self.count, 1)].tobytes())
        params = {
            "lights": buffer,  # a Buffer packs as its GPU address
            "light_count": self.count,
            "camera": (camera.x, camera.y),
            "zoom": camera.zoom,
            "samples": shadow_rays,
        }
        if self.scene is not None:
            params["scene"] = self.scene  # a RayScene packs as its GPU address
        self.renderer.apply(self.effect, source, params)
```

`renderer.apply(effect, source, params)` draws the effect over the **current target** (the
canvas), reading `source` (the scene target). `params` override the effect's stored
parameters for this call only.

Each frame, `draw_lit` fills the list: 10 flickering torches, 7 runes, the player's lantern,
the remaining crystals and the spirit, about 24 lights:

```python
        lit.begin()
        lit.add_world_lights(t)
        if self.state != "title":
            lit.add(px, py - 8, 230, (1.0, 0.85, 0.6), 1.1, size=4)  # the player's lantern
        for crystal in self.crystals:
            if not crystal.taken:
                lit.add(*crystal.pos, 120, (1.0, 0.5, 0.2), 1.3, size=3)
        ...
        lit.apply(self.scene_target, self.camera, self.settings.shadow_rays)
```

## Walls as ray-tracing geometry

Ray queries trace against an **acceleration structure**. In 2D, the world is the z = 0
plane and an occluder is a vertical wall crossing it. `pyvkgame.raytracing.wall_boxes`
turns rectangles into such walls:

```python
        if self.ray_queries:
            self.walls = renderer.create_ray_geometry(*wall_boxes(world.wall_rects()))
            x, y, w, h = world.door_rect()
            self.door = renderer.create_ray_geometry(*wall_boxes([(0, 0, w, h)]))
            self.door_origin = (x, y)
            self.scene = renderer.create_ray_scene(max_instances=4)
            self.set_door(0.0)
```

`World.wall_rects()` merges runs of wall tiles into 152 rectangles (fewer triangles than one
box per tile). One detail matters for a top-down view: a ray starting **inside** a box hits
the box's own walls, so a pixel inside an occluder is always dark. The visible front face of
a wall (a wall tile with floor below it) must stay lit, so its occluder is only a 10 px
strip along the top of the tile:

```python
                height = 10 if face else TILE
                rects.append((start * TILE, ty * TILE, (tx - start) * TILE, height))
```

### Instances: moving the door's shadow

A scene holds **instances** of geometries, each with a transform. The door is its own
geometry, built at the origin and placed by its instance. When it sinks (chapter 3), its
occluder is squashed with a 3×4 matrix:

```python
    def set_door(self, k: float) -> None:
        if self.scene is None:
            return
        if k >= 1.0:
            self.scene.set_instances([self.walls])  # fully open: no occluder at all
            return
        x, y = self.door_origin
        matrix = translation(x, y + TILE * k)
        matrix[1, 1] = 1.0 - k  # scale y
        self.scene.set_instances([self.walls, (self.door, matrix)])
```

| Instance form | Meaning |
|---------------|---------|
| `geometry` | Identity transform. |
| `(geometry, (x, y))` or `(x, y, z)` | Translated. |
| `(geometry, matrix_3x4)` | Any affine transform (`raytracing.translation(x, y)` to start from). |
| `(geometry, transform, custom_index)` | `pvk_trace` reports which instance was hit. |
| `(geometry, transform, custom_index, mask)` | 8-bit cull mask, for `pvk_visible_2d_masked`. |

`set_instances` takes effect at the next frame: the scene is rebuilt before any draw. The
same scene is used by the fog of war in chapter 7.

## Glows: additive blending

After lighting, glowing things are drawn with the camera back on:

```python
        r.camera = self.camera
        for fx, fy in self.world.torches:  # flames are light sources: drawn after lighting
            r.draw_sprite(self.flame, fx - 8, fy - 14, filter=Filter.NEAREST)
        r.sprite_blend = BlendMode.ADDITIVE  # glows add light instead of covering
        for fx, fy in self.world.torches:
            r.draw_sprite(self.glow, fx - 24, fy - 30, 48, 48, color=(1.0, 0.55, 0.2, 0.5))
        ...
        r.sprite_blend = BlendMode.ALPHA
```

`self.glow` is a white radial gradient (chapter 2) tinted by `color`. With `ADDITIVE`, its
colour is **added** to the canvas (scaled by alpha), so overlapping glows brighten instead of
covering each other, and black adds nothing. `sprite_blend` is not reset by `begin_frame()`:
always set it back to `ALPHA`.

## The result

- With ray queries: soft shadows from 4 rays per light per pixel. The Options menu changes
  the ray count (1 = hard shadows, up to 8).
- Without: the same lights, no shadows. The game is fully playable.
- Performance on an RTX 5060 Ti at 1280×720, vsync off: about 1,850 FPS with shadows,
  2,080 without.

## Try it

- Edit `lighting.frag` while the game runs (hot reload, chapter 8): multiply `falloff` by
  `falloff` again for tighter light pools.
- Run with `--no-ray-queries` and compare.
- Give the player's lantern a `size` of 16: wider penumbras.
- Add a light that follows the mouse: `lit.add(*mouse_world, 300, (1, 1, 1), 1.0)` where
  `mouse_world` is `self.mouse_position` converted with the inverse camera formula.
