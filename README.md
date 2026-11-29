# PyVkGame

A GPU-first graphics library for Python games. The core is native C++20 on
Vulkan 1.3; the API is Python (nanobind bindings).

> **Status: v2 rewrite in progress** (branch `v2`), milestone **M3** done:
> a usable 2D renderer. It has a fixed logical resolution scaled to any window, batched
> sprites, shapes, text, render targets, a camera and custom GLSL shaders. Input and the
> app loop (M4) are next.
> The original pure-Python prototype (0.1) is on `main`.

## Goals

- Use the GPU as much as possible: bindless textures, instanced batches, few
  draw calls, and work submitted from C++, not Python.
- Simple 2D rendering for games (sprites, tilemaps, text, render targets,
  resolution-independent scaling).
- A complete shader pipeline for custom effects: **SPIR-V** is the contract.
  GLSL is compiled by the built-in glslang plugin; Slang and HLSL are optional plugins.
- RTX extras when available: DLSS (Streamline) and ray tracing.
- Graphics, window and input only — audio lives in a separate library.

## Requirements

- Python ≥ 3.12
- A Vulkan 1.3 driver (NVIDIA, AMD, Intel, or Mesa lavapipe for software rendering)
- To build from source: CMake ≥ 3.24, a C++20 compiler (MSVC 2022, GCC 12+, Clang 15+), Ninja recommended

Third-party C++ dependencies are pinned and fetched automatically by CMake: Vulkan-Headers,
volk, GLFW, Vulkan Memory Allocator, glslang, SPIRV-Reflect, stb_image, FreeType and Catch2.

## Quick start

```python
import pyvkgame as pv
from pyvkgame import keys

window = pv.Window("My Game", 1280, 720)
renderer = pv.Renderer(window, logical_size=(1920, 1080))   # draw in 1080p, scaled to the window
hero = renderer.load_texture("hero.png")
font = renderer.load_font("fonts/MyFont.ttf", 32)

with renderer:
    while not window.should_close:
        window.poll_events()
        if window.is_key_down(keys.ESCAPE):
            window.close()
        if not renderer.begin_frame():                       # False while minimised
            continue
        renderer.draw_sprite(hero, 900, 500)                 # top-left at (900, 500)
        renderer.draw_rect(160, 780, 1600, 240, (10, 15, 40, 220))
        renderer.draw_text(font, "Bienvenue à Alkya !", 192, 812, max_width=1536)
        renderer.end_frame()
```

Demos (each accepts `--frames N` to quit automatically):

- `python examples/jrpg_bench.py`: a 1080p JRPG-like scene with about 6,000 tiles, 200 animated characters, a typing dialog box and a fade. The overlay shows FPS and timings. `--screenshot out.png` saves the last frame.
- `python examples/shader_effect.py [image.png]`: a texture drawn through a custom GLSL effect
- `python examples/clear_color.py`: window modes (F11 borderless, F10 exclusive fullscreen, V vsync)

### 2D rendering (M3)

**Logical resolution.** `Renderer(window, logical_size=(1920, 1080))` makes every frame draw
into a 1920×1080 *canvas*, which is then scaled into the window:

| `scale_mode` | Result |
|--------------|--------|
| `ScaleMode.FIT` (default) | Largest size that keeps the aspect ratio, with letterbox bars (`letterbox_color`) |
| `ScaleMode.INTEGER` | Whole-number scales only, for crisp pixel art (falls back to FIT when the window is smaller) |
| `ScaleMode.STRETCH` | Fills the window and ignores the aspect ratio |

`scale_filter` picks `Filter.LINEAR` or `Filter.NEAREST` for that final scaling. Without
`logical_size`, the canvas follows the window size 1:1. `renderer.window_to_logical(x, y)`
converts a mouse position, and `renderer.viewport` tells you where the canvas sits.

**Sprites.**

