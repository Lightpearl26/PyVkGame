from __future__ import annotations

from pyvkgame.video import draw
from pyvkgame.video.renderer import Color
from pyvkgame.video.surface import Surface


def test_draw_rect_mutates_surface_pixels() -> None:
    surface = Surface(16, 16)
    before = surface.array.copy()

    draw.rect(surface, Color(255, 0, 0), (0, 0, 16, 16), width=0)

    assert (surface.array != before).any()
    assert int(surface.array[:, :, 0].sum()) > 0


def test_draw_line_bumps_surface_version() -> None:
    surface = Surface(16, 16)
    before_version = surface.version

    draw.line(surface, Color(0, 255, 0), (0, 0), (15, 15), width=1)

    assert surface.version > before_version


def test_draw_polygon_changes_alpha_channel() -> None:
    surface = Surface(20, 20)

    draw.polygon(
        surface,
        Color(255, 255, 255, 180),
        points=[(2, 2), (17, 2), (10, 17)],
        width=0,
    )

    assert int(surface.array[:, :, 3].sum()) > 0
