"""Lights with ray-traced shadows, cast by the enemies and the debris.

Lights live in a GPU buffer (one per frame in flight, regrown when the light count
outgrows it). Occluders are instances of a few square geometries (one per size class) in
a RayScene that is rebuilt every frame, because everything that casts a shadow moves.
"""

from __future__ import annotations

from pathlib import Path

import numpy as np

import pyvkgame as pv
from pyvkgame.raytracing import wall_boxes

SHADERS = Path(__file__).parent / "shaders"
LIGHT_DTYPE = np.dtype([("pos_radius", np.float32, 4), ("color", np.float32, 4)])
BUFFER_SETS = 3  # >= frames in flight
SIZE_CLASSES = np.array([16, 24, 32, 48, 64, 96, 128], np.float32)


class Lighting:
    def __init__(self, renderer: pv.Renderer, *, ray_queries: bool = True):
        self.renderer = renderer
        self.ray_queries = ray_queries and renderer.ray_query_supported
        defines = {"USE_RAY_QUERY": "1"} if self.ray_queries else {}
        shader = renderer.load_shader(SHADERS / "lighting.frag", defines=defines)
        self.effect = renderer.load_effect(shader, name="lighting")
        self.effect["ambient"] = (0.32, 0.34, 0.45, 0.0)
        self.capacity = 0
        self.buffers: list[pv.Buffer] = []
        self.lights = np.zeros(0, LIGHT_DTYPE)
        self.count = 0
        self._grow(256)

        self.scene: pv.RayScene | None = None
        self.scene_capacity = 0
        self.occluder_count = 0
        self.geometries: list[pv.RayGeometry] = []
        if self.ray_queries:
            for s in SIZE_CLASSES:
                h = float(s) / 2
                self.geometries.append(
                    renderer.create_ray_geometry(*wall_boxes([(-h, -h, 2 * h, 2 * h)]))
                )
            self._grow_scene(1024)

    # ---- lights -----------------------------------------------------------------
    def _grow(self, capacity: int) -> None:
        for b in self.buffers:
            b.release()  # the GPU copy lives until the frames in flight are done
        # Written by the CPU every frame and read by every pixel: DYNAMIC memory (video
        # memory the CPU can write, when the GPU has resizable BAR).
        size = capacity * LIGHT_DTYPE.itemsize
        self.buffers = [
            self.renderer.create_buffer(size, memory=pv.BufferMemory.DYNAMIC)
            for _ in range(BUFFER_SETS)
        ]
        lights = np.zeros(capacity, LIGHT_DTYPE)
        lights[: self.count] = self.lights[: self.count]
        self.lights, self.capacity = lights, capacity

    def begin(self) -> None:
        self.count = 0

    def add(self, x: float, y: float, reach: float, color, intensity: float) -> None:
        if self.count >= self.capacity:
            self._grow(self.capacity * 2)
        self.lights[self.count] = ((x, y, reach, 0.0), (color[0], color[1], color[2], intensity))
        self.count += 1

    def add_many(self, xy: np.ndarray, reach, colors: np.ndarray, intensity) -> None:
        """Vectorised add: ``xy`` (k, 2), ``colors`` (k, 3) or (3,)."""
        k = len(xy)
        if k == 0:
            return
        if self.count + k > self.capacity:
            self._grow(max(self.capacity * 2, self.count + k))
        s = self.lights[self.count : self.count + k]
        s["pos_radius"][:, :2] = xy
        s["pos_radius"][:, 2] = reach
        s["color"][:, :3] = colors
        s["color"][:, 3] = intensity
        self.count += k

    # ---- occluders ----------------------------------------------------------------
    def _grow_scene(self, capacity: int) -> None:
        if self.scene is not None:
            self.scene.release()
        self.scene = self.renderer.create_ray_scene(max_instances=capacity)
        self.scene_capacity = capacity

    def set_occluders(self, xy: np.ndarray, sizes: np.ndarray) -> None:
        """Replace the occluders: centres ``xy`` (k, 2) and square sizes (k,) in pixels."""
        if self.scene is None:
            return
        k = len(xy)
        if k > self.scene_capacity:
            self._grow_scene(max(k, self.scene_capacity * 2))
        classes = np.searchsorted(SIZE_CLASSES, sizes).clip(0, len(SIZE_CLASSES) - 1)
        # One call with arrays: no Python object per instance. This is the part of the API
        # the "occluders" stress ladder measures.
        self.scene.set_instances_array(self.geometries, xy, geometry_index=classes)
        self.occluder_count = k

    # ---- drawing ------------------------------------------------------------------
    def apply(self, source: pv.Texture, camera: tuple[float, float], shadows: bool = True) -> None:
        buffer = self.buffers[self.renderer.frame_count % BUFFER_SETS]
        buffer.write(self.lights[: max(self.count, 1)].tobytes())
        params = {
            "lights": buffer,
            "light_count": self.count,
            "shadows": int(shadows and self.scene is not None and self.occluder_count > 0),
            "camera": camera,
        }
        if self.scene is not None:
            params["scene"] = self.scene
        self.renderer.apply(self.effect, source, params)