```python
renderer.draw_sprite(texture, x, y)                          # natural size
renderer.draw_sprite(texture, x, y, 64, 64, src=(32, 0, 32, 32), filter=pv.Filter.NEAREST)
renderer.draw_sprite(texture, x, y, rotation=0.5, origin=(0.5, 0.5), flip_x=True,
                     color=(1, 1, 1, 0.5))                  # tint / transparency
tiles = pv.Atlas.grid(renderer.load_texture("tileset.png"), 32)
renderer.draw_sprite(tiles[42], x, y)                        # atlas Region
```

Colours are `(r, g, b[, a])` in 0–1, or 0–255 when they are ints and one exceeds 1, or
`"#rrggbb[aa]"`. Tints are given in sRGB and blending happens in linear light.

**Batches from numpy.** For tilemap layers and crowds, build a `SPRITE_DTYPE` array once
and draw it in one call. Python does no per-sprite work:

```python
layer = pv.sprite_array(len(tile_ids), texture=tiles.texture, filter=pv.Filter.NEAREST)
layer["pos"] = positions          # (n, 2)
layer["size"] = 32
layer["uv"] = tiles.uvs(tile_ids) # (n, 4)
renderer.draw_sprites(layer)
```

**How it is drawn.** Each sprite is a 64-byte record copied into a per-frame GPU buffer.
The vertex shader builds the quad from it (`gl_InstanceIndex`), and every texture comes
from the bindless table. Consecutive sprites with the same camera and blend mode become a
**single instanced draw call**, whatever their textures. The 1080p bench (6,200 sprites)
runs in 2 draw calls and 0.3–0.5 ms of Python per frame.

**Shapes.** `draw_rect(x, y, w, h, color, thickness=0)`, `draw_line(x1, y1, x2, y2, color,
thickness)`, `draw_circle(cx, cy, r, color, thickness=0)` and `draw_ellipse(...)`.
Circles and ellipses are anti-aliased in the shader, and `thickness > 0` draws outlines
and rings.

**Camera.** `renderer.camera = pv.Camera(x, y, zoom, rotation)` applies to the sprites
drawn next: `(x, y)` scrolls, and zoom/rotation happen around the screen centre. Set
`renderer.camera = None` before drawing the UI. It resets every frame.

**Text.**

```python
font = renderer.load_font("font.ttf", 32)        # or font_from_bytes(data, 32)
w, h = renderer.draw_text(font, "Héritage d'Alkya", x, y, color="#f5f0e6",
                          max_width=800, align=pv.TextAlign.CENTER, line_spacing=1.2)
font.measure(text, max_width), font.wrap(text, max_width), font.preload(chars)
```

Glyphs are rasterised by FreeType the first time they are used and packed into a glyph
atlas texture, which grows up to 4096². They include accents and any Unicode in the
font, with kerning. Text is drawn as sprites, so it batches with everything else.

**Render targets.**

```python
minimap = renderer.create_render_target(256, 256)
renderer.set_target(minimap); renderer.clear((0, 0, 0, 0))
...  # draw the map small
renderer.set_target(None)                        # back to the canvas
renderer.draw_sprite(minimap, 1640, 24)
```

Any pipeline can draw into any target, because they all use the same format (RGBA8 sRGB).
Layout transitions between passes are automatic. Drawing a target into itself raises an
error.

### Textures, shaders and pipelines (M2)

```python
import numpy as np
import pyvkgame as pv

texture = renderer.load_texture("hero.png")                # or create_texture(numpy_rgba)
pipeline = renderer.create_pipeline("shaders/tint.frag")   # vertex=None → fullscreen triangle

if renderer.begin_frame():
    renderer.draw(pipeline, push={                          # packed by name from reflection
        "tint": (1.0, 0.8, 0.8, 1.0),
        "tex": texture,                                     # a Texture packs as its index
        "samp": pv.sampler_index(pv.Filter.NEAREST, pv.Wrap.CLAMP),
    })
    pixels = renderer.end_frame(capture=True)               # (h, w, 4) uint8 numpy array
```

