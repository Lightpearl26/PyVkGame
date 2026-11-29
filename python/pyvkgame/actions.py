"""Named actions bound to keys, mouse buttons, gamepad buttons and stick directions.

    actions = ActionMap(window)
    actions.bind("confirm", keys.ENTER, keys.SPACE, GamepadButton.A)
    actions.bind("left", keys.LEFT, keys.A, GamepadButton.DPAD_LEFT, Stick(GamepadAxis.LEFT_X, -1))
    ...
    actions.update(dt)                    # once per frame, after window.poll_events()
    if actions.pressed("confirm"): ...
    if actions.repeated("down"): ...      # menu navigation: fires on press, then repeats
    x, y = actions.vector("left", "right", "up", "down")

Bindings serialise to plain dicts (``to_dict`` / ``from_dict``) for a key-rebinding menu.
"""

from __future__ import annotations

import math
from dataclasses import dataclass
from typing import Any

from . import keys as _keys
from ._core import GamepadAxis, GamepadButton, MouseButton, Window

_KEY_NAMES = {v: k for k, v in vars(_keys).items() if k.isupper() and isinstance(v, int)}


@dataclass(frozen=True, slots=True)
class Key:
    code: int

    def value(self, window: Window) -> float:
        return 1.0 if window.keyboard.down(self.code) else 0.0

    def tapped(self, window: Window) -> bool:
        return window.keyboard.pressed(self.code)

    device = "keyboard"


@dataclass(frozen=True, slots=True)
class Mouse:
    button: MouseButton

    def value(self, window: Window) -> float:
        return 1.0 if window.mouse.down(self.button) else 0.0

    def tapped(self, window: Window) -> bool:
        return window.mouse.pressed(self.button)

    device = "mouse"


@dataclass(frozen=True, slots=True)
class Pad:
    """A gamepad button on a given slot, or on any connected gamepad (gamepad=None)."""

    button: GamepadButton
    gamepad: int | None = None

    def _pads(self, window: Window):
        return window.gamepads if self.gamepad is None else [window.gamepad(self.gamepad)]

    def value(self, window: Window) -> float:
        return 1.0 if any(p.connected and p.down(self.button) for p in self._pads(window)) else 0.0

    def tapped(self, window: Window) -> bool:
        return any(p.connected and p.pressed(self.button) for p in self._pads(window))

    device = "gamepad"


@dataclass(frozen=True, slots=True)
class Stick:
    """One direction of a gamepad axis: Stick(GamepadAxis.LEFT_X, -1) is "left stick left".

    The action is held once the axis passes ``threshold``; ``value`` is analog (0..1).
    """

    axis: GamepadAxis
    direction: int = 1
    threshold: float = 0.5
    gamepad: int | None = None

    def value(self, window: Window) -> float:
        pads = window.gamepads if self.gamepad is None else [window.gamepad(self.gamepad)]
        best = 0.0
        for p in pads:
            if p.connected:
                best = max(best, p.axis(self.axis) * (1 if self.direction >= 0 else -1))
        return max(0.0, min(1.0, best))

    def tapped(self, window: Window) -> bool:
        return False  # analog: edges come from crossing the threshold

    device = "gamepad"


Binding = Key | Mouse | Pad | Stick
BindingLike = Binding | int | MouseButton | GamepadButton


def as_binding(value: BindingLike) -> Binding:
    """Turn a key code / MouseButton / GamepadButton into a binding object."""
    if isinstance(value, (Key, Mouse, Pad, Stick)):
        return value
    if isinstance(value, MouseButton):
        return Mouse(value)
    if isinstance(value, GamepadButton):
        return Pad(value)
    if isinstance(value, int):
        return Key(value)
    raise TypeError(f"cannot bind {value!r}: use a key code, MouseButton, GamepadButton or Stick")


def _held_threshold(binding: Binding) -> float:
    return binding.threshold if isinstance(binding, Stick) else 0.5


