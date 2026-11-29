# 3. The world: tile layers, camera, sorting and collisions

**Introduces:** `sprite_array` and `draw_sprites`, `Atlas.uvs`, editing sprite records in
place, `Camera` (scroll, zoom, pixel snapping), world↔screen conversion, `draw_sprite`
options, sorting by y, interpolation with `alpha`, tile collisions.

## The map

The crypt is a list of strings in [`world.py`](../../examples/ember_crypt/world.py), 48×30
tiles of 32 px (a 1536×960 world):

```python
# '#' wall · '.' floor · 'P' player start · 'C' ember crystal · 'S' spirit · 'T' torch
# (a wall tile holding a torch) · 'D' door (opens once 3 crystals are found) · 'E' exit
# · '*' glowing rune on the floor
MAP = [
    "################################################",
    "#..............#.......T.........#.............#",
    "#..P...........#.................#......C......#",
    ...
]
```

`load_world()` reads it into a `World` dataclass: the grid, the player start, the crystals,
torches, runes, door tiles and exit, all in **world pixels** (tile centre =
`(tx + 0.5) * 32`). A real game would load a Tiled map here; nothing else would change.

## A whole tile layer in one call

Drawing 1,440 tiles with `draw_sprite` would cost 1,440 Python calls per frame. Instead,
`build_layers()` builds a numpy array of sprite records **once**:

```python
def build_layers(world: World, tiles: pv.Atlas) -> tuple[np.ndarray, np.ndarray]:
    ids, positions = [], []
    door_ids, door_positions = [], []
    for ty, row in enumerate(world.grid):
        for tx, cell in enumerate(row):
            pos = (tx * TILE, ty * TILE)
            if cell in "#T":
                ids.append(WALL_FACE if world.is_face(tx, ty) else WALL)
            elif cell == "D":
                ids.append(FLOOR_B)
                door_ids.append(DOOR)
                door_positions.append(pos)
            ...
            positions.append(pos)

    def layer(tile_ids: list[int], pos: list[tuple[int, int]]) -> np.ndarray:
        sprites = pv.sprite_array(len(tile_ids), texture=tiles.texture, filter=pv.Filter.NEAREST)
        sprites["pos"] = np.asarray(pos, np.float32)
        sprites["size"] = TILE
        sprites["uv"] = tiles.uvs(tile_ids)
        return sprites

    return layer(ids, positions), layer(door_ids, door_positions)
```

- `pv.sprite_array(n, texture=..., color=..., filter=..., wrap=...)` allocates `n` records
  of `SPRITE_DTYPE` (64 bytes each, the exact layout the GPU reads) with full UVs, no
  rotation and the given defaults.
- Each field is a numpy column: `pos` `(n, 2)`, `size` `(n, 2)` (a scalar broadcasts),
  `uv` `(n, 4)`, `origin`, `rotation`, `color`, `texture`, `sampler`, `param`.
- `tiles.uvs(ids)` converts an array of tile indices to UV rectangles in one vectorised step.

Then, every frame:

```python
        r.draw_sprites(self.ground)  # ~1,400 tiles in one call
```

`draw_sprites` copies the array into the frame's sprite buffer: no Python loop at all.

### Animating records in place: the sinking door

Records are plain numpy data: change them and the next `draw_sprites` shows the change.
When the door opens, it sinks into the floor by shrinking its height and its UVs together:

```python
    def set_door(self, k: float) -> None:
        """The door sinks into the floor: edit its sprites' numpy records in place."""
        base = self.door_base                      # a copy of the closed door's records
        self.door_layer["pos"][:, 1] = base["pos"][:, 1] + art.TILE * k
        self.door_layer["size"][:, 1] = art.TILE * (1 - k)
        v0, v1 = base["uv"][:, 1], base["uv"][:, 3]
        self.door_layer["uv"][:, 3] = v0 + (v1 - v0) * (1 - k)
        self.lighting.set_door(k)                  # the shadow-casting part: chapter 6
        ...
```

With `k` from 0 to 1, the top moves down by `k` tiles and only the top `1 - k` of the
texture is shown, so the door seems to slide into the ground.

## The camera

```python
        self.camera = pv.Camera(zoom=2.0)
```

A `Camera(x, y, zoom, rotation)` transforms the sprites drawn while it is set:

- `(x, y)`: the world point at the top-left of the target at zoom 1 (scrolling);
- `zoom` and `rotation`: applied around the **centre of the target**.

The exact formula, which the game reuses for its shaders, is:

```
screen = (world - (camera.x, camera.y) - centre) * zoom + centre      (rotation aside)
```

Centring the view on the player is therefore `camera = player - centre`, whatever the zoom:

```python
        cam = self.camera
        zoom = cam.zoom
        # Centre the camera on the player, snapped to whole screen pixels (no shimmer).
        cam.x = round((px - CANVAS[0] / 2) * zoom) / zoom
        cam.y = round((py - CANVAS[1] / 2) * zoom) / zoom
```

**Pixel snapping.** At zoom 2, one world pixel is two screen pixels. If the camera stops at
a fraction of a screen pixel, `NEAREST`-filtered tiles shift by one pixel from frame to
frame and the floor shimmers. Rounding `x * zoom` to an integer keeps every texel on whole
screen pixels.

