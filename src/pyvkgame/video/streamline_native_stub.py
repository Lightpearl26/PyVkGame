"""Reference native module contract for DLSS Streamline integration.

This pure Python module documents the interface expected by
DLSSStreamlineUpscalerBackend. A production integration should provide a
compiled extension module (for example named "pyvkgame_streamline_native")
with the same function signatures.
"""

from __future__ import annotations

from typing import Any


def is_supported(vulkan_resources: dict[str, Any]) -> bool:
    """Return True when the current Vulkan device/context supports DLSS.

    The native implementation should inspect hardware/driver/runtime state.
    """
    _ = vulkan_resources
    return False


def get_runtime_info(vulkan_resources: dict[str, Any]) -> dict[str, Any]:
    """Return runtime capability flags used by the DLSS bridge backend."""
    _ = vulkan_resources
    return {
        "available": False,
        "backend": "stub_native",
        "supports_dlss": False,
        "supports_dlaa": False,
    }


def configure(settings: dict[str, Any]) -> None:
    """Receive configuration updates (quality, scale, sharpness, etc.)."""
    _ = settings


def begin_frame(frame_payload: dict[str, Any]) -> None:
    """Prepare DLSS for a frame before rendering work is submitted."""
    _ = frame_payload


def end_frame(frame_payload: dict[str, Any]) -> None:
    """Execute or finalize DLSS work for a frame."""
    _ = frame_payload
