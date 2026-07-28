from __future__ import annotations

from dataclasses import dataclass
from enum import Enum


class Upscaler(str, Enum):
    OFF = "off"
    FSR2 = "fsr2"
    DLSS = "dlss"


class UpscalerQuality(str, Enum):
    DLAA = "dlaa"
    NATIVE = "native"
    QUALITY = "quality"
    BALANCED = "balanced"
    PERFORMANCE = "performance"
    ULTRA_PERFORMANCE = "ultra_performance"


_QUALITY_SCALE_DEFAULTS: dict[UpscalerQuality, float] = {
    UpscalerQuality.DLAA: 1.0,
    UpscalerQuality.NATIVE: 1.0,
    UpscalerQuality.QUALITY: 2.0 / 3.0,
    UpscalerQuality.BALANCED: 0.58,
    UpscalerQuality.PERFORMANCE: 0.5,
    UpscalerQuality.ULTRA_PERFORMANCE: 0.33,
}


@dataclass(slots=True)
class UpscalingConfig:
    upscaler: Upscaler = Upscaler.OFF
    quality: UpscalerQuality = UpscalerQuality.QUALITY
    internal_scale: float | None = None
    sharpness: float = 0.2

    def resolved_scale(self) -> float:
        scale = self.internal_scale
        if scale is None:
            scale = _QUALITY_SCALE_DEFAULTS[self.quality]
        # Allow supersampling (scale > 1.0) for "reverse upscaling".
        return max(0.1, min(2.0, float(scale)))

    def is_enabled(self) -> bool:
        if (
            self.upscaler == Upscaler.DLSS
            and self.quality == UpscalerQuality.DLAA
            and self.internal_scale is None
        ):
            return True
        # Any non-native internal scale enables the internal render target path.
        return abs(self.resolved_scale() - 1.0) > 0.001


def halton(index: int, base: int) -> float:
    result = 0.0
    f = 1.0
    i = index
    while i > 0:
        f /= float(base)
        result += f * float(i % base)
        i //= base
    return result


def temporal_jitter(index: int) -> tuple[float, float]:
    # Centered Halton sequence in range [-0.5, 0.5].
    x = halton(index + 1, 2) - 0.5
    y = halton(index + 1, 3) - 0.5
    return (x, y)
