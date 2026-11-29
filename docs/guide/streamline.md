# NVIDIA Reflex and DLSS (optional)

An optional module built on [NVIDIA Streamline](https://github.com/NVIDIA-RTX/Streamline)
adds two features on Windows with NVIDIA GPUs:

- **Reflex** lowers input latency by keeping the CPU from running ahead of the GPU.
- **DLSS Super Resolution** renders the canvas below the window's resolution and upscales it.

Everything degrades gracefully. Without the SDK at build time, without the DLLs at run time,
or on another GPU: `pyvkgame.streamline.available` is `False`, `Renderer(streamline=True)`
runs on plain Vulkan, `ScaleMode.DLSS` behaves like `FIT`, and `renderer.streamline_error`
explains why. Your game needs no special case.

## Setup

1. Download the SDK release zip (tested: `streamline-sdk-v2.14.16.zip`) from the
   [Streamline releases](https://github.com/NVIDIA-RTX/Streamline/releases) and extract it.
2. Build PyVkGame with the SDK:

   ```bat
   set PYVKGAME_STREAMLINE_SDK=C:\path\to\streamline-sdk
   pip install .
   ```

   CMake prints `NVIDIA Streamline SDK found in ...`.
3. Check what was found (loads no DLL):

   ```python
   import pyvkgame
   print(pyvkgame.streamline.info())
   # {'compiled': True, 'sdk_version': '2.14.16', 'runtime_dir': '...', 'files': {...},
   #  'core': True, 'reflex': True, 'dlss': True}
   ```

### Runtime DLLs

They are looked up, in order, in:

1. `PYVKGAME_STREAMLINE_DIR`;
2. `pyvkgame/streamline_runtime/` inside the installed package (for wheels you ship);
3. the SDK's `bin/x64` folder given at build time.

| Feature | DLLs |
|---------|------|
| Core (always) | `sl.interposer.dll`, `sl.common.dll` |
| Reflex | + `sl.reflex.dll`, `sl.pcl.dll` |
| DLSS | + `sl.dlss.dll`, `nvngx_dlss.dll` |

All `sl.*.dll` must come from the **same Streamline release**: PyVkGame checks their versions
and ignores a plugin from another release (mixing them crashes the interposer). To ship a
game, copy the DLLs you need into `streamline_runtime/` or next to your executable and set
`PYVKGAME_STREAMLINE_DIR`.

## Turning it on

```python
renderer = pv.Renderer(window, logical_size=(1280, 720), scale_mode=pv.ScaleMode.DLSS,
                       streamline=True, reflex_mode=pv.ReflexMode.LOW_LATENCY)
print(renderer.streamline_active, renderer.reflex_available, renderer.dlss_available,
      renderer.streamline_error)
```

With `App`:

```python
class Game(pv.App):
    streamline = True
    reflex_mode = pv.ReflexMode.LOW_LATENCY
    logical_size = (1280, 720)
    scale_mode = pv.ScaleMode.DLSS
    size = (1920, 1080)
```

`streamline=True` must be decided when the renderer is created: it loads the interposer
before `vkCreateInstance`, so every Vulkan call goes through Streamline. It shuts down with
the renderer. `slInit` and the first DLSS evaluation take about a second.

## Reflex

Reflex needs to know where each frame's phases start and end. `App` places the markers
for you. In a hand-written loop:

```python
while not window.should_close:
    renderer.begin_simulation()   # Reflex sleep + "simulation start": BEFORE reading input
    window.poll_events()
    update()
    if renderer.begin_frame():    # "simulation end", "render submit start"
        draw()
        renderer.end_frame()      # "render submit end", "present start/end"
```

`begin_frame()` calls `begin_simulation()` itself if you didn't, but then the sleep happens
after input was read, which wastes most of the benefit.

| Setting | Values | Effect |
|---------|--------|--------|
| `renderer.reflex_mode` (rw) | `OFF` | Markers only (latency is measured, not reduced). |
| | `LOW_LATENCY` | The CPU sleeps in `begin_simulation()` so frames don't queue up in front of the GPU. |
| | `BOOST` | `LOW_LATENCY`, and GPU clocks stay high when the CPU is the bottleneck. |
| `renderer.reflex_frame_limit_us` (rw) | `0` (off) or µs per frame | Caps the frame rate through the driver (e.g. `16667` for 60 FPS), with lower latency than a sleep in Python. |

`renderer.latency_report()` returns the latest measurement in milliseconds:
`simulation_ms`, `render_submit_ms`, `present_ms`, `driver_ms`, `os_queue_ms`,
`gpu_render_ms`, `gpu_frame_ms`, `total_ms`, plus `frame_id` and `available` (`False` until
Reflex has data, a few frames in).

`renderer.reflex_available` tells whether the markers work; `reflex_low_latency_available`
whether the driver reports low-latency mode as usable.

## DLSS Super Resolution

DLSS is a **scale mode**: `ScaleMode.DLSS` lays the canvas out like `FIT`, and when the
window's viewport is larger than the canvas, DLSS upscales the canvas (after the post-effect
chain) to the viewport size.

The mode follows the ratio between viewport and canvas:

| Ratio (viewport / canvas) | `DlssQuality` | Example |
|---------------------------|---------------|---------|
| ≈ 1× | `DLAA` | anti-aliasing only |
| ≈ 1.5× | `QUALITY` | 1280×720 → 1920×1080 |
| ≈ 1.72× | `BALANCED` | about 1116×628 → 1920×1080 |
| ≈ 2× | `PERFORMANCE` | 960×540 → 1920×1080, 1920×1080 → 3840×2160 |
| ≈ 3× | `ULTRA_PERFORMANCE` | 640×360 → 1920×1080 |

`renderer.dlss_render_size(quality)` returns the canvas size DLSS recommends for a mode at
the current window size: use it to choose `logical_size` in a graphics menu.
`pyvkgame.streamline.dlss_scale_factor(q)` and `dlss_quality_for_ratio(r)` convert between
modes and ratios.

| State | Meaning |
|-------|---------|
| `renderer.dlss_available` | Streamline + RTX GPU + DLLs: DLSS can run. |
| `renderer.dlss_active` | DLSS upscaled the last presented frame. |
| `renderer.dlss_quality` | Mode in use, or `None`. |
| `renderer.dlss_status` | Why DLSS did not run on the last frame (`""` when it did): no RTX, missing DLLs, viewport not larger than the canvas, canvas size outside the mode's range… The frame is then drawn like `FIT`. |

### Motion vectors in 2D

DLSS is a temporal upscaler: it needs to know where each pixel was on the previous frame.
PyVkGame computes **motion vectors from the camera**: a built-in compute shader works out,
for every canvas pixel, where the world point it shows was on the previous frame, from the
previous and current camera (scroll, zoom and rotation). Depth is a constant image. There is
no jitter, so DLSS acts as a temporal upscaler and anti-aliaser on still pixel art.

- The camera used is the one that drew the most sprites on the canvas this frame. Set
  `renderer.motion_camera = world_camera` to choose it explicitly (recommended when the
  world is drawn into a render target, as in the tutorial).
- Call `renderer.dlss_reset()` after a scene cut, a teleport or a menu that covers the screen:
  DLSS drops its history instead of blending the old image into the new one.

### Limitations

- Things that move on their own (sprites, particles) and things that stay fixed on screen
  while the camera moves (a HUD drawn on the canvas) get the camera's motion: they can ghost
  or smear. Per-sprite velocity and a HUD pass after upscaling are planned.
- DLSS runs after the post-effect chain (effects run at canvas resolution), and only
  upscales: when the viewport is smaller than the canvas, the frame is drawn like `FIT`.
- The interposer prints a line on stdout for every `sl.*.dll` it verifies; a runtime folder
  with only the needed DLLs keeps it short.
- Tested on an RTX 5060 Ti (driver 610.88) with Streamline 2.14.16.

## Environment variables

| Variable | When | Effect |
|----------|------|--------|
| `PYVKGAME_STREAMLINE_SDK` | build | The SDK folder (`include/sl.h`, `bin/x64`). Unset: the module is a stub. |
| `PYVKGAME_STREAMLINE_DIR` | run | Folder of the runtime DLLs (first in the search order). |
| `PYVKGAME_STREAMLINE_VERBOSE=1` | run | Print every Streamline log line (default: warnings and errors). |
| `PYVKGAME_STREAMLINE_LOGS` | run | Folder where Streamline writes its log files. |
| `PYVKGAME_STREAMLINE_PROJECT_ID` | run | Project GUID given to NGX (default: PyVkGame's own). |
