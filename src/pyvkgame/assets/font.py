import freetype
import numpy as np
from pathlib import Path
from ..video.surface import Surface
from ..video.renderer import Color

class Font:
    # Par défaut, on génère l'atlas pour les caractères ASCII imprimables
    DEFAULT_CHARS = ''.join(chr(i) for i in range(32, 127))

    def __init__(self, source: str | Path | bytes | bytearray | memoryview, size: int, chars: str = None):
        self.size = size
        if isinstance(source, (str, Path)):
            self.path = str(source)
            self._font_bytes = None
            self.face = freetype.Face(self.path)
        else:
            self.path = None
            self._font_bytes = bytes(source) if not isinstance(source, (bytes, bytearray, memoryview)) else source
            self.face = freetype.Face(memory=self._font_bytes)
        self.face.set_char_size(size * 64)
        self.chars = chars or self.DEFAULT_CHARS
        self._build_atlas()

    def _build_atlas(self):
        # Mesure des glyphes
        glyphs = {}
        max_w = max_h = 0
        for c in self.chars:
            self.face.load_char(c)
            bitmap = self.face.glyph.bitmap
            w, h = bitmap.width, bitmap.rows
            max_w = max(max_w, w)
            max_h = max(max_h, h)
            glyphs[c] = {
                'w': w,
                'h': h,
                'left': self.face.glyph.bitmap_left,
                'top': self.face.glyph.bitmap_top,
                'advance': self.face.glyph.advance.x // 64,
                'buffer': np.array(bitmap.buffer, dtype=np.uint8).reshape((h, w)) if w > 0 and h > 0 else np.zeros((h, w), dtype=np.uint8)
            }
        # Atlas : 1 ligne, tous les glyphes côte à côte
        atlas_w = sum(g['w'] for g in glyphs.values())
        atlas_h = max_h
        atlas = np.zeros((atlas_h, atlas_w), dtype=np.uint8)
        positions = {}
        x = 0
        for c in self.chars:
            g = glyphs[c]
            w, h = g['w'], g['h']
            positions[c] = {
                'x': x,
                'y': 0,
                'w': w,
                'h': h,
                'left': g['left'],
                'top': g['top'],
                'advance': g['advance']
            }
            if w > 0 and h > 0:
                atlas[0:h, x:x+w] = g['buffer']
            x += w
        self._atlas = atlas
        self._atlas_positions = positions
        self._atlas_height = atlas_h
        self._atlas_width = atlas_w
        self._max_above = max(g['top'] for g in glyphs.values())
        self._max_below = max((g['h'] - g['top']) for g in glyphs.values())
        # Cache des atlas RGBA précalculés par couleur (r, g, b)
        self._colored_atlases: dict[tuple[int, int, int], np.ndarray] = {}

    def _get_colored_atlas(self, color: Color) -> np.ndarray:
        """Retourne (et met en cache) un atlas RGBA précalculé pour la couleur donnée."""
        key = (color.r, color.g, color.b)
        if key not in self._colored_atlases:
            a = self._atlas.astype(np.float32) / 255.0  # float32 > float64
            rgba = np.empty((*self._atlas.shape, 4), dtype=np.uint8)
            rgba[:, :, 0] = (color.r * a).astype(np.uint8)
            rgba[:, :, 1] = (color.g * a).astype(np.uint8)
            rgba[:, :, 2] = (color.b * a).astype(np.uint8)
            rgba[:, :, 3] = self._atlas
            self._colored_atlases[key] = rgba
        return self._colored_atlases[key]

    def render(self, text: str, color: Color = Color(255,255,255), background: Color | None = None, padding: int = 0) -> Surface:
        lines = text.split('\n')
        max_width = 0
        total_height = 0
        line_metrics = []
        for line in lines:
            w, h, baseline = self._measure_line(line)
            max_width = max(max_width, w)
            line_metrics.append((w, h, baseline))
            total_height += h
        line_spacing = int(self.size * 0.2)
        total_height += line_spacing * (len(lines) - 1)
        width = max_width + 2 * padding
        height = total_height + 2 * padding
        arr = np.zeros((height, width, 4), dtype=np.uint8)
        if background is not None:
            arr[:, :, 0] = background.r
            arr[:, :, 1] = background.g
            arr[:, :, 2] = background.b
            arr[:, :, 3] = background.a
        y = padding
        for idx, line in enumerate(lines):
            _, h, baseline = line_metrics[idx]
            self._blit_line(arr, line, y + baseline + padding, color)
            y += h + line_spacing
        return Surface.from_array(arr)

    def _measure_line(self, line: str):
        x = 0
        for char in line:
            g = self._atlas_positions.get(char)
            if g is None:
                continue
            x += g['advance']
        h = self._max_above + self._max_below
        return x, h, self._max_above

    def _blit_line(self, arr, line, y, color):
        colored = self._get_colored_atlas(color)  # atlas RGBA précalculé
        x = 0
        for char in line:
            g = self._atlas_positions.get(char)
            if g is None:
                continue
            w, h = g['w'], g['h']
            if w == 0 or h == 0:
                x += g['advance']
                continue
            x0 = x + g['left']
            y0 = y - g['top']
            x1 = x0 + w
            y1 = y0 + h
            if x0 < 0 or y0 < 0 or x1 > arr.shape[1] or y1 > arr.shape[0]:
                x += g['advance']
                continue
            patch = colored[g['y']:g['y']+h, g['x']:g['x']+w]
            inv_a = (255 - patch[:, :, 3:4]).astype(np.uint16)  # (h, w, 1)
            result = patch.astype(np.uint16) + arr[y0:y1, x0:x1].astype(np.uint16) * inv_a // 255
            arr[y0:y1, x0:x1] = result.clip(0, 255).astype(np.uint8)
            x += g['advance']
