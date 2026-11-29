"""The crypt: map layout, tile layers as numpy sprite batches, collisions and occluders."""

from __future__ import annotations

from dataclasses import dataclass, field

import numpy as np
from art import DOOR, EXIT, FLOOR_A, FLOOR_B, FLOOR_CRACKED, RUNE, TILE, WALL, WALL_FACE

import pyvkgame as pv

# '#' wall · '.' floor · 'P' player start · 'C' ember crystal · 'S' spirit · 'T' torch
# (a wall tile holding a torch) · 'D' door (opens once 3 crystals are found) · 'E' exit
# · '*' glowing rune on the floor
# fmt: off
MAP = [
    "################################################",
    "#..............#.......T.........#.............#",
    "#..P...........#.................#......C......#",
    "#..............#.....#######.....#.............#",
    "#......*.......#.....#.....#.....T.............#",
    "#..............T.....#..C..#.....#....######...#",
    "#..............#.....#.....#.....#....#....#...#",
    "#######..#######.....###.###.....#....#.*..#...#",
    "#..............................................#",
    "#..............................................#",
    "#....S..............*..........................#",
    "#..............................................#",
    "########T#####..########T#######..######T#######",
    "#............#..#..............#..#............#",
    "#............#..#..............#..#............#",
    "#...C........#..#.....####.....#..#.......C....#",
    "#............#..#.....#..#.....#..#............#",
    "#......*.....#..T.....#..#.....T..#............#",
    "#............#..#..............#..#......*.....#",
    "#............#..#..............#..#............#",
    "######..######..######..########..#####..#######",
    "#..............................................#",
    "#..............................................#",
    "#.....*...........................*............#",
    "#..............................................#",
    "################DD##############################",
    "#..............................................#",
    "#....T.........C..........T...........E........#",
    "#..............................................#",
    "################################################",
]
# fmt: on

SOLID = set("#TD")  # D is solid until the door opens


@dataclass
class World:
    width: int
    height: int
    grid: list[list[str]]
    player_start: tuple[float, float] = (0.0, 0.0)
    spirit: tuple[float, float] = (0.0, 0.0)
    exit: tuple[float, float] = (0.0, 0.0)
    crystals: list[tuple[float, float]] = field(default_factory=list)
    torches: list[tuple[float, float]] = field(default_factory=list)
    runes: list[tuple[float, float]] = field(default_factory=list)
    door_tiles: list[tuple[int, int]] = field(default_factory=list)
    door_open: bool = False

    @property
    def pixel_size(self) -> tuple[int, int]:
        return self.width * TILE, self.height * TILE

    # ---- collisions ---------------------------------------------------------------
    def solid(self, tx: int, ty: int) -> bool:
        if not (0 <= tx < self.width and 0 <= ty < self.height):
            return True
        cell = self.grid[ty][tx]
        if cell == "D":
            return not self.door_open
        return cell in SOLID

    def blocked(self, x: float, y: float, half: float) -> bool:
        """True when the square of half-size ``half`` centred on (x, y) touches a wall."""
        x0, x1 = int((x - half) // TILE), int((x + half) // TILE)
        y0, y1 = int((y - half) // TILE), int((y + half) // TILE)
        return any(self.solid(tx, ty) for ty in range(y0, y1 + 1) for tx in range(x0, x1 + 1))

    # ---- occluders for ray queries --------------------------------------------------
    def is_face(self, tx: int, ty: int) -> bool:
        """A wall tile whose front face is visible (open floor below it)."""
        return ty + 1 < self.height and self.grid[ty + 1][tx] not in "#T"

    def wall_rects(self) -> list[tuple[int, int, int, int]]:
        """Occluder rectangles, merged into horizontal runs (fewer triangles).

        A wall top is a full tile. A wall face only blocks light with a thin strip along
        its top edge, so the face itself is lit by the room in front of it.
        """
        rects = []
        for ty, row in enumerate(self.grid):
            tx = 0
            while tx < self.width:
                if row[tx] not in "#T":
                    tx += 1
                    continue
                face = self.is_face(tx, ty)
                start = tx
                while tx < self.width and row[tx] in "#T" and self.is_face(tx, ty) == face:
                    tx += 1
                height = 10 if face else TILE
                rects.append((start * TILE, ty * TILE, (tx - start) * TILE, height))
        return rects

    def door_rect(self) -> tuple[int, int, int, int]:
        xs = [tx for tx, _ in self.door_tiles]
        ty = self.door_tiles[0][1]
        return min(xs) * TILE, ty * TILE, (max(xs) - min(xs) + 1) * TILE, TILE


def load_world() -> World:
    grid = [list(row) for row in MAP]
    world = World(len(grid[0]), len(grid), grid)
    for ty, row in enumerate(grid):
        for tx, cell in enumerate(row):
            centre = ((tx + 0.5) * TILE, (ty + 0.5) * TILE)
            if cell == "P":
                world.player_start = centre
            elif cell == "S":
                world.spirit = centre
            elif cell == "C":
                world.crystals.append(centre)
            elif cell == "T":
                # The flame hangs on the side of the wall that faces open floor (a light
                # inside a wall would be hidden by that wall's own ray-query geometry).
                for dx, dy in ((0, 1), (1, 0), (-1, 0), (0, -1)):
                    nx, ny = tx + dx, ty + dy
                    if 0 <= ny < len(grid) and 0 <= nx < len(row) and grid[ny][nx] not in "#TD":
                        world.torches.append(
                            (centre[0] + dx * TILE * 0.65, centre[1] + dy * TILE * 0.65)
                        )
                        break
            elif cell == "E":
                world.exit = centre
            elif cell == "*":
                world.runes.append(centre)
            elif cell == "D":
                world.door_tiles.append((tx, ty))
    return world


def build_layers(world: World, tiles: pv.Atlas) -> tuple[np.ndarray, np.ndarray]:
    """Turn the map into two SPRITE_DTYPE arrays: the ground and the door.

    Built once: drawing a whole layer is then a single ``renderer.draw_sprites(array)``
    call, with no per-tile Python work.
    """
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
            elif cell == "E":
                ids.append(EXIT)
            elif cell == "*":
                ids.append(RUNE)
            else:
                ids.append((FLOOR_A, FLOOR_B, FLOOR_CRACKED)[(tx * 7 + ty * 13) % 11 % 3])
            positions.append(pos)

    def layer(tile_ids: list[int], pos: list[tuple[int, int]]) -> np.ndarray:
        sprites = pv.sprite_array(len(tile_ids), texture=tiles.texture, filter=pv.Filter.NEAREST)
        sprites["pos"] = np.asarray(pos, np.float32)
        sprites["size"] = TILE
        sprites["uv"] = tiles.uvs(tile_ids)
        return sprites

    return layer(ids, positions), layer(door_ids, door_positions)
