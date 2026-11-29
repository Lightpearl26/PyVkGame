"""M5 demo: compute shaders, post-processing and shader hot reload.

- The background is Conway's game of life, simulated by a compute shader in two storage
  textures (ping-pong) and drawn as a sprite.
- Sprites move on top.
- The canvas goes through a post chain: colour grading, then a CRT effect.
- Shaders reload while the demo runs: edit examples/shaders/grade.frag, crt.frag or
  life.comp and save.

    python examples/effects.py [--frames N]

Keys: 1 grading on/off · 2 CRT on/off · R reseed · UP/DOWN CRT strength · ESC quit
"""

from __future__ import annotations

import argparse
import math
import random
from pathlib import Path

import pyvkgame as pv
from pyvkgame import TextureFormat, keys

SHADERS = Path(__file__).parent / "shaders"
GRID = (320, 180)


class EffectsDemo(pv.App):
    title = "PyVkGame — effects"
    logical_size = (1280, 720)

    def __init__(self, **options: object) -> None:
        super().__init__(**options)
        self.renderer.hot_reload = True  # check shader files every 0.25 s

    def setup(self) -> None:
        r = self.renderer
        if not r.storage_textures_supported:
            raise SystemExit("This GPU has no storage image support (needed for the compute part)")
        self.cells = [r.create_storage_texture(*GRID, TextureFormat.RGBA8) for _ in range(2)]
        self.life = r.create_compute_pipeline(SHADERS / "life.comp")
        self.grade = r.load_effect(SHADERS / "grade.frag")
        self.grade["saturation"] = 1.3
        self.grade["contrast"] = 1.1
        self.grade["tint"] = (1.05, 1.0, 0.92, 1.0)
        self.crt = r.load_effect(SHADERS / "crt.frag")
        self.crt["strength"] = 1.0
        self.use_grade, self.use_crt = True, True
        self.seed = 1
        self.current = 0
        self.balls = [
            [
                random.uniform(100, 1180),
                random.uniform(100, 620),
                random.uniform(-200, 200),
                random.uniform(-200, 200),
            ]
            for _ in range(40)
        ]
        self.actions.bind("grade", keys.NUM_1).bind("crt", keys.NUM_2).bind("reseed", keys.R)
        self.actions.bind("quit", keys.ESCAPE)
        print("Hot reload is on: edit examples/shaders/*.frag / life.comp and save.")

    def update(self, dt: float) -> None:
        a = self.actions
        if a.pressed("quit"):
            self.quit()
        if a.pressed("grade"):
            self.use_grade = not self.use_grade
        if a.pressed("crt"):
            self.use_crt = not self.use_crt
        if a.pressed("reseed"):
            self.seed += 1
        strength = self.crt["strength"] + a.axis("down", "up") * dt
        self.crt["strength"] = min(max(strength, 0.0), 2.0)
        for b in self.balls:
            b[0] += b[2] * dt
            b[1] += b[3] * dt
            if not 20 < b[0] < 1260:
                b[2] = -b[2]
            if not 20 < b[1] < 700:
                b[3] = -b[3]

    def render(self, alpha: float) -> None:
        r = self.renderer
        src, dst = self.cells[self.current], self.cells[1 - self.current]
        with r.debug_group("life"):
            r.dispatch_for(self.life, *GRID, push={"src": src, "dst": dst, "seed": self.seed})
        self.seed = 0
        self.current = 1 - self.current
        r.draw_sprite(dst, 0, 0, 1280, 720, color=(0.2, 0.8, 0.6), filter=pv.Filter.NEAREST)
        for i, (x, y, _, _) in enumerate(self.balls):
            hue = (i / len(self.balls) + r.time * 0.05) % 1.0
            color = tuple(0.5 + 0.5 * math.cos(6.283 * (hue + k / 3)) for k in range(3))
            r.draw_circle(x, y, 18, color)
        r.post_effects = [
            e for e, on in ((self.grade, self.use_grade), (self.crt, self.use_crt)) if on
        ]
        for error in r.shader_errors:
            print("shader error:", error.splitlines()[0])


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--frames", type=int)
    args = parser.parse_args()
    EffectsDemo().run(frames=args.frames)


if __name__ == "__main__":
    main()
