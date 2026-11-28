# PyVkGame

A GPU-first graphics library for Python games. The core is native C++20 on
Vulkan 1.3; the API is Python (nanobind bindings).

> **Status: v2 rewrite in progress** (branch `v2`), milestone **M1** done:
> window, Vulkan device, swapchain and frame loop (clear + present).
> Nothing is drawn yet besides the clear colour. Sprites arrive in M3.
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

Third-party C++ dependencies (Vulkan-Headers, volk, Catch2, and more in later
milestones) are fetched automatically by CMake.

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

Run the demo: `python examples/clear_color.py` (ESC quit, F11 borderless, F10 exclusive
fullscreen, V vsync).

### API so far

| Object | Members |
|--------|---------|
| `Window(title, width, height, mode, resizable, visible)` | `poll_events()`, `should_close`, `close()`, `size`, `framebuffer_size`, `content_scale`, `minimized`, `mode` (rw), `title` (rw), `show()`, `hide()`, `is_key_down(key)` |
| `WindowMode` | `WINDOWED`, `BORDERLESS` (desktop resolution, no mode change), `FULLSCREEN` (exclusive) |
| `Renderer(window, vsync, validation, device, app_name)` | `begin_frame()`, `end_frame()`, `clear_color` (rw), `vsync` (rw), `swapchain_size`, `present_mode`, `swapchain_image_count`, `frame_count`, `swapchain_rebuilds`, `device`, `validation_enabled`, `validation_errors`, `validation_warnings`, `close()`, context manager |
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
| `frame/renderer` | Frames in flight (2), acquire/submit/present with sync2 and dynamic rendering, swapchain rebuild on resize/vsync change |

## Roadmap

| Milestone | Content |
|-----------|---------|
| M0 ✅ | Build system, CI, Vulkan environment probe |
| M1 ✅ | Window, device, swapchain, frames in flight, resize, fullscreen |
| M2 | Memory (VMA), textures, bindless heap, shader compiler plugins, pipelines |
| M3 | 2D renderer: sprite batch, atlas, text, render targets, logical resolution |
| M4 | Input (gamepad, text, action map), app loop |
| M5 | Frame graph and custom effects with hot reload, Slang and HLSL plugins |
| M6 | DLSS (Streamline) and ray tracing |

## Known issues

- X11 under GNOME (Xwayland): after leaving fullscreen, the window comes back 37 px shorter
  (the window manager counts the title bar in the size). Native Wayland is fine. To check on Windows.

## License

MIT
