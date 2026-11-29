# 2D drawing

All drawing happens between `renderer.begin_frame()` and `renderer.end_frame()` (inside
`App.render`). Calling a drawing function outside a frame raises `PyVkGameError`.

## The canvas

The game draws into a **canvas** of a fixed size, the *logical size*, which is then scaled
into the window. Your code always works in canvas pixels, whatever the window size or mode.

```python
renderer = pv.Renderer(window, logical_size=(1920, 1080), scale_mode=pv.ScaleMode.FIT,
                       scale_filter=pv.Filter.LINEAR)
renderer.letterbox_color = (0, 0, 0)       # the bars around the canvas
renderer.clear_color = "#141821"           # canvas background, cleared every frame
```

| `scale_mode` | Result | Good for |
|--------------|--------|----------|
| `FIT` (default) | The largest scale that keeps the aspect ratio; bars fill the rest. | Most games. |
| `INTEGER` | Only whole scales (×1, ×2, ×3…), centred. Falls back to `FIT` when the window is smaller than the canvas. | Pixel art without uneven pixels. |
| `STRETCH` | Fills the window, distorting the image. | Rarely: when bars are unacceptable. |
| `DLSS` | Like `FIT`; when the window is larger than the canvas, NVIDIA DLSS upscales it. Acts as `FIT` when DLSS is unavailable. | Rendering below the display resolution ([guide](streamline.md)). |

| `scale_filter` | Result |
|----------------|--------|
| `LINEAR` (default) | Smooth scaling: right for HD art and non-integer scales. |
| `NEAREST` | Hard pixels: right for pixel art with `INTEGER`. |

`logical_size=None` makes the canvas follow the window 1:1 (no scaling). All three
properties can be changed while the game runs (an options menu).

