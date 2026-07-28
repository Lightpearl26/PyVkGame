from __future__ import annotations

from dataclasses import dataclass, field
from time import perf_counter
from typing import Callable, Protocol

from .assets.manager import AssetManager
from .audio.engine import AudioEngine
from .input.state import KeyState, MouseState
from .video.renderer import Renderer
from .video.upscaling import UpscalingConfig
from .video.window import Window, WindowConfig


class Scene(Protocol):
    """Protocol for scenes managed by the game loop."""

    def update(self, dt: float) -> None:
        ...

    def draw(self, renderer: Renderer) -> None:
        ...


UpdateCallback = Callable[[float], None]
DrawCallback = Callable[[Renderer], None]


@dataclass(slots=True)
class Game:
    """Main pygame-like facade for quickly building games.

    A typical flow is:
    1. Create `Game`.
    2. Register update/draw callbacks.
    3. Call `run()`.
    """

    title: str = "PyVkGame"
    width: int = 1280
    height: int = 720
    target_fps: int = 60
    window_config: WindowConfig | None = None
    _update_callbacks: list[UpdateCallback] = field(default_factory=list)
    _draw_callbacks: list[DrawCallback] = field(default_factory=list)

    def __post_init__(self) -> None:
        config = self.window_config or WindowConfig(
            title=self.title,
            width=self.width,
            height=self.height,
        )
        self.window = Window(config)
        self.renderer = Renderer(self.window)
        self.audio = AudioEngine()
        self.assets = AssetManager(audio_engine=self.audio)
        self.keys = KeyState(self.window)
        self.mouse = MouseState(self.window)
        self._scene: Scene | None = None
        self._is_running = False

    def on_update(self, callback: UpdateCallback) -> UpdateCallback:
        self._update_callbacks.append(callback)
        return callback

    def on_draw(self, callback: DrawCallback) -> DrawCallback:
        self._draw_callbacks.append(callback)
        return callback

    def set_scene(self, scene: Scene) -> None:
        self._scene = scene

    def stop(self) -> None:
        self._is_running = False

    def register_fragment_shader(self, name: str, fragment_bytecode: list[tuple]) -> None:
        self.renderer.register_fragment_shader(name, fragment_bytecode)

    def register_fragment_shader_spirv(self, name: str, fragment_spirv: bytes) -> None:
        self.renderer.register_fragment_shader_spirv(name, fragment_spirv)

    def use_fragment_shader(self, name: str | None = None) -> None:
        self.renderer.use_fragment_shader(name)

    def set_upscaling(self, config: UpscalingConfig) -> None:
        self.renderer.set_upscaling(config)

    @property
    def upscaling(self) -> UpscalingConfig:
        return self.renderer.upscaling

    @property
    def frame_jitter(self) -> tuple[float, float]:
        return self.renderer.frame_jitter

    def run(self) -> None:
        self._is_running = True
        previous = perf_counter()

        try:
            while self._is_running and not self.window.should_close():
                now = perf_counter()
                dt = now - previous
                previous = now

                self.window.poll_events()
                self.keys.refresh()
                self.mouse.refresh()

                if self._scene is not None:
                    self._scene.update(dt)
                for callback in self._update_callbacks:
                    callback(dt)

                self.renderer.begin_frame()
                if self._scene is not None:
                    self._scene.draw(self.renderer)
                for callback in self._draw_callbacks:
                    callback(self.renderer)
                self.renderer.end_frame()

                if self.target_fps > 0:
                    self.window.limit_fps(self.target_fps)
        finally:
            self.shutdown()

    def shutdown(self) -> None:
        self.renderer.shutdown()
        self.audio.shutdown()
        self.window.close()
