from __future__ import annotations

from dataclasses import dataclass, field
from time import perf_counter, sleep


@dataclass(slots=True)
class Clock:
    """Utility clock to compute frame delta and cap FPS."""

    _previous: float = field(default_factory=perf_counter)

    def tick(self, target_fps: int | None = None) -> float:
        """Return frame delta in seconds and optionally cap framerate."""
        now = perf_counter()
        dt = now - self._previous

        if target_fps and target_fps > 0:
            frame_time = 1.0 / float(target_fps)
            if dt < frame_time:
                sleep(frame_time - dt)
                now = perf_counter()
                dt = now - self._previous

        self._previous = now
        return dt
