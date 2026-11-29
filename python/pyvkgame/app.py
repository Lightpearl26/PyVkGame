"""A ready-made game loop: fixed-timestep updates, free-running rendering.

    class Game(pv.App):
        logical_size = (1920, 1080)

        def setup(self):
            self.hero = self.renderer.load_texture("hero.png")
            self.x = 0.0

        def update(self, dt):            # called at a fixed rate (default 60 Hz)
            self.x += self.actions.axis("left", "right") * 300 * dt

        def render(self, alpha):         # called once per displayed frame
            self.renderer.draw_sprite(self.hero, self.x, 500)

    Game().run()

``alpha`` (0..1) is how far the clock is between the last update and the next one: use it
to interpolate positions for smooth motion on high-refresh displays.
"""

from __future__ import annotations

import time
from collections.abc import Callable

from ._core import Event, Filter, ReflexMode, Renderer, ScaleMode, Window, WindowMode
from .actions import ActionMap, default_actions


class App:
    # Override these as class attributes, or pass them to __init__.
    title: str = "PyVkGame"
    size: tuple[int, int] = (1280, 720)
    mode: WindowMode = WindowMode.WINDOWED
    resizable: bool = True
    decorated: bool = True
    logical_size: tuple[int, int] | None = None
    scale_mode: ScaleMode = ScaleMode.FIT
    scale_filter: Filter = Filter.LINEAR
    vsync: bool = True
    validation: bool | None = None
    fixed_dt: float | None = 1 / 60  # None: one update per frame with the real dt
    max_steps: int = 5  # updates per frame before dropping time (avoids the spiral of death)
    max_frame_time: float = 0.25
    clear_color: tuple[float, ...] | str = (0.08, 0.09, 0.12)
    streamline: bool = False  # NVIDIA Reflex + DLSS (pyvkgame.streamline); plain Vulkan if absent
    reflex_mode: ReflexMode = ReflexMode.OFF

    def __init__(self, **options: object) -> None:
        for name, value in options.items():
            if not hasattr(type(self), name) or name.startswith("_"):
                raise TypeError(f"unknown App option {name!r}")
            setattr(self, name, value)
        self.window = Window(
            self.title,
            self.size[0],
            self.size[1],
            mode=self.mode,
            resizable=self.resizable,
            decorated=self.decorated,
        )
        self.renderer = Renderer(
            self.window,
            vsync=self.vsync,
            validation=self.validation,
            logical_size=self.logical_size,
            scale_mode=self.scale_mode,
            scale_filter=self.scale_filter,
            streamline=self.streamline,
            reflex_mode=self.reflex_mode,
        )
        self.renderer.clear_color = self.clear_color
        self.actions: ActionMap = self.create_actions()
        self.time = 0.0  # simulated time (sum of update dts)
        self.frame = 0  # rendered frames
        self.fps = 0.0
        self.frame_time = 0.0  # last real frame duration (seconds)
        self._running = False
        self._quit_requested = False
        self.setup()

    # ---- hooks (override) ------------------------------------------------------
    def create_actions(self) -> ActionMap:
        """Build the action map. Default: arrows/WASD/d-pad/stick, confirm, cancel, menu."""
        return default_actions(self.window)

    def setup(self) -> None:
        """Load resources. The window and renderer exist already."""

    def update(self, dt: float) -> None:
        """Advance the game by dt seconds (fixed when fixed_dt is set)."""

    def render(self, alpha: float) -> None:
        """Draw the current state. Called between begin_frame() and end_frame()."""

    def on_event(self, event: Event) -> None:
        """Every window/input event, in order, before the frame's updates."""

    def on_close(self) -> bool:
        """The user asked to close the window. Return False to keep running."""
        return True

    def shutdown(self) -> None:
        """Called once after the loop ends, before the renderer closes."""

    # ---- helpers -----------------------------------------------------------------
    @property
    def mouse_position(self) -> tuple[float, float]:
        """Mouse position in logical coordinates."""
        return self.renderer.window_to_logical(*self.window.mouse.position)

    @property
    def running(self) -> bool:
        return self._running

    def quit(self) -> None:
        """Stop after the current frame."""
        self._quit_requested = True

    # ---- loop --------------------------------------------------------------------
    def run(
        self, frames: int | None = None, *, clock: Callable[[], float] = time.perf_counter
    ) -> None:
        """Run until quit() or the window closes (or ``frames`` frames were rendered)."""
        self._running = True
        self._quit_requested = False
        last = clock()
        accumulator = 0.0
        fps_frames, fps_start = 0, last
        try:
            while not self._quit_requested:
                # Reflex: sleep here so input and updates happen as late as possible.
                self.renderer.begin_simulation()
                now = clock()
                frame_dt = min(now - last, self.max_frame_time)
                self.frame_time = now - last
                last = now

                self.window.poll_events()
                for event in self.window.events:
                    self.on_event(event)
                if self.window.should_close:  # close button, Alt+F4, window.close()
                    if self.on_close():
                        self.quit()
                    else:
                        self.window.cancel_close()
                if self._quit_requested:
                    break
                self.actions.update(frame_dt)

                if self.fixed_dt is None:
                    self.update(frame_dt)
                    self.actions.end_step()
                    self.time += frame_dt
                    alpha = 1.0
                else:
                    accumulator += frame_dt
                    steps = 0
                    while accumulator >= self.fixed_dt and steps < self.max_steps:
                        self.update(self.fixed_dt)
                        self.actions.end_step()  # edges are seen by exactly one update
                        accumulator -= self.fixed_dt
                        self.time += self.fixed_dt
                        steps += 1
                    if steps == self.max_steps:
                        accumulator = 0.0  # too slow: drop the backlog instead of spiralling
                    alpha = accumulator / self.fixed_dt

                if self.renderer.begin_frame():
                    self.render(alpha)
                    self.renderer.end_frame()
                    self.frame += 1
                    fps_frames += 1
                else:
                    time.sleep(0.005)  # minimised: don't spin

                if now - fps_start >= 0.5:
                    self.fps = fps_frames / (now - fps_start)
                    fps_frames, fps_start = 0, now
                if frames is not None and self.frame >= frames:
                    break
        finally:
            self._running = False
            try:
                self.shutdown()
            finally:
                self.renderer.close()


__all__ = ["App"]