```glsl
// shaders/tint.frag
#version 460
#include "pyvkgame.glsl"           // bindless textures + samplers, built in
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o;
layout(push_constant) uniform P { vec4 tint; uint tex; uint samp; } pc;
void main() { o = pc.tint * pvk_sample(pc.tex, pc.samp, v_uv); }
```

How it works:

Custom pipelines (`create_pipeline`) draw into the current target (the canvas by
default), interleaved with sprites in submission order.

- **One layout for every shader.** Set 0 holds `pvk_textures[]` (every texture, by
  index) and `pvk_samplers[6]` (nearest/linear × clamp/repeat/mirror). Each draw gets up to
  128 bytes of push constants. Other descriptor sets and vertex attributes are rejected with
  a clear message: fetch data with `gl_VertexIndex` and buffer references instead.
- **Buffers through device addresses.** `renderer.create_buffer(size)` gives a host-mapped
  storage buffer. Put a `buffer_reference` in your push constants and pass the `Buffer`:
  it packs as its GPU address. Compute shaders write into it (`renderer.dispatch`), and
  `buffer.read()` after `renderer.wait_idle()` returns the bytes.
- **Shaders.** GLSL (`.vert`, `.frag`, `.comp`) is compiled by the built-in glslang, with
  `#include` (relative to the file, plus the built-in `pyvkgame.glsl`) and `defines={...}`.
  Precompiled `.spv` files load directly. Compiled SPIR-V is cached on disk, keyed by the
  preprocessed source, so includes and defines are part of the key. The driver's pipeline
  cache is saved there too. `Renderer(cache_dir=...)` changes the folder (`""` disables it).
- **Reflection.** `shader.push_constants`, `shader.bindings` and `shader.workgroup_size` come
  from SPIRV-Reflect. `pipeline.pack(dict)` shows the exact bytes `draw()` sends.
- **Safe lifetimes.** Releasing a `Texture`, `Buffer` or `Pipeline`, or letting Python
  garbage-collect it, frees the GPU object once the frames that used it have finished
  (tracked with a timeline semaphore). Handles stay safe after `Renderer.close()`: using
  them raises `PyVkGameError`.
- **Uploads.** `create_texture` / `Texture.update` copy pixels into staging memory
  immediately. The copy to the GPU is recorded at the start of the next frame.
- **Colour.** Textures are sRGB by default (`srgb=False` for data textures). Shaders work in
  linear light, and the sRGB swapchain encodes on output.

### API so far

