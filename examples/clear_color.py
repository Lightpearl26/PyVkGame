"""M1 demo: open a window and animate the clear colour.

Keys: ESC quit · F11 borderless fullscreen · F10 exclusive fullscreen · V toggle vsync

    python examples/clear_color.py [--frames N] [--no-vsync]
"""

from __future__ import annotations

import argparse
import colorsys
import time

import pyvkgame as pv
from pyvkgame import WindowMode, keys


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--frames", type=int, default=0, help="quit after N frames (0 = never)")
    parser.add_argument("--no-vsync", action="store_true")
    args = parser.parse_args()

    window = pv.Window("PyVkGame — clear colour", 1280, 720)
    renderer = pv.Renderer(window, vsync=not args.no_vsync)
    print(f"GPU: {renderer.device.name} | present mode: {renderer.present_mode}")

    held: set[int] = set()

    def pressed(key: int) -> bool:
        """True on the frame a key goes down (raw polling until M4 brings real input)."""
        down = window.is_key_down(key)
        was = key in held
        if down:
            held.add(key)
        else:
            held.discard(key)
        return down and not was

    start = last_report = time.perf_counter()
    frames_since_report = 0
    with renderer:
        while not window.should_close:
            window.poll_events()
            if pressed(keys.ESCAPE):
                window.close()
            if pressed(keys.F11):
                window.mode = (
                    WindowMode.WINDOWED
                    if window.mode == WindowMode.BORDERLESS
                    else WindowMode.BORDERLESS
                )
            if pressed(keys.F10):
                window.mode = (
                    WindowMode.WINDOWED
                    if window.mode == WindowMode.FULLSCREEN
                    else WindowMode.FULLSCREEN
                )
            if pressed(keys.V):
                renderer.vsync = not renderer.vsync

            if not renderer.begin_frame():
                time.sleep(0.01)  # minimised: don't spin
                continue
            hue = ((time.perf_counter() - start) * 0.1) % 1.0
            renderer.clear_color = colorsys.hsv_to_rgb(hue, 0.6, 0.5)
            renderer.end_frame()

            frames_since_report += 1
            now = time.perf_counter()
            if now - last_report >= 1.0:
                fps = frames_since_report / (now - last_report)
                width, height = renderer.swapchain_size
                window.title = (
                    f"PyVkGame — {fps:.0f} FPS — {width}×{height} — {renderer.present_mode}"
                )
                frames_since_report, last_report = 0, now
            if args.frames and renderer.frame_count >= args.frames:
                window.close()


if __name__ == "__main__":
    main()
