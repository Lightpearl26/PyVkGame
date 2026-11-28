"""M2 demo: a texture drawn through a custom GLSL fragment shader.

    python examples/shader_effect.py [image.png] [--frames N]

Without an image, a checkerboard texture is generated with numpy.
Keys: ESC quit · UP/DOWN wave strength · N/L nearest/linear filtering
"""

from __future__ import annotations

import argparse
import time
from pathlib import Path

import numpy as np

import pyvkgame as pv
from pyvkgame import Filter, Wrap, keys

HERE = Path(__file__).parent


def checkerboard(size: int = 256, cells: int = 8) -> np.ndarray:
    y, x = np.mgrid[0:size, 0:size] // (size // cells)
    img = np.zeros((size, size, 4), np.uint8)
    img[..., 3] = 255
    light = (x + y) % 2 == 0
    img[light] = (230, 200, 120, 255)
    img[~light] = (60, 70, 110, 255)
    return img


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("image", nargs="?", help="image file (PNG, JPEG, ...)")
    parser.add_argument("--frames", type=int, default=0, help="quit after N frames")
    args = parser.parse_args()

    window = pv.Window("PyVkGame — shader effect", 1280, 720)
    with pv.Renderer(window) as renderer:
        texture = (
            renderer.load_texture(args.image)
            if args.image
            else renderer.create_texture(checkerboard())
        )
        pipeline = renderer.create_pipeline(HERE / "shaders" / "wave.frag")
        print(f"{texture} | push constants: {[p['name'] for p in pipeline.push_constants]}")
        print(f"shader cache: {renderer.cache_dir or 'disabled'}")

        strength, filt = 1.0, Filter.LINEAR
        start = time.perf_counter()
        while not window.should_close:
            window.poll_events()
            if window.is_key_down(keys.ESCAPE):
                window.close()
            if window.is_key_down(keys.UP):
                strength = min(strength + 0.02, 5.0)
            if window.is_key_down(keys.DOWN):
                strength = max(strength - 0.02, 0.0)
            if window.is_key_down(keys.N):
                filt = Filter.NEAREST
            if window.is_key_down(keys.L):
                filt = Filter.LINEAR

            if not renderer.begin_frame():
                time.sleep(0.01)
                continue
            width, height = renderer.swapchain_size
            renderer.draw(
                pipeline,
                push={
                    "time": time.perf_counter() - start,
                    "strength": strength,
                    "texture_index": texture,
                    "sampler_index": pv.sampler_index(filt, Wrap.REPEAT),
                    "resolution": (width, height),
                },
            )
            renderer.end_frame()
            if args.frames and renderer.frame_count >= args.frames:
                window.close()


if __name__ == "__main__":
    main()
