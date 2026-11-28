"""PyVkGame — GPU-first Vulkan graphics library (native C++ core, Python API)."""

from . import keys
from ._core import (
    DeviceInfo,
    ProbeResult,
    PyVkGameError,
    Renderer,
    Window,
    WindowMode,
    build_type,
    format_version,
    probe_vulkan,
)
from ._core import version as _core_version

__version__ = _core_version()

__all__ = [
    "DeviceInfo",
    "ProbeResult",
    "PyVkGameError",
    "Renderer",
    "Window",
    "WindowMode",
    "__version__",
    "build_type",
    "format_version",
    "keys",
    "probe_vulkan",
]
