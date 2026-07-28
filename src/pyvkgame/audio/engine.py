from __future__ import annotations

import importlib
from dataclasses import dataclass
from pathlib import Path
from typing import Any

try:
    simpleaudio = importlib.import_module("simpleaudio")
except (ImportError, OSError):
    simpleaudio = None


def _require_simpleaudio():
    if simpleaudio is None:
        raise RuntimeError("simpleaudio backend is not available")
    return simpleaudio


@dataclass(slots=True)
class Sound:
    path: Path
    _wave_object: Any

    def play(self) -> None:
        if self._wave_object is None:
            raise RuntimeError("Audio backend is not available")
        self._wave_object.play()


class AudioEngine:
    """Simple sound playback facade.

    The initial implementation supports WAV playback through simpleaudio.
    """

    def __init__(self) -> None:
        self._enabled = simpleaudio is not None

    @property
    def enabled(self) -> bool:
        return self._enabled

    def load_sound(self, path: str | Path) -> Sound:
        file_path = Path(path).resolve()
        if not file_path.exists():
            raise FileNotFoundError(f"Sound file not found: {file_path}")

        if not self._enabled:
            return Sound(path=file_path, _wave_object=None)

        simpleaudio_module = _require_simpleaudio()
        wave_obj = simpleaudio_module.WaveObject.from_wave_file(str(file_path))
        return Sound(path=file_path, _wave_object=wave_obj)

    def shutdown(self) -> None:
        if self._enabled:
            simpleaudio_module = _require_simpleaudio()
            simpleaudio_module.stop_all()
