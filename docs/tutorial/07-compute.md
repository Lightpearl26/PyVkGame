# 7. Compute: fireflies and fog of war

**Introduces:** `create_compute_pipeline`, `dispatch` (workgroups) and `dispatch_for`
(invocations), a GPU-only `Buffer`, `create_pipeline` with a custom vertex shader,
`draw(vertex_count, instance_count)`, push constants shared by two stages, storage textures,
ray queries in a compute shader, a render target drawn once.

## Fireflies: particles that live on the GPU

192 fireflies (24 around each of the 7 runes and the spirit) drift in the crypt. Python never touches them after
start-up: a compute shader moves them, and a custom pipeline draws them
([`particles.py`](../../examples/ember_crypt/particles.py)).

### The buffer

```python
PARTICLE_DTYPE = np.dtype([("pos_vel", np.float32, 4), ("info", np.float32, 4)])
WORKGROUP = 64  # local_size_x in fireflies.comp


class Fireflies:
    def __init__(self, renderer: pv.Renderer, homes: list[tuple[float, float]], per_home: int):
        self.renderer = renderer
        rng = np.random.default_rng(3)
        self.count = len(homes) * per_home
        particles = np.zeros(self.count, PARTICLE_DTYPE)
        home = np.repeat(np.asarray(homes, np.float32), per_home, axis=0)
        home += rng.uniform(-60, 60, home.shape).astype(np.float32)
        particles["pos_vel"][:, :2] = home
        particles["info"][:, :2] = home
        particles["info"][:, 2] = rng.uniform(0, 1, self.count)  # phase
        particles["info"][:, 3] = rng.uniform(2.0, 4.0, self.count)  # size
        # Written once, before any frame uses it: from now on only the GPU touches it, so
        # it lives in video memory (BufferMemory.GPU; the write goes through a staging copy).
        self.buffer = renderer.create_buffer(particles.nbytes, memory=pv.BufferMemory.GPU)
        self.buffer.write(particles.tobytes())
```

The numpy dtype mirrors the GLSL struct (two `vec4`, std430 layout). Unlike the light buffer
of chapter 6, this one needs **no per-frame copies**: the CPU writes it once before the first
frame, then only the GPU reads and writes it, in submission order. That is why it is created
with `memory=pv.BufferMemory.GPU`: video memory the CPU can't map, by far the fastest for a
compute shader. The default (`SHARED`) lives in system RAM, which the GPU reaches over PCIe:
the Overload stress test measured a compute shader 180× slower there.

### The simulation: a compute shader

[`shaders/fireflies.comp`](../../examples/ember_crypt/shaders/fireflies.comp):

```glsl
#extension GL_EXT_buffer_reference : require
layout(local_size_x = 64) in;

struct Particle {
    vec4 pos_vel;  // x, y, vx, vy (world pixels, pixels per second)
    vec4 info;     // home x, home y, phase, size
};
layout(buffer_reference, std430) buffer Particles { Particle p[]; };

layout(push_constant) uniform Push {
    Particles particles;
    uint count;
    float dt;
    float time;
} pc;

void main() {
    const uint i = gl_GlobalInvocationID.x;
    if (i >= pc.count) return;                  // the last group may be partly empty
    Particle q = pc.particles.p[i];
    ...                                          // swirl + spring back home + drag
    pc.particles.p[i] = q;
}
```

```python
        self.move = renderer.create_compute_pipeline(SHADERS / "fireflies.comp")

    def update(self, dt: float, t: float) -> None:
        """Queue the simulation step (runs on the GPU, in submission order)."""
        groups = (self.count + WORKGROUP - 1) // WORKGROUP
        push = {"particles": self.buffer, "count": self.count, "dt": dt, "time": t}
        self.renderer.dispatch(self.move, groups, push=push)  # groups × 64 invocations
```

`dispatch(pipeline, x, y=1, z=1, push=None)` counts **workgroups**: 192 particles / 64 per
group → 3 groups. With 200 particles it would be 4 groups (256 invocations), and the
`if (i >= pc.count) return;` guard makes the last 56 do nothing. `dispatch_for` (used by
the fog below) counts invocations instead and does the division for you.

The step is queued from `render()` (dispatches must happen inside a frame) with the real
frame time, clamped to 0.05 s so a hitch doesn't fling the fireflies away:

```python
        with r.debug_group("simulation"):  # compute work, in submission order
            self.fireflies.update(min(self.frame_time, 0.05), t)
```

### Drawing them: a custom pipeline

```python
        self.pipeline = renderer.create_pipeline(
            SHADERS / "fireflies.frag",
            vertex=SHADERS / "fireflies.vert",
            blend=pv.BlendMode.ADDITIVE,
            topology=pv.Topology.TRIANGLES,
            name="fireflies",
        )
```

