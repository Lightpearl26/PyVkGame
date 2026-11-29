# 10. Debugging, testing, Reflex/DLSS and shipping

**Introduces:** device and feature checks, the validation layer, `frame_stats` and the other
counters, input injection and virtual gamepads, a hand-written loop with
`end_frame(capture=True)`, Reflex (`streamline`, `reflex_mode`, `latency_report`), DLSS
(`ScaleMode.DLSS`, `motion_camera`, `dlss_reset`), what to ship.

## Checking the machine at start-up

```python
    def setup(self) -> None:
        r = self.renderer
        print(f"PyVkGame {pv.__version__} ({pv.build_type()}) on {r.device.name}")
        print(f"  ray queries: {r.ray_query_supported}, storage textures: "
              f"{r.storage_textures_supported}, validation: {r.validation_enabled}")
        if not r.storage_textures_supported:
            raise SystemExit("This GPU has no storage image support (needed for the minimap).")
```

Output on the reference machine:

```
PyVkGame 0.2.0 (Release) on NVIDIA GeForce RTX 5060 Ti
  ray queries: True, storage textures: True, validation: False
  shadows: ray-traced
  shader front ends: GLSL (built in) .slang .hlsl; vignette: vignette.frag.slang
```

Every optional feature is tested once and the game picks a path: shadows or not, Slang or
GLSL, DLSS or not. Nothing else in the code checks for features.

## The validation layer

```bash
python examples/ember_crypt/main.py --validation
```

`--validation` passes `validation=True` to `App`. With the Vulkan SDK installed, every
Vulkan call is checked, problems are printed with a `[pyvkgame]` prefix, and counted in
`renderer.validation_errors` / `validation_warnings`. The game prints the count when it
quits; it should be 0. (Debug builds of PyVkGame turn validation on by default;
`PYVKGAME_VALIDATION=0/1` overrides both.)

Lines tagged `loader error` / `loader warning` come from the Vulkan loader, usually an
overlay tool that left a stale manifest (Medal, Overwolf, OBS…). They are not counted and
don't come from your game.

## The F3 overlay

`draw_debug()` shows what PyVkGame knows about the frame:

```python
        stats = r.frame_stats
        lines = [
            f"{self.fps:5.0f} FPS   frame {self.frame_time * 1000:5.2f} ms   state {self.state}",
            f"sprites {stats['sprites']}  draw calls {stats['draw_calls']}  passes "
            f"{stats['passes']}  dispatches {stats['dispatches']}",
            f"GPU {r.device.name}   present {r.present_mode} ×{r.swapchain_image_count}"
            f"   vsync {r.vsync}",
            f"textures {r.texture_count}/{r.max_textures}  buffers {r.buffer_count}  pipelines "
            f"{r.pipeline_count}  pending deletions {r.pending_deletions}",
            f"shader cache hits {r.shader_cache_hits}  compilations {r.shader_compilations}"
            f"   hot reload {r.hot_reload}",
            f"window {w.size}  framebuffer {w.framebuffer_size}  DPI {w.content_scale}",
            f"viewport {r.viewport}  scale {r.scale_mode.name}  zoom {self.camera.zoom:.2f}",
            f"ray queries {self.lighting.ray_queries}  validation errors {r.validation_errors}"
            f"  warnings {r.validation_warnings}",
            f"input: last device {self.actions.last_device}  gamepads "
            f"{[p.name for p in w.gamepads]}",
        ]
```

Typical values for Ember Crypt: about 1,700 sprites in **9 draw calls**, 5 passes, 2
dispatches. The sprites fall into a handful of batches (the scene, the flames, the additive
glows, the UI); the lighting effect, the fireflies and the post effects are draws of their
own. The count doesn't grow with the number of sprites. If it jumps, a batch is being split
(a camera, blend mode or target change in the middle of sprites).

What to watch:

| Counter | Healthy | Problem |
|---------|---------|---------|
| `draw_calls` | stable, small | grows with the number of objects: batches are being split |
| `texture_count`, `buffer_count` | stable during play | keeps growing: something is created every frame |
| `pending_deletions` | small | large: resources released faster than frames complete |
| `shader_compilations` | 0 on a second run | always > 0: the disk cache is disabled or not writable |

## Automated play: injection and a virtual gamepad

`--autoplay` makes the game play itself, exactly as a test would:

```python
    def autoplay(self) -> None:
        """Drive the game like a test would: injected keys/text and a virtual gamepad."""
        w, t = self.window, self.time
        if self.state == "title" and t > 0.5:
            if not self.player_name:
                w.inject_text("Autopilot")
            else:
                w.inject_key(keys.ENTER, True)
                w.inject_key(keys.ENTER, False)
        pad = 3  # slot 3, so a real gamepad in slot 0 keeps working
        buttons: list[int] = []
        axes = [0.0] * 6
        if self.state == "dialog" and int(t * 4) % 2 == 0:
            buttons.append(GamepadButton.A)
        elif self.state == "play":
            angle = int(t / 1.5) * 2.4  # a new direction every 1.5 s
            axes[GamepadAxis.LEFT_X], axes[GamepadAxis.LEFT_Y] = math.cos(angle), math.sin(angle)
        w.set_virtual_gamepad(pad, buttons, axes)
```

- `inject_text`, `inject_key`, `inject_mouse_move`, `inject_mouse_button`, `inject_scroll`,
  `inject_focus` queue events for the next `poll_events()`. They go through the same path
  as real input: `TEXT` events, keyboard state, actions.
