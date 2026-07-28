from __future__ import annotations

from dataclasses import dataclass

try:
    import glfw
except (ImportError, OSError) as exc:  # pragma: no cover
    glfw = None
    _glfw_import_error = exc
else:
    _glfw_import_error = None

from ..video.window import Window


def _require_glfw():
    if glfw is None:
        raise RuntimeError("glfw is required") from _glfw_import_error
    return glfw


class KeyState:
    def __init__(self, window: Window) -> None:
        if glfw is None:
            raise RuntimeError("glfw is required for keyboard input") from _glfw_import_error
        self._window = window
        self._current: dict[int, bool] = {}
        self._previous: dict[int, bool] = {}

    def refresh(self) -> None:
        self._previous = self._current.copy()

    def is_down(self, key: int) -> bool:
        glfw_module = _require_glfw()
        pressed = glfw_module.get_key(self._window.handle, key) in (
            glfw_module.PRESS,
            glfw_module.REPEAT,
        )
        self._current[key] = pressed
        return pressed

    def just_pressed(self, key: int) -> bool:
        now = self.is_down(key)
        before = self._previous.get(key, False)
        return now and not before

    def just_released(self, key: int) -> bool:
        now = self.is_down(key)
        before = self._previous.get(key, False)
        return not now and before


@dataclass(slots=True)
class MousePosition:
    x: float
    y: float


class MouseState:
    def __init__(self, window: Window) -> None:
        if glfw is None:
            raise RuntimeError("glfw is required for mouse input") from _glfw_import_error
        self._window = window
        self._current: dict[int, bool] = {}
        self._previous: dict[int, bool] = {}
        self._position = MousePosition(0.0, 0.0)

    def refresh(self) -> None:
        self._previous = self._current.copy()
        glfw_module = _require_glfw()
        x, y = glfw_module.get_cursor_pos(self._window.handle)
        self._position = MousePosition(x=x, y=y)

    @property
    def position(self) -> MousePosition:
        return self._position

    def is_down(self, button: int) -> bool:
        glfw_module = _require_glfw()
        pressed = glfw_module.get_mouse_button(self._window.handle, button) == glfw_module.PRESS
        self._current[button] = pressed
        return pressed

    def just_pressed(self, button: int) -> bool:
        now = self.is_down(button)
        before = self._previous.get(button, False)
        return now and not before

    def just_released(self, button: int) -> bool:
        now = self.is_down(button)
        before = self._previous.get(button, False)
        return not now and before