Choosing a logical size: draw at the resolution your art is made for. For pixel art with
32 px tiles, a small canvas (640×360) scaled ×3 by `INTEGER` gives crisp pixels at 1080p; for
HD art, 1920×1080 with `FIT`. A pixel-art game can also use a large canvas and a world
camera with `zoom=2` or `3`, so the UI text stays sharp (that's what the tutorial does).

`renderer.viewport` tells where the canvas sits in the window (framebuffer pixels), and
`renderer.window_to_logical(x, y)` converts a mouse position to canvas pixels.

## Sprites

```python
hero = renderer.load_texture("hero.png")               # or create_texture(numpy_rgba)
renderer.draw_sprite(hero, 100, 200)                   # natural size, top-left at (100, 200)
renderer.draw_sprite(hero, 100, 200, 64, 64)           # resized
renderer.draw_sprite(hero, 100, 200, src=(32, 0, 32, 32))           # part of the texture
renderer.draw_sprite(hero, 100, 200, rotation=0.5, origin=(0.5, 0.5))  # spin around its centre
renderer.draw_sprite(hero, 100, 200, flip_x=True, color=(1, 1, 1, 0.5),  # mirrored, 50 % opaque
                     filter=pv.Filter.NEAREST)
renderer.draw_sprite(water, 0, 0, 640, 360, src=(0, 0, 640, 360), wrap=pv.Wrap.REPEAT)  # tiled
```

Every parameter is described in the [reference](../reference.md#draw_sprite-parameters).
The ones that need explaining:

- **`origin`** is the pivot, in 0..1 of the sprite's size. `(x, y)` is where the pivot goes,
  and rotation turns around it. `(0, 0)` = top-left (default), `(0.5, 0.5)` = centre,
  `(0.5, 1.0)` = feet of a character.
- **`color`** multiplies the texture: `(1, 1, 1)` keeps it as is, `(1, 0.5, 0.5)` reddens it,
  and alpha is the opacity.
- **`filter`** is per sprite: `NEAREST` for pixel art, `LINEAR` for smooth art and anything
  rotated or scaled by non-integer amounts.
- **`wrap`** only matters when `src` (or the UVs) go beyond the texture: `REPEAT` tiles,
  `MIRROR` tiles mirrored, `CLAMP` (default) stretches the edge texels.

### Textures

| Create with | Pixels | Notes |
|-------------|--------|-------|
| `load_texture(path, srgb=True)` | PNG, JPEG, BMP, TGA, GIF (first frame), PSD, HDR, PNM | |
| `create_texture(array, srgb=True)` | `(h, w, 3)` or `(h, w, 4)` uint8 | Procedural art, images from Pillow, video frames. |
| `create_texture(width=w, height=h)` | transparent | Fill it later with `update()`. |
| `create_render_target(w, h)` | drawn by the GPU | [Render targets](#render-targets). |
| `create_storage_texture(w, h, format)` | written by compute shaders | [Shaders guide](shaders-and-effects.md#storage-textures). |

`srgb=True` (default) is right for anything that is a picture. Use `srgb=False` for data
read by shaders (normal maps, noise, lookup tables), so values are not gamma-decoded.

`texture.update(pixels)` replaces all the pixels (same size, RGBA uint8). The upload happens
at the start of the next frame. It suits CPU-generated content (a video, a procedural
effect); for animation frames, prefer an atlas.

### Atlases

An atlas cuts one texture into regions. A `Region` can be drawn like a texture, and
sprites of the same atlas batch together.

```python
tiles = pv.Atlas.grid(renderer.load_texture("tileset.png"), 32)        # 32×32 cells
chars = pv.Atlas.grid(renderer.load_texture("chars.png"), 32, 48, margin=1, spacing=2)
ui = pv.Atlas(renderer.load_texture("ui.png"), {"heart": (0, 0, 16, 16),
                                               "coin": (16, 0, 16, 16)})
renderer.draw_sprite(tiles[42], x, y)               # cell 42 (left to right, top to bottom)
renderer.draw_sprite(ui["heart"], 16, 16, 32, 32)   # named region, drawn at 2×
```

`Atlas.grid` numbers cells like Tiled does (without the tileset's first gid): for a Tiled map,
draw `tiles[gid - firstgid]`.

## Sprite batches from numpy

`draw_sprite` costs a few microseconds of Python per call. For thousands of sprites that
rarely change (tilemap layers, particles, crowds), build a numpy array of `SPRITE_DTYPE` once
and draw it with one call: Python does no per-sprite work.

```python
layer = pv.sprite_array(len(tile_ids), texture=tiles.texture, filter=pv.Filter.NEAREST)
layer["pos"] = positions                 # (n, 2) float32
layer["size"] = 32                       # broadcast to every sprite
layer["uv"] = tiles.uvs(tile_ids)        # (n, 4) from the atlas
renderer.draw_sprites(layer)             # returns n
```

You can change fields between frames (`layer["pos"][:, 1] += 1`), or draw part of an array
(`renderer.draw_sprites(layer[visible_mask])`). Fields: `pos`, `size`, `uv`, `origin`,
`rotation`, `color` (`pv.pack_color(...)`), `texture` (`Texture.index`), `sampler`
(`pv.sprite_sampler(filter, wrap, shape)`), `param`. See the
[reference](../reference.md#sprite-arrays). `shape=1` draws an anti-aliased ellipse filling
the quad, `shape=2` a ring of thickness `param` pixels: thousands of circles in one call.

## Shapes

```python
renderer.draw_rect(x, y, w, h, color)                  # filled
renderer.draw_rect(x, y, w, h, color, thickness=2)     # outline
renderer.draw_line(x1, y1, x2, y2, color, thickness=3)
renderer.draw_circle(cx, cy, r, color)                 # anti-aliased disc
renderer.draw_circle(cx, cy, r, color, thickness=4)    # ring
renderer.draw_ellipse(x, y, w, h, color, thickness=0)  # inscribed in the rectangle
```

Shapes are sprites using the built-in white texture, so they batch with everything else.

## Colours and blending

A colour can be written as:

| Form | Example | Meaning |
|------|---------|---------|
| floats 0–1 | `(1.0, 0.5, 0.2)`, `(1, 0.5, 0.2, 0.8)` | |
| ints 0–255 | `(255, 128, 50)`, `(255, 128, 50, 200)` | Used when at least one value is above 1, so `(1, 1, 1)` is still white. |
| hex string | `"#ff8032"`, `"#ff8032cc"` | |

Colours are **sRGB** (what colour pickers show), but blending happens in **linear light**,
which is physically correct: two lights add up properly and gradients don't darken in the
middle. One consequence surprises people: a nearly opaque dark panel over a bright sprite
shows more of the sprite than you'd expect. 6 % of a bright colour is about 25 % on screen
after sRGB encoding. Make UI panels fully opaque (alpha 1.0), or keep their alpha well
below 0.9 on purpose.

### Blend modes

`renderer.sprite_blend` sets the blend mode of the sprites (and shapes, and text) drawn next:

| `BlendMode` | Result | Use for |
|-------------|--------|---------|
| `ALPHA` (default) | Covers by its alpha. | Everything. |
| `ADDITIVE` | Adds its colour (× alpha). Black is invisible. | Glows, fire, magic, light halos. |
| `MULTIPLY` | Multiplies the target. White is invisible. | Shadows, darkening overlays, stained glass. |
| `PREMULTIPLIED` | Like `ALPHA` for colours already multiplied by alpha. | Images exported premultiplied. |
| `NONE` | Overwrites, alpha included. | Copying into a render target. |

```python
renderer.sprite_blend = pv.BlendMode.ADDITIVE
renderer.draw_sprite(glow, x - 32, y - 32, 64, 64, color=(1.0, 0.6, 0.2, 0.5))
renderer.sprite_blend = pv.BlendMode.ALPHA
```

## Draw order and batching

Sprites are drawn in **submission order**: there is no depth buffer. Draw the background
first, and sort moving objects by their feet (`y`) so the lower ones are drawn last:

```python
for entity in sorted(entities, key=lambda e: e.y):
    renderer.draw_sprite(entity.image, entity.x, entity.y)
```

Consecutive sprites become **one instanced draw call**, whatever their textures (textures are
bindless). A batch is only split when the camera, the blend mode or the target changes, or
by a custom `draw()`, `apply()` or `dispatch()`. The 1080p bench draws 6,000+ sprites in 2
draw calls; `renderer.frame_stats` shows the counts of the last frame.

## Camera

```python
cam = pv.Camera(x=0, y=0, zoom=2.0, rotation=0.0)
renderer.camera = cam            # applies to the sprites drawn next
... draw the world ...
renderer.camera = None           # back to screen coordinates for the UI
```

- `(x, y)` is the world point shown at the top-left of the target at zoom 1.
- `zoom` and `rotation` apply around the **centre of the target**.
- To centre the view on a point `p`, whatever the zoom:
  `cam.x, cam.y = p[0] - W / 2, p[1] - H / 2` (W, H: target size).
- World → screen: `screen = (world - (cam.x, cam.y) - centre) * zoom + centre` (rotation
  aside). Use it to place UI over world objects.
- For pixel art, snap the camera to whole screen pixels to avoid shimmering:
  `cam.x = round(cam.x * zoom) / zoom`.
- The camera is reset to `None` at every `begin_frame()`. Set it again after `set_target()`
  if the next target needs it.

## Text

```python
font = renderer.load_font("fonts/Alkya.ttf", 32)        # TTF, OTF... at 32 px
font = renderer.font_from_bytes(data, 32)               # from memory (archives, packages)
w, h = renderer.draw_text(font, "Héritage d'Alkya", x, y, color="#f5f0e6")
renderer.draw_text(font, long_text, x, y, max_width=800)                # wraps
renderer.draw_text(font, title, 0, 100, max_width=1920, align=pv.TextAlign.CENTER)
renderer.draw_text(font, lines, x, y, line_spacing=1.3)                 # more space
```

- `(x, y)` is the top-left of the text box. `\n` starts a new line.
- `max_width > 0` wraps lines at that width (words stay whole when possible) and defines the
  box that `align` works in: `CENTER` centres each line in `[x, x + max_width]`, `RIGHT`
  aligns lines to `x + max_width`. To right-align text ending at `right`, pass
  `x = right - max_width`.
- `draw_text` returns the box size `(w, h)`; `font.measure(text, max_width, line_spacing)`
  computes it without drawing (to size a panel first), and `font.wrap(text, max_width)`
  returns the lines.
- `font.line_height`, `font.ascender`, `font.descender` give the metrics.

Glyphs are rasterised by FreeType the first time they are drawn, then cached in an atlas
texture (growing up to 4096²), with kerning and any Unicode character the font has. Text
is made of sprites, so it batches with the rest. Two tips:

- Call `font.preload("ABC…éè…")` at load time for the characters you will use: the first use
  of a glyph otherwise costs a little time, and if the atlas has to grow mid-frame, text
  drawn earlier in that frame can show the old atlas for one frame.
- Load one `Font` per size. Scaling text with a camera zoom blurs it; draw UI text with
  `camera = None` at its real size.

A typewriter effect: wrap the whole text first, then reveal characters line by line.
Wrapping a growing string would make words jump to the next line while they type (see
`Dialog` in [`examples/ember_crypt/ui.py`](../../examples/ember_crypt/ui.py)).

## Render targets

A render target is a texture you can draw into, then draw like any texture: minimaps,
mirrors, UI rendered once, a scene that an effect will process.

```python
minimap = renderer.create_render_target(256, 256)

# inside a frame:
renderer.set_target(minimap)
renderer.clear((0, 0, 0, 0))         # targets keep their content between frames
... draw the map small ...
renderer.set_target(None)            # back to the canvas
renderer.draw_sprite(minimap, 1640, 24)
```

- A target **keeps its content** until you clear or redraw it: draw static things once.
- Every target, and the canvas, is RGBA8 sRGB, so any pipeline can draw into any target.
- Layout transitions and barriers between passes are automatic. Drawing a target into
  itself raises an error.
- `set_target()` keeps the current camera and blend mode. Setting the camera explicitly
  after each `set_target()` makes the code easier to follow.
- Only render targets can be targets: passing another texture raises `PyVkGameError`.

## State that persists, state that resets

| State | Reset at `begin_frame()`? |
|-------|---------------------------|
| `renderer.camera` | Yes, to `None`. |
| current target | Yes, to the canvas. |
| `renderer.sprite_blend` | **No**: it stays until you change it. Set it back to `ALPHA` after an additive pass. |
| `clear_color`, `letterbox_color`, `scale_mode`, `post_effects`, `vsync` | No (settings). |
