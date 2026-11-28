"""PyVkGame — GPU-first Vulkan graphics library (native C++ core, Python API)."""

from ._core import DeviceInfo, ProbeResult, build_type, format_version, probe_vulkan
from ._core import version as _core_version

__version__ = _core_version()

__all__ = [
    "DeviceInfo",
    "ProbeResult",
    "__version__",
    "build_type",
    "format_version",
    "probe_vulkan",
]
