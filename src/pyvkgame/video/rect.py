from __future__ import annotations

from dataclasses import dataclass


@dataclass(frozen=True, slots=True)
class Rect:
    x: int
    y: int
    width: int
    height: int

    @property
    def tuple(self) -> tuple[int, int, int, int]:
        return (self.x, self.y, self.width, self.height)


RectLike = Rect | tuple[int, int] | tuple[int, int, int, int]


def normalize_rect(rect: RectLike, size: tuple[int, int] | None = None) -> Rect:
    if isinstance(rect, Rect):
        return rect
    if len(rect) == 2:
        if size is None:
            raise ValueError("A size is required when rect is a position tuple")
        x, y = rect
        width, height = size
        return Rect(x=x, y=y, width=width, height=height)

    x, y, width, height = rect
    return Rect(x=x, y=y, width=width, height=height)
