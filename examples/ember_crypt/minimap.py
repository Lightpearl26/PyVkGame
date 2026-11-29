"""Minimap: a render target drawn once, plus a fog-of-war storage texture written by compute."""

from __future__ import annotations

from pathlib import Path

from art import TILE
from world import World

import pyvkgame as pv

SHADERS = Path(__file__).parent / "shaders"
CELL = 4  # minimap pixels per tile


class Minimap:
    def __init__(self, renderer: pv.Renderer, world: World, scene: pv.RayScene | None):
        self.renderer = renderer
        self.world = world
        self.scene = scene
        self.size = (world.width * CELL, world.height * CELL)

        # A render target keeps its pixels between frames: draw the map once, reuse it.
        self.map = renderer.create_render_target(*self.size)
        self.dirty = True

        # One fog texel per tile. RGBA8 (not sRGB): it holds data, not a picture.
        self.fog = renderer.create_storage_texture(world.width, world.height,
                                                   pv.TextureFormat.RGBA8)  # fmt: skip
        defines = {"USE_RAY_QUERY": "1"} if scene is not None else {}
        shader = renderer.load_shader(SHADERS / "fog.comp", defines=defines)
        self.reveal = renderer.create_compute_pipeline(shader, name="fog")
        self.reset = True

    def redraw(self) -> None:
        """Draw the static map into its render target (again when the door opens)."""
        r = self.renderer
        r.set_target(self.map)
        r.clear((0.05, 0.04, 0.07, 0.9))
        for ty, row in enumerate(self.world.grid):
            for tx, cell in enumerate(row):
                if cell in "#T":
                    color = (0.42, 0.38, 0.5)
                elif cell == "D" and not self.world.door_open:
                    color = (0.6, 0.4, 0.2)
                elif cell == "E":
                    color = (0.3, 0.9, 0.5)
                else:
                    continue
                r.draw_rect(tx * CELL, ty * CELL, CELL, CELL, color)
        r.set_target(None)
        self.dirty = False

    def update(self, player: tuple[float, float]) -> None:
        if self.dirty:
            self.redraw()
        push = {
            "fog": self.fog,  # a Texture packs as its index (pvk_images[index])
            "reset": int(self.reset),
            "player": player,
            "tile": float(TILE),
            "radius": 7.5 * TILE,
        }
        if self.scene is not None:
            push["scene"] = self.scene
        # dispatch_for() works out the workgroup count from the shader's local size.
        self.renderer.dispatch_for(self.reveal, self.world.width, self.world.height, push=push)
        self.reset = False

    def draw(self, x: float, y: float, player: tuple[float, float], markers,
             scale: float = 1.0) -> None:  # fmt: skip
        r = self.renderer
        w, h = self.size[0] * scale, self.size[1] * scale
        cell = CELL * scale
        r.draw_sprite(self.map, x, y, w, h, filter=pv.Filter.NEAREST)
        for (mx, my), color in markers:
            r.draw_circle(x + mx / TILE * cell, y + my / TILE * cell, 2.5 * scale, color)
        # The fog texture is 1 texel per tile: stretch it with NEAREST for crisp cells.
        r.draw_sprite(self.fog, x, y, w, h, filter=pv.Filter.NEAREST)
        px, py = x + player[0] / TILE * cell, y + player[1] / TILE * cell
        r.draw_circle(px, py, 3.5 * scale, (1.0, 1.0, 1.0))
        r.draw_rect(x - 2, y - 2, w + 4, h + 4, (0.75, 0.62, 0.4), thickness=2)
