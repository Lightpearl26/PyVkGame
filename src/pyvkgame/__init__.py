"""Public API for pyvkgame."""

from .app import Game, Scene
from .assets.manager import AssetManager
from .audio.engine import AudioEngine, Sound
from .input.state import KeyState, MouseState
from .runtime.clock import Clock
from .runtime.display import Display, DisplayConfig
from .runtime.events import Event, EventQueue, EventType
from .video.flags import (
    FULLSCREEN,
    HIDDEN,
    MSAA4X,
    MSAA4x,
    NOFRAME,
    RESIZABLE,
    SCALED,
    SRCALPHA,
    VSYNC,
    SurfaceFlags,
    WindowFlags,
)
from .video import draw
from .video.rect import Rect
from .video.renderer import Color, Renderer
from .video.upscaler_backend import (
    DLSSStreamlineUpscalerBackend,
    DLSSStubUpscalerBackend,
    FSR2StubUpscalerBackend,
    NullUpscalerBackend,
    UpscalerBackend,
    UpscalingFrameInfo,
    StreamlineNativeModule,
)
from .video.upscaling import Upscaler, UpscalerQuality, UpscalingConfig
from .video.surface import Surface
from .video.window import Window, WindowConfig

__all__ = [
    "AssetManager",
    "AudioEngine",
    "Color",
    "Clock",
    "Display",
    "DisplayConfig",
    "draw",
    "DLSSStreamlineUpscalerBackend",
    "Event",
    "EventQueue",
    "EventType",
    "FULLSCREEN",
    "Game",
    "DLSSStubUpscalerBackend",
    "FSR2StubUpscalerBackend",
    "HIDDEN",
    "MSAA4X",
    "MSAA4x",
    "KeyState",
    "MouseState",
    "NullUpscalerBackend",
    "NOFRAME",
    "Rect",
    "RESIZABLE",
    "Renderer",
    "SCALED",
    "SRCALPHA",
    "Scene",
    "Sound",
    "Surface",
    "SurfaceFlags",
    "StreamlineNativeModule",
    "Upscaler",
    "UpscalerBackend",
    "UpscalerQuality",
    "UpscalingConfig",
    "UpscalingFrameInfo",
    "VSYNC",
    "Window",
    "WindowFlags",
    "WindowConfig",
]
