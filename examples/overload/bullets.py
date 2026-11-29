"""Bullet pools: structure-of-arrays in numpy, drawn as anti-aliased ellipse sprites.

Every bullet is two sprites: a solid core (alpha blending, on the canvas) and a soft glow
(additive blending, into the trail target). No texture is involved: the sprite shader
draws the disc itself (``sprite_sampler(shape=1)``).
"""

from __future__ import annotations

import numpy as np

import pyvkgame as pv

ELLIPSE = pv.sprite_sampler(shape=1)


class Bullets:
    def __init__(self, capacity: int = 4096):
        self.n = 0
        self._alloc(capacity)

    def _alloc(self, capacity: int) -> None:
        old = getattr(self, "pos", None)
        pos = np.zeros((capacity, 2), np.float32)
        vel = np.zeros((capacity, 2), np.float32)
        color = np.zeros(capacity, np.uint32)
        radius = np.zeros(capacity, np.float32)
        if old is not None and self.n:
            pos[: self.n] = self.pos[: self.n]
            vel[: self.n] = self.vel[: self.n]
            color[: self.n] = self.color[: self.n]
            radius[: self.n] = self.radius[: self.n]
        self.pos, self.vel, self.color, self.radius = pos, vel, color, radius
        self.capacity = capacity
        self.core = pv.sprite_array(capacity, texture=pv.WHITE_TEXTURE)
        self.core["sampler"] = ELLIPSE
        self.core["origin"] = 0.5
        self.glow = self.core.copy()

    def clear(self) -> None:
        self.n = 0

    def spawn(self, pos, vel, color, radius) -> None:
        """Add bullets: ``pos``/``vel`` are (k, 2) arrays; ``color``/``radius`` scalars or (k,)."""
        pos = np.asarray(pos, np.float32).reshape(-1, 2)
        k = len(pos)
        if k == 0:
            return
        if self.n + k > self.capacity:
            self._alloc(max(self.capacity * 2, self.n + k))
        s = slice(self.n, self.n + k)
        self.pos[s] = pos
        self.vel[s] = np.asarray(vel, np.float32).reshape(-1, 2)
        self.color[s] = color
        self.radius[s] = radius
        self.n += k

    def keep(self, mask: np.ndarray) -> None:
        """Keep only the live bullets where ``mask`` is True (compacts the arrays)."""
        k = int(mask.sum())
        if k == self.n:
            return
        for arr in (self.pos, self.vel, self.color, self.radius):
            arr[:k] = arr[: self.n][mask]
        self.n = k

    def update(self, dt: float, width: float, height: float, margin: float = 40.0) -> None:
        n = self.n
        if not n:
            return
        p = self.pos[:n]
        p += self.vel[:n] * dt
        inside = (p[:, 0] > -margin) & (p[:, 0] < width + margin)
        inside &= (p[:, 1] > -margin) & (p[:, 1] < height + margin)
        self.keep(inside)

    def sprites(
        self, glow_scale: float = 3.2, glow_alpha: int = 0x50
    ) -> tuple[np.ndarray, np.ndarray]:
        """Views of the core and glow sprite arrays for the live bullets."""
        n = self.n
        core, glow = self.core[:n], self.glow[:n]
        core["pos"] = self.pos[:n]
        core["size"] = (self.radius[:n] * 2.0)[:, None]
        core["color"] = self.color[:n] | np.uint32(0xFF000000)
        glow["pos"] = self.pos[:n]
        glow["size"] = (self.radius[:n] * 2.0 * glow_scale)[:, None]
        glow["color"] = (self.color[:n] & np.uint32(0x00FFFFFF)) | np.uint32(glow_alpha << 24)
        return core, glow
