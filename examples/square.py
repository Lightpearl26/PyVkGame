"""M4 demo (port of the prototype's demo_pyvkgame_square.py): move a square.

Keyboard (arrows/WASD), gamepad (d-pad or left stick, analog) or mouse (click to teleport).
Uses pyvkgame.App: fixed 60 Hz updates, rendering interpolated between updates.

    python examples/square.py [--frames N]

Keys: ESC / gamepad B quit · F11 borderless · type to see text input · TAB/Y toggles help
"""

from __future__ import annotations

import argparse
from pathlib import Path

import pyvkgame as pv
from pyvkgame import EventType, MouseButton, WindowMode, keys

SIZE = 64
SPEED = 600  # logical pixels per second
FONT_CANDIDATES = [
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
    "C:/Windows/Fonts/segoeui.ttf",
    "C:/Windows/Fonts/arial.ttf",
    "/System/Library/Fonts/Supplemental/Arial.ttf",
]


class SquareDemo(pv.App):
    title = "PyVkGame — square"
    logical_size = (1920, 1080)
    clear_color = (0.08, 0.09, 0.14)

    def setup(self) -> None:
        self.actions.bind("quit", keys.ESCAPE, pv.GamepadButton.B)
        self.actions.bind("fullscreen", keys.F11)
        self.x, self.y = 960.0 - SIZE / 2, 540.0 - SIZE / 2
        self.prev = (self.x, self.y)
        self.typed = ""
        self.show_help = True
        font_path = next((p for p in FONT_CANDIDATES if Path(p).exists()), None)
        self.font = self.renderer.load_font(font_path, 28) if font_path else None

    def on_event(self, event: pv.Event) -> None:
        if event.type == EventType.TEXT:
            self.typed = (self.typed + event.text)[-40:]
        elif event.type == EventType.KEY_DOWN and event.key == keys.BACKSPACE:
            self.typed = self.typed[:-1]
        elif event.type in (EventType.GAMEPAD_CONNECTED, EventType.GAMEPAD_DISCONNECTED):
            pad = self.window.gamepad(event.gamepad)
            print(f"{event.type.name.lower()}: {pad.name or event.gamepad}")

    def update(self, dt: float) -> None:
        if self.actions.pressed("quit"):
            self.quit()
        if self.actions.pressed("fullscreen"):
            borderless = self.window.mode == WindowMode.BORDERLESS
            self.window.mode = WindowMode.WINDOWED if borderless else WindowMode.BORDERLESS
        if self.actions.pressed("menu"):
            self.show_help = not self.show_help

        self.prev = (self.x, self.y)
        dx, dy = self.actions.vector("left", "right", "up", "down")  # analog on sticks
        self.x = min(max(self.x + dx * SPEED * dt, 0.0), 1920.0 - SIZE)
        self.y = min(max(self.y + dy * SPEED * dt, 0.0), 1080.0 - SIZE)
        if self.window.mouse.pressed(MouseButton.LEFT):
            mx, my = self.mouse_position
            self.x, self.y = mx - SIZE / 2, my - SIZE / 2
            self.prev = (self.x, self.y)

    def render(self, alpha: float) -> None:
        # Interpolate between the last two updates for smooth motion at any refresh rate.
        x = self.prev[0] + (self.x - self.prev[0]) * alpha
        y = self.prev[1] + (self.y - self.prev[1]) * alpha
        r = self.renderer
        r.draw_rect(x + 6, y + 8, SIZE, SIZE, (0, 0, 0, 0.35))  # shadow
        r.draw_rect(x, y, SIZE, SIZE, (220, 80, 80))
        if self.font is None:
            return
        if self.show_help:
            r.draw_text(
                self.font,
                "Arrows / WASD / d-pad / stick: move   Click: teleport   F11: borderless   "
                "TAB / Y: help   ESC / B: quit",
                40,
                30,
                color=(0.9, 0.9, 0.95),
                max_width=1840,
            )
        pads = ", ".join(p.name for p in self.window.gamepads) or "none"
        r.draw_text(
            self.font,
            f"{self.fps:4.0f} FPS   last input: {self.actions.last_device}   gamepads: {pads}\n"
            f"typed: {self.typed}",
            40,
            980,
            color=(0.75, 0.8, 0.9),
        )


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--frames", type=int)
    args = parser.parse_args()
    SquareDemo().run(frames=args.frames)


if __name__ == "__main__":
    main()
