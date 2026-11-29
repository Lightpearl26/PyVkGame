"""Geometry helpers for ray queries in a 2D world.

The 2D world is the z = 0 plane. A ray between two points of the plane only hits geometry
that crosses it, so 2D occluders become vertical walls extruded along z. Build them with
:func:`wall_segments` or :func:`wall_boxes`, then::

    vertices, indices = wall_boxes([(64, 64, 32, 128), (300, 200, 64, 64)])
    walls = renderer.create_ray_geometry(vertices, indices)
    scene = renderer.create_ray_scene()
    scene.set_instances([walls])          # or [(walls, (x, y))] to move it

and test visibility in a shader with ``pvk_visible_2d(pc.scene, a, b)`` from
``#include "pyvkgame_rt.glsl"``.
"""

from __future__ import annotations

from collections.abc import Iterable, Sequence

import numpy as np
import numpy.typing as npt

__all__ = ["translation", "wall_boxes", "wall_segments"]

Segment = tuple[float, float, float, float]
Rect = tuple[float, float, float, float]


def wall_segments(
    segments: Iterable[Sequence[float]] | npt.ArrayLike, depth: float = 1.0
) -> tuple[npt.NDArray[np.float32], npt.NDArray[np.uint32]]:
    """Vertical walls (two triangles each) for 2D segments ``(x0, y0, x1, y1)``.

    Each wall spans ``z`` in ``[-depth, depth]``. Returns ``(vertices, indices)``: an
    ``(N, 3)`` float32 array and a flat uint32 triangle list.
    """
    seg = np.asarray(segments, dtype=np.float32).reshape(-1, 4)
    n = len(seg)
    if n == 0:
        raise ValueError("wall_segments needs at least one segment")
    vertices = np.empty((n, 4, 3), np.float32)
    vertices[:, 0] = np.column_stack([seg[:, 0], seg[:, 1], np.full(n, -depth, np.float32)])
    vertices[:, 1] = np.column_stack([seg[:, 2], seg[:, 3], np.full(n, -depth, np.float32)])
    vertices[:, 2] = np.column_stack([seg[:, 2], seg[:, 3], np.full(n, depth, np.float32)])
    vertices[:, 3] = np.column_stack([seg[:, 0], seg[:, 1], np.full(n, depth, np.float32)])
    base = (np.arange(n, dtype=np.uint32) * 4)[:, None]
    indices = base + np.array([0, 1, 2, 0, 2, 3], np.uint32)
    return vertices.reshape(-1, 3), indices.reshape(-1).astype(np.uint32)


def wall_boxes(
    rects: Iterable[Sequence[float]] | npt.ArrayLike, depth: float = 1.0
) -> tuple[npt.NDArray[np.float32], npt.NDArray[np.uint32]]:
    """The four walls around each rectangle ``(x, y, width, height)``.

    Use it for solid tiles, crates, pillars: a ray crossing the rectangle hits its edges.
    """
    r = np.asarray(rects, dtype=np.float32).reshape(-1, 4)
    if len(r) == 0:
        raise ValueError("wall_boxes needs at least one rectangle")
    x0, y0 = r[:, 0], r[:, 1]
    x1, y1 = x0 + r[:, 2], y0 + r[:, 3]
    segments = np.stack(
        [
            np.column_stack([x0, y0, x1, y0]),
            np.column_stack([x1, y0, x1, y1]),
            np.column_stack([x1, y1, x0, y1]),
            np.column_stack([x0, y1, x0, y0]),
        ],
        axis=1,
    )
    return wall_segments(segments.reshape(-1, 4), depth)


def translation(x: float, y: float, z: float = 0.0) -> npt.NDArray[np.float32]:
    """3×4 transform that moves an instance by ``(x, y, z)``."""
    t = np.zeros((3, 4), np.float32)
    t[0, 0] = t[1, 1] = t[2, 2] = 1.0
    t[:, 3] = (x, y, z)
    return t
