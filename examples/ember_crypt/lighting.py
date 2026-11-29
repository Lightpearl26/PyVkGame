"""Lights and ray-traced shadows.

The scene is drawn into a render target, then this effect draws it onto the canvas,
multiplied by the light reaching each pixel. With ray queries the walls cast soft shadows;
without them the same shader is compiled without the shadow code (a ``defines`` switch).
"""

from __future__ import annotations

import math
from pathlib import Path

import numpy as np
from art import TILE
from world import World

import pyvkgame as pv
from pyvkgame.raytracing import translation, wall_boxes

SHADERS = Path(__file__).parent / "shaders"
MAX_LIGHTS = 32
LIGHT_DTYPE = np.dtype([("pos_radius", np.float32, 4), ("color", np.float32, 4)])
FRAMES_IN_FLIGHT = 2


class Lighting:
    def __init__(self, renderer: pv.Renderer, world: World, *, ray_queries: bool = True):
        self.renderer = renderer
        self.world = world
        self.ray_queries = ray_queries and renderer.ray_query_supported
        defines = {"USE_RAY_QUERY": "1"} if self.ray_queries else {}
        # load_shader() keeps the file name and the defines, so hot reload rebuilds the
        # effect with the same defines when lighting.frag changes.
        shader = renderer.load_shader(SHADERS / "lighting.frag", defines=defines)
        self.effect = renderer.load_effect(shader, name="lighting")
        self.effect["ambient"] = (0.22, 0.2, 0.28, 0.0)
        self.effect["samples"] = 4

        # One light buffer per frame in flight: the CPU never rewrites a buffer that the
        # GPU may still be reading for the previous frame.
        self.buffers = [
            renderer.create_buffer(
                MAX_LIGHTS * LIGHT_DTYPE.itemsize, memory=pv.BufferMemory.DYNAMIC
            )
            for _ in range(FRAMES_IN_FLIGHT)
        ]
        self.lights = np.zeros(MAX_LIGHTS, LIGHT_DTYPE)
        self.count = 0

        self.scene: pv.RayScene | None = None
        if self.ray_queries:
            self.walls = renderer.create_ray_geometry(*wall_boxes(world.wall_rects()))
            x, y, w, h = world.door_rect()
            self.door = renderer.create_ray_geometry(*wall_boxes([(0, 0, w, h)]))
            self.door_origin = (x, y)
            self.scene = renderer.create_ray_scene(max_instances=4)
            self.set_door(0.0)

    def set_door(self, k: float) -> None:
        """Sink the door's occluder into the floor (k: 0 closed → 1 open).

        Instances are geometries, or tuples (geometry, transform[, custom_index[, mask]]).
        The transform can be (x, y), (x, y, z) or a 3×4 matrix: here a matrix that squashes
        the door vertically while it sinks. The scene is rebuilt at the next frame.
        """
        if self.scene is None:
            return
        if k >= 1.0:
            self.scene.set_instances([self.walls])  # fully open: no occluder at all
            return
        x, y = self.door_origin
        matrix = translation(x, y + TILE * k)
        matrix[1, 1] = 1.0 - k  # scale y
        self.scene.set_instances([self.walls, (self.door, matrix)])

    # ---- lights -----------------------------------------------------------------
    def begin(self) -> None:
        self.count = 0

    def add(self, x: float, y: float, reach: float, color, intensity: float, size: float = 8):
        if self.count < MAX_LIGHTS:
            self.lights[self.count] = ((x, y, reach, size), (*color[:3], intensity))
            self.count += 1

    def add_world_lights(self, t: float) -> None:
        for i, (x, y) in enumerate(self.world.torches):
            flicker = 1.0 + 0.12 * math.sin(t * 11 + i * 1.7) + 0.06 * math.sin(t * 23 + i)
            self.add(x, y, 260, (1.0, 0.62, 0.3), 1.5 * flicker, size=6)
        for x, y in self.world.runes:
            self.add(x, y, 110, (0.35, 0.65, 1.0), 0.9 + 0.2 * math.sin(t * 2), size=4)

    # ---- drawing ------------------------------------------------------------------
    def apply(self, source: pv.Texture, camera: pv.Camera, shadow_rays: int) -> None:
        """Draw ``source`` lit into the current target (the canvas)."""
        buffer = self.buffers[self.renderer.frame_count % FRAMES_IN_FLIGHT]
        buffer.write(self.lights[: max(self.count, 1)].tobytes())
        params = {
            "lights": buffer,  # a Buffer packs as its GPU address
            "light_count": self.count,
            "camera": (camera.x, camera.y),
            "zoom": camera.zoom,
            "samples": shadow_rays,
        }
        if self.scene is not None:
            params["scene"] = self.scene  # a RayScene packs as its GPU address
        self.renderer.apply(self.effect, source, params)