- `set_virtual_gamepad(index, buttons, axes)` drives a gamepad slot: held buttons, and axes
  in `GamepadAxis` order (sticks −1..1, triggers 0..1). It shows up in `window.gamepads`
  like a real pad, so the default actions (`Pad(..., gamepad=None)`) react to it.
- The A button alternates held/released every 0.25 s, so `pressed("confirm")` fires on each
  new press and the dialog advances.

```bash
python examples/ember_crypt/main.py --autoplay --frames 1200 --validation --fresh
```

runs 20 seconds of play and prints the frame count and the validation error count: a smoke
test for the whole library.

## Screenshots: driving `App` by hand

`App.run()` never asks for a capture. The game's `capture()` function runs the same objects
with a hand-written loop, a fixed clock, and `end_frame(capture=True)` on the last frame:

```python
def capture(game: EmberCrypt, frames: int, path: str) -> None:
    r, dt = game.renderer, 1 / 60
    try:
        for i in range(frames):
            game.window.poll_events()
            for event in game.window.events:
                game.on_event(event)
            game.actions.update(dt)
            game.update(dt)
            game.actions.end_step()
            game.time += dt
            game.frame_time = dt
            if r.begin_frame():
                game.render(1.0)
                pixels = r.end_frame(capture=i == frames - 1)
                game.frame += 1
                if pixels is not None:
                    write_png(path, pixels)
    finally:
        game.shutdown()
        r.close()
```

```bash
python examples/ember_crypt/main.py --autoplay --frames 300 --screenshot shot.png
```

`end_frame(capture=True)` waits for the GPU and returns the presented image as a
`(height, width, 4)` uint8 RGBA numpy array (window size, after scaling and post effects).
`write_png` is a 15-line PNG encoder, so no imaging library is needed. Compare such images in
tests to catch rendering regressions.

This loop is also the template for your own loop if you ever outgrow `App`: it's exactly
what `App.run` does, minus the timing.

## NVIDIA Reflex and DLSS

On Windows with an RTX GPU and a PyVkGame built with the Streamline SDK
([guide](../guide/streamline.md)):

```bash
python examples/ember_crypt/main.py --dlss --reflex low_latency
```

`main()` turns this into `App` options:

```python
    if args.dlss or args.reflex:
        options["streamline"] = True  # falls back to plain Vulkan when unavailable
        options["reflex_mode"] = pv.ReflexMode[(args.reflex or "off").upper()]
    if args.dlss:
        options["scale_mode"] = pv.ScaleMode.DLSS
        options.setdefault("size", (1920, 1080))
```

- **DLSS** is a scale mode. The canvas stays 1280×720; the window is 1920×1080; DLSS
  upscales ×1.5 (`QUALITY` mode, chosen from the ratio). In a 2560×1440 window it would pick
  `PERFORMANCE` (×2).
- **Reflex**: `App` calls `renderer.begin_simulation()` at the top of each frame, before
  polling input, which is where Reflex sleeps to cut latency.
- Without Streamline (no SDK, no DLLs, no RTX), the same command runs with plain Vulkan and
  `FIT` scaling, and `shutdown()` prints why.

Two lines in the game exist for DLSS:

```python
        self.camera = pv.Camera(zoom=2.0)
        r.motion_camera = self.camera  # DLSS: motion vectors follow the world camera
```

DLSS needs motion vectors. PyVkGame derives them from a camera; by default the camera that
drew the most sprites **on the canvas**. Ember Crypt draws its world into a render target, so
the canvas mostly sees UI: `motion_camera` names the right camera explicitly.

```python
    def reset_game(self) -> None:
        ...
        self.renderer.dlss_reset()  # a scene cut: drop DLSS history
```

After a cut (new game, teleport), `dlss_reset()` keeps DLSS from blending the previous
image into the new one.

At exit, the game prints the result:

```
900 frames, 469 FPS at the end, validation errors: 0, crystals found: 0
DLSS: active=True quality=DlssQuality.QUALITY
Reflex LOW_LATENCY: {'available': True, ..., 'gpu_render_ms': 1.42, 'total_ms': 4.75}
```

Known limitation, visible here: the HUD is drawn on the canvas, so it is upscaled with the
world and gets the camera's motion vectors. It can smear slightly while the camera moves.

## Shipping a game

What a player's machine needs:

| Component | How to provide it |
|-----------|-------------------|
| Python ≥ 3.12 and the `pyvkgame` wheel | A bundler (PyInstaller, Nuitka, briefcase) or an embedded Python. The wheel is `cp312-abi3`: one build serves every Python ≥ 3.12. |
| A Vulkan 1.3 driver | Every current NVIDIA, AMD and Intel driver. Check `pv.probe_vulkan()` at start-up and show a readable message if no device meets the baseline. |
| Your assets and shaders | Ship the shader sources (compiled at first run and cached in `%LOCALAPPDATA%\pyvkgame\cache`), or precompiled `.spv` files. |
| Fonts | Bundle the TTF and load it from your game folder. |
| Optional: Streamline DLLs | Copy the needed `sl.*.dll` and `nvngx_dlss.dll` (same release) next to the game and set `PYVKGAME_STREAMLINE_DIR`, or into `pyvkgame/streamline_runtime/`. |

Things to switch off in a release: `hot_reload` (the game sets it from a command-line flag),
validation (off by default in Release builds), and the `--autoplay` style test hooks.

## Where to go from here

- The [guides](../README.md#guides) go deeper into each topic, with every option.
- The [API reference](../reference.md) lists every function and parameter.
- Ideas to extend Ember Crypt: load the map from Tiled (`Atlas.grid` numbering matches),
  enemies that use `pvk_trace` for line of sight, a save file next to the settings, sound
  through your audio library.
