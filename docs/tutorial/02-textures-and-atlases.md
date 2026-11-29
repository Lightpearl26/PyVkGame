# 2. Textures, atlases and procedural art

**Introduces:** `create_texture` from numpy, `load_texture`, sRGB vs data textures,
`Atlas.grid`, named `Atlas` regions, `Region`, `Texture.update`.

## Where the pixels come from

A real game loads image files:

```python
hero = renderer.load_texture("assets/hero.png")             # PNG, JPEG, BMP, TGA, GIF, PSD, HDR, PNM
normal_map = renderer.load_texture("assets/hero_n.png", srgb=False)  # data, not a picture
```

To ship without any image file, Ember Crypt draws its art with numpy
([`art.py`](../../examples/ember_crypt/art.py)). Every function returns a
`(height, width, 4)` `uint8` RGBA array, which is exactly what `create_texture` takes:

```python
def _noise_tile(base, spread: int) -> np.ndarray:
    tile = _canvas(TILE, TILE)
    jitter = _RNG.integers(-spread, spread + 1, (TILE, TILE, 1))
    tile[..., :3] = np.clip(np.array(base[:3]) + jitter, 0, 255)
    tile[..., 3] = 255
    return tile


def make_tileset() -> np.ndarray:
    """An 8 × 1 strip of 32 × 32 tiles: floors, walls, exit, door and a glowing rune."""
    tiles = []
    floor_a = _noise_tile((78, 72, 82), 6)
    floor_a[[0, 15], :, :3] = (58, 54, 62)  # slab joints
    ...
    return np.concatenate(tiles, axis=1)
```

| `create_texture` input | Result |
|------------------------|--------|
| `(h, w, 4)` uint8 | RGBA texture. |
| `(h, w, 3)` uint8 | RGB, alpha set to opaque. |
| `width=, height=` without pixels | A transparent texture, to fill with `update()`. |
| `srgb=True` (default) | The values are sRGB colours (what an image editor shows). |
| `srgb=False` | Raw data, read as is by shaders (noise, normal maps, lookup tables). |

## Loading everything in `setup()`

```python
        # Textures. A real game would load_texture("tiles.png"); see art.py.
        self.tiles = pv.Atlas.grid(r.create_texture(art.make_tileset()), art.TILE)
        self.hero = pv.Atlas.grid(r.create_texture(art.make_hero()), art.TILE)
        self.crystal = r.create_texture(art.make_crystal())
        self.spirit_tex = r.create_texture(art.make_spirit())
        self.glow = r.create_texture(art.make_glow())
        self.ui = pv.Atlas(r.create_texture(art.make_ui()),
                           {"crystal": (0, 0, 16, 16), "empty": (16, 0, 16, 16),
                            "arrow": (32, 4, 12, 8)})
        self.flame_frames = art.make_flame_frames()
        self.flame = r.create_texture(self.flame_frames[0])
```

Textures are created once, at load time. Creating them is cheap (the upload is recorded at
the start of the next frame), but doing it during play wastes memory and time.

## Atlases

### A grid: tilesets and spritesheets

`Atlas.grid(texture, tile_width, tile_height=None, *, margin=0, spacing=0)` cuts a texture
into equal cells, numbered left to right then top to bottom:

```
tileset (256×32):   [0 FLOOR_A][1 FLOOR_B][2 CRACKED][3 WALL][4 WALL_FACE][5 EXIT][6 DOOR][7 RUNE]

hero (96×96):       [0 down idle][1 down step][2 down step]     row 0: facing down
                    [3 side idle][4 side step][5 side step]     row 1: facing left
                    [6 up idle  ][7 up step  ][8 up step  ]     row 2: facing up
```

`self.tiles[art.WALL]` is a `Region`: a texture plus a rectangle. Draw it like a texture:

```python
renderer.draw_sprite(self.tiles[art.WALL], x, y)        # natural size: 32×32
renderer.draw_sprite(self.hero[row * 3 + frame], x, y, flip_x=True)
```

The hero sheet only faces left: `flip_x=True` mirrors it for the right, which saves a row.

If your sheet has a border or gaps between cells (common with exported tilesets), pass
`margin` (pixels around the sheet) and `spacing` (pixels between cells). For a Tiled
tileset, region `i` is tile `gid - firstgid`.

### Named regions: UI icons

Odd-sized pieces are easier to name. `Atlas(texture, {name: (x, y, w, h)})`:

```python
self.ui = pv.Atlas(ui_texture, {"crystal": (0, 0, 16, 16), "empty": (16, 0, 16, 16),
                                "arrow": (32, 4, 12, 8)})
renderer.draw_sprite(self.ui["crystal"], 28, 44, 24, 24, filter=pv.Filter.NEAREST)
```

`atlas.add(name, rect)` adds a region later; `atlas.names()` lists them.

### Why one texture for many images?

Sprites batch into one draw call whatever their textures (PyVkGame uses a bindless texture
array), so atlases aren't needed for speed. They are still worth it: one file to load, one
GPU allocation, and `atlas.uvs(indices)` turns a whole array of tile ids into UV rectangles
for numpy batches (chapter 3).

## CPU-animated textures: `Texture.update`

The torch flames are 8 frames computed by numpy. Instead of an atlas, the game uploads the
current frame into one small texture every frame (in `render`):

```python
        # Torch flames: CPU-made pixels, re-uploaded with the next frame.
        self.flame.update(self.flame_frames[int(t * 12) % len(self.flame_frames)])
```

`update(pixels)` takes an RGBA array (4 channels) of the **same size**, copies it to staging memory at once,
and the GPU copy happens at the start of the next frame. It is meant for pixels produced on
the CPU each frame: a video, an emulator screen, a procedural texture. For animation frames
known in advance, an atlas is cheaper: no upload at all, just a different region.

## Textures you don't create

| Texture | Index | Use |
|---------|-------|-----|
| `pv.WHITE_TEXTURE` | 0 | A 1×1 white texel: untextured sprites and shapes use it. |
| `pv.MISSING_TEXTURE` | 1 | A checkerboard, used where a texture is missing. |

`texture.index` is the texture's position in the bindless array: the number shaders receive.

## Try it

- Replace `art.make_hero()` with `renderer.load_texture("my_hero.png")`, a 96×96 sheet laid
  out like the table above.
- Drop a PNG onto the game window: chapter 4 shows the event that turns it into the spirit's
  portrait.
- Change the colours in `make_tileset()`; restart to see them (textures don't hot reload,
  only shaders do).