The mouse wheel changes the zoom (an event, chapter 4):

```python
        if t == EventType.SCROLL and self.state == "play":
            self.camera.zoom = min(3.0, max(1.0, self.camera.zoom + event.dy * 0.25))
```

The camera applies to what is drawn while it is set. The world is drawn with it, and the
UI after `r.camera = None`, in plain canvas coordinates.

### World → screen, for UI over the world

The "[E] Talk" prompt floats over the spirit. It's UI (drawn without the camera, so the
text isn't magnified), placed with the same formula:

```python
    def world_to_screen(self, x: float, y: float) -> tuple[float, float]:
        """The sprite camera's transform: screen = (world - camera - centre) * zoom + centre."""
        c = self.camera
        cx, cy = CANVAS[0] / 2, CANVAS[1] / 2
        return (x - c.x - cx) * c.zoom + cx, (y - c.y - cy) * c.zoom + cy
```

## Drawing the entities

```python
    def draw_scene(self, px: float, py: float, t: float) -> None:
        """World sprites into the scene render target (the lighting reads it)."""
        r = self.renderer
        r.set_target(self.scene_target)            # chapter 6
        r.clear((0, 0, 0, 1))
        r.camera = self.camera
        r.draw_sprites(self.ground)
        if self.door < 1.0:
            r.draw_sprites(self.door_layer)
        # Sprites are drawn in submission order: sort them by their feet (y) so that
        # whoever stands lower on screen is drawn last, in front.
        sprites: list[tuple[float, pv.Texture | pv.Region, float, float, dict]] = []
        for i, crystal in enumerate(self.crystals):
            if not crystal.taken:
                cx, cy = crystal.pos
                bob = math.sin(t * 2.5 + i) * 3
                sprites.append((cy, self.crystal, cx - 8, cy - 22 + bob, {}))
        sx, sy = self.world.spirit
        ghost = {"color": (1, 1, 1, 0.75)}  # 25 % transparent
        sprites.append((sy, self.spirit_tex, sx - 16, sy - 34 + math.sin(t * 1.7) * 4, ghost))
        if self.state != "title":
            row = ("down", "side", "up").index(self.facing)
            frame = (0, 1, 0, 2)[int(self.walk) % 4] if self.walk else 0
            # The sheet only faces left: flip_x mirrors it for "right".
            hero = {"flip_x": self.flip}
            sprites.append((py, self.hero[row * 3 + frame], px - 16, py - 26, hero))
        for _, image, x, y, options in sorted(sprites, key=lambda s: s[0]):
            r.draw_sprite(image, x, y, filter=Filter.NEAREST, **options)
        r.camera = None
        r.set_target(None)  # back to the canvas
```

- **Draw order is submission order.** There is no depth buffer: the ground goes first,
  then entities sorted by the y of their feet, so the hero walking below the spirit covers it.
- **Positions** are the sprite's top-left (`origin=(0, 0)`, the default): `px - 16, py - 26`
  puts the 32×32 hero's feet near `(px, py)`. With `origin=(0.5, 1.0)` you could pass the
  feet directly.
- **`color=(1, 1, 1, 0.75)`** keeps the spirit's colours and makes it 25 % transparent.
- **`filter=NEAREST`** keeps pixel art crisp under the ×2 zoom.
- **Walk cycle:** `(0, 1, 0, 2)` alternates idle, left step, idle, right step.

All these sprites, and the 1,440 tiles, end up in **one** instanced draw call: textures don't
split batches. `renderer.frame_stats` (F3 in game) shows the count.

## Movement, collisions and interpolation

The player moves in `update_play`, at a fixed 60 Hz:

```python
        dx, dy = a.vector("left", "right", "up", "down")  # analog on sticks, length ≤ 1
        speed = PLAYER_SPEED * (1.7 if a.held("run") else 1.0)
        x, y = self.player
        if not self.world.blocked(x + dx * speed * dt, y, 9):  # one axis at a time: slide
            x += dx * speed * dt
        if not self.world.blocked(x, y + dy * speed * dt, 9):
            y += dy * speed * dt
        self.player = [x, y]
```

`World.blocked(x, y, half)` tests the tiles under a square of half-size 9 px around the
feet. Testing x and y separately lets the player slide along a wall instead of sticking to
it when moving diagonally.

`update()` remembers the position before moving (`self.previous`), and `render(alpha)`
interpolates:

```python
        # Interpolate between the last two fixed updates for smooth motion at any FPS.
        px = self.previous[0] + (self.player[0] - self.previous[0]) * alpha
        py = self.previous[1] + (self.player[1] - self.previous[1]) * alpha
```

On a 144 Hz display, the 60 Hz simulation would otherwise show each position for 2 or 3
frames unevenly: a visible judder. With `alpha`, every displayed frame shows the exact
position at its own time.

## Try it

- Set `self.camera = pv.Camera(zoom=1.0)`: you see the whole width of the map.
- Give the camera a slight `rotation` (0.05) during the victory screen.
- Remove the `sorted(...)` and walk around the spirit: the hero is drawn under it.
- Remove the interpolation (use `self.player` directly) and run with `fixed_dt = 1/20`.
- Add a second layer for decorations (`build_layers` returns arrays; draw them after the
  ground and before the entities).