| Object | Members |
|--------|---------|
| `Window(title, width, height, mode, resizable, visible)` | `poll_events()`, `should_close`, `close()`, `size`, `framebuffer_size`, `content_scale`, `minimized`, `mode` (rw), `title` (rw), `show()`, `hide()`, `is_key_down(key)` |
| `WindowMode` | `WINDOWED`, `BORDERLESS` (desktop resolution, no mode change), `FULLSCREEN` (exclusive) |
| `Renderer(window, vsync, validation, device, app_name, cache_dir, logical_size, scale_mode, scale_filter)` | `begin_frame()`, `end_frame()`, `clear_color` (rw), `vsync` (rw), `swapchain_size`, `present_mode`, `swapchain_image_count`, `frame_count`, `swapchain_rebuilds`, `device`, `validation_enabled`, `validation_errors`, `validation_warnings`, `close()`, context manager |
| `Renderer` (M2) | `create_texture(pixels \| width, height, srgb)`, `load_texture(path, srgb)`, `create_buffer(size)`, `load_shader(path, stage, defines)`, `compile_shader(source, stage, name, defines)`, `create_pipeline(fragment, vertex, blend, topology, name)`, `create_compute_pipeline(shader)`, `draw(pipeline, vertex_count, instance_count, first_vertex, push)`, `dispatch(pipeline, x, y, z, push)`, `end_frame(capture)`, `wait_idle()`, `texture_count`, `buffer_count`, `pipeline_count`, `max_textures`, `pending_deletions`, `shader_cache_hits`, `shader_compilations`, `cache_dir` |
| `Renderer` (M3) | `draw_sprite(texture \| region, x, y, width, height, *, src, color, rotation, origin, flip_x, flip_y, filter, wrap)`, `draw_sprites(array)`, `draw_rect`, `draw_line`, `draw_circle`, `draw_ellipse`, `load_font(path, size)`, `font_from_bytes(data, size)`, `draw_text(font, text, x, y, color, max_width, align, line_spacing)`, `create_render_target(w, h)`, `set_target(target \| None)`, `clear(color)`, `camera`, `sprite_blend`, `logical_size`, `scale_mode`, `scale_filter`, `letterbox_color`, `viewport`, `window_to_logical(x, y)`, `frame_stats` |
| `Texture` | `width`, `height`, `size`, `index`, `srgb`, `valid`, `update(pixels)`, `release()` |
| `Font` | `size`, `line_height`, `ascender`, `descender`, `family`, `glyph_count`, `atlas_size`, `measure(text, max_width, line_spacing)`, `wrap(text, max_width)`, `preload(text)`, `release()` |
| `Camera(x, y, zoom, rotation)` | 2D camera for sprites |
| `Atlas`, `Region` | `Atlas.grid(texture, tile_w, tile_h, margin, spacing)`, `Atlas(texture, {name: rect})`, `atlas[i]`, `atlas["name"]`, `atlas.uvs(indices)`, `region.rect`, `region.uv` |
| `SPRITE_DTYPE`, `sprite_array(n, texture, color, filter, wrap)`, `pack_color(c)`, `sprite_sampler(filter, wrap, shape)` | numpy batches for `draw_sprites` |
| `Buffer` | `size`, `address`, `write(data, offset)`, `read(size, offset)`, `release()` |
| `Shader` | `name`, `stage`, `from_cache`, `push_constants`, `push_constant_size`, `bindings`, `workgroup_size`, `spirv` |
| `Pipeline` | `name`, `compute`, `push_constants`, `push_constant_size`, `workgroup_size`, `pack(values)`, `release()` |
| Enums and constants | `BlendMode` (NONE, ALPHA, PREMULTIPLIED, ADDITIVE, MULTIPLY), `ScaleMode`, `TextAlign`, `Topology`, `ShaderStage`, `Filter`, `Wrap`, `sampler_index(filter, wrap)`, `WHITE_TEXTURE`, `MISSING_TEXTURE` |

Type stubs (`_core.pyi`) are generated at build time, so editors and mypy see the whole API.
| `keys` | GLFW key codes: `ESCAPE`, `ENTER`, `SPACE`, arrows, `A`–`Z`, `NUM_0`–`NUM_9`, `F1`–`F25`, modifiers |
| `probe_vulkan()`, `DeviceInfo` | environment report (also `python -m pyvkgame.info`) |

Errors raise `pyvkgame.PyVkGameError` (a `RuntimeError`).
Only one `Renderer` can exist at a time for now.

### Environment variables

| Variable | Effect |
|----------|--------|
| `PYVKGAME_VALIDATION=1/0` | Force the Vulkan validation layer on or off (default: on in Debug builds) |
| `PYVKGAME_DEVICE=<index or name>` | Choose the GPU (same as `Renderer(device=...)`) |
| `PYVKGAME_GLFW_PLATFORM=x11/wayland/win32` | Force the GLFW platform backend |
| `PYVKGAME_CACHE_DIR=<folder>` | Shader/pipeline cache location (default: `%LOCALAPPDATA%\pyvkgame\cache` or `~/.cache/pyvkgame`) |

## Build and install

```bash
python -m venv .venv && source .venv/bin/activate   # Windows: .venv\Scripts\activate
pip install ".[dev]"
python -m pyvkgame.info        # Vulkan environment report (add --json for bug reports)
pytest                         # window tests are skipped
tools/test_gui.sh              # full suite, including window tests
```

