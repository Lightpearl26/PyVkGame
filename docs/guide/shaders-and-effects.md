# Shaders, effects and compute

PyVkGame's 2D layer covers most needs, but every part of the GPU is reachable from Python:
fullscreen effects, post-processing, custom pipelines with your own vertex shaders, compute
shaders writing buffers and textures, and hot reload while the game runs.

## One resource layout for every shader

Every shader sees the same resources, so there is no descriptor management in Python:

| GLSL (`#include "pyvkgame.glsl"`) | Contents |
|-----------------------------------|----------|
| `uniform texture2D pvk_textures[]` (set 0, binding 0) | Every texture, by `Texture.index`. |
| `uniform sampler pvk_samplers[6]` (binding 1) | `PVK_NEAREST_CLAMP`, `PVK_NEAREST_REPEAT`, `PVK_NEAREST_MIRROR`, `PVK_LINEAR_CLAMP`, `PVK_LINEAR_REPEAT`, `PVK_LINEAR_MIRROR` (indices 0–5; `pv.sampler_index(filter, wrap)` in Python). |
| `uniform image2D pvk_images[]` (binding 2) | Storage textures, at the same index as in `pvk_textures[]`. |
| `vec4 pvk_sample(uint tex, uint samp, vec2 uv)` | Samples a texture with a sampler. |
| `ivec2 pvk_texture_size(uint tex)` | Size of a texture. |
| `PVK_WHITE_TEXTURE`, `PVK_MISSING_TEXTURE` | Built-in textures 0 and 1. |

Per draw or dispatch, a shader also gets up to **128 bytes of push constants**, filled from
Python by member name. Buffers are reached through **buffer device addresses**
(`GL_EXT_buffer_reference`) in those push constants. There are no vertex attributes: vertex
shaders build their geometry from `gl_VertexIndex` / `gl_InstanceIndex` and buffers.
A shader that declares other descriptor sets or vertex inputs is rejected with a message.

## Loading shaders

```python
frag = renderer.load_shader("fx/glow.frag")                        # stage from the extension
frag = renderer.load_shader("fx/glow.frag", defines={"QUALITY": "2", "USE_NOISE": ""})
comp = renderer.load_shader("sim.glsl", stage=pv.ShaderStage.COMPUTE)
spv = renderer.load_shader("prebuilt.frag.spv")                     # precompiled SPIR-V
src = renderer.compile_shader(glsl_text, pv.ShaderStage.FRAGMENT, name="inline")
```

| Extension | Stage | Compiler |
|-----------|-------|----------|
| `.vert`/`.vs`, `.frag`/`.fs`, `.comp`/`.cs` | vertex, fragment, compute | built-in glslang |
| `.glsl` (e.g. `x.frag.glsl`) | from the name before `.glsl`, or `stage=` | built-in glslang |
| `.spv` (e.g. `x.frag.spv`) | from the name before `.spv`, or `stage=` | none (loaded as is) |
| `.slang`, `.hlsl` (e.g. `x.frag.slang`) | from the name before the extension | `slangc` / `dxc`, after `pyvkgame.compilers.enable(renderer)` |
| anything you register | from the name | your function (`register_compiler`) |

- `#include "file.glsl"` is resolved relative to the including file. `pyvkgame.glsl` and
  `pyvkgame_rt.glsl` are built in and always available.
- `defines` are `#define NAME value` lines; use them to build variants of one file (the
  tutorial compiles its lighting shader with and without ray queries).
- Compiled SPIR-V is cached on disk, keyed by the **preprocessed** source (so includes and
  defines are part of the key). The driver's pipeline cache is saved there too.
  `Renderer(cache_dir=...)` moves it, `cache_dir=""` disables it, `PYVKGAME_CACHE_DIR`
  sets the default. `renderer.shader_cache_hits` / `shader_compilations` count both cases.
- `shader.push_constants`, `shader.workgroup_size` and `shader.bindings` come from reflection.

## Push constants

