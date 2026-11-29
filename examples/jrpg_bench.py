"""M3 benchmark: a 1920x1080 JRPG-like scene.

3 tile layers of 32px tiles (~5,900 quads), 200 animated characters, a dialog box that
types French text, a fade, and an overlay with FPS, Python time (building the frame) and
submit time (end_frame: recording + submission; on a software renderer like llvmpipe it
also includes the rasterisation itself). Every asset is generated with
numpy, so the demo needs no files (pass --font to use a specific TTF).

    python examples/jrpg_bench.py [--frames N] [--no-vsync] [--font path.ttf] [--screenshot out.png]

Keys: ESC quit · F11 borderless · V vsync · arrows scroll the camera · SPACE restart the dialog
"""

from __future__ import annotations

import argparse
import struct
import time
import zlib
from pathlib import Path

import numpy as np

import pyvkgame as pv
from pyvkgame import Atlas, Camera, Filter, WindowMode, keys

LOGICAL = (1920, 1080)
TILE = 32
DIALOG = (
    "Bienvenue dans le royaume d'Alkya ! Les héros se réveillent à l'aube, prêts à "
    "défendre l'héritage de leurs ancêtres. « Où allons-nous ? » demanda Élise. "
    "Le vieux mage sourit : « Là où la forêt rencontre la mer, voyageuse. »"
)
FONT_CANDIDATES = [
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
    "C:/Windows/Fonts/segoeui.ttf",
    "C:/Windows/Fonts/arial.ttf",
    "/System/Library/Fonts/Supplemental/Arial.ttf",
]


