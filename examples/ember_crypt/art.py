"""Procedural pixel art, generated with numpy so the tutorial needs no image files.

Every function returns a (height, width, 4) uint8 RGBA array, which is exactly what
``Renderer.create_texture`` takes. A real game would call ``renderer.load_texture("x.png")``
instead (PNG, JPEG, BMP, TGA, GIF, PSD, HDR and PNM are supported).
"""

from __future__ import annotations

import numpy as np

TILE = 32  # tile size in texels (and in world units)

# Tile indices in the tileset produced by make_tileset() (Atlas.grid numbering: left to
# right, then top to bottom).
FLOOR_A, FLOOR_B, FLOOR_CRACKED, WALL, WALL_FACE, EXIT, DOOR, RUNE = range(8)

_RNG = np.random.default_rng(7)


def _canvas(width: int, height: int) -> np.ndarray:
    return np.zeros((height, width, 4), np.uint8)


def _grid(height: int, width: int) -> tuple[np.ndarray, np.ndarray]:
    yy, xx = np.mgrid[0:height, 0:width].astype(np.float32)
    return yy, xx


def _disc(img: np.ndarray, cx: float, cy: float, r: float, color) -> None:
    yy, xx = _grid(*img.shape[:2])
    img[(xx + 0.5 - cx) ** 2 + (yy + 0.5 - cy) ** 2 <= r * r] = color


def _rect(img: np.ndarray, x: int, y: int, w: int, h: int, color) -> None:
    img[y : y + h, x : x + w] = color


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
    floor_a[:, [0, 16], :3] = (58, 54, 62)
    tiles.append(floor_a)

    floor_b = _noise_tile((72, 68, 78), 8)
    floor_b[[0, 31], :, :3] = (56, 52, 60)
    tiles.append(floor_b)

    cracked = floor_a.copy()
    for i in range(14):  # a diagonal crack
        cracked[6 + i, 8 + i + (i % 3), :3] = (40, 36, 44)
    tiles.append(cracked)

    wall = _noise_tile((70, 64, 86), 5)  # top of a wall, seen from above
    wall[:2, :, :3] = (96, 90, 112)
    tiles.append(wall)

    face = _noise_tile((96, 84, 92), 6)  # the visible front face of a wall
    for row in (0, 10, 21):
        face[row : row + 2, :, :3] = (62, 54, 62)
    for row, offset in ((0, 0), (10, 8), (21, 0)):
        for x in range(offset, TILE, 16):
            face[row : row + 11, x, :3] = (62, 54, 62)
    tiles.append(face)

    exit_tile = _noise_tile((30, 26, 34), 3)  # stairs going down
    for step in range(5):
        shade = 110 - step * 18
        exit_tile[4 + step * 5 : 8 + step * 5, 4:28, :3] = (shade, shade - 6, shade + 10)
    tiles.append(exit_tile)

    door = _noise_tile((92, 70, 46), 6)  # a heavy stone-and-wood door
    door[:, [0, 1, 30, 31], :3] = (50, 40, 30)
    door[[0, 1, 15, 16, 30, 31], :, :3] = (50, 40, 30)
    tiles.append(door)

    rune = floor_b.copy()  # floor with a carved rune (lit by the shader)
    yy, xx = _grid(TILE, TILE)
    ring = np.abs(np.hypot(xx - 15.5, yy - 15.5) - 10) < 1.2
    rune[ring, :3] = (120, 200, 255)
    rune[14:18, 6:26, :3] = (120, 200, 255)
    tiles.append(rune)

    return np.concatenate(tiles, axis=1)


