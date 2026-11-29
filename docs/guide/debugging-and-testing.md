# Debugging, testing and performance

## Checking the environment

```bash
python -m pyvkgame.info          # loader, validation layer, each GPU and what it supports
python -m pyvkgame.info --json   # the same, for a bug report
```

From code: `pv.probe_vulkan()` (no window needed) and `renderer.device` (the GPU in use).
`device.missing_baseline()` lists what a GPU lacks when it is rejected.

## Validation layer

The Vulkan validation layer checks every API call. It is the first thing to turn on when
something renders wrong or crashes.

| How | Effect |
|-----|--------|
| Debug build (`pip install . -Ccmake.build-type=Debug`) | On by default. |
| `PYVKGAME_VALIDATION=1` / `0` | Forces it on or off. |
| `Renderer(validation=True)` / `App.validation = True` | Forces it on for this renderer. |

The layer comes with the Vulkan SDK; `probe_vulkan().validation_layer_available` tells
whether it is installed. Messages are printed with a `[pyvkgame]` prefix, and counted in
`renderer.validation_errors` / `validation_warnings`. Tests should assert both are 0.

Messages from the **Vulkan loader** (a stale manifest left by an overlay or capture tool:
Medal, Overwolf, OBS…) are printed as `loader error` / `loader warning` but **not** counted:
they come from your system, not your game.

## In-game diagnostics

| Property | What it tells |
|----------|---------------|
| `renderer.frame_stats` | Last frame: `sprites`, `draw_calls`, `passes`, `dispatches`. |
| `app.fps`, `app.frame_time` | Frame rate and the real duration of the last frame. |
| `renderer.present_mode`, `swapchain_image_count` | `fifo` (vsync), `mailbox`, `immediate`. |
| `renderer.texture_count` / `max_textures`, `buffer_count`, `pipeline_count` | Live resources. A count that keeps growing is a leak. |
| `renderer.pending_deletions` | Released resources waiting for the GPU (should stay small). |
| `renderer.shader_cache_hits`, `shader_compilations` | Disk cache efficiency. |
| `renderer.shader_errors` | Failed hot reloads. |
| `renderer.viewport`, `window.framebuffer_size`, `window.content_scale` | Scaling and DPI. |

The tutorial's F3 overlay shows all of them (`draw_debug` in
[`examples/ember_crypt/main.py`](../../examples/ember_crypt/main.py)).

## GPU debuggers

PyVkGame works with RenderDoc and NVIDIA Nsight Graphics like any Vulkan application:
launch `python your_game.py` from the tool. Label the work so a capture is readable:

```python
with renderer.debug_group("world"):
    ...
with renderer.debug_group("lighting"):
    ...
```


## Resource lifetimes and errors

- `Texture`, `Buffer`, `Pipeline`, `Font`, `RayGeometry`, `RayScene` are freed when you call
  `release()` or when Python garbage-collects them, but the GPU object is destroyed only once
  the frames that used it have finished (tracked by a timeline semaphore). Releasing
  something drawn this frame is safe.
- After `renderer.close()`, handles still held by Python raise `PyVkGameError` when used,
  instead of crashing. `texture.valid` tells whether a texture can still be used.
- GPU objects can't be copied (`copy.copy(texture)` raises): share references instead.
- Only one `Renderer` per process (volk keeps global function pointers). Close it before
  creating another.

## Automated tests

### Window tests

Tests that open windows only run with `PYVKGAME_GUI_TESTS=1`:

```bash
pytest                              # skips them
set PYVKGAME_GUI_TESTS=1 && pytest  # Windows: windows open on the desktop
tools\test_gui.bat                  # same thing
tools/test_gui.sh                   # Linux: inside a private Xvfb server (-noreset)
```

Use small undecorated windows in tests (`Window(..., decorated=False)`), and close the
renderer **before** asserting, so a failing test doesn't leave a renderer open for the next
one (only one may exist).

### Driving a game from a test

Everything a player does can be simulated:

```python
window.inject_text("Hero")
window.inject_key(keys.ENTER, True); window.inject_key(keys.ENTER, False)
window.inject_mouse_move(100, 200); window.inject_mouse_button(pv.MouseButton.LEFT)
window.set_virtual_gamepad(3, [pv.GamepadButton.A], [0.0, -1.0])   # stick up
```

