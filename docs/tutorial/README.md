# Tutorial: Ember Crypt

This tutorial builds **Ember Crypt**, a small top-down exploration game, and uses every
feature of PyVkGame along the way. The finished game is in
[`examples/ember_crypt/`](../../examples/ember_crypt/); each chapter explains one part of it.

> The player wakes in a crypt lit by torches. A spirit asks them to find the ember crystals.
> Three crystals open a sealed door; all five open the stairs out. The lantern only reaches
> so far, walls cast soft shadows, fireflies drift around the runes, and a minimap fills in
> as the player explores.

![Ember Crypt](images/ember_crypt.png)

## Run it first

```bash
python examples/ember_crypt/main.py
```

| Option | Effect |
|--------|--------|
| `--window WxH` | Window size (the canvas is always 1280×720). |
| `--font PATH` | TTF/OTF font (default: Segoe UI or Arial on Windows, DejaVu/Liberation on Linux). |
| `--frames N` | Quit after N frames. |
| `--screenshot out.png` | Run `--frames` frames (default 240) with a fixed clock and save the last one. |
| `--autoplay` | Play by itself: injected text and keys, a virtual gamepad. |
| `--no-ray-queries` | Light the crypt without ray-traced shadows. |
| `--no-hot-reload` | Don't watch the shader files. |
| `--fresh` | Ignore the saved settings, and don't save them. |
| `--dlss` | NVIDIA DLSS: 1280×720 canvas upscaled into a 1920×1080 window. |
| `--reflex off\|low_latency\|boost` | NVIDIA Reflex. |
| `--validation` | Turn the Vulkan validation layer on. |

| Control | Keyboard / mouse | Gamepad |
|---------|------------------|---------|
| Move | arrows, WASD (ZQSD on AZERTY) | d-pad, left stick (analog) |
| Run | Shift | RB, RT |
| Talk, confirm | E, Enter, Space, Z | A |
| Big map | Tab, C | Y |
| Pause | Esc, P | Start |
| Zoom | mouse wheel | |
| Debug overlay / fullscreen | F3 / F11 | |

Settings and key bindings are saved to `%LOCALAPPDATA%\ember_crypt\settings.json`
(`~/.local/share/ember_crypt/` on Linux).

## The files

| File | Role | Chapter |
|------|------|---------|
| `main.py` | The `App` subclass: states, update, render, menus, title screen. | 1, 3, 4, 9, 10 |
| `art.py` | Procedural pixel art with numpy (so the tutorial ships no image). | 2 |
| `world.py` | The map, collisions, tile layers as sprite arrays, occluders. | 3, 6 |
| `settings.py` | Actions and saved settings. | 4, 9 |
| `ui.py` | Fonts, panels, dialog box, menus, input prompts. | 5 |
| `lighting.py` | Light buffer, lighting effect, ray-traced shadows. | 6 |
| `particles.py` | Fireflies: compute + custom pipeline. | 7 |
| `minimap.py` | Render target + fog of war in a storage texture. | 7 |
| `shaders/` | GLSL (and one Slang) shaders. | 6, 7, 8 |

## Chapters

1. [The skeleton: App, canvas and options](01-skeleton.md)
2. [Textures, atlases and procedural art](02-textures-and-atlases.md)
3. [The world: tile layers, camera, sorting and collisions](03-world-and-camera.md)
4. [Input: actions, events, text and the mouse](04-input.md)
5. [Text and user interface](05-text-and-ui.md)
6. [Render targets, lighting and ray-traced shadows](06-lighting-and-shadows.md)
7. [Compute: fireflies and fog of war](07-compute.md)
8. [Post-processing, Slang and hot reload](08-post-processing.md)
9. [Options menu, settings and window modes](09-options-and-settings.md)
10. [Debugging, testing, Reflex/DLSS and shipping](10-debugging-testing-shipping.md)

Each chapter lists the features it introduces, shows the code from the game, explains the
choices and the options, and ends with exercises.

## Feature map

| Feature | Where |
|---------|-------|
| `App` options, hooks, fixed timestep, interpolation | [1](01-skeleton.md), [3](03-world-and-camera.md) |
| Logical canvas, `ScaleMode`, letterbox | [1](01-skeleton.md), [9](09-options-and-settings.md) |
| `create_texture`, `Texture.update`, `load_texture` | [2](02-textures-and-atlases.md), [4](04-input.md) |
| `Atlas.grid`, named `Atlas`, `Region` | [2](02-textures-and-atlases.md) |
| `sprite_array`, `draw_sprites`, editing records | [3](03-world-and-camera.md) |
| `draw_sprite` (src, flip, rotation, origin, color, filter) | [3](03-world-and-camera.md), [5](05-text-and-ui.md) |
| `Camera`, zoom, pixel snapping, world↔screen | [3](03-world-and-camera.md) |
| `ActionMap`, `Stick`, `default_actions`, `last_device` | [4](04-input.md) |
| Events: text, clipboard, drop, focus, gamepad, scroll | [4](04-input.md) |
| `on_close` | [9](09-options-and-settings.md) |
| Fonts, `preload`, `wrap`, `measure`, alignment | [5](05-text-and-ui.md) |
| Shapes, colours, linear blending | [5](05-text-and-ui.md) |
| `sprite_blend` (ADDITIVE) | [6](06-lighting-and-shadows.md) |
| Render targets, `set_target`, `clear` | [6](06-lighting-and-shadows.md), [7](07-compute.md) |
| `load_shader(defines=)`, `load_effect`, `apply` | [6](06-lighting-and-shadows.md) |
| `Buffer`, `buffer_reference`, frames in flight | [6](06-lighting-and-shadows.md), [7](07-compute.md) |
| Ray queries: geometry, scene, instances, matrices | [6](06-lighting-and-shadows.md), [7](07-compute.md) |
| `create_compute_pipeline`, `dispatch`, `dispatch_for` | [7](07-compute.md) |
| `create_pipeline` with a vertex shader, `draw`, instancing | [7](07-compute.md) |
| Storage textures | [7](07-compute.md) |
| `post_effects`, effect parameters | [8](08-post-processing.md) |
| `pyvkgame.compilers` (Slang), hot reload, `shader_errors` | [8](08-post-processing.md) |
| `debug_group` | [8](08-post-processing.md) |
| `to_dict` / `load_dict`, rebinding, window modes, vsync | [9](09-options-and-settings.md) |
| Diagnostics, `frame_stats`, validation | [10](10-debugging-testing-shipping.md) |
| Input injection, virtual gamepad, `end_frame(capture=True)` | [10](10-debugging-testing-shipping.md) |
| Reflex, DLSS, `motion_camera`, `dlss_reset` | [10](10-debugging-testing-shipping.md) |
