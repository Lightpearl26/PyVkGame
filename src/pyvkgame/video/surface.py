from __future__ import annotations


from typing import ClassVar
from dataclasses import dataclass, field


import numpy as np
from PIL import Image

from .flags import SRCALPHA, SurfaceFlags
from .renderer import Color


@dataclass(slots=True)
class Surface:
    width: int
    height: int
    flags: SurfaceFlags = SRCALPHA
    _array: np.ndarray = field(init=False, repr=False)
    _version: int = field(init=False, default=0, repr=False)
    _global_version_counter: ClassVar[int] = 1  # Compteur de version global pour toutes les Surfaces
    """CPU-side pixel surface similar to pygame.Surface."""

    def __post_init__(self) -> None:
        # Initialise un array numpy RGBA (H, W, 4), uint8, transparent
        self._array = np.zeros((self.height, self.width, 4), dtype=np.uint8)
        # Attribue une version unique à chaque nouvelle Surface
        self._version = Surface._global_version_counter
        Surface._global_version_counter += 1


    @property
    def array(self) -> np.ndarray:
        """Retourne l'array numpy (H, W, 4) RGBA."""
        return self._array
    
    @property
    def image(self) -> Image.Image:
        """Retourne une image PIL (copie) pour debug ou compatibilité."""
        return Image.fromarray(self._array, "RGBA")

    def to_pil(self) -> Image.Image:
        """Retourne une image PIL (copie) pour debug ou compatibilité."""
        return Image.fromarray(self._array, "RGBA")

    @property
    def size(self) -> tuple[int, int]:
        return (self.width, self.height)

    @property
    def version(self) -> int:
        return self._version

    @property
    def has_srcalpha(self) -> bool:
        return bool(self.flags & SurfaceFlags.SRCALPHA)

    def fill(self, color: Color) -> None:
        alpha = color.a if self.has_srcalpha else 255
        self._array[:, :, 0] = color.r
        self._array[:, :, 1] = color.g
        self._array[:, :, 2] = color.b
        self._array[:, :, 3] = alpha
        self._version += 1

    def blit(self, source: "Surface", x: int, y: int) -> None:
        # Blit RGBA avec alpha simple (pas de blend avancé)
        sh, sw, _ = source.array.shape
        dh, dw, _ = self.array.shape
        x1, y1 = max(0, x), max(0, y)
        x2, y2 = min(dw, x + sw), min(dh, y + sh)
        sx1, sy1 = max(0, -x), max(0, -y)
        sx2, sy2 = sx1 + (x2 - x1), sy1 + (y2 - y1)
        if x2 > x1 and y2 > y1:
            src = source.array[sy1:sy2, sx1:sx2]
            dst = self.array[y1:y2, x1:x2]
            alpha = src[..., 3:4] / 255.0
            self.array[y1:y2, x1:x2] = (src * alpha + dst * (1 - alpha)).astype(np.uint8)
        self._version += 1

    @classmethod
    def from_image(cls, image: Image.Image, flags: SurfaceFlags = SRCALPHA) -> "Surface":
        arr = np.array(image.convert("RGBA"), dtype=np.uint8)
        return cls.from_array(arr, flags=flags)
    
    @classmethod
    def from_array(cls, array, flags: SurfaceFlags = SRCALPHA) -> "Surface":
        if not isinstance(array, np.ndarray):
            array = np.array(array)
        if array.dtype != np.uint8:
            array = array.astype(np.uint8)
        if array.ndim != 3 or array.shape[2] not in (3, 4):
            raise ValueError("Le tableau doit être de forme (H, W, 3/4) pour RGB/RGBA")
        if array.shape[2] == 3:
            arr = np.zeros((array.shape[0], array.shape[1], 4), dtype=np.uint8)
            arr[..., :3] = array
            arr[..., 3] = 255
            array = arr
        h, w, _ = array.shape
        obj = cls(width=w, height=h, flags=flags)
        obj._array = array.copy()
        # La version unique est déjà attribuée dans __post_init__
        return obj
