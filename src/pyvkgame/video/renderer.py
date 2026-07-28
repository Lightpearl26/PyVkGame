from __future__ import annotations

from dataclasses import dataclass
from typing import TYPE_CHECKING

from .rect import Rect, RectLike
from .upscaling import UpscalingConfig
from .window import Window
from .vulkan_backend import VulkanBackend

if TYPE_CHECKING:
    from pyvkgame.video.surface import Surface


@dataclass(frozen=True, slots=True)
class Color:
    r: int
    g: int
    b: int
    a: int = 255


@dataclass(frozen=True, slots=True)
class BlitCommand:
    surface: "Surface"
    rect: Rect


class Renderer:
    """Vulkan renderer facade."""

    def __init__(self, window: Window, upscaling_config: UpscalingConfig | None = None) -> None:
        if window.backend != "vulkan":
            raise ValueError("Only backend='vulkan' is supported")

        self.window = window
        self._clear_color = Color(20, 24, 32, 255)
        self._upscaling = upscaling_config or UpscalingConfig()
        self._vulkan_backend = VulkanBackend(window, upscaling_config=self._upscaling)

    def begin_frame(self) -> None:
        self._vulkan_backend.begin_frame()

    def end_frame(self) -> None:
        self._vulkan_backend.end_frame()

    def clear(self, color: Color) -> None:
        self._clear_color = color
        self._vulkan_backend.clear(color)

    @property
    def clear_color(self) -> Color:
        return self._clear_color

    def blit(self, surface: "Surface", rect: RectLike) -> None:
        self._vulkan_backend.blit(surface, rect)

    def blit_overlay(self, surface: "Surface", rect: RectLike) -> None:
        self._vulkan_backend.blit_overlay(surface, rect)

    def queued_blits(self) -> tuple[BlitCommand, ...]:
        return tuple(
            BlitCommand(surface=surface, rect=rect)
            for surface, rect in self._vulkan_backend.queued_blits()
        )

    def register_fragment_shader_spirv(self, name: str, fragment_spirv: bytes) -> None:
        self._vulkan_backend.register_fragment_shader_from_spirv(name, fragment_spirv)

    def register_fragment_shader(self, name: str, fragment_bytecode: list[tuple]) -> None:
        self._vulkan_backend.register_fragment_shader_from_pyshader(name, fragment_bytecode)

    def use_fragment_shader(self, name: str | None = None) -> None:
        self._vulkan_backend.use_fragment_shader(name)

    @property
    def active_fragment_shader(self) -> str | None:
        return self._vulkan_backend.active_fragment_shader

    def set_upscaling(self, config: UpscalingConfig) -> None:
        self._upscaling = config
        self._vulkan_backend.set_upscaling(config)

    @property
    def upscaling(self) -> UpscalingConfig:
        return self._vulkan_backend.upscaling

    @property
    def frame_jitter(self) -> tuple[float, float]:
        return self._vulkan_backend.frame_jitter

    @property
    def upscaler_backend_name(self) -> str:
        return self._vulkan_backend.upscaler_backend_name

    @property
    def upscaler_runtime_info(self) -> dict[str, object]:
        return self._vulkan_backend.upscaler_runtime_info

    def use_auto_upscaler_backend(self) -> None:
        self._vulkan_backend.use_auto_upscaler_backend()

    def shutdown(self) -> None:
        self._vulkan_backend.shutdown()
