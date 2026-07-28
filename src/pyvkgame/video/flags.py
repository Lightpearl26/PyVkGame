from __future__ import annotations

from enum import IntFlag, auto


class WindowFlags(IntFlag):
    NONE = 0
    FULLSCREEN = auto()
    NOFRAME = auto()
    RESIZABLE = auto()
    HIDDEN = auto()
    VSYNC = auto()
    SCALED = auto()
    MSAA4X = auto()


class SurfaceFlags(IntFlag):
    NONE = 0
    SRCALPHA = auto()


# Pygame-like convenient aliases.
FULLSCREEN = WindowFlags.FULLSCREEN
NOFRAME = WindowFlags.NOFRAME
RESIZABLE = WindowFlags.RESIZABLE
HIDDEN = WindowFlags.HIDDEN
VSYNC = WindowFlags.VSYNC
SCALED = WindowFlags.SCALED
MSAA4X = WindowFlags.MSAA4X
MSAA4x = WindowFlags.MSAA4X
SRCALPHA = SurfaceFlags.SRCALPHA