def make_tileset() -> np.ndarray:
    """8x4 tiles of 32px: grass, water, sand, stone, flowers, trees, ..."""
    rng = np.random.default_rng(7)
    img = np.zeros((4 * TILE, 8 * TILE, 4), np.uint8)
    palette = [
        (76, 140, 64),
        (64, 120, 180),
        (210, 190, 120),
        (120, 120, 130),
        (90, 160, 70),
        (40, 100, 50),
        (150, 110, 70),
        (180, 180, 190),
    ]
    for i in range(32):
        tx, ty = (i % 8) * TILE, (i // 8) * TILE
        base = np.array(palette[i % 8], np.int16)
        noise = rng.integers(-18, 18, (TILE, TILE, 1))
        tile = np.clip(base + noise, 0, 255).astype(np.uint8)
        img[ty : ty + TILE, tx : tx + TILE, :3] = tile
        img[ty : ty + TILE, tx : tx + TILE, 3] = 255
        if i >= 16:  # decoration layer: transparent tiles with a shape
            img[ty : ty + TILE, tx : tx + TILE, 3] = 0
            yy, xx = np.mgrid[0:TILE, 0:TILE]
            mask = (xx - 16) ** 2 + (yy - 16) ** 2 < (6 + i % 8) ** 2
            img[ty : ty + TILE, tx : tx + TILE][mask] = (*palette[(i + 3) % 8], 255)
    return img


def make_characters() -> np.ndarray:
    """4 directions x 4 frames of 32x48 characters (simple bodies that bob)."""
    img = np.zeros((4 * 48, 4 * 32, 4), np.uint8)
    for d in range(4):
        for f in range(4):
            x0, y0 = f * 32, d * 48
            bob = (0, 2, 0, -2)[f]
            body = (60 + 40 * d, 80, 200 - 30 * d, 255)
            img[y0 + 18 + bob : y0 + 44 + bob, x0 + 8 : x0 + 24] = body
            yy, xx = np.mgrid[0:16, 0:16]
            head = (xx - 8) ** 2 + (yy - 8) ** 2 < 49
            img[y0 + 4 + bob : y0 + 20 + bob, x0 + 8 : x0 + 24][head] = (240, 200, 170, 255)
    return img


def build_layers(atlas: Atlas) -> list[np.ndarray]:
    """Three full-screen tile layers as SPRITE_DTYPE arrays (built once)."""
    cols, rows = LOGICAL[0] // TILE + 1, LOGICAL[1] // TILE + 1
    gy, gx = np.mgrid[0:rows, 0:cols]
    positions = np.stack([gx.ravel() * TILE, gy.ravel() * TILE], axis=1).astype(np.float32)
    rng = np.random.default_rng(3)
    layers = []
    for lo, hi, density in [(0, 8, 1.0), (8, 16, 0.9), (16, 32, 0.9)]:
        keep = rng.random(len(positions)) < density
        ids = rng.integers(lo, hi, keep.sum())
        sprites = pv.sprite_array(int(keep.sum()), texture=atlas.texture, filter=Filter.NEAREST)
        sprites["pos"] = positions[keep]
        sprites["size"] = TILE
        sprites["uv"] = atlas.uvs(ids)
        layers.append(sprites)
    return layers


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


def find_font(path: str | None) -> str:
    for candidate in ([path] if path else []) + FONT_CANDIDATES:
        if candidate and Path(candidate).exists():
            return candidate
    raise SystemExit("No font found: pass --font path/to/font.ttf")


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--frames", type=int, default=0)
    parser.add_argument("--no-vsync", action="store_true")
    parser.add_argument("--font")
    parser.add_argument("--screenshot", help="save the last frame as PNG (with --frames)")
    args = parser.parse_args()

    window = pv.Window("Heritage of Alkya — PyVkGame M3 bench", 1280, 720)
    renderer = pv.Renderer(window, vsync=not args.no_vsync, logical_size=LOGICAL)
    tiles = Atlas.grid(renderer.create_texture(make_tileset()), TILE)
    chars = Atlas.grid(renderer.create_texture(make_characters()), 32, 48)
    layers = build_layers(tiles)
    font = renderer.load_font(find_font(args.font), 30)
    small = renderer.load_font(find_font(args.font), 20)
    font.preload(DIALOG)

    rng = np.random.default_rng(11)
    n_chars = 200
    char_pos = rng.random((n_chars, 2)) * (LOGICAL[0] - 64, LOGICAL[1] - 400) + (32, 32)
    char_vel = (rng.random((n_chars, 2)) - 0.5) * 120
    print(f"GPU: {renderer.device.name} | tiles per frame: {sum(len(layer) for layer in layers)}")

    held: set[int] = set()

    def pressed(key: int) -> bool:
        down = window.is_key_down(key)
        was = key in held
        (held.add if down else held.discard)(key)
        return down and not was

    camera = Camera()
    start = last = time.perf_counter()
    dialog_start = start
    cpu_ms = submit_ms = fps = 0.0
    frames_since, report_t = 0, start
    with renderer:
        while not window.should_close:
            window.poll_events()
            now = time.perf_counter()
            dt, last = now - last, now
            if pressed(keys.ESCAPE):
                window.close()
            if pressed(keys.F11):
                window.mode = (
                    WindowMode.WINDOWED
                    if window.mode == WindowMode.BORDERLESS
                    else WindowMode.BORDERLESS
                )
            if pressed(keys.V):
                renderer.vsync = not renderer.vsync
            if pressed(keys.SPACE):
                dialog_start = now
            speed = 400 * dt
            camera.x += (window.is_key_down(keys.RIGHT) - window.is_key_down(keys.LEFT)) * speed
            camera.y += (window.is_key_down(keys.DOWN) - window.is_key_down(keys.UP)) * speed

            # Update characters (vectorised): bounce inside the map.
            char_pos += char_vel * dt
            for axis, limit in ((0, LOGICAL[0] - 32), (1, LOGICAL[1] - 48)):
                out = (char_pos[:, axis] < 0) | (char_pos[:, axis] > limit)
                char_vel[out, axis] *= -1
            char_pos.clip((0, 0), (LOGICAL[0] - 32, LOGICAL[1] - 48), out=char_pos)

            if not renderer.begin_frame():
                time.sleep(0.01)
                continue
            cpu_start = time.perf_counter()

            # World (scrolled by the camera).
            renderer.camera = camera
            for layer in layers:
                renderer.draw_sprites(layer)
            frame = int(now * 8) % 4
            direction = np.where(
                np.abs(char_vel[:, 0]) > np.abs(char_vel[:, 1]),
                np.where(char_vel[:, 0] > 0, 2, 1),
                np.where(char_vel[:, 1] > 0, 0, 3),
            )
            order = np.argsort(char_pos[:, 1])  # y-sort: lower characters drawn last
            people = pv.sprite_array(n_chars, texture=chars.texture, filter=Filter.NEAREST)
            people["pos"] = char_pos[order]
            people["size"] = (32, 48)
            people["uv"] = chars.uvs(direction[order] * 4 + frame)
            renderer.draw_sprites(people)

            # UI (screen space).
            renderer.camera = None
            box = (160, LOGICAL[1] - 300, LOGICAL[0] - 320, 240)
            renderer.draw_rect(*box, (12, 16, 40, 225))
            renderer.draw_rect(*box, (230, 220, 180), thickness=4)
            shown = DIALOG[: int((now - dialog_start) * 40)]
            renderer.draw_text(
                font,
                shown,
                box[0] + 32,
                box[1] + 28,
                color=(250, 245, 230),
                max_width=box[2] - 64,
                line_spacing=1.2,
            )
            renderer.draw_circle(
                box[0] + box[2] - 40,
                box[1] + box[3] - 36,
                10,
                (230, 220, 180),
                thickness=3 if len(shown) < len(DIALOG) else 0,
            )
            stats = renderer.frame_stats
            renderer.draw_text(
                small,
                f"{fps:5.0f} FPS   Python {cpu_ms:4.1f} ms   submit {submit_ms:4.1f} ms   "
                f"{stats['sprites']} sprites   "
                f"{stats['draw_calls']} draw calls   {renderer.present_mode}",
                24,
                20,
                color=(255, 255, 255),
            )
            # Fade in over the first 1.5 seconds.
            fade = max(0.0, 1.0 - (now - start) / 1.5)
            if fade > 0:
                renderer.draw_rect(0, 0, *LOGICAL, (0.0, 0.0, 0.0, fade))

            submit_start = time.perf_counter()
            last_frame = bool(args.frames) and renderer.frame_count + 1 >= args.frames
            pixels = renderer.end_frame(capture=bool(args.screenshot) and last_frame)
            done = time.perf_counter()
            if pixels is None:  # the capture frame waits for the GPU: keep it out of the stats
                cpu_ms = 0.9 * cpu_ms + 0.1 * (submit_start - cpu_start) * 1000
                submit_ms = 0.9 * submit_ms + 0.1 * (done - submit_start) * 1000
            else:
                write_png(args.screenshot, pixels)
                print(f"screenshot saved to {args.screenshot}")

            frames_since += 1
            if now - report_t >= 1.0:
                fps, frames_since, report_t = frames_since / (now - report_t), 0, now
            if args.frames and renderer.frame_count >= args.frames:
                # Average over the whole run: short runs may end before the first 1 s report.
                avg_fps = renderer.frame_count / max(done - start, 1e-9)
                print(
                    f"{renderer.frame_count} frames | FPS {avg_fps:.0f} | Python {cpu_ms:.2f} ms | "
                    f"submit {submit_ms:.2f} ms | {stats}"
                )
                window.close()


if __name__ == "__main__":
    main()
