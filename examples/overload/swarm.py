"""GPU particles: explosions spawned through a burst buffer, plus an ambient swarm.

The particle buffer is written by the GPU only (``swarm.comp``). Python describes what to
spawn in a small burst buffer (one per frame in flight) and keeps a ring cursor; the
compute shader initialises the claimed slots. The ambient swarm is the "particles" stress
knob: it can grow to tens of millions of particles (32 bytes each).
"""

from __future__ import annotations

from pathlib import Path

import numpy as np

import pyvkgame as pv

SHADERS = Path(__file__).parent / "shaders"
PARTICLE_BYTES = 32
BURST_DTYPE = np.dtype([("pos_speed", np.float32, 4), ("info", np.uint32, 4)])
MAX_BURSTS = 256
BUFFER_SETS = 3  # >= frames in flight
WORKGROUP = 256  # local_size_x in swarm.comp


class Swarm:
    def __init__(
        self,
        renderer: pv.Renderer,
        ring_size: int = 1 << 16,
        ambient: int = 0,
        memory: pv.BufferMemory = pv.BufferMemory.GPU,
    ):
        self.renderer = renderer
        self.memory = memory  # GPU (fast); SHARED reproduces the old system-RAM behaviour
        self.ring_size = ring_size
        self.ambient = 0
        self.capacity = 0
        self.buffer: pv.Buffer | None = None
        self.cursor = 0
        self.pending = np.zeros(MAX_BURSTS, BURST_DTYPE)
        self.pending_count = 0
        self.dropped = 0
        self.seed = 1
        burst_bytes = MAX_BURSTS * BURST_DTYPE.itemsize
        self.burst_buffers = [  # written by the CPU each frame, read by the GPU
            renderer.create_buffer(burst_bytes, memory=pv.BufferMemory.DYNAMIC)
            for _ in range(BUFFER_SETS)
        ]
        self.move = renderer.create_compute_pipeline(SHADERS / "swarm.comp", name="swarm.move")
        self.pipeline = renderer.create_pipeline(
            SHADERS / "swarm.frag",
            vertex=SHADERS / "swarm.vert",
            blend=pv.BlendMode.ADDITIVE,
            name="swarm.draw",
        )
        self.set_ambient(ambient)

    @property
    def count(self) -> int:
        return self.ring_size + self.ambient

    @property
    def memory_bytes(self) -> int:
        return self.capacity * PARTICLE_BYTES

    def set_ambient(self, ambient: int) -> None:
        """Resize the ambient swarm (reallocates the buffer when it grows)."""
        needed = self.ring_size + ambient
        if needed > self.capacity:
            capacity = max(needed, self.capacity * 2, 1 << 17)
            # Only the GPU touches particles: device-local memory, which starts zeroed (the
            # shader reads a zero "max life" as "not initialised yet"). A SHARED buffer is
            # host memory with no such guarantee: clear it by hand.
            buffer = self.renderer.create_buffer(capacity * PARTICLE_BYTES, memory=self.memory)
            if buffer.mapped:
                zeros = bytes(min(64 << 20, buffer.size))
                for offset in range(0, buffer.size, len(zeros)):
                    buffer.write(zeros[: min(len(zeros), buffer.size - offset)], offset)
            if self.buffer is not None:
                self.buffer.release()  # freed once the frames in flight are done with it
            self.buffer, self.capacity = buffer, capacity
        self.ambient = ambient

    def burst(
        self, x: float, y: float, count: int, color: int, speed: float = 420.0, size: float = 3.0
    ):
        if self.pending_count >= MAX_BURSTS:
            self.dropped += 1
            return
        count = min(count, self.ring_size)
        self.pending[self.pending_count] = (
            (x, y, speed, size),
            (self.cursor, count, color, self.seed),
        )
        self.pending_count += 1
        self.cursor = (self.cursor + count) % self.ring_size
        self.seed = (self.seed * 1103515245 + 12345) & 0x7FFFFFFF

    def update(self, dt: float, time: float, attractor: tuple[float, float]) -> None:
        """Queue the simulation step (call between begin_frame and end_frame)."""
        bursts = self.burst_buffers[self.renderer.frame_count % BUFFER_SETS]
        if self.pending_count:
            bursts.write(self.pending[: self.pending_count].tobytes())
        push = {
            "particles": self.buffer,
            "bursts": bursts,
            "burst_count": self.pending_count,
            "ring_size": self.ring_size,
            "ambient": self.ambient,
            "dt": dt,
            "time": time,
            "attractor": attractor,
        }
        self.renderer.dispatch(self.move, (self.count + WORKGROUP - 1) // WORKGROUP, push=push)
        self.pending_count = 0

    def draw(self, camera: tuple[float, float], resolution: tuple[int, int]) -> None:
        self.renderer.draw(
            self.pipeline,
            vertex_count=6,
            instance_count=self.count,
            push={"particles": self.buffer, "camera": camera, "resolution": resolution},
        )