Window tests only run with `PYVKGAME_GUI_TESTS=1`. On Linux, `tools/test_gui.sh` runs
them inside a private Xvfb server (`apt install xvfb`), so they never open windows on your
desktop. Some compositors running in a VM without 3D acceleration can crash when test
windows switch modes. The script starts Xvfb with `-noreset`. Without it, Xvfb resets when
its last client disconnects, and the next test's window can fail with "Failed to open
display".

A Debug build of the Python package (validation on by default):
`pip install . -Ccmake.build-type=Debug`

C++ tests:

```bash
cmake -S . -B build/dev -G Ninja -DPYVKGAME_BUILD_TESTS=ON
cmake --build build/dev
ctest --test-dir build/dev --output-on-failure
```

## Layout

```
src/        native core (C++20)
bindings/   nanobind module (pyvkgame._core)
python/     Python package
shaders/    built-in GLSL shaders (compiled to SPIR-V at build time)
tests/      cpp/ (Catch2) and python/ (pytest)
cmake/      dependency pins
examples/   runnable demos
tools/      helper scripts (test_gui.sh)
```

Native core modules:

| Module | Role |
|--------|------|
| `core/vulkan_probe` | Loader and device capability report |
| `core/context` | Instance, validation messenger, GPU selection, logical device and queue |
| `platform/window` | GLFW window, fullscreen modes, raw key state |
| `frame/swapchain` | Format, present mode and extent selection; swapchain and image views |
| `memory/gpu` | VMA allocator, buffers/images, GPU timeline semaphore, deferred deletion |
| `resources/resources` | Textures, buffers, samplers, bindless descriptor set, uploads, pipelines, pipeline cache |
| `resources/image_loader` | stb_image decoding to RGBA8 |
| `shader/*` | Compiler interface, glslang plugin (includes, defines), SPIR-V disk cache, SPIRV-Reflect reflection, layout checks |
| `pipeline/pipeline` | Graphics (dynamic rendering, blend modes) and compute pipeline builder |
| `render2d/scaling` | Logical size → window viewport (fit / integer / stretch), coordinate mapping |
| `render2d/sprite_batch` | 64-byte sprite records, per-frame instance buffers |
| `render2d/font` | FreeType faces, on-demand glyph atlas, kerning, wrapping, alignment |
| `frame/renderer` | Frames in flight (2). Each frame records uploads, then compute, then passes per target (sprite runs and custom draws), then the present pass that scales the canvas into the window, then optional capture. Also swapchain rebuilds. |

Built-in shaders (`shaders/builtin/`: fullscreen triangle, sprites, present pass) are
compiled to SPIR-V at build time and embedded, along with `shaders/include/pyvkgame.glsl`.

## Roadmap

| Milestone | Content |
|-----------|---------|
| M0 ✅ | Build system, CI, Vulkan environment probe |
| M1 ✅ | Window, device, swapchain, frames in flight, resize, fullscreen |
| M2 ✅ | Memory (VMA), textures, bindless heap, shader compiler plugins, pipelines |
| M3 ✅ | 2D renderer: sprite batch, atlas, text, render targets, logical resolution |
| M4 | Input (gamepad, text, action map), app loop |
| M5 | Frame graph and custom effects with hot reload, Slang and HLSL plugins |
| M6 | DLSS (Streamline) and ray tracing |

## Known issues

- Only one `Renderer` per process for now.
- Sprites are drawn in submission order: sort them yourself (e.g. by y) when depth matters.
- If a font atlas has to grow in the middle of a frame, glyphs drawn earlier in that frame
  can show their old atlas for one frame. Call `font.preload(...)` to avoid it.

- X11 under GNOME (Xwayland): after leaving fullscreen, the window comes back 37 px shorter
  (the window manager counts the title bar in the size). Native Wayland is fine. To check on Windows.

## License

MIT