```glsl
layout(push_constant) uniform Params {
    vec4 tint;
    uint tex;            // a Texture
    uint samp;
    float strength;
    mat3 transform;
    Lights lights;       // a buffer_reference: a Buffer
    uint64_t scene;      // a RayScene
} pc;
```

```python
renderer.draw(pipeline, push={
    "tint": (1.0, 0.8, 0.8, 1.0),
    "tex": texture,                                  # packs as texture.index
    "samp": pv.sampler_index(pv.Filter.NEAREST, pv.Wrap.CLAMP),
    "strength": 0.5,
    "transform": numpy_3x3.T.flatten(),              # column-major
    "lights": light_buffer,                          # packs as its GPU address
    "scene": ray_scene,                              # packs as its GPU address
})
```

The conversion rules are in the [reference](../reference.md#how-push-constants-are-packed).
Members you don't pass are zero. `pipeline.pack(values)` returns the exact bytes, which
helps when debugging a layout. You can also pass raw `bytes` instead of a dict.

Members are reflected per pipeline: when the vertex and fragment shaders both declare push
constants, give the fragment block an explicit `layout(offset = N)` after the vertex
members (see `fireflies.frag` in the tutorial). Compilers remove members the shader never
reads; setting one then raises `KeyError`.

## Pipelines

```python
# Fullscreen: no vertex shader; the fragment shader gets v_uv (0..1) at location 0.
sky = renderer.create_pipeline("sky.frag")
renderer.draw(sky, push={"time": renderer.time})            # vertex_count=3 by default

# Your own geometry: 6 vertices per quad, one instance per particle.
particles = renderer.create_pipeline("p.frag", vertex="p.vert",
                                     blend=pv.BlendMode.ADDITIVE,
                                     topology=pv.Topology.TRIANGLES, name="particles")
renderer.draw(particles, vertex_count=6, instance_count=n, push={"particles": buffer})
```

| `create_pipeline` parameter | Default | Values |
|-----------------------------|---------|--------|
| `fragment` | — | `Shader` or path |
| `vertex` | `None` (fullscreen triangle) | `Shader` or path |
| `blend` | `ALPHA` | `NONE`, `ALPHA`, `PREMULTIPLIED`, `ADDITIVE`, `MULTIPLY` |
| `topology` | `TRIANGLES` | `TRIANGLE_STRIP`, `LINES`, `POINTS` (write `gl_PointSize`) |
| `name` | the fragment's name | label for debuggers and error messages |

`draw()` records into the **current target** (the canvas or a render target), in submission
order with sprites: what you draw after it covers it. A custom vertex shader outputs
clip-space positions; to match sprites, convert logical pixels with
`pos / resolution * 2.0 - 1.0` (y points down in Vulkan clip space too).

## Buffers

```python
buffer = renderer.create_buffer(1024 * 32)     # bytes; SHARED memory by default
buffer.write(numpy_array.tobytes())            # or any buffer-protocol object
buffer.write(data, offset=256)
renderer.wait_idle(); data = buffer.read()     # read GPU results back

lights = renderer.create_buffer(4096, memory=pv.BufferMemory.DYNAMIC)   # CPU writes each frame
particles = renderer.create_buffer(1 << 24, memory=pv.BufferMemory.GPU)  # only the GPU touches it
```

Pick the memory by who touches the data. `SHARED` is cached host memory: the CPU reads and
writes it fast, but it usually sits in system RAM and the GPU reaches it over PCIe, which is
very slow for shaders that read or write a lot (a compute shader ran 180× slower on it than
on video memory in the Overload stress test). `DYNAMIC` is meant for data the CPU rewrites
every frame and the GPU reads (lights, instance data): it lands in video memory when the GPU
has resizable BAR. `GPU` is video memory the CPU can't map: `write()` goes through a staging
copy that runs before the next frame's commands, `read()` waits for the GPU, and the buffer
starts zeroed. Use it for anything the GPU keeps rewriting (particles, simulations, sprites
built by a compute shader) and for static data uploaded once.

```glsl
#extension GL_EXT_buffer_reference : require
struct Light { vec4 pos_radius; vec4 color; };
layout(buffer_reference, std430) readonly buffer Lights { Light l[]; };
layout(push_constant) uniform P { Lights lights; uint count; } pc;
... pc.lights.l[i].color ...
```

Mapped buffers (`SHARED`, `DYNAMIC`) are visible to the CPU and the GPU at the same time. Two
frames are in flight: while the CPU prepares frame N+1, the GPU may still read frame N's
data. So:

- data written **every frame** by the CPU needs **one buffer per frame in flight**:
  `buffers[renderer.frame_count % 2]`;
- data written **once** (initial state) and then only by the GPU needs one buffer, best in
  `GPU` memory;
- `numpy` structured dtypes with `std430` layouts (vec4-aligned fields) make the packing easy.

## Compute

```python
life = renderer.create_compute_pipeline("life.comp")
renderer.dispatch(life, 40, 23)                          # 40 × 23 workgroups
renderer.dispatch_for(life, 320, 180, push={"src": a, "dst": b})   # covers 320×180 invocations
```

| Function | Counts | Use |
|----------|--------|-----|
| `dispatch(pipeline, x, y=1, z=1, push=None)` | **workgroups** | 1D work (`(n + 63) // 64` groups for `local_size_x = 64`). |
| `dispatch_for(pipeline, width, height=1, depth=1, push=None)` | **invocations**; groups computed from the shader's `local_size` | Images and grids. Guard `if (p.x >= size.x) return;` in the shader. |

Dispatches run **in submission order**, interleaved with drawing: a dispatch sees everything
drawn before it, and what is drawn after it sees its output. Barriers are inserted for you
(deliberately broad: a full memory barrier around each dispatch). Dispatches must happen
inside a frame, like drawing.

### Storage textures

```python
cells = renderer.create_storage_texture(320, 180, pv.TextureFormat.RGBA8)  # cleared to 0
renderer.dispatch_for(sim, 320, 180, push={"dst": cells})                # pvk_images[dst]
renderer.draw_sprite(cells, 0, 0, 1280, 720, filter=pv.Filter.NEAREST)  # sample it
```

| `TextureFormat` | Bytes/texel | Use |
|-----------------|-------------|-----|
| `RGBA8` | 4 | Colours and masks (linear, not sRGB). |
| `RGBA16F` (default) | 8 | HDR colours, accumulation. |
| `RGBA32F` | 16 | Precise simulation data. |
| `R32F` | 4 | One float per texel: heights, distances. |
| `RGBA8_SRGB` | 4 | Images and render targets only: `create_storage_texture` rejects it (storage images can't be sRGB). |

`renderer.storage_textures_supported` tells whether the GPU can write format-less storage
images (all desktop GPUs; check it on exotic hardware). In GLSL, use `imageLoad` /
`imageStore` on `pvk_images[index]`; wrap a varying index in `nonuniformEXT()`.

## Effects and post-processing

An **effect** is a fragment shader drawn over a whole target, reading a source texture.

```glsl
#version 460
#include "pyvkgame.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o;
layout(push_constant) uniform P {
    uint source;          // filled in: the source texture
    uint sampler_index;   // filled in: from effect.filter
    vec2 source_size;     // filled in
    vec2 resolution;      // filled in: target size
    float time;           // filled in: renderer.time
    uint frame;           // filled in: frame number
    float saturation;     // yours
} pc;
void main() { ... pvk_sample(pc.source, pc.sampler_index, v_uv) ... }
```

The six members `source`, `sampler_index`, `source_size`, `resolution`, `time` and `frame`
are filled automatically when the shader declares them (any subset, any order) with these
types: `uint source`, `uint sampler_index`, `vec2 source_size`, `vec2 resolution`,
`float time`, `uint frame` (or `int`). A member with one of these names but another type is
treated as an ordinary parameter. Everything else is a parameter:

```python
grade = renderer.load_effect("fx/grade.frag")        # blend=NONE, filter=LINEAR, name=None
grade["saturation"] = 1.3                             # persists until changed
grade.filter = pv.Filter.NEAREST                      # how `source` is sampled
```

Two ways to use an effect:

```python
renderer.post_effects = [grade, crt]           # applied to the canvas at every end_frame()
renderer.apply(blur, source=minimap_target)    # once, now, over the current target
renderer.apply(blur, minimap_target, {"radius": 4})   # with per-call parameters
```

- **Post chain**: the canvas goes through each effect in order (ping-ponging between two
  internal targets of the logical size), and the last result is shown. Effects run at
  canvas resolution, before the scaling to the window. Parameters are read at every
  `end_frame()`, so animate them freely. `post_effects = []` turns the chain off.
- **`apply`** draws immediately (in submission order) over the **current target**, reading
  `source`, which must be another texture. `blend` (from `load_effect`) decides how the
  result combines with what is already in the target: `NONE` (default) replaces it.

A common pattern: draw the world into a render target, then `apply` a lighting effect that
reads it and writes the lit result to the canvas, then draw the UI on top unlit. That's what
the tutorial does.

## Hot reload

Pipelines and effects built **from files** remember how they were made (file, stage,
defines, blend, topology). When a shader file or any file it `#include`s changes:

```python
renderer.hot_reload = True       # check every 0.25 s (or Renderer(hot_reload=True))
count = renderer.reload_shaders()  # or check now; returns how many were rebuilt
for error in renderer.shader_errors:
    print(error)   # "grade.frag: Shader compiling failed for ...  ERROR: 0:24: syntax error..."
```

PyVkGame also prints each failed reload on the console (`[pyvkgame] shader reload failed
for ...`) with the compiler's message, file and line.

The Python objects (`Pipeline`, `Effect`) stay valid: they point to the rebuilt pipeline. If
the new code doesn't compile, the previous pipeline keeps running and `shader_errors` holds
the message until the file compiles again. Shaders created with `load_shader(path,
defines=...)` reload with the same defines. Shaders compiled from strings
(`compile_shader`) can't reload. For Slang and HLSL, only the file itself is watched (not
its includes).

## Slang and HLSL

```python
import pyvkgame.compilers
enabled = pyvkgame.compilers.enable(renderer)     # {".slang": "C:/.../slangc.exe", ".hlsl": ...}
effect = renderer.load_effect("fx/vignette.frag.slang")
```

`enable()` looks for each tool in `PYVKGAME_SLANGC` / `PYVKGAME_DXC`, then `PATH`, then
`$VULKAN_SDK/bin`, and registers only what it finds (pass `slangc=` / `dxc=` to force a
path). Name files `x.<stage>.slang` / `x.<stage>.hlsl`; the entry point is `main`. Include
`pyvkgame.slang` or `pyvkgame.hlsl` for the bindless arrays and `pvk_sample`:

```slang
#include "pyvkgame.slang"
struct Params { uint source; uint sampler_index; float strength; };
[[vk::push_constant]] ConstantBuffer<Params> pc;

[shader("fragment")]
float4 main([[vk::location(0)]] float2 uv : TEXCOORD0) : SV_Target0 {
    return pvk_sample(pc.source, pc.sampler_index, uv) * pc.strength;
}
```

Results of external compilers are not cached on disk. Ray queries are only available from
GLSL for now. `python tools/check_shader_compilers.py` tests both front ends on your machine.

### Your own front end

```python
def compile_wgsl(path: str, stage: pv.ShaderStage, defines: dict) -> bytes:
    ...  # run your tool, return SPIR-V bytes; raise an exception with a clear message
renderer.register_compiler(".wgsl", compile_wgsl)
renderer.compiler_extensions          # [".slang", ".hlsl", ".wgsl"]
renderer.unregister_compiler(".wgsl")
```

## Debug labels

```python
with renderer.debug_group("lighting"):
    renderer.apply(lighting, scene)
```

Labels show up in RenderDoc, Nsight Graphics and validation messages, which makes a frame
capture readable. They cost nothing when no tool is attached.
