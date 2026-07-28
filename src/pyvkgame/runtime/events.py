from __future__ import annotations

from dataclasses import dataclass
from enum import Enum

try:
    import glfw
except (ImportError, OSError) as exc:  # pragma: no cover
    glfw = None
    _glfw_import_error = exc
else:
    _glfw_import_error = None

from ..video.window import Window


class EventType(str, Enum):
    KEY_DOWN = "key_down"
    KEY_UP = "key_up"
    MOUSE_BUTTON_DOWN = "mouse_button_down"
    MOUSE_BUTTON_UP = "mouse_button_up"
    MOUSE_MOVE = "mouse_move"
    WINDOW_CLOSE = "window_close"


@dataclass(frozen=True, slots=True)
class Event:
    type: EventType
    key: int | None = None
    button: int | None = None
    action: int | None = None
    mods: int | None = None
    x: float | None = None
    y: float | None = None


class EventQueue:
    """Collect GLFW events into a queue consumable in a manual game loop."""

    def __init__(self, window: Window) -> None:
        if glfw is None:
            raise RuntimeError("glfw is required for events") from _glfw_import_error

        self._window = window
        self._events: list[Event] = []

        glfw.set_key_callback(self._window.handle, self._on_key)
        glfw.set_mouse_button_callback(self._window.handle, self._on_mouse_button)
        glfw.set_cursor_pos_callback(self._window.handle, self._on_cursor_pos)
        glfw.set_window_close_callback(self._window.handle, self._on_window_close)

    def pump(self) -> list[Event]:
        self._window.poll_events()
        events = self._events.copy()
        self._events.clear()
        return events

    def _on_key(self, _window, key: int, _scancode: int, action: int, mods: int) -> None:
        if action == glfw.PRESS:
            event_type = EventType.KEY_DOWN
        elif action == glfw.RELEASE:
            event_type = EventType.KEY_UP
        else:
            return

        self._events.append(Event(type=event_type, key=key, action=action, mods=mods))

    def _on_mouse_button(self, _window, button: int, action: int, mods: int) -> None:
        if action == glfw.PRESS:
            event_type = EventType.MOUSE_BUTTON_DOWN
        elif action == glfw.RELEASE:
            event_type = EventType.MOUSE_BUTTON_UP
        else:
            return

        # Récupère la position courante de la souris et la convertit en logique
        x, y = glfw.get_cursor_pos(self._window.handle)
        fw, fh = self._window.framebuffer_size()
        lw, lh = self._window.logical_render_size()
        if fw > 0 and fh > 0:
            x_logical = x * lw / fw
            y_logical = y * lh / fh
        else:
            x_logical, y_logical = x, y

        self._events.append(
            Event(type=event_type, button=button, action=action, mods=mods, x=x_logical, y=y_logical)
        )

    def _on_cursor_pos(self, _window, x: float, y: float) -> None:
        fw, fh = self._window.framebuffer_size()
        lw, lh = self._window.logical_render_size()
        if fw > 0 and fh > 0:
            x_logical = x * lw / fw
            y_logical = y * lh / fh
        else:
            x_logical, y_logical = x, y
        self._events.append(Event(type=EventType.MOUSE_MOVE, x=x_logical, y=y_logical))

    def _on_window_close(self, _window) -> None:
        self._events.append(Event(type=EventType.WINDOW_CLOSE))
