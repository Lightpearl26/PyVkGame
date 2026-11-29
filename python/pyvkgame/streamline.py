"""Optional NVIDIA Streamline features: Reflex (low latency) and DLSS Super Resolution.

Windows only, and only when PyVkGame was built with the Streamline SDK
(``PYVKGAME_STREAMLINE_SDK``) and the runtime DLLs can be found. Everything degrades
gracefully: without them ``available`` is False, ``Renderer(streamline=True)`` falls back to
plain Vulkan and ``ScaleMode.DLSS`` behaves like ``ScaleMode.FIT``.

Runtime DLLs are looked up, in order, in:

1. ``PYVKGAME_STREAMLINE_DIR``;
2. the ``streamline_runtime`` folder inside this package (for bundled wheels);
3. the SDK's ``bin/x64`` folder given at build time.

Reflex needs ``sl.interposer.dll``, ``sl.common.dll``, ``sl.reflex.dll`` and ``sl.pcl.dll``;
DLSS needs the first two plus ``sl.dlss.dll`` and ``nvngx_dlss.dll``. Whether the GPU and
driver support each feature is only known once a Renderer exists:
``renderer.reflex_available``, ``renderer.dlss_available`` and ``renderer.streamline_error``.

Example::

    renderer = Renderer(window, logical_size=(1280, 720), scale_mode=ScaleMode.DLSS,
                        streamline=True, reflex_mode=ReflexMode.LOW_LATENCY)
    while running:
        renderer.begin_simulation()   # Reflex sleep, before input and game logic
        window.poll_events()
        update()
        if renderer.begin_frame():
            draw()
            renderer.end_frame()
    print(renderer.latency_report()["total_ms"], renderer.dlss_quality)
"""

from __future__ import annotations

from pathlib import Path
from typing import Any

from ._core import (
    DlssQuality,
    ReflexMode,
    dlss_quality_for_ratio,
    dlss_scale_factor,
    set_streamline_search_paths,
)
from ._core import streamline_info as _streamline_info

#: Folder of this package where a wheel may bundle the Streamline runtime DLLs.
RUNTIME_DIR = Path(__file__).resolve().parent / "streamline_runtime"
set_streamline_search_paths([str(RUNTIME_DIR)])


def info() -> dict[str, Any]:
    """What the module can find, without loading any DLL.

    Keys: ``compiled`` (built with the SDK), ``sdk_version``, ``runtime_dir``, ``files``
    (DLL name → present), ``core``, ``reflex`` and ``dlss`` (all DLLs of that part found).
    """
    return dict(_streamline_info())


def is_available() -> bool:
    """Built with the SDK and the core runtime DLLs are present (re-checked on each call)."""
    i = _streamline_info()
    return bool(i["compiled"] and i["core"])


#: Value of is_available() when the module was imported.
available: bool = is_available()

__all__ = [
    "RUNTIME_DIR",
    "DlssQuality",
    "ReflexMode",
    "available",
    "dlss_quality_for_ratio",
    "dlss_scale_factor",
    "info",
    "is_available",
]
