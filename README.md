# PyVkGame

A GPU-first graphics library for Python games. The core is native C++20 on
Vulkan 1.3; the API is Python (nanobind bindings).

> **Status: v2 rewrite in progress** (branch `v2`), milestone **M6** done:
> a complete 2D game toolkit with a shader pipeline for effects. It has a fixed logical
> resolution scaled to any window, batched sprites, shapes, text, render targets and a
> camera; keyboard, mouse, gamepad and text input, rebindable actions and a fixed-timestep
> app loop; plus post-processing effects, compute shaders writing textures, shader hot
> reload and optional Slang/HLSL front ends. **M6:** ray queries (2D lights and shadows) and
> an optional NVIDIA Streamline module (Reflex low latency + DLSS Super Resolution, Windows).
> **0.3.0:** depth targets and depth/cull pipeline options, for 3D scenes such as a diorama
> map, with sprites, text and effects drawn in the same pass.
> The original pure-Python prototype (0.1) is on `main`.

## Documentation

- [docs/README.md](docs/README.md): index of the documentation.
- [Getting started](docs/getting-started.md), the [API reference](docs/reference.md) and seven
  topic [guides](docs/README.md#guides).
- [Tutorial: Ember Crypt](docs/tutorial/README.md): a complete game built in 10 chapters that
  uses every feature (`python examples/ember_crypt/main.py`).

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

Optional, Windows only: the [NVIDIA Streamline SDK](https://github.com/NVIDIA-RTX/Streamline)
(tested with 2.14.16) for Reflex and DLSS. It is not downloaded by the build: point
`PYVKGAME_STREAMLINE_SDK` at it (see [Build and install](#build-and-install)).

## Quick start

```python
import pyvkgame as pv


class Game(pv.App):
    title = "My Game"
    logical_size = (1920, 1080)          # draw in 1080p, scaled to any window

    def setup(self):
        self.hero = self.renderer.load_texture("hero.png")
        self.font = self.renderer.load_font("fonts/MyFont.ttf", 32)
        self.x, self.y = 900.0, 500.0

    def update(self, dt):                # fixed 60 Hz
        dx, dy = self.actions.vector("left", "right", "up", "down")   # keys, d-pad or stick
        self.x += dx * 400 * dt
        self.y += dy * 400 * dt
        if self.actions.pressed("cancel"):
            self.quit()

    def render(self, alpha):
        self.renderer.draw_sprite(self.hero, self.x, self.y)
        self.renderer.draw_rect(160, 780, 1600, 240, (10, 15, 40, 220))
        self.renderer.draw_text(self.font, "Bienvenue à Alkya !", 192, 812, max_width=1536)


Game().run()
```

The lower-level pieces (`Window`, `Renderer`, `begin_frame()` / `end_frame()`) can be used
directly when you want your own loop.

Demos (each accepts `--frames N` to quit automatically):

- `python examples/overload/main.py`: **Overload**, a neon bullet-hell built as a stress test. Endless waves load every system at once: numpy-simulated bullets (two sprites each), GPU particles moved by a compute shader, lights with ray-traced shadows cast by every enemy and rock (the ray scene is rebuilt every frame), a trail feedback loop between two render targets, damage numbers and a post chain. Page Up/Down raise the overdrive (a load multiplier), F3 shows the timings. `--stress [DIM ...]` turns it into a benchmark: the game plays itself, a ladder raises one load at a time (`sprites`, `raw_sprites`, `buffer_sprites`, `particles`, `draw_calls`, `text`, `lights`, `occluders`, `targets`, `effects`, `churn`) until the frame rate drops under `--threshold` (60 FPS), capacity probes (`textures`, `glyphs`, `buffer`) look for the hard limits, and a report lands in `reports/overload/<date>/` (Markdown and JSON). `--particle-memory shared` puts the particles back in `SHARED` memory to compare. See [Stress test results](#stress-test-results-overload).

- `python examples/diorama.py`: a small 3D diorama (boxes and standing cut-out cards) drawn with a depth target and an oblique camera matrix in push constants; the text overlay is drawn in the same depth pass. Arrows or WASD move the hero card behind and in front of the boxes, Page Up/Down tilt the camera. `--screenshot out.png` (with `--frames N`) saves the last frame.
- `python examples/lights2d.py`: 2D lights with soft ray-traced shadows in a small dungeon; the mouse carries a light (needs ray queries).
- `python examples/effects.py`: a compute-shader game of life drawn under moving sprites, then colour grading and a CRT effect. Shaders hot-reload: edit `examples/shaders/*.frag` or `life.comp` while it runs.
- `python examples/square.py`: the prototype's square demo on `App`. Move with keyboard, gamepad (analog) or mouse; it also shows text input and the last device used.
- `python examples/jrpg_bench.py`: a 1080p JRPG-like scene with about 6,000 tiles, 200 animated characters, a typing dialog box and a fade. The overlay shows FPS and timings. `--screenshot out.png` saves the last frame.
- `python examples/shader_effect.py [image.png]`: a texture drawn through a custom GLSL effect
- `python examples/clear_color.py`: window modes (F11 borderless, F10 exclusive fullscreen, V vsync)

### Input and the game loop (M4)

**State per frame.** `window.poll_events()` starts an input frame. After it:

```python
kb, mouse = window.keyboard, window.mouse
kb.down(keys.A), kb.pressed(keys.A), kb.released(keys.A), kb.repeated(keys.A)  # repeat = OS auto-repeat
kb.text                                    # characters typed this frame ("é", dead keys, IME)
mouse.position, mouse.delta, mouse.scroll, mouse.pressed(pv.MouseButton.LEFT)
pad = window.gamepad(0)                    # or window.gamepads (connected only)
pad.pressed(pv.GamepadButton.A), pad.left_stick, pad.axis(pv.GamepadAxis.RIGHT_TRIGGER)
for event in window.events: ...            # KEY_DOWN, TEXT, MOUSE_MOVE, GAMEPAD_CONNECTED, DROP, ...
```

- A key pressed and released within one frame still reports `pressed` and `released`.
- Losing focus releases every held key, so nothing stays stuck after Alt+Tab.
- Gamepads use GLFW's standard mapping (SDL's controller database). Add mappings with
  `pv.update_gamepad_mappings(text)`.
- Sticks get a radial dead zone (`window.gamepad_deadzone`, 0.15 by default). Triggers
  read 0..1.
- `window.cursor_mode` (NORMAL / HIDDEN / DISABLED for mouse-look) and
  `window.clipboard` are also available. `pv.key_name(key)` gives the layout-aware label of
  a key.

**Actions.** `ActionMap` names your inputs, so game code never tests raw keys:

```python
actions = pv.ActionMap(window)
actions.bind("confirm", keys.ENTER, keys.SPACE, pv.GamepadButton.A)
actions.bind("left", keys.LEFT, pv.GamepadButton.DPAD_LEFT, pv.Stick(pv.GamepadAxis.LEFT_X, -1))
actions.update(dt)                         # once per frame (App does it)
actions.pressed("confirm"), actions.held("left"), actions.released("confirm")
actions.repeated("down")                   # menus: on press, then every 0.08 s after 0.35 s
actions.value("left")                      # analog 0..1 from sticks
actions.vector("left", "right", "up", "down")
actions.last_device                        # "keyboard" / "gamepad" / "mouse": show the right prompts
save(actions.to_dict()); actions.load_dict(load())   # key rebinding menu
```

`pv.default_actions(window)` (used by `App`) binds `up`, `down`, `left`, `right` to
arrows, WASD, the d-pad and the left stick. It also binds `confirm` (Enter, Space, Z, A),
`cancel` (Esc, Backspace, X, B) and `menu` (Tab, C, Y, Start).

**App.** `pv.App` runs a fixed-timestep loop. `update(dt)` runs at `fixed_dt` (1/60 s by
default). `render(alpha)` runs once per displayed frame, with `alpha` in 0..1 for
interpolation. Configure it with class attributes or keyword arguments:

| Option | Default | Meaning |
|--------|---------|---------|
| `title`, `size`, `mode`, `resizable`, `decorated` | "PyVkGame", (1280, 720), WINDOWED, True, True | window |
| `logical_size`, `scale_mode`, `scale_filter`, `clear_color` | None, FIT, LINEAR, dark blue | canvas |
| `vsync`, `validation` | True, None | renderer |
| `fixed_dt` | 1/60 | update rate (`None`: one update per frame with the real dt) |
| `max_steps`, `max_frame_time` | 5, 0.25 | after a hitch, drop time instead of spiralling |

The hooks are `setup()`, `update(dt)`, `render(alpha)`, `on_event(event)`, `on_close()`
(return False to stay open) and `shutdown()`. Each press or release is seen by **exactly
one** `update`: a tap in a frame that ran no update is kept for the next one, and it is
not repeated when a frame runs several. Also available: `self.window`, `self.renderer`,
`self.actions`, `self.time`, `self.frame`, `self.fps`, `self.mouse_position` (in logical
coordinates) and `self.quit()`.

**Testing and automation.** `window.inject_key/inject_text/inject_mouse_button/
inject_mouse_move/inject_scroll/inject_focus` queue synthetic events for the next
`poll_events()`. `window.set_virtual_gamepad(index, buttons, axes)` drives a gamepad slot
from code. `App.run(frames=N, clock=fake_clock)` makes the loop deterministic, which is
how the test suite checks it.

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

**How it is drawn.** Each sprite is a 64-byte record written straight into a per-frame,
host-mapped GPU buffer (one copy, none at submit time).
The vertex shader builds the quad from it (`gl_InstanceIndex`), and every texture comes
from the bindless table. Consecutive sprites with the same camera and blend mode become a
**single instanced draw call**, whatever their textures. The 1080p bench (6,200 sprites)
runs in 2 draw calls and 0.3–0.5 ms of Python per frame.

**Sprites that stay on the GPU.** `draw_sprites(buffer, count=None, first=0)` draws
`SPRITE_DTYPE` records straight from a `Buffer`, with no copy at all: upload static scenery
once into a `BufferMemory.GPU` buffer, or let a compute shader write the sprites (GPU
bullets, particles as sprites). 8 million static sprites draw at over 100 FPS this way.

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

Glyphs are rasterised by FreeType the first time they are used and packed into glyph
atlas pages. A page grows up to 4096², then a new page starts (`font.page_count`), so
large alphabets fit: all 20,992 CJK ideographs at 64 px take 8 pages. They include accents
and any Unicode in the font, with kerning. Text is drawn as sprites (every page is a
bindless texture), so it batches with everything else.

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

### ScaleMode.UPSCALE (0.4.0)

`ScaleMode.UPSCALE` lays the canvas out like `FIT` and, when the window is larger, draws it
with PyVkGame's own edge-adaptive upscaler: a Lanczos-2-like kernel over the 4 x 4 texels
around each point, narrower across edges and wider along them, clamped to the local range
(no halo). It is in the spirit of AMD FSR 1 (EASU), not AMD's code. It is a cheap fallback
when DLSS is not available; for pixel art, `INTEGER` with `Filter.NEAREST` stays the crispest.

### UI layer (0.4.0)

A render target given to `set_ui_layer()` is drawn over the window **after** the canvas is
scaled, and after DLSS: menus and text stay out of the upscaler and never smear. It is
blended with its alpha and scaled with `scale_filter` into the same viewport as the canvas.
The game draws into it like any render target and clears it itself.

```python
ui = renderer.create_render_target(640, 360)
renderer.set_ui_layer(ui)
# each frame
renderer.set_target(ui)
renderer.clear((0, 0, 0, 0))
renderer.draw_text(font, "Hello", 8, 8)
renderer.set_target(None)
```

`renderer.ui_layer` returns the target (or `None`); `set_ui_layer(None)` removes it.

### Depth (0.3.0)

Custom pipelines can test and write a depth buffer, for 3D scenes (a diorama map, boxes and
standing cards) drawn with your own vertex shader and camera matrix:

```python
depth = renderer.create_depth_target(1920, 1080)       # D32_SFLOAT, starts cleared to 1.0
boxes = renderer.create_pipeline("box.frag", "box.vert", depth_test=True, depth_write=True,
                                 depth_compare=pv.CompareOp.LESS_OR_EQUAL,
                                 cull=pv.CullMode.BACK)
assert boxes.depth

renderer.set_target(None, depth=depth, clear_depth=1.0)  # the canvas, with depth
renderer.draw(boxes, 36, push={"view_proj": matrix, ...})
renderer.draw_text(font, "HUD", 20, 20)                # built-ins ignore depth: on top
renderer.set_target(None)                              # later passes have no depth
```

- **Depth targets.** `create_depth_target(width, height)` returns a `Texture` (format
  `R32F` as shaders see it, `render_target` false). It must have the size of the colour
  target it goes with (the canvas size for `set_target(None, depth=...)`), otherwise
  `set_target` raises.
- **`set_target(target, depth=None, clear_depth=None)`** attaches `depth` to the passes that
  follow, until the next `set_target`. `clear_depth` (0 to 1) clears it right away, even if
  nothing is drawn; it needs a depth target. Without `clear_depth` the depth buffer keeps its
  content (several passes can share it).
- **Pipeline options.** `create_pipeline(..., depth_test=False, depth_write=False,
  depth_compare=CompareOp.LESS_OR_EQUAL, cull=CullMode.NONE)`. `depth_test` or `depth_write`
  makes the pipeline a depth pipeline (`Pipeline.depth` is true): it can only draw while a
  depth target is set, and a plain pipeline can't draw while one is set (both raise a clear
  `PyVkGameError` naming the pipeline). Write without test is allowed (the depth buffer then
  records the last draw). `CompareOp`: `LESS`, `LESS_OR_EQUAL`, `GREATER`,
  `GREATER_OR_EQUAL`, `ALWAYS`. `CullMode`: `NONE`, `BACK`, `FRONT`; front faces are
  counter-clockwise in framebuffer coordinates (y down), so keep that in mind when your
  matrix flips an axis. Hot reload keeps all of these options.
- **Built-ins in a depth pass.** Sprites (`draw_sprite`, `draw_sprites`, from an array or a
  `Buffer`), shapes, text and effects (`apply`) also draw in a pass with a depth target.
  They neither test nor write depth: they cover whatever was drawn before them, in
  submission order, so a HUD drawn last stays on top. Each uses a variant of its pipeline
  built on first use for the depth format (effects follow hot reload). Post effects run on
  the canvas after the frame, without depth.
- **Sampling depth.** Once its pass is over, a depth target is a regular bindless texture
  (`pvk_textures[depth.index]`, one float in `.r`): use `texelFetch` or `Filter.NEAREST`,
  because Vulkan does not guarantee linear filtering of D32 float. Sampling it while it is
  attached to the current pass is undefined behaviour; an effect that reads the depth target
  of its own pass raises. `Texture.update` refuses depth targets.

### Ray queries (M6)

On GPUs with `VK_KHR_acceleration_structure` and `VK_KHR_ray_query` (RTX-class),
`renderer.ray_query_supported` is `True` and any shader (fragment, compute) can trace rays
with `rayQueryEXT`. There's no ray tracing pipeline or shader binding table, just ray
queries, which is what 2D lighting, shadows and line-of-sight need.

```python
from pyvkgame.raytracing import wall_boxes

walls = renderer.create_ray_geometry(*wall_boxes([(400, 40, 40, 240), (600, 300, 80, 120)]))
crate = renderer.create_ray_geometry(*wall_boxes([(0, 0, 60, 60)]))
scene = renderer.create_ray_scene(max_instances=64)

# every frame (or whenever something moves):
scene.set_instances([walls, (crate, (crate_x, 540))])
renderer.apply(lighting, floor, {"scene": scene, "lights": light_buffer, "light_count": 5})
```

```glsl
#include "pyvkgame_rt.glsl"
layout(push_constant) uniform Params { uint64_t scene; vec2 light; /* ... */ } pc;
...
if (pvk_visible_2d(pc.scene, pixel, pc.light)) colour += light_colour;
```

- **Geometry.** `create_ray_geometry(vertices, indices=None, opaque=True)` builds triangles
  (an `(N, 3)` float array plus an optional triangle list) into a bottom-level structure.
  The 2D world is the z = 0 plane, so occluders are vertical walls extruded along z:
  `pyvkgame.raytracing.wall_segments(segments)` and `wall_boxes(rects)` make them.
- **Scenes.** `create_ray_scene(max_instances)` makes a top-level structure.
  `scene.set_instances([...])` takes geometries, or tuples `(geometry, transform,
  custom_index, mask)`, where the transform is `(x, y)`, `(x, y, z)` or a 3×4 matrix
  (`raytracing.translation`). For many moving instances, `scene.set_instances_array(
  geometries, transforms, geometry_index=None, custom_index=None, mask=None)` takes numpy
  arrays instead (`(n, 2)`, `(n, 3)` or `(n, 3, 4)` transforms): 65,536 instances in
  ~1.2 ms, against ~100 ms through tuples.
- **Builds.** Geometries and changed scenes are built at the start of the next frame's
  command buffer, before any draw or dispatch, so every command of a frame sees the
  instances set last.
- **In shaders.** A scene reaches a shader through its device address, as a `uint64_t`
  push constant: pass the `RayScene` object as its value. The include `pyvkgame_rt.glsl`
  provides:
  - `pvk_occluded(scene, origin, dir, tmin, tmax, mask)`, any hit;
  - `pvk_trace(..., out custom_index)`, closest hit distance and instance;
  - `pvk_visible_2d(scene, a, b)` and `pvk_visible_2d_masked`.
- **Lifetimes.** Releasing a geometry removes its instances from every scene.
  `PYVKGAME_RAY_QUERY=0` turns ray queries off, to test fallbacks.

`python examples/lights2d.py` lights a small dungeon with five lights and soft ray-traced
shadows (four rays per light per pixel, keys 1-8 change it), including a moving crate.

### NVIDIA Reflex and DLSS (M6, optional)

An optional module built on [NVIDIA Streamline](https://github.com/NVIDIA-RTX/Streamline)
(Windows, NVIDIA GPUs). Without the SDK at build time, or without the runtime DLLs, it still
compiles and everything degrades gracefully: `pyvkgame.streamline.available` is `False`,
`Renderer(streamline=True)` falls back to plain Vulkan and `ScaleMode.DLSS` acts like `FIT`.

```python
import pyvkgame as pv
from pyvkgame import DlssQuality, ReflexMode, ScaleMode

window = pv.Window("Game", 1920, 1080)
renderer = pv.Renderer(window, logical_size=(1280, 720), scale_mode=ScaleMode.DLSS,
                       streamline=True, reflex_mode=ReflexMode.LOW_LATENCY)
while not window.should_close:
    renderer.begin_simulation()    # Reflex sleep + marker, before input and game logic
    window.poll_events()
    update()
    if renderer.begin_frame():     # simulation end, render submit start
        draw()
        renderer.end_frame()       # render submit end, present start/end
print(renderer.dlss_quality, renderer.latency_report()["total_ms"])
```

With `App`, set `streamline = True` and `reflex_mode = ReflexMode.LOW_LATENCY`: the loop
calls `begin_simulation()` for you.

- **How it plugs in.** With `streamline=True`, `slInit` runs before `vkCreateInstance`, and
  volk is initialised with the `vkGetInstanceProcAddr` of `sl.interposer.dll`, so every
  Vulkan call goes through Streamline. The interposer adds the extensions, features and
  queues the features need; PyVkGame also enables `VK_KHR_present_id` and `privateData`,
  which Reflex's `VK_NV_low_latency2` needs. Streamline shuts down with the renderer,
  before the device is destroyed, and volk goes back to the system loader; a later
  `Renderer` can turn it on again.
- **Reflex.** Latency markers surround the frame loop: `begin_simulation()` (Reflex sleep,
  simulation start), `begin_frame()` (simulation end, render submit start), and
  `end_frame()` (render submit end after `vkQueueSubmit2`, present start/end around
  `vkQueuePresentKHR`). `begin_frame()` calls `begin_simulation()` if the game did not.
  `reflex_mode` is `OFF` (markers only), `LOW_LATENCY` or `BOOST`; `reflex_frame_limit_us`
  caps the frame rate through the driver. `latency_report()` returns the latest Reflex
  report in milliseconds (simulation, render submit, present, driver, OS queue, GPU render,
  total).
- **DLSS Super Resolution** is a scale mode: `ScaleMode.DLSS` lays the canvas out like
  `FIT`, and when the window viewport is larger than the canvas, DLSS upscales the canvas
  (after the post-effect chain) to the viewport size, which is then presented 1:1. The
  mode follows the ratio: about 1× → `DLAA`, 1.5× → `QUALITY`, 1.72× → `BALANCED`,
  2× → `PERFORMANCE`, 3× → `ULTRA_PERFORMANCE`, as long as the canvas size is within the
  range DLSS accepts for that mode. `dlss_render_size(quality)` gives the canvas size DLSS
  recommends for the current window. When DLSS can't run (no RTX, no DLLs, viewport
  smaller than the canvas), the frame is drawn like `FIT` and `dlss_status` says why.
- **DLSS inputs in 2D.** Depth is a constant image. Motion vectors come from the camera:
  a built-in compute shader (`dlss_motion.comp`) works out, for every canvas pixel, where
  the world point it shows was on the previous frame, from the previous and current camera
  (scroll, zoom and rotation). The camera is the one that drew the most sprites on the
  canvas this frame, or `renderer.motion_camera` if you set it. Call `dlss_reset()` after a
  scene cut or a teleport. There is no jitter, so DLSS works as a temporal upscaler and
  anti-aliaser on still pixel art.
- **Runtime DLLs** are looked up in `PYVKGAME_STREAMLINE_DIR`, then the package's
  `streamline_runtime/` folder (for bundled wheels), then the SDK's `bin/x64` given at
  build time. Reflex needs `sl.interposer.dll`, `sl.common.dll`, `sl.reflex.dll` and
  `sl.pcl.dll`; DLSS needs the first two plus `sl.dlss.dll` and `nvngx_dlss.dll`. All the
  `sl.*.dll` must come from the same Streamline release: PyVkGame checks their versions and
  ignores a plugin from another release (mixing them crashes the interposer).
  `pyvkgame.streamline.info()` reports what was found without loading anything.

`python examples/lights2d.py --dlss --reflex low_latency` runs the 2D lights demo in a
1920×1080 window with a 1280×720 canvas upscaled by DLSS (`QUALITY`), with Reflex on. The
window title shows the DLSS mode and the measured latency.

### Effects, compute and hot reload (M5)

**Effects.** An effect is a fragment shader drawn over a whole target. It reads a source
texture and gets `v_uv` at location 0.

```glsl
// fx/grade.frag
#version 460
#include "pyvkgame.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o;
layout(push_constant) uniform P {
    uint source; uint sampler_index;  // filled in by PyVkGame
    float time;                       // filled in too
    float saturation;                 // yours
} pc;
void main() { ... pvk_sample(pc.source, pc.sampler_index, v_uv) ... }
```

```python
grade = renderer.load_effect("fx/grade.frag")
grade["saturation"] = 1.3
renderer.post_effects = [grade, crt]        # applied to the canvas every frame, in order
renderer.apply(blur, source=minimap)        # or once, into the current target
```

Push-constant members with these names are filled in automatically: `source` (input
texture index), `sampler_index`, `source_size`, `resolution` (target size), `time`
(seconds) and `frame`. Everything else comes from `effect[name] = value`. The post chain
ping-pongs between two render targets of the logical size, and the result is what the
window shows.

**Compute and storage textures.** `renderer.create_storage_texture(w, h, format)` (RGBA8,
RGBA16F, RGBA32F or R32F) creates a texture that compute shaders write with
`imageStore(pvk_images[index], ...)` and that sprites and effects can sample. Dispatches now
run **in submission order**, interleaved with drawing. Barriers are inserted for you, so a
dispatch can read a target drawn just before it, and a sprite drawn after a dispatch sees
its output.

```python
life = renderer.create_compute_pipeline("life.comp")
renderer.dispatch_for(life, width, height, push={"src": a, "dst": b})  # workgroups computed for you
renderer.draw_sprite(b, 0, 0, 1280, 720)
```

**Hot reload.** Pipelines and effects built from files remember how they were made. When a
shader file or **any file it includes** changes, `renderer.reload_shaders()` rebuilds them
in place, so your Python objects keep working. Set `Renderer(hot_reload=True)`, or
`renderer.hot_reload = True`, to check every 0.25 s. If the new code doesn't compile, the
previous pipeline stays active and `renderer.shader_errors` holds the message with file
and line.

**Slang and HLSL (optional).** `python tools/check_shader_compilers.py` checks both front
ends end to end on your machine. It compiles, runs and hot-reloads a fragment effect and a
compute shader in each language. Install the Vulkan SDK, which ships `slangc` and `dxc`, or put
those tools on PATH, or set `PYVKGAME_SLANGC` / `PYVKGAME_DXC`, then call
`pyvkgame.compilers.enable(renderer)`. Files named `x.frag.slang` or `x.comp.hlsl` then load
like GLSL ones. Tested with the `slangc` and `dxc` shipped in the Vulkan SDK. Include `pyvkgame.slang` / `pyvkgame.hlsl` for the bindless arrays; they
ship in the package. Any other front end can be plugged in with
`renderer.register_compiler(".ext", compile)`, where `compile(path, stage, defines)` returns
SPIR-V bytes.

**Validation counters.** `renderer.validation_errors` / `validation_warnings` count only
validation and performance messages. Loader messages (for example a stale manifest left by an
overlay or capture tool) are still printed, tagged `loader error` / `loader warning`, but
not counted.

**Debug labels.** `with renderer.debug_group("map"): ...` labels the GPU work inside it, and
the label shows up in RenderDoc, Nsight and validation messages. `renderer.frame_stats`
also counts `dispatches`.

### Textures, shaders and pipelines (M2)

Every function that takes a file path (`load_texture`, `load_shader`, `create_pipeline`,
`load_effect`, `load_font`, `cache_dir`) accepts a `str` or an `os.PathLike` with any Unicode
characters: on Windows the path is decoded as UTF-8, not in the ANSI code page.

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
  index), `pvk_samplers[6]` (nearest/linear × clamp/repeat/mirror) and `pvk_images[]`
  (storage textures, same index). Each draw gets up to
  128 bytes of push constants. Other descriptor sets and vertex attributes are rejected with
  a clear message: fetch data with `gl_VertexIndex` and buffer references instead.
- **Buffers through device addresses.** `renderer.create_buffer(size, memory=...)` gives a
  storage buffer. Put a `buffer_reference` in your push constants and pass the `Buffer`:
  it packs as its GPU address. Compute shaders write into it (`renderer.dispatch`).
  `memory` says where it lives: `BufferMemory.SHARED` (default: cached host memory, fast for
  the CPU, slow for the GPU), `DYNAMIC` (written by the CPU every frame, fast GPU reads
  thanks to resizable BAR) or `GPU` (video memory: `write()` is staged before the next
  frame, `read()` waits for the GPU, starts zeroed). A compute shader moving 4 million
  particles runs at 2.3 GB/s on `SHARED` and 362 GB/s on `GPU` or `DYNAMIC` (RTX 5060 Ti).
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
| `Window(title, width, height, mode, resizable, visible, decorated)` | `poll_events()`, `should_close`, `close()`, `size`, `framebuffer_size`, `content_scale`, `minimized`, `mode` (rw), `title` (rw), `show()`, `hide()`, `is_key_down(key)` |
| `WindowMode` | `WINDOWED`, `BORDERLESS` (desktop resolution, no mode change), `FULLSCREEN` (exclusive) |
| `Renderer(window, vsync, validation, device, app_name, cache_dir, logical_size, scale_mode, scale_filter, hot_reload, streamline, reflex_mode)` | `begin_frame()`, `end_frame()`, `clear_color` (rw), `vsync` (rw), `swapchain_size`, `present_mode`, `swapchain_image_count`, `frame_count`, `swapchain_rebuilds`, `device`, `validation_enabled`, `validation_errors`, `validation_warnings`, `close()`, context manager |
| `Renderer` (M2) | `create_texture(pixels \| width, height, srgb)`, `load_texture(path, srgb)`, `create_buffer(size, memory)`, `load_shader(path, stage, defines)`, `compile_shader(source, stage, name, defines)`, `create_pipeline(fragment, vertex, blend, topology, name)`, `create_compute_pipeline(shader)`, `draw(pipeline, vertex_count, instance_count, first_vertex, push)`, `dispatch(pipeline, x, y, z, push)`, `end_frame(capture)`, `wait_idle()`, `texture_count`, `buffer_count`, `pipeline_count`, `max_textures`, `pending_deletions`, `shader_cache_hits`, `shader_compilations`, `cache_dir` |
| `Renderer` (M3) | `draw_sprite(texture \| region, x, y, width, height, *, src, color, rotation, origin, flip_x, flip_y, filter, wrap)`, `draw_sprites(array \| buffer, count, first)`, `draw_rect`, `draw_line`, `draw_circle`, `draw_ellipse`, `load_font(path, size)`, `font_from_bytes(data, size)`, `draw_text(font, text, x, y, color, max_width, align, line_spacing)`, `create_render_target(w, h)`, `set_target(target \| None)`, `clear(color)`, `camera`, `sprite_blend`, `logical_size`, `scale_mode`, `scale_filter`, `letterbox_color`, `viewport`, `window_to_logical(x, y)`, `frame_stats` |
| `Texture` | `width`, `height`, `size`, `index`, `srgb`, `valid`, `update(pixels)`, `release()` |
| `Font` | `size`, `line_height`, `ascender`, `descender`, `family`, `glyph_count`, `atlas_size`, `page_count`, `measure(text, max_width, line_spacing)`, `wrap(text, max_width)`, `preload(text)`, `release()` |
| `Camera(x, y, zoom, rotation)` | 2D camera for sprites |
| `Atlas`, `Region` | `Atlas.grid(texture, tile_w, tile_h, margin, spacing)`, `Atlas(texture, {name: rect})`, `atlas[i]`, `atlas["name"]`, `atlas.uvs(indices)`, `region.rect`, `region.uv` |
| `SPRITE_DTYPE`, `sprite_array(n, texture, color, filter, wrap)`, `pack_color(c)`, `sprite_sampler(filter, wrap, shape)` | numpy batches for `draw_sprites` |
| `Buffer`, `BufferMemory` | `size`, `address`, `memory`, `mapped`, `device_local`, `write(data, offset)`, `read(size, offset)`, `release()`; `BufferMemory.SHARED`, `DYNAMIC`, `GPU` |
| `Shader` | `name`, `stage`, `from_cache`, `push_constants`, `push_constant_size`, `bindings`, `workgroup_size`, `spirv` |
| `Pipeline` | `name`, `compute`, `push_constants`, `push_constant_size`, `workgroup_size`, `pack(values)`, `release()` |
| `Renderer` (M5) | `load_effect(fragment, blend, filter, name)`, `apply(effect, source, params)`, `post_effects`, `create_storage_texture(w, h, format)`, `storage_textures_supported`, `dispatch_for(pipeline, w, h, d, push)`, `reload_shaders()`, `hot_reload`, `shader_errors`, `register_compiler(ext, fn)`, `unregister_compiler`, `compiler_extensions`, `debug_group(name)`, `time` |
| `Renderer` (M6) | `ray_query_supported`, `create_ray_geometry(vertices, indices, opaque)`, `create_ray_scene(max_instances)` |
| `Renderer` (M6, Streamline) | `streamline_active`, `streamline_error`, `begin_simulation()`, `reflex_available`, `reflex_low_latency_available`, `reflex_mode` (rw), `reflex_frame_limit_us` (rw), `latency_report()`, `dlss_available`, `dlss_active`, `dlss_quality`, `dlss_status`, `dlss_render_size(quality)`, `dlss_reset()`, `motion_camera` (rw) |
| `pyvkgame.streamline` | `available`, `is_available()`, `info()`, `RUNTIME_DIR`, `ReflexMode`, `DlssQuality`, `dlss_scale_factor(quality)`, `dlss_quality_for_ratio(ratio)` |
| `App` (M6) | `streamline`, `reflex_mode` options; the loop calls `begin_simulation()` |
| `RayGeometry` | `triangle_count`, `alive`, `release()` |
| `RayScene` | `set_instances(instances)`, `set_instances_array(geometries, transforms, geometry_index, custom_index, mask)`, `instance_count`, `max_instances`, `address`, `release()` |
| `pyvkgame.raytracing` | `wall_segments(segments, depth)`, `wall_boxes(rects, depth)`, `translation(x, y, z)` |
| `Effect` | `effect[name] = value`, `params`, `filter`, `pipeline`, `push_constants` |
| `Texture` (M5) | `format`, `render_target`, `storage` |
| `Renderer` (0.3.0, depth) | `create_depth_target(w, h)`, `set_target(target \| None, depth=None, clear_depth=None)`, `create_pipeline(..., depth_test, depth_write, depth_compare, cull)` |
| `Pipeline` (0.3.0) | `depth` (true when it tests or writes depth) |
| `pyvkgame.compilers` | `enable(renderer)`, `find_slangc()`, `find_dxc()`, `slang_compiler(path)`, `hlsl_compiler(path)`, `INCLUDE_DIR`, `CompilerError` |
| Enums and constants | `TextureFormat` (RGBA8_SRGB, RGBA8, RGBA16F, RGBA32F, R32F), `BlendMode` (NONE, ALPHA, PREMULTIPLIED, ADDITIVE, MULTIPLY), `ScaleMode` (FIT, INTEGER, STRETCH, DLSS), `ReflexMode` (OFF, LOW_LATENCY, BOOST), `DlssQuality` (ULTRA_PERFORMANCE, PERFORMANCE, BALANCED, QUALITY, DLAA), `TextAlign`, `Topology`, `CompareOp` (LESS, LESS_OR_EQUAL, GREATER, GREATER_OR_EQUAL, ALWAYS), `CullMode` (NONE, BACK, FRONT), `ShaderStage`, `Filter`, `Wrap`, `sampler_index(filter, wrap)`, `WHITE_TEXTURE`, `MISSING_TEXTURE` |

Type stubs (`_core.pyi`) are generated at build time, so editors and mypy see the whole API.
| `Window` (M4) | `keyboard`, `mouse`, `gamepad(i)`, `gamepads`, `events`, `gamepad_deadzone`, `focused`, `cursor_mode`, `clipboard`, `cancel_close()`, `inject_key/text/mouse_button/mouse_move/scroll/focus`, `set_virtual_gamepad`, `clear_virtual_gamepad` |
| `Keyboard` | `down`, `pressed`, `released`, `repeated`, `mods`, `text`, `down_keys` |
| `MouseState` | `down`, `pressed`, `released`, `position`, `x`, `y`, `delta`, `scroll`, `inside` |
| `Gamepad` | `index`, `connected`, `name`, `guid`, `virtual`, `down`, `pressed`, `released`, `axis`, `left_stick`, `right_stick` |
| `Event`, `EventType` | `type`, `key`, `scancode`, `mods`, `button`, `gamepad`, `x`, `y`, `dx`, `dy`, `text`, `focused`, `paths` |
| `ActionMap` | `bind`, `unbind`, `bindings`, `actions`, `update`, `end_step`, `pressed`, `held`, `released`, `repeated`, `hold_time`, `value`, `axis`, `vector`, `last_device`, `to_dict`, `load_dict`, `from_dict` |
| `Key`, `Mouse`, `Pad`, `Stick`, `default_actions` | binding types (ints, `MouseButton` and `GamepadButton` convert automatically) |
| `App` | see the table above |
| Input enums and constants | `MouseButton`, `GamepadButton`, `GamepadAxis`, `CursorMode`, `MOD_SHIFT`/`CONTROL`/`ALT`/`SUPER`/`CAPS_LOCK`/`NUM_LOCK`, `key_name`, `update_gamepad_mappings` |
| `keys` | GLFW key codes: `ESCAPE`, `ENTER`, `SPACE`, arrows, `A`–`Z`, `NUM_0`–`NUM_9`, `F1`–`F25`, modifiers |
| `probe_vulkan()`, `DeviceInfo` | environment report (also `python -m pyvkgame.info`) |

Errors raise `pyvkgame.PyVkGameError` (a `RuntimeError`).
Only one `Renderer` can exist at a time for now.


#### Motion vectors in 3D (0.4.0)

A 3D scene (a diorama, block maps) gives DLSS its camera as a view-projection matrix and the
depth target it was drawn with. Each canvas pixel is reprojected with its depth into the
previous frame, so the vectors are exact for everything static in the world:

```python
depth = renderer.create_depth_target(*renderer.logical_size)
# each frame, after drawing the world with that depth target
renderer.motion_view_proj = view_proj      # 4x4, clip = M @ (x, y, z, 1), depth 0..1
renderer.motion_depth = depth
```

Characters and other sprites that move by themselves are given with
`renderer.set_motion_sprites(buffer, count)`: `count` records of 8 float32 (x0, y0, x1, y1 in
canvas pixels, the sprite's depth in NDC (its farthest point), unused, then mx, my = previous -
current position in pixels). A pixel inside a rectangle and not farther than its sprite takes
its motion, so DLSS follows walking characters instead of smearing them. Set it every frame.

`renderer.dlss_motion_source` tells which vectors the last frame used (`"view_proj"` or
`"camera"`). A depth target of another size than the canvas falls back to the 2D camera.
Switching between the two drops the DLSS history.

### Environment variables

| Variable | Effect |
|----------|--------|
| `PYVKGAME_VALIDATION=1/0` | Force the Vulkan validation layer on or off (default: on in Debug builds) |
| `PYVKGAME_RAY_QUERY=0` | Turn ray queries off even when the GPU has them |
| `PYVKGAME_DEVICE=<index or name>` | Choose the GPU (same as `Renderer(device=...)`) |
| `PYVKGAME_GLFW_PLATFORM=x11/wayland/win32` | Force the GLFW platform backend |
| `PYVKGAME_CACHE_DIR=<folder>` | Shader/pipeline cache location (default: `%LOCALAPPDATA%\pyvkgame\cache` or `~/.cache/pyvkgame`) |
| `PYVKGAME_STREAMLINE_SDK=<folder>` | Build time: the Streamline SDK (holds `include/sl.h` and `bin/x64`). Unset: the module is a stub |
| `PYVKGAME_STREAMLINE_DIR=<folder>` | Run time: folder of the Streamline DLLs (overrides the package and SDK folders) |
| `PYVKGAME_STREAMLINE_VERBOSE=1` | Print every Streamline log line (default: warnings and errors) |
| `PYVKGAME_STREAMLINE_LOGS=<folder>` | Let Streamline write its log files there |
| `PYVKGAME_STREAMLINE_PROJECT_ID=<guid>` | Project id given to NGX (default: PyVkGame's own) |

## Build and install

```bash
python -m venv .venv && source .venv/bin/activate   # Windows: .venv\Scripts\activate
pip install ".[dev]"
python -m pyvkgame.info        # Vulkan environment report (add --json for bug reports)
pytest                         # window tests are skipped
tools/test_gui.sh              # full suite, including window tests
```

On Windows, `tools\test_gui.bat` runs the full suite (windows open on the desktop). Windows
won't make a decorated window narrower than about 120 px, so the small test windows use
`decorated=False`. Gamepad tests ignore real controllers plugged into the machine.

**Full machine check:** `python tools/run_checks.py` runs the Vulkan report, the whole test
suite, the Slang/HLSL check and the 1080p benchmark. It writes everything to
`reports/<date-time>/` with a `summary.txt` and a `.zip` ready to share. Use `--skip-tests`,
`--skip-compilers`, `--skip-bench` or `--frames N` to trim it.

Window tests only run with `PYVKGAME_GUI_TESTS=1`. On Linux, `tools/test_gui.sh` runs
them inside a private Xvfb server (`apt install xvfb`), so they never open windows on your
desktop. Some compositors running in a VM without 3D acceleration can crash when test
windows switch modes. The script starts Xvfb with `-noreset`. Without it, Xvfb resets when
its last client disconnects, and the next test's window can fail with "Failed to open
display".

**With NVIDIA Streamline (Windows):** extract the SDK release zip
(`streamline-sdk-v2.14.16.zip` from <https://github.com/NVIDIA-RTX/Streamline/releases>)
somewhere, then build with `PYVKGAME_STREAMLINE_SDK` pointing at it:

```bat
set PYVKGAME_STREAMLINE_SDK=A:\AppData\Streamline\2.14.16
pip install ".[dev]"
python -c "import pyvkgame; print(pyvkgame.streamline.info())"
```

CMake reports `NVIDIA Streamline SDK found in ...`. The option `-DPYVKGAME_STREAMLINE=OFF`
builds the stub even when the variable is set. The DLLs are not copied into the package;
at run time they are loaded from the SDK's `bin\x64` (or `PYVKGAME_STREAMLINE_DIR`).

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
python/     pyvkgame package: native bindings + actions.py, app.py, atlas.py, sprites.py, keys.py
tools/      helper scripts (test_gui.sh/.bat, run_checks.py, check_shader_compilers.py)
```

Native core modules:

| Module | Role |
|--------|------|
| `core/vulkan_probe` | Loader and device capability report |
| `core/context` | Instance, validation messenger, GPU selection, logical device and queue |
| `platform/window` | GLFW window, fullscreen modes, input callbacks, event list, injection, cursor, clipboard |
| `platform/input` | Keyboard/mouse state with per-frame edges, gamepads (standard mapping, radial dead zone, virtual pads) |
| `frame/swapchain` | Format, present mode and extent selection; swapchain and image views |
| `memory/gpu` | VMA allocator, buffers/images, GPU timeline semaphore, deferred deletion |
| `resources/resources` | Textures, buffers, samplers, bindless descriptor set, uploads, pipelines, pipeline cache |
| `resources/image_loader` | stb_image decoding to RGBA8 |
| `shader/*` | Compiler interface, glslang plugin (includes, defines, dependency tracking), external compiler registry, SPIR-V disk cache, SPIRV-Reflect reflection, layout checks |
| `pipeline/pipeline` | Graphics (dynamic rendering, blend modes, depth format, depth test/write/compare, culling) and compute pipeline builder |
| `render2d/scaling` | Logical size → window viewport (fit / integer / stretch), coordinate mapping |
| `render2d/sprite_batch` | 64-byte sprite records, per-frame host-mapped instance buffers written in place |
| `render2d/font` | FreeType faces, on-demand glyph atlas pages, kerning, wrapping, alignment |
| `streamline/streamline` | Optional NVIDIA Streamline bridge (stub without the SDK): runtime lookup and DLL version checks, `slInit` and the interposer's `vkGetInstanceProcAddr`, Reflex options/sleep/markers/reports, DLSS options, tagging and evaluation |
| `raytracing/ray_tracing` | Bottom-level (triangles) and top-level (instances) acceleration structures, per-frame instance uploads, shared scratch buffer, builds recorded before the frame's passes |
| `frame/renderer` | Frames in flight (2). Each frame records uploads and acceleration structure builds, then every command in submission order: passes per target (sprite runs, custom draws, effects) and compute dispatches, with automatic barriers. Then the post-effect chain, DLSS (motion vectors + evaluation) when the scale mode asks for it, the present pass that scales the result into the window, and optional capture. Reflex latency markers surround the loop. Also swapchain rebuilds, reloadable pipeline recipes and debug labels. |

Built-in shaders (`shaders/builtin/`: fullscreen triangle, sprites, present pass, DLSS motion vectors) are
compiled to SPIR-V at build time and embedded, along with `shaders/include/pyvkgame.glsl` and `pyvkgame_rt.glsl`.

## Roadmap

| Milestone | Content |
|-----------|---------|
| M0 ✅ | Build system, CI, Vulkan environment probe |
| M1 ✅ | Window, device, swapchain, frames in flight, resize, fullscreen |
| M2 ✅ | Memory (VMA), textures, bindless heap, shader compiler plugins, pipelines |
| M3 ✅ | 2D renderer: sprite batch, atlas, text, render targets, logical resolution |
| M4 ✅ | Input (gamepad, text, action map), app loop |
| M5 ✅ | Effects and post chain, compute with storage textures in submission order, hot reload, Slang and HLSL plugins |
| M6 ✅ | Ray queries (acceleration structures, 2D shadows and line of sight); optional NVIDIA Streamline module: Reflex + DLSS Super Resolution |
| 0.3.0 ✅ | Depth targets, depth test/write/compare and culling for custom pipelines; sprites, shapes, text and effects in depth passes; `examples/diorama.py` |
| 0.4.1 | Per-sprite motion vectors for DLSS (`set_motion_sprites`) |
| 0.4.0 ✅ | `ScaleMode.UPSCALE` (own edge-adaptive upscaler); file paths with any Unicode characters on Windows; UI layer drawn after scaling and DLSS (`set_ui_layer`); DLSS motion vectors from a 3D view-projection and depth (`motion_view_proj`, `motion_depth`) |
| Later | Per-sprite motion vectors for DLSS; HUD drawn after upscaling; the audio library, then the game (Heritage of Alkya) |

## Stress test results (Overload)

`python examples/overload/main.py --stress` on Windows 11, RTX 5060 Ti (driver 610.88), Python
3.13, Release build, 1920×1080 canvas, MAILBOX, 60 FPS threshold, 120 measured frames per
level. "Highest level" is the last one at 60 FPS or more, with the game itself running
underneath (wave 3, ~20 enemies, lighting, trails, post chain). "Before" is the first
campaign; "after" follows the fixes of the five limits it found (GPU-local buffers, in-place
sprite writes and sprites from a `Buffer`, `set_instances_array`, multi-page glyph atlas,
texture slot reclaim).

| Load | Before | After | What limits it now |
|------|--------|-------|--------------------|
| Bullets simulated in numpy (2 sprites each) | 100,000 (69 FPS) | 100,000 (72 FPS) | The game's numpy logic (13 ms); engine submit 0.5 ms (was 1.5) |
| Sprite array from numpy (`draw_sprites`) | 1,000,000 (66 FPS) | 2,000,000 (72 FPS) | The single copy into the mapped buffer (~7 ms per million) |
| Static sprites in a GPU `Buffer` (`draw_sprites(buffer)`) | — | 8,000,000 (103 FPS) | GPU (vertex and raster work) |
| GPU particles (compute + instanced draw) | 250,000 (123 FPS) | 16,000,000 (89 FPS) | GPU; the buffer sat in system RAM before (64× more particles now) |
| Draw calls (blend mode switches) | 16,384 (77 FPS) | 16,384 (75 FPS) | ~0.3 µs of recording plus ~0.5 µs of Python per draw |
| `draw_text` calls | 10,000 (97 FPS) | 10,000 (76 FPS) | Python call overhead, ~1.3 µs per call |
| Lights with a ray-query shadow test per pixel | 1,024 (120 FPS) | 2,048 (65 FPS) | GPU (the example shader loops over every light, no culling); the light buffer is now `DYNAMIC` |
| Ray-scene instances rebuilt each frame | 4,096 (125 FPS) | 65,536 (188 FPS) | Building the transforms in numpy and the TLAS upload |
| Fullscreen render-target passes | 512 (62 FPS) | 512 (65 FPS) | GPU, ~25 µs per 1080p blur pass |
| Post effects | 512 (100 FPS) | 512 (103 FPS) | GPU, ~15 µs per pass |
| Textures created + released per frame | 2,048 (112 FPS) | 2,048 (101 FPS) | Python, ~4 µs per create/draw/release |

Capacity probes:

- **Bindless textures**: 16,384 live textures, all drawn in a single sprite run. Released
  slots come back after 3 frames; when the table is full, `create_texture` first waits for
  the submitted frames instead of failing.
- **Glyph atlas**: every CJK ideograph (20,992 glyphs at 64 px) fits in 8 pages of
  4096²; preloading 400 glyphs takes ~17 ms. Before, the single page was full at 2,730.
- **Buffers**: `SHARED` buffers up to 2 GiB and `GPU` buffers of 4 and 8 GiB work (written
  at their end and read back). 4 GiB `SHARED` buffers are refused (see below).
- **Bandwidth** (compute shader reading and writing 32 B per element, 4 million elements):
  `SHARED` 2.3 GB/s, `DYNAMIC` 362 GB/s, `GPU` 362 GB/s, storage texture 411 GB/s.

## Known issues

- **`SHARED` buffers are capped at 4 GiB − 64 MiB.** On Windows with the NVIDIA driver
  610.88, a host-cached allocation of about 4 GiB or more, made after large textures were
  freed, comes back with unmapped 64 MiB holes: the first write there is an access
  violation, with no Vulkan error and nothing from the validation layer (found by the
  Overload campaign). `create_buffer` refuses such `SHARED` buffers with a clear error;
  `DYNAMIC` and `GPU` buffers of 4 GiB and more work.
- `SHARED` (the default buffer memory) is slow for shaders that read or write a lot: use
  `DYNAMIC` for per-frame CPU data and `GPU` for data the GPU keeps rewriting.
- `draw_sprites(array)` still copies the array once per frame (~7 ms per million sprites);
  keep large static sets in a `Buffer` and draw them with `draw_sprites(buffer)`.
- `RayScene.set_instances([...])` costs ~1.3 µs per tuple; use `set_instances_array` for
  thousands of instances.
- A font holds at most 32 atlas pages of 4096² (no eviction).

- GitHub Actions doesn't run at the moment (the account is locked for billing), so CI results are unavailable. Everything is tested locally.
- Ray queries: triangle geometry only (no AABB/procedural primitives), scenes are fully rebuilt when their instances change (no refit), and scenes are reachable from GLSL only (`pyvkgame_rt.glsl`): Slang and HLSL have no tested way yet to turn a `uint64_t` address into an acceleration structure. Tested on an RTX 5060 Ti; GPUs without ray queries (llvmpipe in the Linux VM) skip those tests.
- Streamline (Reflex, DLSS) is Windows only, and tested on an RTX 5060 Ti (driver 610.88) with Streamline 2.14.16.
  - DLSS motion vectors only know the camera. Anything that moves on its own (sprites,
    particles), or stays put on screen while the camera moves (a HUD drawn on the canvas),
    gets wrong motion vectors and can ghost or smear. Draw the HUD in the UI layer
    (`set_ui_layer`), which is composited after DLSS. Moving sprites get their own motion with `set_motion_sprites`.
  - DLSS runs after the post-effect chain (effects run at canvas resolution), and only
    upscales: when the viewport is smaller than the canvas, the frame is drawn like `FIT`.
  - The interposer prints a line on stdout for every `sl.*.dll` it verifies
    (`File '...' is signed by NVIDIA ...`); this comes from Streamline itself. A runtime
    folder with only the needed DLLs keeps it short.
  - `slInit` plus the first DLSS evaluation take about a second.
- Gamepads have only been tested through virtual pads so far; real controllers still need a check on hardware.
- Slang and HLSL pass the end-to-end check with the real `slangc` and `dxc` from the Vulkan SDK on Windows (RTX 5060 Ti). Compilers drop unused push constant members, and may fold away whole expressions (`x * 0.0`), so a member the shader no longer reads can't be set by name, including after a hot reload.
- Sync is deliberately coarse: there's a full memory barrier around each dispatch. It is correct, but not as tight as per-resource tracking. There is no reordering or culling of passes yet: commands run in the order you submit them.

- Only one `Renderer` per process for now.
- Sprites are drawn in submission order: sort them yourself (e.g. by y) when depth matters.
  In a pass with a depth target, sprites, shapes, text and effects still ignore depth
  (no test, no write); draw 3D cut-outs with your own depth pipeline instead.
- Depth: one format (`D32_SFLOAT`), no stencil, no depth bias, no MSAA. A depth target
  can't be a colour target, and linear filtering of it is not guaranteed by Vulkan: sample
  it with `texelFetch` or `Filter.NEAREST`. Sampling a depth target while it is attached to
  the current pass is undefined behaviour. When the device lacks
  `separateDepthStencilLayouts`, the depth-stencil layout is used instead (same behaviour).
- If a font atlas has to grow in the middle of a frame, glyphs drawn earlier in that frame
  can show their old atlas for one frame. Call `font.preload(...)` to avoid it.

- X11 under GNOME (Xwayland): after leaving fullscreen, the window comes back 37 px shorter
  (the window manager counts the title bar in the size). Native Wayland is fine. To check on Windows.

## License

MIT
