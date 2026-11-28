# PyVkGame

A GPU-first graphics library for Python games. The core is native C++20 on
Vulkan 1.3; the API is Python (nanobind bindings).

> **Status: v2 rewrite in progress** (branch `v2`), milestone **M2** done:
> GPU memory, textures, a bindless texture table, GLSL shaders (compiled, cached and
> reflected at runtime), graphics/compute pipelines and frame capture.
> The 2D renderer (sprites, text, scaling) arrives in M3. Until then you draw with your
> own shaders.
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
volk, GLFW, Vulkan Memory Allocator, glslang, SPIRV-Reflect, stb_image and Catch2.

## Quick start

```python
import pyvkgame as pv
from pyvkgame import WindowMode, keys

window = pv.Window("My Game", 1280, 720)              # mode=WindowMode.BORDERLESS, …
with pv.Renderer(window, vsync=True) as renderer:     # picks the best GPU automatically
    print(renderer.device.name, renderer.present_mode)
    while not window.should_close:
        window.poll_events()
        if window.is_key_down(keys.ESCAPE):
            window.close()
        if window.is_key_down(keys.F11):
            window.mode = WindowMode.BORDERLESS
        if renderer.begin_frame():                    # False while minimised: skip drawing
            renderer.clear_color = (0.1, 0.2, 0.3)    # sRGB floats in [0, 1]
            renderer.end_frame()
```

Run the demos:

- `python examples/clear_color.py`: window modes (ESC quit, F11 borderless, F10 exclusive fullscreen, V vsync)
- `python examples/shader_effect.py [image.png]`: a texture drawn through a GLSL effect (UP/DOWN strength, N/L filtering)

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
| `Renderer(window, vsync, validation, device, app_name)` | `begin_frame()`, `end_frame()`, `clear_color` (rw), `vsync` (rw), `swapchain_size`, `present_mode`, `swapchain_image_count`, `frame_count`, `swapchain_rebuilds`, `device`, `validation_enabled`, `validation_errors`, `validation_warnings`, `close()`, context manager |
| `Renderer` (M2) | `create_texture(pixels \| width, height, srgb)`, `load_texture(path, srgb)`, `create_buffer(size)`, `load_shader(path, stage, defines)`, `compile_shader(source, stage, name, defines)`, `create_pipeline(fragment, vertex, blend, topology, name)`, `create_compute_pipeline(shader)`, `draw(pipeline, vertex_count, instance_count, first_vertex, push)`, `dispatch(pipeline, x, y, z, push)`, `end_frame(capture)`, `wait_idle()`, `texture_count`, `buffer_count`, `pipeline_count`, `max_textures`, `pending_deletions`, `shader_cache_hits`, `shader_compilations`, `cache_dir` |
| `Texture` | `width`, `height`, `size`, `index`, `srgb`, `valid`, `update(pixels)`, `release()` |
| `Buffer` | `size`, `address`, `write(data, offset)`, `read(size, offset)`, `release()` |
| `Shader` | `name`, `stage`, `from_cache`, `push_constants`, `push_constant_size`, `bindings`, `workgroup_size`, `spirv` |
| `Pipeline` | `name`, `compute`, `push_constants`, `push_constant_size`, `workgroup_size`, `pack(values)`, `release()` |
| Enums and constants | `BlendMode` (NONE, ALPHA, PREMULTIPLIED, ADDITIVE, MULTIPLY), `Topology`, `ShaderStage`, `Filter`, `Wrap`, `sampler_index(filter, wrap)`, `WHITE_TEXTURE`, `MISSING_TEXTURE` |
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
windows switch modes.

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
| `frame/renderer` | Frames in flight (2), uploads → compute → draws per frame, capture, swapchain rebuild on resize/vsync change |

Built-in shaders (`shaders/builtin/`) are compiled to SPIR-V at build time and embedded,
along with `shaders/include/pyvkgame.glsl`.

## Roadmap

| Milestone | Content |
|-----------|---------|
| M0 ✅ | Build system, CI, Vulkan environment probe |
| M1 ✅ | Window, device, swapchain, frames in flight, resize, fullscreen |
| M2 ✅ | Memory (VMA), textures, bindless heap, shader compiler plugins, pipelines |
| M3 | 2D renderer: sprite batch, atlas, text, render targets, logical resolution |
| M4 | Input (gamepad, text, action map), app loop |
| M5 | Frame graph and custom effects with hot reload, Slang and HLSL plugins |
| M6 | DLSS (Streamline) and ray tracing |

## Known issues

- Only one `Renderer` per process for now.
- Pipelines are built for the window's colour format. Off-screen targets come in M3.

- X11 under GNOME (Xwayland): after leaving fullscreen, the window comes back 37 px shorter
  (the window manager counts the title bar in the size). Native Wayland is fine. To check on Windows.

## License

MIT
