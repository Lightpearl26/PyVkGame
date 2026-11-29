"""Texture atlases: tilesets and spritesheets split into regions."""

from __future__ import annotations

from collections.abc import Iterator, Sequence
from dataclasses import dataclass

import numpy as np

from ._core import Texture


@dataclass(frozen=True, slots=True)
class Region:
    """A rectangle of a texture, in texels. Pass it to ``Renderer.draw_sprite``."""

    texture: Texture
    rect: tuple[int, int, int, int]  # x, y, width, height

    @property
    def size(self) -> tuple[int, int]:
        return self.rect[2], self.rect[3]

    @property
    def uv(self) -> tuple[float, float, float, float]:
        x, y, w, h = self.rect
        tw, th = self.texture.size
        return x / tw, y / th, (x + w) / tw, (y + h) / th


class Atlas:
    """Named or indexed regions of one texture.

    ``Atlas.grid`` cuts a tileset into equal cells, numbered left to right then top to
    bottom (Tiled's convention, without the first-gid offset).
    """

    def __init__(
        self, texture: Texture, regions: dict[str, tuple[int, int, int, int]] | None = None
    ):
        self.texture = texture
        self.columns = 0  # set by Atlas.grid
        self.rows = 0
        self._rects: list[tuple[int, int, int, int]] = []
        self._names: dict[str, int] = {}
        for name, rect in (regions or {}).items():
            self.add(name, rect)
        self._uv_table: np.ndarray | None = None

    @classmethod
    def grid(
        cls,
        texture: Texture,
        tile_width: int,
        tile_height: int | None = None,
        *,
        margin: int = 0,
        spacing: int = 0,
    ) -> Atlas:
        tile_height = tile_height or tile_width
        atlas = cls(texture)
        tw, th = texture.size
        columns = (tw - 2 * margin + spacing) // (tile_width + spacing)
        rows = (th - 2 * margin + spacing) // (tile_height + spacing)
        if columns <= 0 or rows <= 0:
            raise ValueError("tiles are larger than the texture")
        for row in range(rows):
            for col in range(columns):
                x = margin + col * (tile_width + spacing)
                y = margin + row * (tile_height + spacing)
                atlas._rects.append((x, y, tile_width, tile_height))
        atlas.columns, atlas.rows = columns, rows
        return atlas

    def add(self, name: str | None, rect: Sequence[int]) -> int:
        """Add a region; returns its index."""
        self._rects.append(tuple(int(v) for v in rect))  # type: ignore[arg-type]
        self._uv_table = None
        index = len(self._rects) - 1
        if name is not None:
            self._names[name] = index
        return index

    def __len__(self) -> int:
        return len(self._rects)

    def __getitem__(self, key: int | str) -> Region:
        index = self._names[key] if isinstance(key, str) else key
        return Region(self.texture, self._rects[index])

    def __iter__(self) -> Iterator[Region]:
        return (Region(self.texture, r) for r in self._rects)

    def names(self) -> list[str]:
        return list(self._names)

    def uvs(self, indices) -> np.ndarray:
        """UV rectangles (n, 4) for an array of region indices: vectorised for SPRITE_DTYPE."""
        if self._uv_table is None:
            tw, th = self.texture.size
            rects = np.asarray(self._rects, dtype=np.float32).reshape(-1, 4)
            table = np.empty_like(rects)
            table[:, 0] = rects[:, 0] / tw
            table[:, 1] = rects[:, 1] / th
            table[:, 2] = (rects[:, 0] + rects[:, 2]) / tw
            table[:, 3] = (rects[:, 1] + rects[:, 3]) / th
            self._uv_table = table
        return self._uv_table[np.asarray(indices, dtype=np.intp)]


__all__ = ["Atlas", "Region"]