There are no vertex buffers in PyVkGame. The vertex shader builds each quad from
`gl_VertexIndex` (0–5, two triangles) and reads its particle with `gl_InstanceIndex`
([`fireflies.vert`](../../examples/ember_crypt/shaders/fireflies.vert)):

```glsl
layout(push_constant) uniform Push {
    Particles particles;
    vec2 camera;      // Camera.x, Camera.y
    vec2 resolution;  // target size in pixels
    float zoom;
    float time;
} pc;

const vec2 kCorners[6] = vec2[](vec2(-1, -1), vec2(1, -1), vec2(1, 1),
                                vec2(-1, -1), vec2(1, 1), vec2(-1, 1));

void main() {
    const Particle q = pc.particles.p[gl_InstanceIndex];
    const vec2 corner = kCorners[gl_VertexIndex];
    const vec2 centre = pc.resolution * 0.5;
    // Same camera as the sprites: screen = (world - camera - centre) * zoom + centre.
    const vec2 screen = (q.pos_vel.xy + corner * q.info.w - pc.camera - centre) * pc.zoom + centre;
    gl_Position = vec4(screen / pc.resolution * 2.0 - 1.0, 0.0, 1.0);
    ...
}
```

- A custom pipeline doesn't use `renderer.camera`: the shader applies the same formula itself,
  so fireflies line up with the sprites.
- `screen / resolution * 2 - 1` converts canvas pixels to Vulkan clip space (y down).

The fragment shader declares its own member **after** the vertex shader's 32 bytes:

```glsl
layout(push_constant) uniform Push {
    layout(offset = 32) vec4 color;  // after the vertex shader's 32 bytes
} pc;
```

Both stages share one 128-byte push constant block. PyVkGame merges the members the two
shaders declare, so a single `push` dict fills both:

```python
    def draw(self, camera: pv.Camera, resolution: tuple[int, int], t: float) -> None:
        self.renderer.draw(
            self.pipeline,
            vertex_count=6,  # one quad = two triangles, built in the vertex shader
            instance_count=self.count,
            push={
                "particles": self.buffer,
                "camera": (camera.x, camera.y),
                "resolution": resolution,
                "zoom": camera.zoom,
                "time": t,
                "color": (0.75, 1.0, 0.45, 1.6),
            },
        )
```

`draw()` is recorded in submission order on the current target (the canvas, after the
lighting), with the pipeline's own blend mode (`ADDITIVE`). It runs after this frame's
dispatch, so it shows the particles' new positions. PyVkGame inserted the barrier between
the two.

## Fog of war: a storage texture written by compute

The minimap ([`minimap.py`](../../examples/ember_crypt/minimap.py)) has two layers:

1. the **map**, a render target drawn once with rectangles;
2. the **fog**, a 48×30 storage texture, one texel per tile: opaque black where the player
   hasn't been, transparent once explored. A compute shader updates it every frame.

### The map: draw once, keep

```python
        # A render target keeps its pixels between frames: draw the map once, reuse it.
        self.map = renderer.create_render_target(*self.size)
        self.dirty = True

    def redraw(self) -> None:
        """Draw the static map into its render target (again when the door opens)."""
        r = self.renderer
        r.set_target(self.map)
        r.clear((0.05, 0.04, 0.07, 0.9))
        for ty, row in enumerate(self.world.grid):
            for tx, cell in enumerate(row):
                ...
                r.draw_rect(tx * CELL, ty * CELL, CELL, CELL, color)
        r.set_target(None)
        self.dirty = False
```

The loop runs once at start-up and once more when the door opens (`dirty = True`). Every
other frame, the minimap costs one sprite.

### The fog texture

```python
        # One fog texel per tile. RGBA8 (not sRGB): it holds data, not a picture.
        self.fog = renderer.create_storage_texture(world.width, world.height,
                                                   pv.TextureFormat.RGBA8)
        defines = {"USE_RAY_QUERY": "1"} if scene is not None else {}
        shader = renderer.load_shader(SHADERS / "fog.comp", defines=defines)
        self.reveal = renderer.create_compute_pipeline(shader, name="fog")
        self.reset = True
```

| `TextureFormat` | Use |
|-----------------|-----|
| `RGBA8` | What we need: a colour with alpha, 4 bytes per texel. |
| `RGBA16F` (default) | HDR values, accumulation. |
| `RGBA32F`, `R32F` | Simulation data (heights, distances). |

A storage texture starts cleared to zero (transparent black). The first dispatch passes
`reset=1` to cover the whole map in opaque black.

