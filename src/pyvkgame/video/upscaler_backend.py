from __future__ import annotations

import importlib
import os
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Protocol

from .upscaling import Upscaler, UpscalingConfig


@dataclass(frozen=True, slots=True)
class UpscalingFrameInfo:
    frame_index: int
    jitter_x: float
    jitter_y: float
    internal_width: int
    internal_height: int
    output_width: int
    output_height: int
    vulkan_resources: dict[str, Any]


class UpscalerBackend(Protocol):
    def configure(self, config: UpscalingConfig) -> None:
        ...

    def begin_frame(self, frame: UpscalingFrameInfo) -> None:
        ...

    def end_frame(self, frame: UpscalingFrameInfo) -> None:
        ...

    def is_available(self, upscaler: Upscaler) -> bool:
        ...

    @property
    def name(self) -> str:
        ...


class StreamlineNativeModule(Protocol):
    def is_supported(self, vulkan_resources: dict[str, Any]) -> bool:
        ...

    def get_runtime_info(self, vulkan_resources: dict[str, Any]) -> dict[str, Any]:
        ...

    def configure(self, settings: dict[str, Any]) -> None:
        ...

    def begin_frame(self, frame_payload: dict[str, Any]) -> None:
        ...

    def end_frame(self, frame_payload: dict[str, Any]) -> None:
        ...


class NullUpscalerBackend:
    """No-op backend used until a native FSR2 or DLSS integration is plugged in."""

    def __init__(self) -> None:
        self._config = UpscalingConfig()

    def configure(self, config: UpscalingConfig) -> None:
        self._config = config

    def begin_frame(self, frame: UpscalingFrameInfo) -> None:
        _ = (self._config, frame)

    def end_frame(self, frame: UpscalingFrameInfo) -> None:
        _ = (self._config, frame)

    def is_available(self, upscaler: Upscaler) -> bool:
        return upscaler == Upscaler.OFF

    @property
    def name(self) -> str:
        return "null"


class FSR2StubUpscalerBackend:
    """Stub backend for future native FSR2 integration."""

    def __init__(self) -> None:
        self._config = UpscalingConfig()
        self._last_frame: UpscalingFrameInfo | None = None

    def configure(self, config: UpscalingConfig) -> None:
        self._config = config

    def begin_frame(self, frame: UpscalingFrameInfo) -> None:
        self._last_frame = frame
        _ = self._config

    def end_frame(self, frame: UpscalingFrameInfo) -> None:
        self._last_frame = frame
        _ = self._config

    def is_available(self, upscaler: Upscaler) -> bool:
        return upscaler == Upscaler.FSR2

    @property
    def name(self) -> str:
        return "fsr2_stub"


class DLSSStubUpscalerBackend:
    """Stub backend for future native DLSS Streamline integration."""

    def __init__(self) -> None:
        self._config = UpscalingConfig()
        self._last_frame: UpscalingFrameInfo | None = None

    def configure(self, config: UpscalingConfig) -> None:
        self._config = config

    def begin_frame(self, frame: UpscalingFrameInfo) -> None:
        self._last_frame = frame
        _ = self._config

    def end_frame(self, frame: UpscalingFrameInfo) -> None:
        self._last_frame = frame
        _ = self._config

    def is_available(self, upscaler: Upscaler) -> bool:
        return upscaler == Upscaler.DLSS

    @property
    def name(self) -> str:
        return "dlss_stub"


