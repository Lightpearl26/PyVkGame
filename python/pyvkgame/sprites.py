"""Batched sprites as numpy arrays.

Each record matches the 64-byte sprite the GPU reads, so ``Renderer.draw_sprites(array)``
copies the whole array in one call: fast enough for full tilemap layers every frame.

    sprites = pv.sprite_array(1000)            # sensible defaults (white, untextured)
    sprites["pos"] = positions                 # (n, 2) float32
    sprites["size"] = 32
    sprites["uv"] = atlas.uvs(tile_ids)        # (n, 4) u0, v0, u1, v1
    sprites["texture"] = atlas.texture.index
    renderer.draw_sprites(sprites)
"""

from __future__ import annotations

import numpy as np

from ._core import Filter, Texture, Wrap, pack_color, sprite_sampler

SPRITE_DTYPE = np.dtype(
    [
        ("pos", np.float32, 2),  # world position of the pivot (top-left when origin is 0, 0)
        ("size", np.float32, 2),  # pixels
        ("uv", np.float32, 4),  # u0, v0, u1, v1 (swap for flips)
        ("origin", np.float32, 2),  # pivot inside the sprite, 0..1
        ("rotation", np.float32),  # radians
        ("color", np.uint32),  # pack_color(...) — RGBA8 sRGB
        ("texture", np.uint32),  # Texture.index
        ("sampler", np.uint32),  # sprite_sampler(filter, wrap, shape)
        ("param", np.float32),  # ring thickness (shape 2)
        ("reserved", np.float32),
    ]
)
assert SPRITE_DTYPE.itemsize == 64

WHITE = 0xFFFFFFFF


def sprite_array(
    count: int,
    *,
    texture: Texture | int = 0,
    color: int | str | tuple[float, ...] = WHITE,
    filter: Filter = Filter.LINEAR,
    wrap: Wrap = Wrap.CLAMP,
) -> np.ndarray:
    """Allocate ``count`` sprites with full UVs, no rotation and the given defaults."""
    sprites = np.zeros(count, dtype=SPRITE_DTYPE)
    sprites["uv"] = (0.0, 0.0, 1.0, 1.0)
    sprites["color"] = color if isinstance(color, int) else pack_color(color)
    sprites["texture"] = texture.index if isinstance(texture, Texture) else texture
    sprites["sampler"] = sprite_sampler(filter, wrap, 0)
    return sprites


__all__ = ["SPRITE_DTYPE", "WHITE", "sprite_array"]
