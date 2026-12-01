"""Depth demo: a small 3D diorama of boxes and standing cards, with a 2D overlay.

- Boxes are 36-vertex cubes built in examples/shaders/diorama_box.vert; cards are upright
  cut-out quads (examples/shaders/diorama_card.*) whose transparent texels are discarded.
- Both pipelines test and write depth (create_pipeline(..., depth_test=True,
  depth_write=True)); boxes cull their back faces (CullMode.BACK).
- The camera is an oblique orthographic matrix (the camera looks north and down at the
  table), passed to the shaders in push constants.
- The canvas pass has a depth target (set_target(None, depth=..., clear_depth=1.0)). The
  text and panel overlay are drawn in that same pass: built-in sprites, shapes and text
  neither test nor write depth, so they stay on top.

    python examples/diorama.py [--frames N] [--screenshot out.png] [--font path.ttf]

Keys: arrows/WASD move the hero card · PAGE UP/DOWN tilt the camera · ESC quit
"""

from __future__ import annotations

import argparse
import math
import struct
import time
import zlib
from pathlib import Path

import numpy as np

import pyvkgame as pv
from pyvkgame import CullMode, keys

SHADERS = Path(__file__).parent / "shaders"
SIZE = (1280, 720)
FONT_CANDIDATES = [
    "C:/Windows/Fonts/segoeui.ttf",
    "C:/Windows/Fonts/arial.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/TTF/DejaVuSans.ttf",
    "/System/Library/Fonts/Supplemental/Arial.ttf",
]

# The table: x east, y north, z up, in tiles. Boxes are (x, y, z, width, depth, height, rgb).
# fmt: off
GROUND = (0.0, 0.0, -0.25, 12.0, 8.0, 0.25, (0.36, 0.55, 0.30))
BOXES = [
    (2.0, 2.0, 0.0, 1.0, 1.0, 1.0, (0.62, 0.44, 0.25)),   # crates
    (3.0, 2.0, 0.0, 1.0, 1.0, 1.0, (0.58, 0.40, 0.22)),
    (2.5, 2.0, 1.0, 1.0, 1.0, 1.0, (0.66, 0.48, 0.28)),
    (6.0, 4.5, 0.0, 4.0, 0.6, 1.6, (0.55, 0.55, 0.60)),   # wall
    (8.5, 1.5, 0.0, 1.5, 1.5, 0.5, (0.45, 0.45, 0.52)),   # step
    (1.0, 6.0, 0.0, 0.8, 0.8, 2.2, (0.50, 0.50, 0.58)),   # pillar
]
# fmt: on
# Cards: (texture name, x, y, width, height).
CARDS = [("tree", 4.5, 6.5, 1.6, 2.4), ("tree", 10.5, 6.0, 1.6, 2.4), ("npc", 7.5, 5.8, 0.8, 1.4)]


def oblique_camera(pitch_degrees: float, center: tuple[float, float], width: float) -> np.ndarray:
    """World (x, y, z) to Vulkan clip space: x to the right, north and up both rise on
    screen, depth grows towards the north. Orthographic, so w stays 1."""
    pitch = math.radians(pitch_degrees)
    s, c = math.sin(pitch), math.cos(pitch)
    sx = 2.0 / width
    sy = sx * SIZE[0] / SIZE[1]  # square tiles on a 16:9 canvas
    near, far = -6.0, 10.0  # range of y*cos - z*sin over the table
    cx, cy = center
    up_center = cy * s  # screen-up coordinate of the centre (at z = 0)
    return np.array(
        [
            [sx, 0.0, 0.0, -cx * sx],
            [0.0, -sy * s, -sy * c, up_center * sy],  # Vulkan clip y points down
            [0.0, c / (far - near), -s / (far - near), -near / (far - near)],
            [0.0, 0.0, 0.0, 1.0],
        ],
        np.float32,
    )


def column_major(matrix: np.ndarray) -> list[float]:
    """Push constants fill a mat4 column by column."""
    return [float(v) for v in matrix.T.flatten()]


def card_textures(renderer: pv.Renderer) -> dict[str, pv.Texture]:
    """Small cut-out images drawn with numpy: a tree, a villager and the hero."""
    size = 64
    y, x = np.mgrid[0:size, 0:size].astype(np.float32) / size

    def image(layers: list[tuple[np.ndarray, tuple[int, int, int]]]) -> np.ndarray:
        img = np.zeros((size, size, 4), np.uint8)
        for mask, rgb in layers:
            img[mask] = (*rgb, 255)
        return img

    trunk = (abs(x - 0.5) < 0.08) & (y > 0.7)
    crown = (y > 0.05) & (y < 0.78) & (abs(x - 0.5) < (y - 0.05) * 0.6)
    tree = image([(trunk, (110, 75, 45)), (crown, (40, 120, 60))])

    def person(cloth: tuple[int, int, int]) -> np.ndarray:
        head = (x - 0.5) ** 2 + (y - 0.2) ** 2 < 0.018
        body = (abs(x - 0.5) < 0.25 - (0.9 - y) * 0.1) & (y > 0.34) & (y < 0.95)
        return image([(body, cloth), (head, (240, 205, 170))])

    return {
        "tree": renderer.create_texture(tree),
        "npc": renderer.create_texture(person((70, 90, 170))),
        "hero": renderer.create_texture(person((190, 60, 50))),
    }


