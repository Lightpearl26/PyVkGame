"""Fireflies: a compute shader moves particles in a GPU buffer, a custom pipeline draws them.

This is the lowest-level drawing path of PyVkGame: your own vertex and fragment shaders,
a ``Buffer`` reached through ``buffer_reference``, ``dispatch`` with explicit workgroup
counts and ``draw`` with instancing.
"""

from __future__ import annotations

from pathlib import Path

import numpy as np

import pyvkgame as pv

SHADERS = Path(__file__).parent / "shaders"
PARTICLE_DTYPE = np.dtype([("pos_vel", np.float32, 4), ("info", np.float32, 4)])
WORKGROUP = 64  # local_size_x in fireflies.comp


class Fireflies:
    def __init__(self, renderer: pv.Renderer, homes: list[tuple[float, float]], per_home: int):
        self.renderer = renderer
        rng = np.random.default_rng(3)
        self.count = len(homes) * per_home
        particles = np.zeros(self.count, PARTICLE_DTYPE)
        home = np.repeat(np.asarray(homes, np.float32), per_home, axis=0)
        home += rng.uniform(-60, 60, home.shape).astype(np.float32)
        particles["pos_vel"][:, :2] = home
        particles["info"][:, :2] = home
        particles["info"][:, 2] = rng.uniform(0, 1, self.count)  # phase
        particles["info"][:, 3] = rng.uniform(2.0, 4.0, self.count)  # size
        # Written once, before any frame uses it: from now on only the GPU touches it, so
        # it lives in video memory (BufferMemory.GPU; the write goes through a staging copy).
        self.buffer = renderer.create_buffer(particles.nbytes, memory=pv.BufferMemory.GPU)
        self.buffer.write(particles.tobytes())

        self.move = renderer.create_compute_pipeline(SHADERS / "fireflies.comp")
        self.pipeline = renderer.create_pipeline(
            SHADERS / "fireflies.frag",
            vertex=SHADERS / "fireflies.vert",
            blend=pv.BlendMode.ADDITIVE,
            topology=pv.Topology.TRIANGLES,
            name="fireflies",
        )

    def update(self, dt: float, t: float) -> None:
        """Queue the simulation step (runs on the GPU, in submission order)."""
        groups = (self.count + WORKGROUP - 1) // WORKGROUP
        push = {"particles": self.buffer, "count": self.count, "dt": dt, "time": t}
        self.renderer.dispatch(self.move, groups, push=push)  # groups × 64 invocations

    def draw(self, camera: pv.Camera, resolution: tuple[int, int], t: float) -> None:
        self.renderer.draw(
            self.pipeline,
            vertex_count=6,  # one quad = two triangles, built in the vertex shader
            instance_count=self.count,
            push={
                "particles": self.buffer,
                "camera": (camera.x, camera.y),
                "resolution": resolution,
                "zoom": camera.zoom,
                "time": t,
                "color": (0.75, 1.0, 0.45, 1.6),
            },
        )
