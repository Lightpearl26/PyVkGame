from __future__ import annotations

from dataclasses import dataclass, field
from typing import TYPE_CHECKING

from ..video.upscaling import UpscalingConfig
from ..video.flags import WindowFlags
from ..video.renderer import Color, Renderer
from ..video.rect import RectLike
from ..video.window import Window, WindowConfig

if TYPE_CHECKING:
    from pyvkgame.video.surface import Surface


@dataclass(slots=True)
class DisplayConfig:
    title: str = "PyVkGame"
    width: int = 1280
    height: int = 720
    backend: str = "vulkan"
    flags: WindowFlags = WindowFlags.RESIZABLE | WindowFlags.VSYNC
    resizable: bool = True
    visible: bool = True
    upscaling: UpscalingConfig = field(default_factory=UpscalingConfig)


class Display:
    """Display primitive used by user-defined game loops."""

    def __init__(self, config: DisplayConfig | None = None) -> None:
        cfg = config or DisplayConfig()
        if cfg.backend != "vulkan":
            raise ValueError("Only backend='vulkan' is supported")
        self.window = Window(
            WindowConfig(
                title=cfg.title,
                width=cfg.width,
                height=cfg.height,
                backend=cfg.backend,
                flags=cfg.flags,
                resizable=cfg.resizable,
                visible=cfg.visible,
            ),
            upscaling_config=cfg.upscaling
        )
        self.renderer = Renderer(self.window, upscaling_config=cfg.upscaling)
        set_upscaling = getattr(self.renderer, "set_upscaling", None)
        if callable(set_upscaling):
            set_upscaling(cfg.upscaling)

    def should_close(self) -> bool:
        return self.window.should_close()

    def clear(self, color: Color) -> None:
        self.renderer.clear(color)

    def begin_frame(self) -> None:
        self.renderer.begin_frame()

    def end_frame(self) -> None:
        self.renderer.end_frame()

    def blit(self, surface: "Surface", rect: RectLike) -> None:
        self.renderer.blit(surface, rect)

    def blit_overlay(self, surface: "Surface", rect: RectLike) -> None:
        self.renderer.blit_overlay(surface, rect)

    def register_fragment_shader(self, name: str, fragment_bytecode: list[tuple]) -> None:
        self.renderer.register_fragment_shader(name, fragment_bytecode)

    def register_fragment_shader_spirv(self, name: str, fragment_spirv: bytes) -> None:
        self.renderer.register_fragment_shader_spirv(name, fragment_spirv)

    def use_fragment_shader(self, name: str | None = None) -> None:
        self.renderer.use_fragment_shader(name)

    def set_upscaling(self, config: UpscalingConfig) -> None:
        set_upscaling = getattr(self.renderer, "set_upscaling", None)
        if callable(set_upscaling):
            set_upscaling(config)

    @property
    def upscaling(self) -> UpscalingConfig:
        current = getattr(self.renderer, "upscaling", None)
        if isinstance(current, UpscalingConfig):
            return current
        return UpscalingConfig()

    @property
    def frame_jitter(self) -> tuple[float, float]:
        jitter = getattr(self.renderer, "frame_jitter", (0.0, 0.0))
        if isinstance(jitter, tuple) and len(jitter) == 2:
            return float(jitter[0]), float(jitter[1])
        return (0.0, 0.0)

    @property
    def upscaler_backend_name(self) -> str:
        value = getattr(self.renderer, "upscaler_backend_name", "none")
        return str(value)

    @property
    def upscaler_runtime_info(self) -> dict[str, object]:
        value = getattr(self.renderer, "upscaler_runtime_info", {"backend_name": "none", "available": False})
        if isinstance(value, dict):
            return value
        return {"backend_name": "none", "available": False}

    def close(self) -> None:
        self.renderer.shutdown()
        self.window.close()
