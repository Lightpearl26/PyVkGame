"""M6 demo: 2D lights with ray-traced soft shadows (ray queries, RTX-class GPUs).

- The walls of a small dungeon are turned into a ray tracing scene
  (pyvkgame.raytracing.wall_boxes → Renderer.create_ray_geometry → RayScene).
- A crate slides back and forth: it is a second instance whose transform changes every
  frame, so its shadow moves too.
- examples/shaders/light2d.frag lights the floor: for every pixel and every light, a few
  rays towards the light's disc decide how much of it is visible (soft shadows).
- The mouse carries a light. Shaders reload while the demo runs.
- NVIDIA Streamline (optional, Windows + RTX, see pyvkgame.streamline): --dlss renders the
  1280×720 canvas into a larger window (1920×1080 by default) and lets DLSS upscale it;
  --reflex turns on Reflex low latency. The title shows the DLSS mode and Reflex latency.

    python examples/lights2d.py [--frames N] [--screenshot out.png]
                                [--dlss] [--reflex off|low_latency|boost] [--window WxH]

Keys: 1-8 rays per light · SPACE pause the lights · ESC quit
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
from pyvkgame import keys
from pyvkgame.raytracing import wall_boxes

SHADERS = Path(__file__).parent / "shaders"
SIZE = (1280, 720)
TILE = 40

# Dungeon walls as (x, y, width, height) rectangles in logical pixels.
# fmt: off
WALLS = [
    (0, 0, 1280, 40), (0, 680, 1280, 40), (0, 0, 40, 720), (1240, 0, 40, 720),  # border
    (400, 40, 40, 240), (400, 440, 40, 240),  # left room, with a doorway
    (840, 40, 40, 200), (840, 400, 40, 280), (880, 360, 200, 40),  # right rooms
    (200, 200, 80, 80), (200, 440, 80, 80),  # pillars
    (600, 300, 80, 120),  # centre block
    (1040, 160, 40, 40), (1120, 520, 40, 40),
]
# fmt: on
CRATE = (0, 0, 60, 60)  # moved by its instance transform

LIGHT_DTYPE = np.dtype([("pos_radius", np.float32, 4), ("color", np.float32, 4)])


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


def draw_floor(r: pv.Renderer) -> None:
    for ty in range(SIZE[1] // TILE):
        for tx in range(SIZE[0] // TILE):
            shade = 0.55 + 0.08 * ((tx * 7 + ty * 13) % 5) / 4
            tint = (shade, shade * 0.95, shade * 0.85) if (tx + ty) % 2 else (shade * 0.9,) * 3
            r.draw_rect(tx * TILE + 1, ty * TILE + 1, TILE - 2, TILE - 2, tint)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--frames", type=int)
    parser.add_argument("--screenshot", help="save the last frame as a PNG")
    parser.add_argument("--dlss", action="store_true", help="upscale the canvas with DLSS")
    parser.add_argument(
        "--reflex",
        choices=["off", "low_latency", "boost"],
        help="NVIDIA Reflex mode (enables Streamline)",
    )
    parser.add_argument("--window", help="window size, e.g. 1920x1080")
    args = parser.parse_args()

    use_streamline = args.dlss or args.reflex is not None
    if args.window:
        width, height = (int(v) for v in args.window.lower().split("x"))
        window_size = (width, height)
    else:
        window_size = (1920, 1080) if args.dlss else SIZE
    title = "PyVkGame — 2D lights and ray-traced shadows"
    window = pv.Window(title, *window_size)
    renderer = pv.Renderer(
        window,
        vsync=not args.frames,
        logical_size=SIZE,
        scale_mode=pv.ScaleMode.DLSS if args.dlss else pv.ScaleMode.FIT,
        streamline=use_streamline,
        reflex_mode=pv.ReflexMode[(args.reflex or "off").upper()],
    )
    if not renderer.ray_query_supported:
        raise SystemExit("This GPU has no ray query support (VK_KHR_ray_query).")
    renderer.hot_reload = True
    print(f"GPU: {renderer.device.name}")
    if use_streamline:
        print(
            f"Streamline: active={renderer.streamline_active} reflex={renderer.reflex_available} "
            f"dlss={renderer.dlss_available} {renderer.streamline_error}"
        )

    walls = renderer.create_ray_geometry(*wall_boxes(WALLS))
    crate = renderer.create_ray_geometry(*wall_boxes([CRATE]))
    scene = renderer.create_ray_scene(max_instances=8)

    floor = renderer.create_render_target(*SIZE)
    lighting = renderer.load_effect(SHADERS / "light2d.frag")
    lighting["scene"] = scene
    lighting["ambient"] = (0.05, 0.05, 0.08)
    lighting["samples"] = 4
    # One light buffer per frame in flight: the CPU never rewrites what the GPU still reads.
    light_buffers = [renderer.create_buffer(8 * LIGHT_DTYPE.itemsize) for _ in range(2)]
    lights = np.zeros(8, LIGHT_DTYPE)

    held: set[int] = set()

    def pressed(key: int) -> bool:
        down = window.is_key_down(key)
        was = key in held
        (held.add if down else held.discard)(key)
        return down and not was

    start = time.perf_counter()
    paused_at: float | None = None
    floor_ready = False
    last_title = 0.0
    with renderer:
        while not window.should_close:
            renderer.begin_simulation()  # Reflex sleeps here, before input and updates
            window.poll_events()
            if pressed(keys.ESCAPE):
                window.close()
            if pressed(keys.SPACE):
                paused_at = None if paused_at is not None else time.perf_counter() - start
            for n in range(1, 9):
                if pressed(getattr(keys, f"NUM_{n}")):
                    lighting["samples"] = n
            t = paused_at if paused_at is not None else time.perf_counter() - start

            crate_x = 560 + 180 * math.sin(t * 0.8)
            scene.set_instances([walls, (crate, (crate_x, 540))])

            mouse = renderer.window_to_logical(*window.mouse.position)
            lights[:] = 0
            lights[0] = ((*mouse, 420, 10), (1.0, 0.9, 0.7, 1.4))
            lights[1] = (
                (220 + 120 * math.cos(t), 360 + 120 * math.sin(t), 380, 14),
                (0.3, 0.5, 1.0, 1.2),
            )
            lights[2] = ((1050, 260 + 60 * math.sin(t * 1.7), 360, 12), (1.0, 0.3, 0.2, 1.3))
            lights[3] = ((660, 120, 300, 8), (0.4, 1.0, 0.5, 0.9))
            lights[4] = ((980, 560, 260, 6), (1.0, 0.8, 0.3, 1.0 + 0.3 * math.sin(t * 9)))
            count = 5

            if not renderer.begin_frame():
                time.sleep(0.01)
                continue
            buffer = light_buffers[renderer.frame_count % 2]
            buffer.write(lights.tobytes())

            if not floor_ready:  # render targets keep their content between frames
                renderer.set_target(floor)
                draw_floor(renderer)
                renderer.set_target(None)
                floor_ready = True
            renderer.apply(lighting, floor, {"lights": buffer, "light_count": count})
            for x, y, w, h in WALLS:
                renderer.draw_rect(x, y, w, h, (0.16, 0.15, 0.2))
            renderer.draw_rect(crate_x, 540, CRATE[2], CRATE[3], (0.45, 0.3, 0.15))
            renderer.draw_rect(crate_x, 540, CRATE[2], CRATE[3], (0.25, 0.15, 0.05), thickness=4)
            for light in lights[:count]:
                (x, y, _, size), color = light["pos_radius"], light["color"]
                renderer.draw_circle(x, y, max(size * 0.6, 4), (*color[:3], 1.0))

            last = bool(args.frames) and renderer.frame_count + 1 >= args.frames
            pixels = renderer.end_frame(capture=bool(args.screenshot) and last)
            if pixels is not None:
                write_png(args.screenshot, pixels)
                print(f"screenshot saved to {args.screenshot}")
            for error in renderer.shader_errors:
                print("shader error:", error.splitlines()[0])
            if use_streamline and time.perf_counter() - last_title > 0.5:
                last_title = time.perf_counter()
                parts = [title]
                if args.dlss:
                    quality = renderer.dlss_quality
                    parts.append(f"DLSS {quality.name}" if quality else "DLSS off")
                report = renderer.latency_report()
                if report["available"]:
                    parts.append(f"Reflex {renderer.reflex_mode.name} {report['total_ms']:.1f} ms")
                window.title = " · ".join(parts)
            if args.frames and renderer.frame_count >= args.frames:
                elapsed = time.perf_counter() - start
                print(
                    f"{renderer.frame_count} frames | FPS {renderer.frame_count / elapsed:.0f} "
                    f"| validation errors {renderer.validation_errors}"
                )
                if args.dlss:
                    print(
                        f"DLSS: active={renderer.dlss_active} quality={renderer.dlss_quality} "
                        f"{renderer.dlss_status}"
                    )
                if use_streamline:
                    print("Reflex latency:", renderer.latency_report())
                window.close()


if __name__ == "__main__":
    main()
