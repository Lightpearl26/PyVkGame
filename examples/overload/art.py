"""Procedural art for Overload: every texture is generated with numpy, no asset files."""

from __future__ import annotations

import struct
import zlib
from pathlib import Path

import numpy as np

FONT_CANDIDATES = [
    "C:/Windows/Fonts/consola.ttf",
    "C:/Windows/Fonts/segoeui.ttf",
    "C:/Windows/Fonts/arial.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/System/Library/Fonts/Supplemental/Arial.ttf",
]
# Fonts with thousands of CJK glyphs, for the glyph-atlas capacity test.
CJK_FONT_CANDIDATES = [
    "C:/Windows/Fonts/msyh.ttc",
    "C:/Windows/Fonts/msgothic.ttc",
    "C:/Windows/Fonts/simsun.ttc",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf",
]


def find_font(path: str | None, candidates: list[str] = FONT_CANDIDATES) -> str | None:
    for candidate in ([path] if path else []) + candidates:
        if candidate and Path(candidate).exists():
            return candidate
    return None


def _canvas(size: int) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    img = np.zeros((size, size, 4), np.float32)
    yy, xx = np.mgrid[0:size, 0:size].astype(np.float32)
    c = (size - 1) / 2.0
    return img, (xx - c) / c, (yy - c) / c  # coordinates in -1..1


def _to_u8(img: np.ndarray) -> np.ndarray:
    return (np.clip(img, 0.0, 1.0) * 255.0 + 0.5).astype(np.uint8)


def _paint(img: np.ndarray, inside: np.ndarray, edge: np.ndarray, fill, rim) -> np.ndarray:
    """Fill a shape (signed distance < 0) with a glowing rim of width ``edge``."""
    a_fill = np.clip(-inside / edge, 0, 1)
    a_rim = np.clip(1.0 - np.abs(inside) / edge, 0, 1)
    for ch in range(3):
        img[..., ch] = fill[ch] * a_fill + rim[ch] * a_rim
    img[..., 3] = np.maximum(a_fill * fill[3], a_rim)
    return img


def ship(size: int = 64) -> np.ndarray:
    """The player: an arrow pointing to +x (rotation 0)."""
    img, x, y = _canvas(size)
    # Signed distance to a triangle-ish arrow, approximated by three half-planes.
    d = np.maximum.reduce(
        [-x - 0.7, (x * 0.55 + np.abs(y)) - 0.62, -(x + 0.25) * 0.4 + np.abs(y) * 1.4 - 0.75]
    )
    d = np.maximum(d, -(np.abs(y) - 0.12) - (x + 0.35) * 2)  # notch at the back
    return _to_u8(_paint(img, d, 0.12, (0.2, 0.8, 1.0, 0.85), (0.85, 1.0, 1.0)))


def diamond(size: int = 48) -> np.ndarray:
    img, x, y = _canvas(size)
    d = np.abs(x) + np.abs(y) * 1.3 - 0.85
    return _to_u8(_paint(img, d, 0.15, (1.0, 0.15, 0.55, 0.7), (1.0, 0.7, 0.9)))


def hexagon(size: int = 56) -> np.ndarray:
    img, x, y = _canvas(size)
    ax, ay = np.abs(x), np.abs(y)
    d = np.maximum(ax * 0.866 + ay * 0.5, ay) - 0.82
    core = np.sqrt(x * x + y * y) - 0.28
    img = _paint(img, d, 0.12, (1.0, 0.55, 0.1, 0.65), (1.0, 0.9, 0.5))
    hot = np.clip(-core / 0.1, 0, 1)
    img[..., :3] = img[..., :3] * (1 - hot[..., None]) + np.array([1.0, 1.0, 0.8]) * hot[..., None]
    return _to_u8(img)


def weaver(size: int = 48) -> np.ndarray:
    img, x, y = _canvas(size)
    r = np.sqrt(x * x + y * y)
    a = np.arctan2(y, x)
    d = r - (0.62 + 0.25 * np.cos(a * 3))
    return _to_u8(_paint(img, d, 0.14, (0.6, 1.0, 0.2, 0.7), (0.9, 1.0, 0.7)))


def boss(size: int = 192) -> np.ndarray:
    img, x, y = _canvas(size)
    r = np.sqrt(x * x + y * y)
    a = np.arctan2(y, x)
    d = r - (0.7 + 0.18 * np.cos(a * 8))
    ring = np.abs(r - 0.35) - 0.06
    img = _paint(img, d, 0.06, (0.55, 0.1, 1.0, 0.75), (0.95, 0.75, 1.0))
    glow = np.clip(1.0 - np.abs(ring) / 0.05, 0, 1)
    img[..., :3] += glow[..., None] * np.array([1.0, 0.4, 0.9])
    return _to_u8(img)


def debris(size: int = 48, seed: int = 0) -> np.ndarray:
    """A dark rock (it is an occluder: it casts ray-traced shadows on the floor)."""
    rng = np.random.default_rng(seed)
    img, x, y = _canvas(size)
    d = np.maximum(np.abs(x), np.abs(y)) - 0.86
    noise = rng.uniform(0.0, 0.08, (size, size)).astype(np.float32)
    img = _paint(img, d, 0.1, (0.16, 0.17, 0.22, 1.0), (0.45, 0.5, 0.65))
    img[..., :3] += noise[..., None] * (img[..., 3:4] > 0.5)
    return _to_u8(img)


def grid_tile(size: int = 96) -> np.ndarray:
    """One repeating cell of the neon floor."""
    img = np.zeros((size, size, 4), np.float32)
    img[...] = (0.035, 0.04, 0.07, 1.0)
    yy, xx = np.mgrid[0:size, 0:size]
    line = (xx < 2) | (yy < 2)
    img[line] = (0.12, 0.2, 0.42, 1.0)
    sub = ((xx % (size // 4)) == 0) | ((yy % (size // 4)) == 0)
    img[sub & ~line] = (0.06, 0.08, 0.15, 1.0)
    return _to_u8(img)


def noise_texture(size: int, seed: int) -> np.ndarray:
    rng = np.random.default_rng(seed)
    img = rng.integers(0, 256, (size, size, 4), dtype=np.uint8)
    img[..., 3] = 255
    return img


def write_png(path: str | Path, rgba: np.ndarray) -> None:
    """Minimal PNG writer (no Pillow needed)."""
    height, width, _ = rgba.shape
    raw = b"".join(b"\x00" + rgba[y].tobytes() for y in range(height))

    def chunk(kind: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(kind + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", crc)

    header = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    Path(path).write_bytes(
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", header)
        + chunk(b"IDAT", zlib.compress(raw, 6))
        + chunk(b"IEND", b"")
    )