A fake clock makes `App.run` deterministic:

```python
class Clock:
    t = 0.0
    def __call__(self):
        self.t += 1 / 60
        return self.t

class Checked(MyGame):
    def shutdown(self):                      # runs before the renderer closes
        self.errors = self.renderer.validation_errors

game = Checked(validation=True)
game.run(frames=300, clock=Clock())
assert game.errors == 0
```

`run()` closes the renderer when it returns, so read renderer counters in `shutdown()` (or
drive the loop by hand).

### Comparing images

`renderer.end_frame(capture=True)` waits for the GPU and returns the presented frame as a
`(height, width, 4)` uint8 numpy array: compare pixels, or save a PNG for a golden-image
test. The capture is of the **window** (after scaling and post effects), at the framebuffer
size. `App.run()` never captures; the tutorial's `capture()` function shows how to drive an
`App` frame by frame and capture the last one.

### Machine report

`python tools/run_checks.py` runs the Vulkan report, the whole test suite, the Slang/HLSL
check and the 1080p benchmark, and writes everything to `reports/<date-time>/` with a
`summary.txt` and a zip. Options: `--skip-tests`, `--skip-compilers`, `--skip-bench`,
`--frames N`.

## Performance

PyVkGame moves the per-sprite work to C++ and the GPU; what remains in Python is your game
code and one call per `draw_*`. Guidelines, in order of impact:

1. **Batch static sprites with numpy.** A tilemap layer as a `SPRITE_DTYPE` array is one
   `draw_sprites` call, however many tiles.
2. **Keep batches long.** Changing the camera, the blend mode or the target, or inserting a
   custom `draw`/`apply`/`dispatch`, ends a batch. Group the additive sprites together,
   draw the world with the camera, then the UI without it.
3. **Draw static things once** into a render target (minimaps, backgrounds, UI frames).
4. **Preload glyphs** (`font.preload`) and create textures, pipelines and fonts at load
   time, not during play.
5. **Avoid GPU→CPU syncs** in the frame loop: `wait_idle()`, `buffer.read()` after it, and
   `end_frame(capture=True)` all stall the pipeline.
6. **Turn vsync off to measure** (`vsync=False`): with vsync, the frame rate is the display's.

Reference numbers (RTX 5060 Ti, 1080p, `examples/jrpg_bench.py`): ~6,100 sprites in 2 draw
calls, 0.08 ms of Python and 0.15 ms of submission per frame, about 1,660 FPS.

## Environment variables

| Variable | Effect |
|----------|--------|
| `PYVKGAME_VALIDATION=1/0` | Force the validation layer on or off. |
| `PYVKGAME_DEVICE=<index or name>` | Choose the GPU (same as `Renderer(device=...)`). |
| `PYVKGAME_RAY_QUERY=0` | Turn ray queries off even when the GPU has them. |
| `PYVKGAME_GLFW_PLATFORM=x11/wayland/win32` | Force GLFW's platform backend. |
| `PYVKGAME_CACHE_DIR=<folder>` | Shader/pipeline cache (default `%LOCALAPPDATA%\pyvkgame\cache` or `~/.cache/pyvkgame`). |
| `PYVKGAME_SLANGC`, `PYVKGAME_DXC` | Paths of the Slang and HLSL compilers. |
| `PYVKGAME_STREAMLINE_*` | See the [Streamline guide](streamline.md#environment-variables). |
| `PYVKGAME_GUI_TESTS=1` | Run the tests that open windows. |
| `PYVKGAME_CHECK_TRACEBACK=1` | `tools/check_shader_compilers.py`: print full tracebacks on failure. |

## Known limitations

- One `Renderer` per process.
- Sprites are drawn in submission order (no depth sorting): sort them yourself.
- Synchronisation is deliberately coarse (a full barrier around each dispatch); commands are
  never reordered.
- If a font atlas grows in the middle of a frame, text drawn earlier in that frame can show
  the old atlas for one frame (preload glyphs).
- Ray queries: triangles only, full scene rebuilds, GLSL only.
- DLSS: camera-only motion vectors; the HUD is upscaled with the world.
- X11 under GNOME (Xwayland): after leaving fullscreen, the window can come back 37 px
  shorter.