class _State:
    __slots__ = ("held", "pressed", "released", "repeated", "hold_time", "next_repeat", "value")

    def __init__(self) -> None:
        self.held = self.pressed = self.released = self.repeated = False
        self.hold_time = 0.0
        self.next_repeat = 0.0
        self.value = 0.0


class ActionMap:
    """Maps action names to inputs and tracks pressed / held / released / repeated.

    Edges (pressed, released, repeated) are *latched*: they stay true until
    ``end_step()`` is called, so a fixed-timestep loop that runs zero updates in a frame
    does not lose a tap. ``App`` calls ``end_step()`` after each update; when you drive
    ActionMap yourself, call ``update(dt)`` once per frame and ``end_step()`` after using it.
    """

    def __init__(
        self, window: Window, *, repeat_delay: float = 0.35, repeat_interval: float = 0.08
    ):
        self.window = window
        self.repeat_delay = repeat_delay
        self.repeat_interval = repeat_interval
        self.last_device = "keyboard"
        self._bindings: dict[str, list[Binding]] = {}
        self._states: dict[str, _State] = {}

    # ---- configuration -----------------------------------------------------
    def bind(self, action: str, *inputs: BindingLike) -> ActionMap:
        """Add inputs to an action (creating it). Returns self for chaining."""
        bound = self._bindings.setdefault(action, [])
        self._states.setdefault(action, _State())
        for value in inputs:
            binding = as_binding(value)
            if binding not in bound:
                bound.append(binding)
        return self

    def unbind(self, action: str, input: BindingLike | None = None) -> None:
        """Remove one input from an action, or every input when ``input`` is None."""
        if input is None:
            self._bindings[action] = []
        else:
            binding = as_binding(input)
            self._bindings[action] = [b for b in self._bindings.get(action, []) if b != binding]

    def bindings(self, action: str) -> list[Binding]:
        return list(self._bindings.get(action, []))

    @property
    def actions(self) -> list[str]:
        return list(self._bindings)

    # ---- per frame -----------------------------------------------------------
    def update(self, dt: float) -> None:
        """Read the window's input state. Call once per frame after ``window.poll_events()``."""
        for name, bindings in self._bindings.items():
            state = self._states[name]
            value = 0.0
            held = False
            tapped = False
            for b in bindings:
                v = b.value(self.window)
                if v > value:
                    value = v
                if v >= _held_threshold(b):
                    if not state.held:
                        self.last_device = b.device
                    held = True
                if b.tapped(self.window):
                    tapped = True
                    self.last_device = b.device
            was_held = state.held
            state.value = value
            if (held and not was_held) or (tapped and not was_held):
                state.pressed = True
                state.repeated = True
                state.hold_time = 0.0
                state.next_repeat = self.repeat_delay
            if was_held and not held:
                state.released = True
            if tapped and not held:  # pressed and released inside one frame
                state.released = True
            if held and was_held:
                state.hold_time += dt
                if state.hold_time >= state.next_repeat:
                    state.repeated = True
                    state.next_repeat += self.repeat_interval
            state.held = held

    def end_step(self) -> None:
        """Clear the latched edges (after the game consumed them)."""
        for state in self._states.values():
            state.pressed = state.released = state.repeated = False

    # ---- queries -----------------------------------------------------------
    def _state(self, action: str) -> _State:
        try:
            return self._states[action]
        except KeyError:
            raise KeyError(
                f"unknown action {action!r} (bound: {', '.join(self._bindings) or 'none'})"
            ) from None

    def held(self, action: str) -> bool:
        return self._state(action).held

    def pressed(self, action: str) -> bool:
        return self._state(action).pressed

    def released(self, action: str) -> bool:
        return self._state(action).released

    def repeated(self, action: str) -> bool:
        """True when pressed, then every ``repeat_interval`` once held for ``repeat_delay``."""
        return self._state(action).repeated

    def hold_time(self, action: str) -> float:
        return self._state(action).hold_time if self._state(action).held else 0.0

    def value(self, action: str) -> float:
        """Analog strength 0..1 (sticks and triggers), 1.0 for digital inputs."""
        return self._state(action).value

    def axis(self, negative: str, positive: str) -> float:
        return self.value(positive) - self.value(negative)

    def vector(self, left: str, right: str, up: str, down: str) -> tuple[float, float]:
        """2D direction, length clamped to 1 (y down is positive)."""
        x, y = self.axis(left, right), self.axis(up, down)
        length = math.hypot(x, y)
        return (x / length, y / length) if length > 1.0 else (x, y)

    # ---- serialisation -------------------------------------------------------
    def to_dict(self) -> dict[str, list[dict[str, Any]]]:
        out: dict[str, list[dict[str, Any]]] = {}
        for action, bindings in self._bindings.items():
            items: list[dict[str, Any]] = []
            for b in bindings:
                if isinstance(b, Key):
                    items.append({"key": _KEY_NAMES.get(b.code, b.code)})
                elif isinstance(b, Mouse):
                    items.append({"mouse": b.button.name})
                elif isinstance(b, Pad):
                    items.append(
                        {
                            "pad": b.button.name,
                            **({"gamepad": b.gamepad} if b.gamepad is not None else {}),
                        }
                    )
                else:
                    item: dict[str, Any] = {"stick": b.axis.name, "direction": b.direction}
                    if b.threshold != 0.5:
                        item["threshold"] = b.threshold
                    if b.gamepad is not None:
                        item["gamepad"] = b.gamepad
                    items.append(item)
            out[action] = items
        return out

    def load_dict(self, data: dict[str, list[dict[str, Any]]]) -> None:
        """Replace the bindings of every action present in ``data``."""
        for action, items in data.items():
            self.unbind(action)
            for item in items:
                if "key" in item:
                    code = item["key"]
                    self.bind(
                        action, Key(getattr(_keys, code) if isinstance(code, str) else int(code))
                    )
                elif "mouse" in item:
                    self.bind(action, Mouse(MouseButton[item["mouse"]]))
                elif "pad" in item:
                    self.bind(action, Pad(GamepadButton[item["pad"]], item.get("gamepad")))
                elif "stick" in item:
                    self.bind(
                        action,
                        Stick(
                            GamepadAxis[item["stick"]],
                            int(item.get("direction", 1)),
                            float(item.get("threshold", 0.5)),
                            item.get("gamepad"),
                        ),
                    )
                else:
                    raise ValueError(f"unknown binding {item!r}")

    @classmethod
    def from_dict(
        cls, window: Window, data: dict[str, list[dict[str, Any]]], **kwargs: float
    ) -> ActionMap:
        actions = cls(window, **kwargs)
        actions.load_dict(data)
        return actions


def default_actions(window: Window) -> ActionMap:
    """Common JRPG/menu bindings for keyboard and gamepad."""
    k = _keys
    return (
        ActionMap(window)
        .bind("up", k.UP, k.W, GamepadButton.DPAD_UP, Stick(GamepadAxis.LEFT_Y, -1))
        .bind("down", k.DOWN, k.S, GamepadButton.DPAD_DOWN, Stick(GamepadAxis.LEFT_Y, 1))
        .bind("left", k.LEFT, k.A, GamepadButton.DPAD_LEFT, Stick(GamepadAxis.LEFT_X, -1))
        .bind("right", k.RIGHT, k.D, GamepadButton.DPAD_RIGHT, Stick(GamepadAxis.LEFT_X, 1))
        .bind("confirm", k.ENTER, k.SPACE, k.Z, GamepadButton.A)
        .bind("cancel", k.ESCAPE, k.BACKSPACE, k.X, GamepadButton.B)
        .bind("menu", k.TAB, k.C, GamepadButton.Y, GamepadButton.START)
    )


__all__ = ["ActionMap", "Binding", "Key", "Mouse", "Pad", "Stick", "as_binding", "default_actions"]