def write_png(path: str, rgba: np.ndarray) -> None:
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


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--frames", type=int, default=0, help="quit after N frames")
    parser.add_argument("--screenshot", help="save the last frame as PNG (with --frames)")
    parser.add_argument("--font", help="TrueType font for the overlay")
    args = parser.parse_args()

    window = pv.Window("PyVkGame — diorama (depth)", *SIZE)
    with pv.Renderer(window, logical_size=SIZE) as renderer:
        renderer.clear_color = (0.10, 0.12, 0.18)
        boxes = renderer.create_pipeline(
            SHADERS / "diorama_box.frag",
            SHADERS / "diorama_box.vert",
            depth_test=True,
            depth_write=True,
            cull=CullMode.BACK,
        )
        cards = renderer.create_pipeline(
            SHADERS / "diorama_card.frag",
            SHADERS / "diorama_card.vert",
            depth_test=True,
            depth_write=True,
        )
        depth = renderer.create_depth_target(*SIZE)
        textures = card_textures(renderer)
        font_path = next((p for p in [args.font, *FONT_CANDIDATES] if p and Path(p).exists()), None)
        font = renderer.load_font(font_path, 22) if font_path else None
        sampler = pv.sampler_index(pv.Filter.NEAREST, pv.Wrap.CLAMP)

        hero = [5.0, 2.5]
        pitch = 50.0
        last = time.perf_counter()
        fps = 0.0
        while not window.should_close:
            window.poll_events()
            now = time.perf_counter()
            dt, last = min(now - last, 0.1), now
            fps = fps * 0.95 + (1.0 / dt if dt > 0 else 0.0) * 0.05
            if window.is_key_down(keys.ESCAPE):
                window.close()
            speed = 3.0 * dt
            if window.is_key_down(keys.LEFT) or window.is_key_down(keys.A):
                hero[0] -= speed
            if window.is_key_down(keys.RIGHT) or window.is_key_down(keys.D):
                hero[0] += speed
            if window.is_key_down(keys.UP) or window.is_key_down(keys.W):
                hero[1] += speed
            if window.is_key_down(keys.DOWN) or window.is_key_down(keys.S):
                hero[1] -= speed
            hero[0] = min(max(hero[0], 0.5), 11.5)
            hero[1] = min(max(hero[1], 0.2), 7.8)
            if window.is_key_down(keys.PAGE_UP):
                pitch = min(pitch + 30.0 * dt, 80.0)
            if window.is_key_down(keys.PAGE_DOWN):
                pitch = max(pitch - 30.0 * dt, 20.0)

            if not renderer.begin_frame():
                time.sleep(0.01)
                continue
            view_proj = column_major(oblique_camera(pitch, (6.0, 3.6), 13.0))

            # 3D: everything tests and writes the depth target.
            renderer.set_target(None, depth=depth, clear_depth=1.0)
            for x, y, z, w, d, h, rgb in [GROUND, *BOXES]:
                renderer.draw(
                    boxes,
                    36,
                    push={
                        "view_proj": view_proj,
                        "origin": (x, y, z, 0.0),
                        "size": (w, d, h, 0.0),
                        "color": (*rgb, 1.0),
                    },
                )
            for name, x, y, w, h in [*CARDS, ("hero", hero[0], hero[1], 0.8, 1.4)]:
                renderer.draw(
                    cards,
                    6,
                    push={
                        "view_proj": view_proj,
                        "base": (x, y, 0.0, w),
                        "height": h,
                        "texture_index": textures[name],
                        "sampler_index": sampler,
                    },
                )

            # 2D overlay in the same pass: built-ins ignore depth, so they draw on top.
            renderer.draw_rect(16, 16, 470, 92, (0, 0, 0, 0.55))
            renderer.draw_rect(16, 16, 470, 92, (1, 1, 1, 0.6), thickness=2)
            if font:
                renderer.draw_text(font, "Diorama: boxes and cards with depth", 30, 26)
                renderer.draw_text(
                    font,
                    f"arrows move, PgUp/PgDn tilt ({pitch:.0f} deg)   {fps:.0f} fps",
                    30,
                    62,
                    color=(0.8, 0.85, 1.0),
                )
            renderer.set_target(None)

            last_frame = bool(args.frames) and renderer.frame_count + 1 >= args.frames
            pixels = renderer.end_frame(capture=bool(args.screenshot) and last_frame)
            if last_frame:
                if args.screenshot and pixels is not None:
                    write_png(args.screenshot, pixels)
                    print(f"screenshot saved to {args.screenshot}")
                window.close()
        print(f"validation errors: {renderer.validation_errors}")


if __name__ == "__main__":
    main()