class DLSSStreamlineUpscalerBackend:
    """Bridge backend that calls an optional native Streamline module.

    The native module can be provided by setting PYVKGAME_STREAMLINE_NATIVE_MODULE,
    defaulting to "pyvkgame_streamline_native".
    """

    def __init__(self, native_module_name: str | None = None) -> None:
        self._config = UpscalingConfig()
        self._last_frame: UpscalingFrameInfo | None = None
        self._native_module_name = native_module_name or os.getenv(
            "PYVKGAME_STREAMLINE_NATIVE_MODULE",
            "pyvkgame_streamline_native",
        )
        self._native: StreamlineNativeModule | None = None
        self._load_error: str | None = None
        self._runtime_error: str | None = None
        self._auto_configure_streamline_sdk_bin()

    def _auto_configure_streamline_sdk_bin(self) -> None:
        """Configure le dossier bin/ comme dossier runtime pour les DLLs Streamline."""
        if os.getenv("PYVKGAME_STREAMLINE_SDK_BIN"):
            return
        repo_root = Path(__file__).resolve().parents[3]
        bin_dir = repo_root / "bin"
        if bin_dir.is_dir():
            os.environ["PYVKGAME_STREAMLINE_SDK_BIN"] = str(bin_dir)
            # Ajoute bin/ au sys.path pour l'import du module natif si besoin
            import sys
            if str(bin_dir) not in sys.path:
                sys.path.insert(0, str(bin_dir))

    @property
    def native_available(self) -> bool:
        self._ensure_native_loaded()
        return self._native is not None

    @property
    def last_error(self) -> str | None:
        return self._runtime_error or self._load_error

    def _ensure_native_loaded(self) -> None:
        if self._native is not None or self._load_error is not None:
            return
        try:
            module = importlib.import_module(self._native_module_name)
            self._native = module  # type: ignore[assignment]
        except (ImportError, AttributeError, OSError, RuntimeError, TypeError, ValueError) as exc:
            self._load_error = str(exc)
            self._native = None

    def _required_resources_ready(self, frame: UpscalingFrameInfo) -> bool:
        resources = frame.vulkan_resources
        required_keys = ("device", "color_image", "depth_image", "motion_image")
        return all(resources.get(key) is not None for key in required_keys)

    def _runtime_info(self, resources: dict[str, Any]) -> dict[str, Any]:
        self._ensure_native_loaded()
        if self._native is None:
            return {"available": False, "backend": "missing_native", "supports_dlss": False, "supports_dlaa": False}
        try:
            info = self._native.get_runtime_info(resources)
            if isinstance(info, dict):
                mapped = {
                    "available": bool(info.get("available", False)),
                    "backend": str(info.get("backend", "unknown")),
                    "supports_dlss": bool(info.get("supports_dlss", False)),
                    "supports_dlaa": bool(info.get("supports_dlaa", False)),
                }
                for key in (
                    "active",
                    "resources_ready",
                    "dlss_loaded",
                    "last_error",
                    "evaluate_calls",
                    "evaluate_success",
                    "last_allocate_result",
                    "last_set_constants_result",
                    "last_set_tag_result",
                    "last_evaluate_result",
                    "last_set_vulkan_info_result",
                    "vulkan_info_initialized",
                ):
                    if key in info:
                        mapped[key] = info[key]
                return mapped
        except AttributeError:
            pass
        except (OSError, RuntimeError, TypeError, ValueError) as exc:
            self._runtime_error = str(exc)

        # Compatibility fallback for older native modules exposing only is_supported().
        try:
            supported = bool(self._native.is_supported(resources))
            return {
                "available": supported,
                "backend": "legacy_native",
                "supports_dlss": supported,
                "supports_dlaa": supported,
            }
        except (AttributeError, OSError, RuntimeError, TypeError, ValueError) as exc:
            self._runtime_error = str(exc)
            return {"available": False, "backend": "native_error", "supports_dlss": False, "supports_dlaa": False}

    def _frame_payload(self, frame: UpscalingFrameInfo) -> dict[str, Any]:
        return {
            "frame_index": frame.frame_index,
            "jitter_x": frame.jitter_x,
            "jitter_y": frame.jitter_y,
            "internal_width": frame.internal_width,
            "internal_height": frame.internal_height,
            "output_width": frame.output_width,
            "output_height": frame.output_height,
            "resources": frame.vulkan_resources,
        }

    def configure(self, config: UpscalingConfig) -> None:
        self._config = config
        self._ensure_native_loaded()
        if self._native is None:
            return
        try:
            self._native.configure(
                {
                    "upscaler": config.upscaler.value,
                    "quality": config.quality.value,
                    "internal_scale": config.resolved_scale(),
                    "sharpness": config.sharpness,
                }
            )
        except (AttributeError, OSError, RuntimeError, TypeError, ValueError) as exc:
            self._runtime_error = str(exc)

    def begin_frame(self, frame: UpscalingFrameInfo) -> None:
        self._last_frame = frame
        self._ensure_native_loaded()
        if self._native is None or not self._required_resources_ready(frame):
            return
        try:
            self._native.begin_frame(self._frame_payload(frame))
        except (AttributeError, OSError, RuntimeError, TypeError, ValueError) as exc:
            self._runtime_error = str(exc)

    def end_frame(self, frame: UpscalingFrameInfo) -> None:
        self._last_frame = frame
        self._ensure_native_loaded()
        if self._native is None or not self._required_resources_ready(frame):
            return
        try:
            self._native.end_frame(self._frame_payload(frame))
        except (AttributeError, OSError, RuntimeError, TypeError, ValueError) as exc:
            self._runtime_error = str(exc)

    def is_available(self, upscaler: Upscaler) -> bool:
        if upscaler != Upscaler.DLSS:
            return False
        self._ensure_native_loaded()
        if self._native is None:
            return False
        if self._last_frame is None:
            return True
        if not self._required_resources_ready(self._last_frame):
            return False
        resources = self._last_frame.vulkan_resources
        runtime_info = self._runtime_info(resources)
        if not runtime_info["available"]:
            return False
        if self._config.quality.value == "dlaa":
            return bool(runtime_info["supports_dlaa"])
        return bool(runtime_info["supports_dlss"])

    @property
    def name(self) -> str:
        if not self.native_available:
            return "dlss_streamline_unavailable"

        # If DLSS has already evaluated successfully at least once in this runtime,
        # report the native backend as active even between frames.
        runtime_info = self._runtime_info({})
        try:
            eval_success = int(runtime_info.get("evaluate_success", 0))
        except (TypeError, ValueError):
            eval_success = 0
        if eval_success > 0:
            return "dlss_streamline"

        if self._last_frame is None or not self._required_resources_ready(self._last_frame):
            return "dlss_streamline_bridge"
        backend = self._runtime_info(self._last_frame.vulkan_resources).get("backend", "unknown")
        if backend == "streamline_sdk":
            return "dlss_streamline"
        if backend == "legacy_native":
            return "dlss_streamline_legacy"
        if backend == "stub_native":
            return "dlss_streamline_stub"
        return "dlss_streamline_unavailable"


def make_auto_upscaler_backend(upscaler: Upscaler) -> UpscalerBackend:
    if upscaler == Upscaler.FSR2:
        return FSR2StubUpscalerBackend()
    if upscaler == Upscaler.DLSS:
        backend = DLSSStreamlineUpscalerBackend()
        if backend.native_available:
            return backend
        return DLSSStubUpscalerBackend()
    return NullUpscalerBackend()
