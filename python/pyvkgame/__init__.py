"""PyVkGame — GPU-first Vulkan graphics library (native C++ core, Python API)."""

from . import keys
from ._core import (
    MISSING_TEXTURE,
    WHITE_TEXTURE,
    BlendMode,
    Buffer,
    DeviceInfo,
    Filter,
    Pipeline,
    ProbeResult,
    PyVkGameError,
    Renderer,
    Shader,
    ShaderStage,
    Texture,
    Topology,
    Window,
    WindowMode,
    Wrap,
    build_type,
    format_version,
    probe_vulkan,
    sampler_index,
)
from ._core import version as _core_version

__version__ = _core_version()

__all__ = [
    "MISSING_TEXTURE",
    "WHITE_TEXTURE",
    "BlendMode",
    "Buffer",
    "DeviceInfo",
    "Filter",
    "Pipeline",
    "ProbeResult",
    "PyVkGameError",
    "Renderer",
    "Shader",
    "ShaderStage",
    "Texture",
    "Topology",
    "Window",
    "WindowMode",
    "Wrap",
    "__version__",
    "build_type",
    "format_version",
    "keys",
    "probe_vulkan",
    "sampler_index",
]