[`shaders/fog.comp`](../../examples/ember_crypt/shaders/fog.comp) runs one invocation per
tile. Storage textures are `pvk_images[index]`, at the same index as in `pvk_textures[]`:

```glsl
layout(local_size_x = 8, local_size_y = 8) in;
layout(push_constant) uniform Push {
#ifdef USE_RAY_QUERY
    uint64_t scene;
#endif
    uint fog;        // storage texture index (Texture.index, or pass the Texture)
    uint reset;      // non-zero: cover everything again
    vec2 player;     // player position in world pixels
    float tile;      // tile size in world pixels
    float radius;    // reveal radius in world pixels
} pc;

void main() {
    const ivec2 cell = ivec2(gl_GlobalInvocationID.xy);
    const ivec2 size = imageSize(pvk_images[pc.fog]);
    if (cell.x >= size.x || cell.y >= size.y) return;
    if (pc.reset != 0u) {
        imageStore(pvk_images[pc.fog], cell, vec4(0.0, 0.0, 0.0, 1.0));
        return;
    }
    const vec2 centre = (vec2(cell) + 0.5) * pc.tile;
    if (distance(centre, pc.player) > pc.radius) return;
#ifdef USE_RAY_QUERY
    // Look at the tile's centre and, for walls, at the edge facing the player.
    const vec2 toward = normalize(pc.player - centre) * pc.tile * 0.55;
    if (!pvk_visible_2d(pc.scene, pc.player, centre) &&
        !pvk_visible_2d(pc.scene, pc.player, centre + toward)) return;
#endif
    imageStore(pvk_images[pc.fog], cell, vec4(0.0));  // explored: transparent from now on
}
```

With ray queries, a tile is revealed only if the player can **see** it: the same `RayScene`
as the lighting serves as line of sight. Without them, everything within the radius is
revealed.

```python
    def update(self, player: tuple[float, float]) -> None:
        if self.dirty:
            self.redraw()
        push = {
            "fog": self.fog,  # a Texture packs as its index (pvk_images[index])
            "reset": int(self.reset),
            "player": player,
            "tile": float(TILE),
            "radius": 7.5 * TILE,
        }
        if self.scene is not None:
            push["scene"] = self.scene
        # dispatch_for() works out the workgroup count from the shader's local size.
        self.renderer.dispatch_for(self.reveal, self.world.width, self.world.height, push=push)
        self.reset = False
```

`dispatch_for(pipeline, 48, 30)` reads the shader's `local_size` (8×8) and dispatches 6×4
groups.

### Drawing the minimap

A storage texture is also a normal texture: it can be drawn as a sprite. `NEAREST` keeps
the 1-texel-per-tile fog crisp when stretched ×4:

```python
        r.draw_sprite(self.map, x, y, w, h, filter=pv.Filter.NEAREST)
        for (mx, my), color in markers:
            r.draw_circle(x + mx / TILE * cell, y + my / TILE * cell, 2.5 * scale, color)
        # The fog texture is 1 texel per tile: stretch it with NEAREST for crisp cells.
        r.draw_sprite(self.fog, x, y, w, h, filter=pv.Filter.NEAREST)
        px, py = x + player[0] / TILE * cell, y + player[1] / TILE * cell
        r.draw_circle(px, py, 3.5 * scale, (1.0, 1.0, 1.0))
        r.draw_rect(x - 2, y - 2, w + 4, h + 4, (0.75, 0.62, 0.4), thickness=2)
```

Crystal markers are drawn **under** the fog: they appear once their area is explored. The
`menu` action (Tab / Y) shows the same minimap at ×2 in the middle of the screen
(`scale=2.0`).

## Order of operations in one frame

```
dispatch fireflies.comp      ─┐ compute, in submission order
dispatch fog.comp             ┘ (minimap redraw first, if dirty)
scene target: tiles, entities
canvas: apply lighting        ← reads the scene target
canvas: flames, glows, draw fireflies   ← reads the buffer the dispatch wrote
canvas: UI, minimap           ← samples the fog texture the dispatch wrote
```

Barriers between these steps are automatic and conservative (a full memory barrier around
each dispatch). `renderer.frame_stats["dispatches"]` shows 2.

## Try it

- Raise `per_home` to 1,000: 8,000 fireflies still cost Python nothing per particle.
- Change `Topology.TRIANGLES` to `POINTS` with `vertex_count=1` and set `gl_PointSize` in
  the vertex shader: one vertex per firefly.
- Store the time a tile was revealed in the fog texture (use `RGBA16F`) and fade it in.
- Make the fog reveal with `pvk_visible_2d_masked` so the door (give it a mask) doesn't block
  sight.
