from __future__ import annotations

from pathlib import Path


import io
from PIL import Image, ImageDraw, ImageFont


from .font import Font
from ..audio.engine import AudioEngine, Sound
from ..video.flags import SRCALPHA, SurfaceFlags
from ..video.surface import Surface


class AssetManager:
    """Centralized cache for game assets."""

    def __init__(self, audio_engine: AudioEngine, base_dir: str | Path = "assets") -> None:
        self.audio_engine = audio_engine
        self.base_dir = Path(base_dir)
        self._images: dict[tuple[Path, SurfaceFlags], Surface] = {}
        self._fonts: dict[tuple[Path, int], ImageFont.FreeTypeFont] = {}
        self._sounds: dict[Path, Sound] = {}
        # self._texts supprimé : le rendu texte passe par Font.render()

    def _resolve(self, path: str | Path) -> Path:
        p = Path(path)
        if p.is_absolute():
            return p
        if p.parts and p.parts[0] == self.base_dir.name:
            return p.resolve()
        return (self.base_dir / p).resolve()

    def image(self, path: str | Path, flags: SurfaceFlags = SRCALPHA) -> Surface:
        full_path = self._resolve(path)
        cache_key = (full_path, flags)
        if cache_key not in self._images:
            with Image.open(full_path) as image:
                self._images[cache_key] = Surface.from_image(image, flags=flags)
        return self._images[cache_key]

    def image_surface(self, path: str | Path, flags: SurfaceFlags = SRCALPHA) -> Surface:
        return self.image(path, flags=flags)


    def font(self, source: str | Path | bytes | bytearray | memoryview, size: int) -> Font:
        if isinstance(source, (bytes, bytearray, memoryview)):
            key = (id(source), size)
            if key not in self._fonts:
                self._fonts[key] = Font(source, size)
            return self._fonts[key]
        else:
            full_path = self._resolve(source)
            key = (str(full_path), size)
            if key not in self._fonts:
                self._fonts[key] = Font(full_path, size)
            return self._fonts[key]

    def _resolve_font(
        self,
        font: Font | str | Path,
        size: int | None,
    ) -> tuple[Font, tuple[str, int, int]]:
        if isinstance(font, Font):
            return font, ("object", id(font), int(getattr(font, "size", size or 0)))
        if size is None:
            raise ValueError("A font size is required when loading a font from path")
        resolved = self._resolve(font)
        return self.font(resolved, size), ("path", hash(resolved), size)

    def sound(self, path: str | Path) -> Sound:
        full_path = self._resolve(path)
        if full_path not in self._sounds:
            self._sounds[full_path] = self.audio_engine.load_sound(full_path)
        return self._sounds[full_path]

    def unload_all(self) -> None:
        self._images.clear()
        self._fonts.clear()
        self._sounds.clear()
