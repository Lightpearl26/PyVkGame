"""Drawing primitives operating directly on a Surface, similar to pygame.draw.

All functions modify *surface* in-place and bump its version counter so the
GPU-side texture is automatically re-uploaded on the next frame.

Color may be a :class:`~pyvkgame.video.renderer.Color` instance or any
``(r, g, b)`` / ``(r, g, b, a)`` tuple/sequence of ints in [0, 255].

Angle arguments (used by :func:`arc`) are **radians**, measured
counter-clockwise from the positive X axis — matching pygame's convention.
"""
from __future__ import annotations

import math
from typing import Sequence

import numpy as np
from PIL import Image, ImageDraw

from .rect import Rect, RectLike
from .renderer import Color
from .surface import Surface


# ---------------------------------------------------------------------------
# Internal helpers
# ---------------------------------------------------------------------------

def _rgba(color: Color | tuple) -> tuple[int, int, int, int]:
    if isinstance(color, Color):
        return (color.r, color.g, color.b, color.a)
    if len(color) == 3:
        return (int(color[0]), int(color[1]), int(color[2]), 255)
    return (int(color[0]), int(color[1]), int(color[2]), int(color[3]))


def _box(r: RectLike) -> tuple[int, int, int, int]:
    """Convert any RectLike to a PIL bounding box (x0, y0, x1, y1)."""
    if isinstance(r, Rect):
        return (r.x, r.y, r.x + r.width - 1, r.y + r.height - 1)
    if len(r) == 4:
        x, y, w, h = r
        return (x, y, x + w - 1, y + h - 1)
    if len(r) == 2:
        (x, y), (w, h) = r  # type: ignore[misc]
        return (x, y, x + w - 1, y + h - 1)
    raise TypeError(f"Cannot convert {r!r} to a bounding box")


def _draw(surface: Surface) -> tuple[ImageDraw.ImageDraw, Image.Image]:
    image = surface.to_pil()
    return ImageDraw.Draw(image), image


def _commit(surface: Surface, image: Image.Image) -> None:
    surface.array[:, :, :] = np.array(image, dtype=np.uint8)


# ---------------------------------------------------------------------------
# Public API
# ---------------------------------------------------------------------------

def rect(
    surface: Surface,
    color: Color | tuple,
    r: RectLike,
    width: int = 0,
    border_radius: int = 0,
) -> None:
    """Draw a rectangle.

    Parameters
    ----------
    width:
        0 → filled; >0 → outline of that thickness (pixels).
    border_radius:
        ≥1 enables rounded corners with the given radius.
    """
    d, image = _draw(surface)
    rgba = _rgba(color)
    x0, y0, x1, y1 = _box(r)
    if border_radius > 0:
        if width == 0:
            d.rounded_rectangle((x0, y0, x1, y1), radius=border_radius, fill=rgba)
        else:
            d.rounded_rectangle(
                (x0, y0, x1, y1), radius=border_radius, outline=rgba, width=width
            )
    else:
        if width == 0:
            d.rectangle((x0, y0, x1, y1), fill=rgba)
        else:
            d.rectangle((x0, y0, x1, y1), outline=rgba, width=width)
    _commit(surface, image)
    surface._version += 1


def circle(
    surface: Surface,
    color: Color | tuple,
    center: tuple[int, int],
    radius: int,
    width: int = 0,
) -> None:
    """Draw a circle.

    Parameters
    ----------
    width:
        0 → filled; >0 → outline of that thickness (pixels).
    """
    d, image = _draw(surface)
    rgba = _rgba(color)
    cx, cy = center
    box = (cx - radius, cy - radius, cx + radius, cy + radius)
    if width == 0:
        d.ellipse(box, fill=rgba)
    else:
        d.ellipse(box, outline=rgba, width=width)
    _commit(surface, image)
    surface._version += 1


def ellipse(
    surface: Surface,
    color: Color | tuple,
    r: RectLike,
    width: int = 0,
) -> None:
    """Draw an ellipse inscribed in bounding rect *r*.

    Parameters
    ----------
    width:
        0 → filled; >0 → outline of that thickness (pixels).
    """
    d, image = _draw(surface)
    rgba = _rgba(color)
    box = _box(r)
    if width == 0:
        d.ellipse(box, fill=rgba)
    else:
        d.ellipse(box, outline=rgba, width=width)
    _commit(surface, image)
    surface._version += 1


def line(
    surface: Surface,
    color: Color | tuple,
    start_pos: tuple[int, int],
    end_pos: tuple[int, int],
    width: int = 1,
) -> None:
    """Draw a straight line from *start_pos* to *end_pos*."""
    d, image = _draw(surface)
    d.line([start_pos, end_pos], fill=_rgba(color), width=width)
    _commit(surface, image)
    surface._version += 1


def lines(
    surface: Surface,
    color: Color | tuple,
    closed: bool,
    points: Sequence[tuple[int, int]],
    width: int = 1,
) -> None:
    """Draw a sequence of connected line segments.

    Parameters
    ----------
    closed:
        If True the last point is connected back to the first.
    """
    if len(points) < 2:
        return
    rgba = _rgba(color)
    pts: list[tuple[int, int]] = list(points)
    if closed:
        pts = pts + [pts[0]]
    d, image = _draw(surface)
    d.line(pts, fill=rgba, width=width)
    _commit(surface, image)
    surface._version += 1


def polygon(
    surface: Surface,
    color: Color | tuple,
    points: Sequence[tuple[int, int]],
    width: int = 0,
) -> None:
    """Draw a polygon defined by *points*.

    Parameters
    ----------
    width:
        0 → filled; >0 → outline only of that thickness (pixels).
    """
    if len(points) < 3:
        return
    d, image = _draw(surface)
    rgba = _rgba(color)
    if width == 0:
        d.polygon(list(points), fill=rgba)
    else:
        d.polygon(list(points), outline=rgba, width=width)
    _commit(surface, image)
    surface._version += 1


def arc(
    surface: Surface,
    color: Color | tuple,
    r: RectLike,
    start_angle: float,
    stop_angle: float,
    width: int = 1,
) -> None:
    """Draw a circular arc inside bounding rect *r*.

    Angles are in **radians**, counter-clockwise from the positive X axis
    (same as pygame).  The arc is drawn from *start_angle* to *stop_angle*
    in that direction.
    """
    d, image = _draw(surface)
    rgba = _rgba(color)
    box = _box(r)
    # PIL uses clockwise degrees from 3 o'clock; negate and swap to convert.
    start_deg = -math.degrees(stop_angle)
    end_deg = -math.degrees(start_angle)
    d.arc(box, start=start_deg, end=end_deg, fill=rgba, width=width)
    _commit(surface, image)
    surface._version += 1