def make_hero() -> np.ndarray:
    """A 3 × 3 spritesheet of 32 × 32 frames: rows = down, side (facing left), up."""
    sheet = _canvas(TILE * 3, TILE * 3)
    cloak, skin, hair, boots = (
        (60, 90, 170, 255),
        (240, 200, 160, 255),
        (90, 50, 30, 255),
        (
            40,
            30,
            30,
            255,
        ),
    )
    for row, facing in enumerate(("down", "side", "up")):
        for frame in range(3):
            img = _canvas(TILE, TILE)
            step = (0, -2, 2)[frame]  # legs move on frames 1 and 2
            _rect(img, 11 + step, 25, 4, 5, boots)
            _rect(img, 17 - step, 25, 4, 5, boots)
            _rect(img, 9, 14, 14, 12, cloak)  # body
            _disc(img, 16, 10, 7, skin)  # head
            if facing == "up":
                _disc(img, 16, 9, 7, hair)
            elif facing == "down":
                _rect(img, 9, 3, 14, 4, hair)
                _rect(img, 12, 10, 2, 2, (20, 20, 30, 255))  # eyes
                _rect(img, 18, 10, 2, 2, (20, 20, 30, 255))
            else:  # side, facing left
                _rect(img, 12, 3, 12, 4, hair)
                _rect(img, 18, 5, 6, 8, hair)
                _rect(img, 11, 10, 2, 2, (20, 20, 30, 255))
            sheet[row * TILE : (row + 1) * TILE, frame * TILE : (frame + 1) * TILE] = img
    return sheet


def make_crystal() -> np.ndarray:
    """A 16 × 24 ember crystal (a glowing diamond)."""
    img = _canvas(16, 24)
    yy, xx = _grid(24, 16)
    inside = np.abs(xx - 7.5) / 8 + np.abs(yy - 11.5) / 12 <= 1.0
    light = np.clip(1.2 - (xx + yy) / 30, 0.5, 1.0)[..., None]
    img[inside, :3] = (np.array([255, 140, 60]) * light[inside]).astype(np.uint8)
    img[inside, 3] = 255
    img[(np.abs(xx - 5) < 1.5) & (np.abs(yy - 8) < 3) & inside] = (255, 230, 190, 255)
    return img


def make_spirit() -> np.ndarray:
    """A 32 × 40 friendly ghost: drawn with a translucent tint in the game."""
    img = _canvas(32, 40)
    _disc(img, 16, 14, 12, (190, 225, 255, 255))
    _rect(img, 4, 14, 24, 18, (190, 225, 255, 255))
    for i, x in enumerate(range(4, 28, 6)):  # wavy hem
        _disc(img, x + 3, 32 + (i % 2) * 2, 3, (190, 225, 255, 255))
    _rect(img, 11, 12, 3, 5, (30, 40, 70, 255))
    _rect(img, 18, 12, 3, 5, (30, 40, 70, 255))
    return img


def make_glow(size: int = 64) -> np.ndarray:
    """A soft white radial gradient, tinted and drawn additively for glows."""
    yy, xx = _grid(size, size)
    d = np.hypot(xx + 0.5 - size / 2, yy + 0.5 - size / 2) / (size / 2)
    img = _canvas(size, size)
    img[..., :3] = 255
    img[..., 3] = (np.clip(1.0 - d, 0.0, 1.0) ** 2 * 255).astype(np.uint8)
    return img


def make_ui() -> np.ndarray:
    """A 48 × 16 strip of UI icons, split into a named Atlas by the game."""
    img = _canvas(48, 16)
    crystal = make_crystal()[4:20, :, :]  # 16 × 16 crop
    img[:, 0:16] = crystal
    empty = crystal.copy()
    empty[empty[..., 3] > 0] = (70, 60, 70, 255)
    img[:, 16:32] = empty
    for x in range(8):  # a menu arrow pointing right
        img[8 - (7 - x) // 2 - 1 : 8 + (7 - x) // 2 + 1, 36 + x] = (255, 220, 150, 255)
    return img


def make_flame_frames(count: int = 8) -> list[np.ndarray]:
    """CPU-animated 16 × 16 torch flames, uploaded with Texture.update() in turn."""
    frames = []
    yy, xx = _grid(16, 16)
    for i in range(count):
        phase = i / count * 2 * np.pi
        sway = np.sin(phase + yy / 4) * 1.5 * (1 - yy / 16)
        width = 5.5 * (yy / 16) ** 0.7 + 0.5
        inside = np.abs(xx - 7.5 - sway) < width
        heat = np.clip(yy / 16 + 0.2 * np.sin(phase * 2), 0, 1)
        img = _canvas(16, 16)
        img[inside, 0] = 255
        img[inside, 1] = (90 + 150 * heat[inside]).astype(np.uint8)
        img[inside, 2] = (30 + 80 * heat[inside] ** 3).astype(np.uint8)
        img[inside, 3] = 255
        frames.append(img)
    return frames
