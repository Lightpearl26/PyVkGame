# API reference

Every public name of `pyvkgame` (version 0.3, branch `v2`), with its signature, default
values and accepted values. The [guides](README.md#guides) explain how the pieces fit
together; this page is for looking things up.

Conventions used below:

- **Colour**: `(r, g, b)` or `(r, g, b, a)` floats in 0–1; or ints in 0–255 (used when at
  least one component is above 1); or a string `"#rrggbb"` / `"#rrggbbaa"`. Colours are
  given in sRGB; blending happens in linear light (see
  [Colours and blending](guide/drawing-2d.md#colours-and-blending)).
- **Path**: a `str` or any `os.PathLike` (`pathlib.Path`).
- **Logical coordinates**: pixels of the canvas (`Renderer.logical_size`), y pointing down.
- **Window coordinates**: what the OS reports for the mouse, in screen units of the window.
- `rw` marks a property you can assign; the others are read-only.
- Errors raised by the native core are `pyvkgame.PyVkGameError` (a `RuntimeError`).
  Bad argument types raise `TypeError`, bad values `ValueError`, unknown names `KeyError`.

Contents: [Module](#module-level) · [Window](#window) · [Input](#input) ·
[ActionMap](#actionmap) · [App](#app) · [Renderer](#renderer) · [Texture](#texture) ·
[Buffer](#buffer) · [Shader](#shader) · [Pipeline](#pipeline) · [Effect](#effect) ·
[Camera](#camera) · [Font](#font) · [Atlas and Region](#atlas-and-region) ·
[Sprite arrays](#sprite-arrays) · [Ray tracing](#ray-tracing) · [Streamline](#streamline) ·
[Compilers](#pyvkgamecompilers) · [Enums](#enums) · [keys](#pyvkgamekeys) ·
[Diagnostics](#diagnostics)

---

## Module level

| Name | Description |
|------|-------------|
| `__version__` | Version string of the package (`"0.3.0"`). |
| `build_type()` | `"Debug"` or `"Release"`: how the native core was built. Debug builds turn validation on by default. |
| `format_version(packed: int) -> str` | Formats a packed Vulkan version (`DeviceInfo.api_version`) as `"major.minor.patch"`. |
| `probe_vulkan() -> ProbeResult` | Reports the Vulkan loader and every GPU without creating a window. Never raises. See [Diagnostics](#diagnostics). |
| `key_name(key: int, scancode: int = 0) -> str` | Layout-aware printable name of a key (`"a"`, `"é"`, …), `""` when the key prints nothing (Enter, F1…). Needs a `Window` to exist. |
| `update_gamepad_mappings(mappings: str) -> bool` | Adds gamepad mappings in SDL_GameControllerDB format. Needs a `Window`. Returns `False` if the text could not be parsed. |
| `sampler_index(filter: Filter, wrap: Wrap) -> int` | Index into `pvk_samplers[]` for a filter/wrap pair (the `PVK_*` constants in GLSL). |
| `pack_color(color) -> int` | Packs a colour into the `uint32` used by `SPRITE_DTYPE["color"]` (RGBA8, sRGB). |
| `sprite_sampler(filter=Filter.LINEAR, wrap=Wrap.CLAMP, shape=0) -> int` | Value for `SPRITE_DTYPE["sampler"]`. `shape`: `0` textured quad, `1` anti-aliased ellipse, `2` ring (thickness in `param`). |
| `WHITE_TEXTURE = 0` | Bindless index of the built-in 1×1 white texture (untextured sprites and shapes use it). |
| `MISSING_TEXTURE = 1` | Bindless index of the built-in "missing" texture. |
| `MOD_SHIFT=1`, `MOD_CONTROL=2`, `MOD_ALT=4`, `MOD_SUPER=8`, `MOD_CAPS_LOCK=16`, `MOD_NUM_LOCK=32` | Bit flags of `Event.mods` and `Keyboard.mods`. |
| `PyVkGameError` | Exception raised by the native core (subclass of `RuntimeError`). |

Submodules: `pyvkgame.keys`, `pyvkgame.compilers`, `pyvkgame.raytracing`,
`pyvkgame.streamline`, `pyvkgame.info` (command line: `python -m pyvkgame.info [--json]`).

---

## Window

```python
Window(title="PyVkGame", width=1280, height=720, mode=WindowMode.WINDOWED,
       resizable=True, visible=True, decorated=True)
```

| Parameter | Type / values | Default | Meaning |
|-----------|---------------|---------|---------|
| `title` | `str` | `"PyVkGame"` | Title bar text (UTF-8). |
| `width`, `height` | `int` | `1280`, `720` | Size in screen coordinates when windowed. |
| `mode` | `WindowMode.WINDOWED`, `BORDERLESS`, `FULLSCREEN` | `WINDOWED` | See [WindowMode](#enums). |
| `resizable` | `bool` | `True` | The user can resize the window. |
| `visible` | `bool` | `True` | Create it hidden with `False` (tests, loading screens), then `show()`. |
| `decorated` | `bool` | `True` | Title bar and borders. Windows enforces ~120 px minimum width on decorated windows. |

| Member | Description |
|--------|-------------|
| `poll_events()` | Starts a new input frame: processes OS events, reads gamepads, fills `events`, updates `keyboard`/`mouse` edges. Call once per frame. |
| `events -> list[Event]` | Events of the current frame, in order. |
| `should_close -> bool` | `True` once the user asked to close (close button, Alt+F4) or `close()` was called. |
| `close()` | Requests closing: `should_close` becomes `True`. |
| `cancel_close()` | Clears a close request (to show a "Quit?" dialog instead). |
| `size -> (int, int)` | Window size in screen coordinates. |
| `framebuffer_size -> (int, int)` | Drawable size in pixels (differs from `size` on HiDPI setups). |
| `content_scale -> (float, float)` | OS DPI scale factors. |
| `minimized -> bool` | The window is iconified (the renderer skips frames). |
| `mode` (rw) | `WindowMode`; assign to switch between windowed, borderless and exclusive fullscreen at run time. |
| `title` (rw) | Title text. |
| `show()`, `hide()` | Show or hide the window. |
| `focused -> bool` | The window has keyboard focus. |
| `is_key_down(key: int) -> bool` | Raw key state (same as `keyboard.down`). |
| `keyboard -> Keyboard` | Keyboard state of the current frame. |
| `mouse -> MouseState` | Mouse state of the current frame (window coordinates). |
| `gamepad(index=0) -> Gamepad` | Gamepad slot `index` (0–15), connected or not. |
| `gamepads -> list[Gamepad]` | Connected gamepads only (real and virtual). |
| `gamepad_deadzone` (rw) | Radial dead zone applied to both sticks, `0.15` by default. |
| `cursor_mode` (rw) | `CursorMode.NORMAL`, `HIDDEN` (invisible over the window) or `DISABLED` (hidden and captured: use `mouse.delta` for mouse-look). |
| `clipboard` (rw) | System clipboard text. |
| `inject_key(key, down=True, repeat=False, mods=0)` | Queues a synthetic key event for the next `poll_events()`. |
| `inject_text(text: str)` | Queues typed text (a `TEXT` event). |
| `inject_mouse_button(button: int, down=True)` | Queues a mouse button event. |
| `inject_mouse_move(x: float, y: float)` | Queues a cursor move (window coordinates). |
| `inject_scroll(dx: float, dy: float)` | Queues a wheel event. |
| `inject_focus(focused: bool)` | Queues a focus change. |
| `set_virtual_gamepad(index, buttons=[], axes=[])` | Drives gamepad slot `index` from code: `buttons` are the held `GamepadButton`s, `axes` up to 6 floats in `GamepadAxis` order (sticks −1..1, triggers 0..1). Applied at the next `poll_events()`; replaces a real pad in that slot. |
| `clear_virtual_gamepad(index)` | Releases the slot (a real pad there becomes visible again). |

---

## Input

### Keyboard (`window.keyboard`)

| Member | Description |
|--------|-------------|
| `down(key) -> bool` | Held now. |
| `pressed(key) -> bool` | Went down this frame (also true for a press and release inside one frame). |
| `released(key) -> bool` | Went up this frame. |
| `repeated(key) -> bool` | Pressed this frame, or auto-repeated by the OS this frame. |
| `mods -> int` | Current modifier flags (`MOD_*`). |
| `text -> str` | Characters typed this frame, with the keyboard layout, dead keys and IME applied. |
| `down_keys -> list[int]` | Every key held now. |

Key codes are the constants of [`pyvkgame.keys`](#pyvkgamekeys). Losing focus releases every
held key.

### MouseState (`window.mouse`)

| Member | Description |
|--------|-------------|
| `down(button)`, `pressed(button)`, `released(button)` | Like the keyboard; `button` is a `MouseButton` or its int. |
| `position -> (float, float)`, `x`, `y` | Cursor in window coordinates. Convert with `renderer.window_to_logical(x, y)` (or `App.mouse_position`). |
| `delta -> (float, float)` | Movement since the last frame. |
| `scroll -> (float, float)` | Wheel movement this frame (`y` > 0 is away from the user). |
| `inside -> bool` | The cursor is over the window. |

### Gamepad (`window.gamepad(i)`)

| Member | Description |
|--------|-------------|
| `index`, `connected`, `name`, `guid` | Slot number, state and identity (`name` is from the mapping database). |
| `virtual -> bool` | Driven by `set_virtual_gamepad`. |
| `down(button)`, `pressed(button)`, `released(button)` | `button`: a `GamepadButton`. |
| `axis(axis) -> float` | `GamepadAxis`: sticks −1..1 (y down is positive) after the dead zone, triggers 0..1. |
| `left_stick`, `right_stick -> (float, float)` | Both axes of a stick. |

Gamepads use GLFW's standard mapping (Xbox layout names; `A` is the bottom face button on
every brand).

### Event (`window.events`)

| Field | Filled for |
|-------|-----------|
| `type -> EventType` | always |
| `key`, `scancode`, `mods` | `KEY_DOWN`, `KEY_UP`, `KEY_REPEAT` (`mods` also for mouse buttons) |
| `text` | `TEXT` (one or more characters) |
| `button` | `MOUSE_DOWN`, `MOUSE_UP` |
| `x`, `y` | `MOUSE_MOVE`, `MOUSE_DOWN`, `MOUSE_UP` (window coordinates); `RESIZE` (new framebuffer size) |
| `dx`, `dy` | `SCROLL` |
| `gamepad` | `GAMEPAD_CONNECTED`, `GAMEPAD_DISCONNECTED` (slot index) |
| `focused` | `FOCUS` |
| `paths` | `DROP` (files dropped on the window) |

`EventType`: `KEY_DOWN`, `KEY_UP`, `KEY_REPEAT`, `TEXT`, `MOUSE_DOWN`, `MOUSE_UP`,
`MOUSE_MOVE`, `SCROLL`, `GAMEPAD_CONNECTED`, `GAMEPAD_DISCONNECTED`, `FOCUS`, `RESIZE`,
`CLOSE`, `DROP`.

---

## ActionMap

```python
ActionMap(window, *, repeat_delay=0.35, repeat_interval=0.08)
```

| Parameter | Default | Meaning |
|-----------|---------|---------|
| `window` | — | The `Window` whose input is read. |
| `repeat_delay` | `0.35` s | Hold time before `repeated()` starts repeating. |
| `repeat_interval` | `0.08` s | Time between repeats after that. |

| Member | Description |
|--------|-------------|
| `bind(action, *inputs) -> ActionMap` | Adds inputs to an action (creating it); returns `self` for chaining. Inputs: a key code (`int`), a `MouseButton`, a `GamepadButton`, or a binding object below. Duplicates are ignored. |
| `unbind(action, input=None)` | Removes one input, or all of them when `input` is `None`. |
| `bindings(action) -> list[Binding]` | The action's inputs, as binding objects. |
| `actions -> list[str]` | Every action name. |
| `update(dt)` | Reads the window's input. Call once per frame after `poll_events()`. `App` does it. |
| `end_step()` | Clears the latched edges after the game used them. `App` calls it after every `update(dt)`. |
| `pressed(action)` | Became held (an analog input crossing its threshold counts). |
| `held(action)` | Held now. |
| `released(action)` | Stopped being held. |
| `repeated(action)` | `True` when pressed, then every `repeat_interval` once held for `repeat_delay` (menus). |
| `hold_time(action) -> float` | Seconds held, `0.0` when not held. |
| `value(action) -> float` | Analog strength 0..1 (the strongest input), `1.0` for digital inputs. |
| `axis(negative, positive) -> float` | `value(positive) - value(negative)`, −1..1. |
| `vector(left, right, up, down) -> (float, float)` | 2D direction, length clamped to 1 (y down is positive). |
| `last_device -> str` | `"keyboard"`, `"mouse"` or `"gamepad"`: the device that last activated an action. |
| `to_dict() -> dict` | Bindings as plain data (JSON-friendly): `{"jump": [{"key": "SPACE"}, {"pad": "A"}, {"stick": "LEFT_Y", "direction": -1}]}`. |
| `load_dict(data)` | Replaces the bindings of every action present in `data`. Raises `ValueError` on an unknown entry. |
| `ActionMap.from_dict(window, data, **kwargs)` | New map from `to_dict()` data (`kwargs`: `repeat_delay`, `repeat_interval`). |
| `unknown action` | Querying an action that was never bound raises `KeyError` listing the bound ones. |

Edges (`pressed`, `released`, `repeated`) are **latched** until `end_step()`: a tap in a
frame that runs no fixed update is kept for the next update, and a frame that runs several
updates reports it in the first one only.

### Binding objects

| Class | Fields (defaults) | Meaning |
|-------|-------------------|---------|
| `Key(code)` | `code: int` | A keyboard key (`pyvkgame.keys`). |
| `Mouse(button)` | `button: MouseButton` | A mouse button. |
| `Pad(button, gamepad=None)` | `button: GamepadButton`, `gamepad: int \| None` | A gamepad button on slot `gamepad`, or on **any** connected pad when `None`. |
| `Stick(axis, direction=1, threshold=0.5, gamepad=None)` | `axis: GamepadAxis`, `direction: ±1`, `threshold: float`, `gamepad` | One direction of an axis: `Stick(GamepadAxis.LEFT_X, -1)` is "left stick to the left". Held once past `threshold`; `value()` is analog. Works for triggers too (`direction=1`). |

### `default_actions(window) -> ActionMap`

| Action | Keyboard | Gamepad |
|--------|----------|---------|
| `up` | Up, W | D-pad up, left stick up |
| `down` | Down, S | D-pad down, left stick down |
| `left` | Left, A | D-pad left, left stick left |
| `right` | Right, D | D-pad right, left stick right |
| `confirm` | Enter, Space, Z | A |
| `cancel` | Escape, Backspace, X | B |
| `menu` | Tab, C | Y, Start |

---

## App

`pyvkgame.App` is a ready-made game loop: subclass it, override the hooks, call `run()`.

### Options

Set them as **class attributes** of your subclass, or pass them as **keyword arguments** to
`App(...)` (an unknown name raises `TypeError`).

| Option | Type | Default | Passed to |
|--------|------|---------|-----------|
| `title` | `str` | `"PyVkGame"` | `Window` |
| `size` | `(int, int)` | `(1280, 720)` | `Window` width, height |
| `mode` | `WindowMode` | `WINDOWED` | `Window` |
| `resizable` | `bool` | `True` | `Window` |
| `decorated` | `bool` | `True` | `Window` |
| `logical_size` | `(int, int) \| None` | `None` (canvas = window size) | `Renderer` |
| `scale_mode` | `ScaleMode` | `FIT` | `Renderer` |
| `scale_filter` | `Filter` | `LINEAR` | `Renderer` |
| `clear_color` | colour | `(0.08, 0.09, 0.12)` | `Renderer.clear_color` |
| `vsync` | `bool` | `True` | `Renderer` |
| `validation` | `bool \| None` | `None` (env var, then build type) | `Renderer` |
| `streamline` | `bool` | `False` | `Renderer` (Reflex + DLSS) |
| `reflex_mode` | `ReflexMode` | `OFF` | `Renderer` |
| `fixed_dt` | `float \| None` | `1/60` | Fixed update step; `None` = one `update` per frame with the real `dt`. |
| `max_steps` | `int` | `5` | Most updates in one frame; past it the backlog is dropped (no spiral of death). |
| `max_frame_time` | `float` | `0.25` s | Longest real frame time fed to the accumulator (after a hitch or a breakpoint). |

### Hooks (override)

| Hook | When |
|------|------|
| `setup()` | At the end of `__init__`; the window, renderer and actions exist. Load resources here. |
| `create_actions() -> ActionMap` | Before `setup()`; default `default_actions(self.window)`. |
| `update(dt)` | Every fixed step (`fixed_dt`), or once per frame if `fixed_dt is None`. |
| `render(alpha)` | Once per displayed frame, between `begin_frame()` and `end_frame()`. `alpha` (0..1) is how far the clock is between the last update and the next: interpolate with it. |
| `on_event(event)` | For every event of the frame, in order, before that frame's updates. |
| `on_close() -> bool` | The user asked to close. Return `False` to stay open (the request is cancelled). |
| `shutdown()` | Once after the loop ends, before the renderer closes. |

### Attributes and methods

| Member | Description |
|--------|-------------|
| `window`, `renderer`, `actions` | The objects the app created. |
| `time` | Simulated time: the sum of the `dt` given to `update`. |
| `frame` | Number of rendered frames. |
| `fps` | Frames per second, measured every 0.5 s. |
| `frame_time` | Real duration of the last frame (seconds). |
| `mouse_position` | Mouse in **logical** coordinates. |
| `running` | `True` inside `run()`. |
| `quit()` | Stop after the current frame. |
| `run(frames=None, *, clock=time.perf_counter)` | Run until `quit()`, the window closes, or `frames` frames were rendered. `clock` can be replaced (deterministic tests). Closes the renderer at the end. |

---

## Renderer

```python
Renderer(window, vsync=True, validation=None, device=None, app_name="PyVkGame",
         cache_dir=None, logical_size=None, scale_mode=ScaleMode.FIT,
         scale_filter=Filter.LINEAR, hot_reload=False, streamline=False,
         reflex_mode=ReflexMode.OFF)
```

| Parameter | Type / values | Default | Meaning |
|-----------|---------------|---------|---------|
| `window` | `Window` | — | The window to present into. |
| `vsync` | `bool` | `True` | `True`: FIFO (no tearing, capped to the display). `False`: MAILBOX if available, else IMMEDIATE. Changeable later (`renderer.vsync`). |
| `validation` | `bool \| None` | `None` | Vulkan validation layer. `None`: `PYVKGAME_VALIDATION` if set, else on for Debug builds only. Needs the layer installed (Vulkan SDK). |
| `device` | `str \| None` | `None` | GPU to use: an index (`"1"`) or part of its name (`"RTX"`). `None`: `PYVKGAME_DEVICE`, else the best discrete GPU. |
| `app_name` | `str` | `"PyVkGame"` | Name given to the driver (`VkApplicationInfo`). |
| `cache_dir` | path \| `None` \| `""` | `None` | Shader and pipeline cache folder. `None`: `PYVKGAME_CACHE_DIR`, else `%LOCALAPPDATA%\pyvkgame\cache` / `~/.cache/pyvkgame`. `""` disables the cache. |
| `logical_size` | `(int, int) \| None` | `None` | Canvas size the game draws in. `None`: follows the window size 1:1. |
| `scale_mode` | `ScaleMode` | `FIT` | How the canvas is scaled into the window. |
| `scale_filter` | `Filter` | `LINEAR` | Filter of that final scaling (`NEAREST` for crisp pixel art). |
| `hot_reload` | `bool` | `False` | Check shader files every 0.25 s and rebuild changed pipelines. |
| `streamline` | `bool` | `False` | Route Vulkan through NVIDIA Streamline (Reflex, DLSS). Falls back to plain Vulkan when unavailable. |
| `reflex_mode` | `ReflexMode` | `OFF` | Reflex mode (needs `streamline=True`). |

Only **one** `Renderer` can exist per process. It is a context manager (`with Renderer(...)
as r:` closes it on exit).

### Frame

| Member | Description |
|--------|-------------|
| `begin_frame() -> bool` | Starts a frame. Returns `False` when nothing can be drawn (minimised window): skip drawing and `end_frame()`. |
| `end_frame(capture=False) -> ndarray \| None` | Submits and presents. With `capture=True`, waits for the GPU and returns the presented frame as a `(height, width, 4)` uint8 RGBA array. |
| `in_frame -> bool` | Between `begin_frame()` and `end_frame()`. |
| `begin_simulation()` | Reflex: marks the start of the frame's game logic (call before polling input). No-op without Streamline; `begin_frame()` calls it if you didn't. |
| `wait_idle()` | Waits until the GPU finished all submitted work. |
| `close()` | Waits for the GPU and frees everything. Safe to call twice. Handles kept by Python then raise `PyVkGameError` when used. |
| `closed -> bool` | `close()` was called. |
| `time -> float` | Seconds since the renderer was created (what effects receive as `time`). |
| `frame_count -> int` | Frames submitted so far. |
| `frame_stats -> dict` | Counts from the last submitted frame: `sprites`, `draw_calls`, `passes`, `dispatches`. |
| `debug_group(name)` | Context manager labelling the GPU work inside it (RenderDoc, Nsight, validation messages). |

### Canvas and presentation

| Member | Description |
|--------|-------------|
| `logical_size` (rw) | Canvas size; assign `None` to follow the window. |
| `fixed_logical_size -> bool` | A fixed `logical_size` is set. |
| `scale_mode` (rw) | `ScaleMode` (see [Enums](#enums)). |
| `scale_filter` (rw) | `Filter` used when scaling the canvas into the window. |
| `letterbox_color` (rw) | Colour of the bars around the canvas. |
| `clear_color` (rw) | Canvas background, cleared at the start of every frame. |
| `viewport -> (x, y, width, height)` | Where the canvas sits in the window, in framebuffer pixels. |
| `window_to_logical(x, y) -> (float, float)` | Window coordinates (mouse) → logical coordinates. |
| `vsync` (rw) | Changing it rebuilds the swapchain. |
| `present_mode -> str` | `"fifo"`, `"mailbox"`, `"immediate"`… |
| `swapchain_size`, `swapchain_image_count`, `swapchain_rebuilds` | Swapchain details. |
| `set_ui_layer(target)`, `ui_layer` | A render target drawn over the window after scaling and DLSS, alpha-blended (`None` removes it). The game clears it. |
| `post_effects` (rw) | List of `Effect`s applied to the canvas, in order, at every `end_frame()`. `None` or `[]` clears it. |

### Resources

| Member | Description |
|--------|-------------|
| `create_texture(pixels=None, width=0, height=0, srgb=True) -> Texture` | From a `(height, width, 3 or 4)` uint8 array, or an empty transparent `width × height` texture. `srgb=False` for data (normal maps, lookup tables). |
| `load_texture(path, srgb=True) -> Texture` | PNG, JPEG, BMP, TGA, GIF (first frame), PSD, HDR, PNM (stb_image). |
| `create_render_target(width, height) -> Texture` | A texture you can draw into with `set_target()`. Keeps its content between frames. |
| `create_depth_target(width, height) -> Texture` | A depth buffer (`D32_SFLOAT`, starts cleared to 1.0) to attach with `set_target(target, depth=...)`. See [Depth](#depth). |
| `create_storage_texture(width, height, format=TextureFormat.RGBA16F) -> Texture` | Writable by compute shaders (`pvk_images[index]`), sampleable by everything. Starts cleared to zero. |
| `storage_textures_supported -> bool` | The GPU supports storage images without a declared format. |
| `create_buffer(size: int, memory=BufferMemory.SHARED) -> Buffer` | GPU storage buffer of `size` bytes. `memory` picks where it lives: see [BufferMemory](#buffer). |
| `load_font(path, size: int) -> Font` | TTF/OTF/… at a pixel size (FreeType). |
| `font_from_bytes(data: bytes, size: int) -> Font` | Same, from memory. |
| `texture_count`, `max_textures`, `buffer_count`, `pipeline_count`, `pending_deletions` | Live resources (the texture count includes the 2 built-in ones) and released resources waiting for the GPU. A released texture keeps its bindless slot until the GPU is done with it; when the table is full, creating a texture first waits for the submitted frames, so slots released before the current frame come back instead of raising. |

### 2D drawing

| Member | Description |
|--------|-------------|
| `draw_sprite(texture, x, y, width=None, height=None, *, src=None, color=None, rotation=0.0, origin=(0, 0), flip_x=False, flip_y=False, filter=Filter.LINEAR, wrap=Wrap.CLAMP)` | Draws a `Texture` or an atlas `Region` with its top-left at `(x, y)`. Details in [the table below](#draw_sprite-parameters). |
| `draw_sprites(sprites, count=None, first=0) -> int` | Queues a numpy array of `SPRITE_DTYPE` (or raw 64-byte records), copied once into the frame's GPU buffer. With a `Buffer` instead, draws `count` records (default: all) from record `first` straight from GPU memory, with no copy: static scenery, or sprites written by a compute shader. Returns the count. |
| `draw_rect(x, y, width, height, color, thickness=0.0)` | Filled rectangle, or an outline of `thickness` pixels. |
| `draw_line(x1, y1, x2, y2, color, thickness=1.0)` | A line (a rotated quad). |
| `draw_circle(x, y, radius, color, thickness=0.0)` | Anti-aliased disc centred on `(x, y)`, or a ring. |
| `draw_ellipse(x, y, width, height, color, thickness=0.0)` | Ellipse inscribed in the rectangle, or its outline. |
| `draw_text(font, text, x, y, color=None, max_width=0.0, align=TextAlign.LEFT, line_spacing=1.0) -> (w, h)` | Draws text with the top-left of its box at `(x, y)`. Wraps at `max_width` when > 0; `align` places each line in a box `max_width` wide. `color=None` is white. `\n` starts a new line. Returns the box size. |
| `camera` (rw) | `Camera` for the sprites drawn next, or `None` (identity). Reset at every `begin_frame()`. |
| `sprite_blend` (rw) | `BlendMode` for the sprites drawn next (`ALPHA` by default). |
| `set_target(target, depth=None, clear_depth=None)` | Draw into a render target (`Texture` from `create_render_target`), or back into the canvas with `None`. `depth`: a depth target of the same size attached to the passes that follow; `clear_depth` (0 to 1) clears it at once. See [Depth](#depth). |
| `clear(color=(0, 0, 0, 0))` | Clears the current target. |

#### `draw_sprite` parameters

| Parameter | Default | Meaning |
|-----------|---------|---------|
| `texture` | — | A `Texture` (including render targets and storage textures) or an `atlas.Region`. |
| `x`, `y` | — | Position of the sprite's top-left corner when `origin` is `(0, 0)`; otherwise of the pivot. |
| `width`, `height` | `None` | Size on screen. Default: the `src` size, the region size, or the texture size. |
| `src` | `None` | `(x, y, w, h)` in texels: the part of the texture to draw. Ignored for a `Region` (it has its own). |
| `color` | `None` (white) | Tint multiplied with the texture; its alpha is the sprite's opacity. |
| `rotation` | `0.0` | Radians, clockwise on screen. |
| `origin` | `(0, 0)` | Pivot inside the sprite, 0..1. `(0.5, 0.5)` rotates around the centre and makes `(x, y)` the centre. |
| `flip_x`, `flip_y` | `False` | Mirror the image. |
| `filter` | `LINEAR` | `NEAREST` for pixel art. |
| `wrap` | `CLAMP` | `REPEAT` or `MIRROR` tile the texture when `src` goes past its edges. |

### Shaders, pipelines and compute

| Member | Description |
|--------|-------------|
| `load_shader(path, stage=None, defines=None) -> Shader` | Loads `.vert` / `.frag` / `.comp` GLSL, `.spv`, or a registered extension (`.slang`, `.hlsl`). The stage comes from the extension (`x.frag.slang` → fragment) unless `stage` is given. `defines`: `{"NAME": "value"}` (use `""` for a bare define). |
| `compile_shader(source, stage, name="<source>", defines=None) -> Shader` | Compiles GLSL source text. `#include` of `pyvkgame.glsl` / `pyvkgame_rt.glsl` works; relative includes don't (there is no file). |
| `create_pipeline(fragment, vertex=None, blend=BlendMode.ALPHA, topology=Topology.TRIANGLES, name=None, depth_test=False, depth_write=False, depth_compare=CompareOp.LESS_OR_EQUAL, cull=CullMode.NONE) -> Pipeline` | Graphics pipeline drawing into the canvas or render targets. `fragment`/`vertex`: `Shader` or path. Without `vertex`, a fullscreen triangle (draw 3 vertices; the fragment shader gets `v_uv` at location 0). `depth_test` / `depth_write` make it a depth pipeline, `depth_compare` is its test, `cull` the faces it drops: see [Depth](#depth). |
| `create_compute_pipeline(shader, name=None) -> Pipeline` | Compute pipeline from a `Shader` or path. |
| `draw(pipeline, vertex_count=3, instance_count=1, first_vertex=0, push=None)` | Queues a draw on the current target. `push`: dict of push constants by name, or raw `bytes`. |
| `dispatch(pipeline, x, y=1, z=1, push=None)` | Queues a compute dispatch of `x × y × z` **workgroups**. |
| `dispatch_for(pipeline, width, height=1, depth=1, push=None)` | Queues enough workgroups to cover `width × height × depth` **invocations** (uses the shader's `local_size`). |
| `load_effect(fragment, blend=BlendMode.NONE, filter=Filter.LINEAR, name=None) -> Effect` | Fullscreen effect from a fragment shader (path or `Shader`). |
| `apply(effect, source, params=None)` | Draws `effect` over the whole current target, reading `source` (must not be the current target). `params` override `effect.params` for this call. |
| `reload_shaders() -> int` | Rebuilds pipelines whose shader files or includes changed. Returns how many. |
| `hot_reload` (rw) | Call `reload_shaders()` automatically every 0.25 s (in `begin_frame()`). |
| `shader_errors -> list[str]` | `"name: message"` for each pipeline whose last rebuild failed (it keeps the previous version). |
| `register_compiler(extension, compile)` | Compiles files ending in `extension` with `compile(path: str, stage: ShaderStage, defines: dict) -> bytes` (SPIR-V). |
| `unregister_compiler(extension)`, `compiler_extensions -> list[str]` | Manage the registry. |
| `shader_cache_hits`, `shader_compilations`, `cache_dir` | Disk cache statistics and folder (`""` when disabled). |

### Depth

For 3D scenes (a diorama map, boxes and standing cards) drawn with your own vertex shader and
camera matrix.

```python
depth = renderer.create_depth_target(1920, 1080)        # D32_SFLOAT, starts cleared to 1.0
boxes = renderer.create_pipeline("box.frag", "box.vert", depth_test=True, depth_write=True,
                                 depth_compare=pv.CompareOp.LESS_OR_EQUAL,
                                 cull=pv.CullMode.BACK)
renderer.set_target(None, depth=depth, clear_depth=1.0)  # the canvas, with depth
renderer.draw(boxes, 36, push={"view_proj": matrix})
renderer.draw_text(font, "HUD", 20, 20)                 # built-ins ignore depth: on top
renderer.set_target(None)                               # later passes have no depth
```

| Member | Description |
|--------|-------------|
| `create_depth_target(width, height) -> Texture` | A depth target, `D32_SFLOAT`, starts cleared to 1.0. As a `Texture` its `format` is `R32F` and `render_target` is `False`. Raises when the GPU can't use `D32_SFLOAT` as an attachment, for sampling and clears. |
| `set_target(target, depth=None, clear_depth=None)` | `depth` is attached to the passes that follow, until the next `set_target`. It must come from `create_depth_target` and have the size of the colour target (the canvas size for `None`); otherwise `PyVkGameError`. `clear_depth` (0 to 1) clears it right away, even if nothing is drawn; it needs a depth target. Without `clear_depth` the depth keeps its content, so several passes can share it. Layout transitions and barriers are automatic. |
| `create_pipeline(..., depth_test=False, depth_write=False, depth_compare=CompareOp.LESS_OR_EQUAL, cull=CullMode.NONE)` | `depth_test` or `depth_write` builds a depth pipeline (it records the depth format). Write without test is allowed (the depth then keeps the last draw). `cull`: `CullMode.BACK` or `FRONT` drops those faces; front faces are counter-clockwise in framebuffer coordinates (y down), so mind a matrix that flips an axis. Hot reload keeps all of these options. |
| `Pipeline.depth -> bool` | Built with `depth_test` or `depth_write`. Such a pipeline draws only while a depth target is set; a pipeline without depth state can't draw while one is set. Both mistakes raise `PyVkGameError` naming the pipeline. |

**Built-ins in a depth pass.** Sprites (`draw_sprite`, `draw_sprites` from an array or a
`Buffer`), shapes, text and effects (`apply`) also draw in a pass with a depth target. They
neither test nor write depth: they cover whatever was drawn before them, in submission order,
so a HUD drawn last stays on top. Each uses a variant of its pipeline for the depth format,
built on first use (effects follow hot reload). Post effects (`post_effects`) run on the canvas
after the frame, without depth.

**Sampling depth.** Once its pass is over, a depth target is a regular bindless texture
(`pvk_textures[depth.index]`, one float in `.r`). Use `texelFetch` or `Filter.NEAREST`: Vulkan
does not guarantee linear filtering of D32 float. Sampling it while it is attached to the
current pass is undefined behaviour; `apply()` with the depth target of the current pass as its
`source` raises. `Texture.update` refuses depth targets.

**Limits.** One format (`D32_SFLOAT`), no stencil, no depth bias, no MSAA. A depth target
can't be a colour target. When the device lacks `separateDepthStencilLayouts`, the
depth-stencil layout is used instead (same behaviour).

### Device and validation

| Member | Description |
|--------|-------------|
| `device -> DeviceInfo` | The GPU in use. |
| `validation_enabled -> bool` | The validation layer is active. |
| `validation_errors`, `validation_warnings -> int` | Validation and performance messages counted so far (loader messages are printed but not counted). |

### Ray queries (M6)

| Member | Description |
|--------|-------------|
| `ray_query_supported -> bool` | Acceleration structures and ray queries are enabled. |
| `create_ray_geometry(vertices, indices=None, opaque=True) -> RayGeometry` | Builds triangles: `vertices` an `(N, 3)` float array, `indices` a flat triangle list (`None`: every 3 vertices). |
| `create_ray_scene(max_instances=1024) -> RayScene` | An empty top-level structure. |

### Streamline: Reflex and DLSS (M6, optional)

| Member | Description |
|--------|-------------|
| `streamline_active -> bool` | Vulkan goes through Streamline. |
| `streamline_error -> str` | Why Streamline, Reflex or DLSS is unavailable (`""` when everything works). |
| `reflex_available`, `reflex_low_latency_available -> bool` | Reflex markers work / the driver reports low-latency mode as usable. |
| `reflex_mode` (rw) | `ReflexMode`. |
| `reflex_frame_limit_us` (rw) | Frame limiter in microseconds per frame (`0` = off). |
| `latency_report() -> dict` | Latest Reflex report in ms: `simulation_ms`, `render_submit_ms`, `present_ms`, `driver_ms`, `os_queue_ms`, `gpu_render_ms`, `gpu_frame_ms`, `total_ms`, plus `frame_id` and `available` (`False` until Reflex has data). |
| `dlss_available -> bool` | DLSS Super Resolution can run (Streamline, RTX GPU, DLLs). |
| `dlss_active -> bool` | DLSS upscaled the last presented frame. |
| `dlss_quality -> DlssQuality \| None` | Mode chosen for the canvas/window ratio. |
| `dlss_status -> str` | Why DLSS did not run on the last frame (`""` when it did). |
| `dlss_render_size(quality) -> (int, int)` | Canvas size DLSS recommends for `quality` at the current window size. |
| `dlss_reset()` | Drops the DLSS history on the next frame (scene cut, teleport). |
| `motion_camera` (rw) | `Camera` used for DLSS motion vectors; `None`: the camera that drew the most sprites on the canvas this frame. |
| `motion_view_proj` (rw) | `None` or a 4x4 view-projection (`clip = M @ (x, y, z, 1)`, depth 0..1) for 3D motion vectors, with `motion_depth`. Set it every frame. |
| `motion_depth` (rw) | `None` or the depth target (canvas size) the scene was drawn with. |
| `dlss_motion_source -> str` | `"view_proj"` or `"camera"`: what the last motion vectors came from. |

---

## Texture

Created by `create_texture`, `load_texture`, `create_render_target`,
`create_storage_texture` or `create_depth_target`. Not copyable; freed when released or garbage-collected (once the
GPU no longer uses it).

| Member | Description |
|--------|-------------|
| `width`, `height`, `size` | Size in texels. |
| `index` | Position in `pvk_textures[]` / `pvk_images[]`: what shaders receive. |
| `format -> TextureFormat` | `RGBA8_SRGB` for images and render targets, the requested format for storage textures. |
| `srgb -> bool` | The texture is sRGB-encoded. |
| `render_target -> bool`, `storage -> bool` | What it was created as (a depth target from `create_depth_target` is neither; its `format` is `R32F`). |
| `valid -> bool` | Not released, and the renderer is still open. |
| `update(pixels)` | Replaces the pixels with a `(height, width, 4)` uint8 array of the same size. Uploaded at the start of the next frame. |
| `release()` | Frees it now (the GPU copy is destroyed when no frame in flight uses it). |

## Buffer

`BufferMemory` (argument of `create_buffer`) says where the buffer lives:

| Value | CPU access | GPU speed | Use it for |
|-------|------------|-----------|------------|
| `SHARED` (default) | mapped, cached: fast reads and writes | slow: usually system RAM, reached over PCIe (~2.4 GB/s measured for a compute shader on an RTX 5060 Ti) | small data both sides read, results the CPU reads back often |
| `DYNAMIC` | mapped, write-combined: fast sequential writes, slow reads | fast: video memory when the GPU has resizable BAR | data the CPU rewrites every frame (lights, instances) |
| `GPU` | not mapped: `write()` is staged, `read()` waits for the GPU | fastest (~420 GB/s measured) | data the GPU keeps rewriting (particles, simulations, GPU-built sprites), static data uploaded once |

| Member | Description |
|--------|-------------|
| `size` | Bytes. |
| `address` | GPU device address (what a `buffer_reference` push constant receives). |
| `memory` | The `BufferMemory` it was created with. |
| `mapped` | The CPU writes and reads it directly (`SHARED`, `DYNAMIC`). |
| `device_local` | The allocation landed in video memory. |
| `write(data, offset=0)` | Copies bytes (`bytes`, `bytearray`, numpy array, any buffer object) into the buffer. Frames submitted afterwards see them. Mapped buffers are written in place: don't overwrite data a frame in flight still reads (use one buffer per frame in flight). `GPU` buffers get a staging copy that runs before the next frame's commands, in order. |
| `read(size=-1, offset=0) -> bytes` | Copies bytes out. For mapped buffers, call `renderer.wait_idle()` first to see the GPU's latest writes. `GPU` buffers wait for the GPU by themselves (and see pending writes). |
| `release()` | Frees it once the GPU is done with it. |

`GPU` buffers start zeroed. `SHARED` and `DYNAMIC` buffers start with undefined contents. `SHARED` buffers are limited to 4 GiB − 64 MiB: on Windows,
the NVIDIA driver (610.88) returns broken mappings for host-cached allocations of about 4 GiB
and more once large textures have been freed (an access violation, with no Vulkan error), so
`create_buffer` refuses them. `DYNAMIC` and `GPU` buffers can be larger.

## Shader

| Member | Description |
|--------|-------------|
| `name`, `stage` | File name (or `name=`) and `ShaderStage`. |
| `from_cache -> bool` | The SPIR-V came from the disk cache. |
| `push_constants -> list[dict]` | `{name, type, offset, size, array_size}` per member (from SPIRV-Reflect). |
| `push_constant_size -> int` | Bytes (128 at most). |
| `bindings -> list` | Descriptor bindings the shader uses. |
| `workgroup_size -> list[int]` | `local_size` of a compute shader. |
| `spirv -> bytes` | The SPIR-V binary. |

## Pipeline

| Member | Description |
|--------|-------------|
| `name`, `compute` | Label; `True` for compute pipelines. |
| `depth -> bool` | Built with `depth_test` or `depth_write`: it draws only into passes with a depth target. See [Depth](#depth). |
| `push_constants`, `push_constant_size`, `workgroup_size` | Merged from its shaders. |
| `pack(values: dict) -> bytes` | The exact bytes `draw()`/`dispatch()` would send for `values`. |
| `release()` | Frees it once the GPU is done with it. |

### How push constants are packed

`push={...}` and `effect[name] = value` fill members **by name** (from reflection). Missing
members are zero. Per member type:

| GLSL member | Accepted Python values |
|-------------|------------------------|
| `float`, `int`, `uint`, `bool` | a number (`int`, `float`, `bool`, numpy scalar). A `Texture` packs as its `index` (into a `uint`). |
| `vec2..4`, `ivec*`, `uvec*` | a sequence of the right length (tuple, list, numpy array) |
| `mat2..4` (and `matCxR`) | a flat or nested sequence, **column-major** |
| arrays (`float x[4]`, `vec4 y[2]`) | a flat or nested sequence of all the values |
| `uint64_t`, `buffer_reference` pointers | a `Buffer` (its address), a `RayScene` (its address) or an int |
| a `struct` member | raw `bytes` of exactly its size |

A wrong count raises `ValueError` naming the member and the expected count; an unknown name
raises `KeyError` listing the known ones. Passing `bytes` instead of a dict sends them as-is.
Compilers drop unused members: a member the shader never reads can't be set.

## Effect

Returned by `load_effect`. Members named `source`, `sampler_index`, `source_size`,
`resolution`, `time` and `frame` are filled automatically.

| Member | Description |
|--------|-------------|
| `effect[name] = value`, `effect[name]` | Set or read a parameter (`KeyError` for a member the shader doesn't have). |
| `params -> dict` | Current parameters. |
| `filter` (rw) | How `source` is sampled (`LINEAR` or `NEAREST`). |
| `pipeline`, `push_constants` | The underlying `Pipeline` and its reflected members. |

## Camera

```python
Camera(x=0.0, y=0.0, zoom=1.0, rotation=0.0)      # all four are rw properties
```

`(x, y)` is the world point at the top-left of the target when `zoom` is 1. Zoom and rotation
(radians) apply around the target's centre. A sprite at world position `w` lands on screen at
`(w - (x, y) - centre) · R(-rotation) · zoom + centre`. To centre the view on `p`:
`camera.x, camera.y = p[0] - W/2, p[1] - H/2` (whatever the zoom). Cameras compare with `==`.

## Font

| Member | Description |
|--------|-------------|
| `size` | Pixel size given at load time. |
| `line_height`, `ascender`, `descender` | Metrics in pixels. |
| `family` | Family name from the font file. |
| `glyph_count`, `atlas_size` | Glyphs rasterised so far, and the size of the newest atlas page (grows from 512² to 4096²). |
| `page_count` | Atlas pages in use. When a 4096² page is full a new one starts (up to 32), so large alphabets (CJK) keep working; glyphs of every page still share one sprite run. |
| `measure(text, max_width=0.0, line_spacing=1.0) -> (w, h)` | Size of the text box, with wrapping when `max_width` > 0. |
| `wrap(text, max_width) -> list[str]` | Lines no wider than `max_width` (words are kept whole when possible). |
| `preload(text)` | Rasterises these characters now. |
| `release()` | Frees the font. |

## Atlas and Region

```python
Atlas(texture, regions: dict[str, (x, y, w, h)] | None = None)
Atlas.grid(texture, tile_width, tile_height=None, *, margin=0, spacing=0)
```

| Member | Description |
|--------|-------------|
| `Atlas.grid(...)` | Cuts the texture into equal cells, numbered left to right then top to bottom (Tiled's order without the first-gid offset). `tile_height` defaults to `tile_width`. `margin`: border around the sheet; `spacing`: gap between cells. |
| `atlas.add(name, rect) -> int` | Adds a region (named or `None`); returns its index. |
| `atlas[i]`, `atlas["name"] -> Region` | A region by index or name. |
| `len(atlas)`, `iter(atlas)`, `atlas.names()` | Count, regions, names. |
| `atlas.uvs(indices) -> ndarray (n, 4)` | UV rectangles for an array of indices (vectorised, for sprite arrays). |
| `atlas.texture`, `atlas.columns`, `atlas.rows` | The texture and the grid shape. |
| `Region.texture`, `Region.rect`, `Region.size`, `Region.uv` | The texture, `(x, y, w, h)` in texels, `(w, h)`, `(u0, v0, u1, v1)`. Frozen dataclass. |

## Sprite arrays

`SPRITE_DTYPE` is a 64-byte numpy record matching what the GPU reads:

| Field | Type | Meaning |
|-------|------|---------|
| `pos` | `float32[2]` | World position of the pivot (the top-left when `origin` is 0, 0). |
| `size` | `float32[2]` | Size in pixels. |
| `uv` | `float32[4]` | `u0, v0, u1, v1`; swap `u0`/`u1` to flip horizontally. |
| `origin` | `float32[2]` | Pivot inside the sprite, 0..1. |
| `rotation` | `float32` | Radians. |
| `color` | `uint32` | `pack_color(...)`, RGBA8 sRGB. |
| `texture` | `uint32` | `Texture.index` (`WHITE_TEXTURE` for plain colour). |
| `sampler` | `uint32` | `sprite_sampler(filter, wrap, shape)`. |
| `param` | `float32` | Ring thickness when `shape` is 2. |
| `reserved` | `float32` | Unused. |

`sprite_array(count, *, texture=0, color=0xFFFFFFFF, filter=Filter.LINEAR, wrap=Wrap.CLAMP)`
allocates `count` records with full UVs, no rotation, the given texture (a `Texture` or an
index), colour (packed int or any colour) and sampler.

---

## Ray tracing

### RayGeometry

| Member | Description |
|--------|-------------|
| `triangle_count` | Triangles in the structure. |
| `alive` | Not released. |
| `release()` | Frees it once the GPU is done; every scene drops its instances. |

### RayScene

| Member | Description |
|--------|-------------|
| `set_instances(instances)` | Replaces the instances. Each item: a `RayGeometry`, or a tuple `(geometry, transform[, custom_index[, mask]])`. `transform`: `(x, y)`, `(x, y, z)` or a 3×4 row-major matrix. `custom_index`: 24-bit int returned by `pvk_trace`. `mask`: 8-bit cull mask (default `0xFF`). The scene is rebuilt at the start of the next frame. |
| `set_instances_array(geometries, transforms, geometry_index=None, custom_index=None, mask=None)` | Same, from arrays, with no Python object per instance (about 80× faster: 65,536 instances in ~1.2 ms instead of ~100 ms). `geometries`: a `RayGeometry` or a list of them; `transforms`: `(n, 2)` or `(n, 3)` translations, or `(n, 3, 4)` row-major matrices; `geometry_index`: `(n,)` indices into `geometries` (default 0); `custom_index`: `(n,)` 24-bit values; `mask`: `(n,)` 8-bit masks. |
| `instance_count`, `max_instances` | Current and maximum instances. |
| `address` | Device address: what a `uint64_t` push constant receives (passing the scene object does the same). |
| `release()` | Frees the scene. |

### `pyvkgame.raytracing`

| Function | Description |
|----------|-------------|
| `wall_segments(segments, depth=1.0) -> (vertices, indices)` | Vertical walls (two triangles each) for 2D segments `(x0, y0, x1, y1)`, spanning z in `[-depth, depth]`. |
| `wall_boxes(rects, depth=1.0) -> (vertices, indices)` | The four walls around each rectangle `(x, y, w, h)`. |
| `translation(x, y, z=0.0) -> ndarray (3, 4)` | A transform matrix for `set_instances`. |

### GLSL (`#include "pyvkgame_rt.glsl"`)

| Function | Description |
|----------|-------------|
| `bool pvk_occluded(uint64_t scene, vec3 origin, vec3 dir, float tmin, float tmax, uint mask)` | Any hit between `origin + dir*tmin` and `origin + dir*tmax`. |
| `float pvk_trace(uint64_t scene, vec3 origin, vec3 dir, float tmin, float tmax, uint mask, out uint custom_index)` | Distance (in units of `dir`) to the closest hit, `-1.0` if none; the hit instance's custom index. |
| `bool pvk_visible_2d(uint64_t scene, vec2 from, vec2 to)` | Nothing blocks the segment in the z = 0 plane. |
| `bool pvk_visible_2d_masked(uint64_t scene, vec2 from, vec2 to, uint mask)` | Same, tested only against instances whose mask intersects `mask`. |

---

## Streamline

`pyvkgame.streamline`:

| Name | Description |
|------|-------------|
| `available` | `is_available()` at import time. |
| `is_available() -> bool` | Built with the SDK and the core runtime DLLs are present. |
| `info() -> dict` | `compiled`, `sdk_version`, `runtime_dir`, `files` (DLL → found), `core`, `reflex`, `dlss` (each part's DLLs all found). Loads nothing. |
| `RUNTIME_DIR` | Folder inside the package where a wheel can bundle the DLLs. |
| `dlss_scale_factor(quality) -> float` | Output/input scale of a mode (`DLAA` = 1). |
| `dlss_quality_for_ratio(ratio) -> DlssQuality` | The mode whose scale is closest to `ratio`. |
| `ReflexMode`, `DlssQuality` | Re-exported enums. |

---

## `pyvkgame.compilers`

| Name | Description |
|------|-------------|
| `enable(renderer, *, slangc=None, dxc=None) -> dict[str, str]` | Registers `.slang` and `.hlsl` for every tool found; returns `{extension: tool path}`. |
| `find_slangc()`, `find_dxc() -> str \| None` | Lookup order: `PYVKGAME_SLANGC` / `PYVKGAME_DXC`, then `PATH`, then `$VULKAN_SDK/bin`. |
| `slang_compiler(path)`, `hlsl_compiler(path)` | The compile functions `enable()` registers (usable with `register_compiler`). |
| `INCLUDE_DIR` | Folder holding `pyvkgame.slang` and `pyvkgame.hlsl` (on the include path automatically). |
| `CompilerError` | Raised with the tool's output when compilation fails. |

---

## Enums

| Enum | Values |
|------|--------|
| `WindowMode` | `WINDOWED` (decorated window), `BORDERLESS` (fullscreen at the desktop resolution, no mode change; fast Alt+Tab), `FULLSCREEN` (exclusive; the monitor switches to the window size) |
| `ScaleMode` | `FIT` (largest scale that keeps the aspect ratio, letterbox bars), `INTEGER` (whole scales only, crisp pixel art; falls back to `FIT` when the window is smaller than the canvas), `STRETCH` (fills the window, distorts), `DLSS` (like `FIT`, upscaled by DLSS when available), `UPSCALE` (like `FIT`, PyVkGame's own edge-adaptive upscaler with sharpening) |
| `Filter` | `NEAREST`, `LINEAR` |
| `Wrap` | `CLAMP`, `REPEAT`, `MIRROR` |
| `BlendMode` | `NONE` (overwrite), `ALPHA` (straight alpha, default), `PREMULTIPLIED` (colour already multiplied by alpha), `ADDITIVE` (adds light: glows, fire), `MULTIPLY` (darkens: shadows, tinted glass) |
| `TextAlign` | `LEFT`, `CENTER`, `RIGHT` |
| `Topology` | `TRIANGLES`, `TRIANGLE_STRIP`, `LINES`, `POINTS` (set `gl_PointSize`) |
| `ShaderStage` | `VERTEX`, `FRAGMENT`, `COMPUTE` |
| `BufferMemory` | `SHARED` (host-cached, the default), `DYNAMIC` (CPU-written, fast GPU reads), `GPU` (device-local, fastest for the GPU). See [Buffer](#buffer). |
| `TextureFormat` | `RGBA8_SRGB`, `RGBA8`, `RGBA16F`, `RGBA32F`, `R32F` |
| `CompareOp` | Depth test of a pipeline (`depth_compare`): a fragment passes when its depth compares so with the stored one. `LESS`, `LESS_OR_EQUAL` (default), `GREATER`, `GREATER_OR_EQUAL`, `ALWAYS` |
| `CullMode` | Faces a pipeline drops (`cull`): `NONE` (default), `BACK`, `FRONT` (front = counter-clockwise in framebuffer coordinates, y down) |
| `CursorMode` | `NORMAL`, `HIDDEN`, `DISABLED` |
| `MouseButton` (IntEnum) | `LEFT`, `RIGHT`, `MIDDLE`, `BUTTON_4` … `BUTTON_8` |
| `GamepadButton` (IntEnum) | `A`, `B`, `X`, `Y`, `LEFT_BUMPER`, `RIGHT_BUMPER`, `BACK`, `START`, `GUIDE`, `LEFT_THUMB`, `RIGHT_THUMB`, `DPAD_UP`, `DPAD_RIGHT`, `DPAD_DOWN`, `DPAD_LEFT` |
| `GamepadAxis` (IntEnum) | `LEFT_X`, `LEFT_Y`, `RIGHT_X`, `RIGHT_Y`, `LEFT_TRIGGER`, `RIGHT_TRIGGER` |
| `ReflexMode` | `OFF` (latency markers only), `LOW_LATENCY` (the CPU waits so frames don't queue), `BOOST` (`LOW_LATENCY` + GPU clocks kept up) |
| `DlssQuality` | `ULTRA_PERFORMANCE` (3×), `PERFORMANCE` (2×), `BALANCED` (~1.72×), `QUALITY` (1.5×), `DLAA` (1×, anti-aliasing only) |
| `EventType` | see [Event](#event-windowevents) |

## `pyvkgame.keys`

GLFW key codes (US layout positions): `SPACE`, `APOSTROPHE`, `COMMA`, `MINUS`, `PERIOD`,
`SLASH`, `NUM_0`–`NUM_9`, `A`–`Z`, `ESCAPE`, `ENTER`, `TAB`, `BACKSPACE`, `INSERT`,
`DELETE`, `RIGHT`, `LEFT`, `DOWN`, `UP`, `PAGE_UP`, `PAGE_DOWN`, `HOME`, `END`, `F1`–`F25`,
`LEFT_SHIFT`, `LEFT_CONTROL`, `LEFT_ALT`, `RIGHT_SHIFT`, `RIGHT_CONTROL`, `RIGHT_ALT`.

Key codes name **positions**: `keys.W` is the key left of `E` on any layout (it reads `Z` on
AZERTY), which is what movement wants. To show the label printed on the player's key, use
`key_name(code)`. For text, use `TEXT` events or `keyboard.text`, never key codes.

## Diagnostics

`probe_vulkan()` returns a `ProbeResult`: `loader_available`, `error`, `instance_version`,
`validation_layer_available`, `devices`. Each `DeviceInfo` has `name`, `type`, `vendor_id`,
`device_id`, `api_version`, `driver_name`, `driver_info`, the feature flags
`dynamic_rendering`, `synchronization2`, `descriptor_indexing`, `buffer_device_address`,
`timeline_semaphore`, `ray_tracing_pipeline`, `acceleration_structure`, `ray_query`, and the
methods `meets_baseline()` and `missing_baseline() -> list[str]`.

`python -m pyvkgame.info` prints the same report (`--json` for bug reports).
