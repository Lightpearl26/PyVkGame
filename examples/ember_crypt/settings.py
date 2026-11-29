"""Player settings saved between runs: display options and key bindings (JSON)."""

from __future__ import annotations

import json
import os
from dataclasses import asdict, dataclass, field
from pathlib import Path
from typing import Any

import pyvkgame as pv
from pyvkgame import GamepadAxis, GamepadButton, Stick, keys


def settings_path() -> Path:
    base = os.environ.get("LOCALAPPDATA") or os.path.join(Path.home(), ".local", "share")
    return Path(base) / "ember_crypt" / "settings.json"


@dataclass
class Settings:
    scale_mode: str = "FIT"  # a pv.ScaleMode name
    window_mode: str = "WINDOWED"  # a pv.WindowMode name
    vsync: bool = True
    grading: bool = True
    vignette: bool = True
    shadow_rays: int = 4
    bindings: dict[str, list[dict[str, Any]]] = field(default_factory=dict)

    @classmethod
    def load(cls, path: Path) -> Settings:
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return cls()
        known = {k: v for k, v in data.items() if k in cls.__dataclass_fields__}
        return cls(**known)

    def save(self, path: Path) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps(asdict(self), indent=2), encoding="utf-8")


def create_actions(window: pv.Window) -> pv.ActionMap:
    """The game's actions: the library defaults plus a few of our own.

    ``default_actions`` already binds up/down/left/right (arrows, WASD, d-pad, left stick),
    confirm (Enter, Space, Z, A), cancel (Esc, Backspace, X, B) and menu (Tab, C, Y, Start).
    """
    actions = pv.default_actions(window)
    actions.bind("interact", keys.E, keys.ENTER, GamepadButton.A)
    actions.bind("pause", keys.ESCAPE, keys.P, GamepadButton.START)
    actions.bind("run", keys.LEFT_SHIFT, GamepadButton.RIGHT_BUMPER,
                 Stick(GamepadAxis.RIGHT_TRIGGER, 1, threshold=0.3))  # fmt: skip
    actions.bind("debug", keys.F3)
    actions.bind("fullscreen", keys.F11)
    actions.bind("click", pv.MouseButton.LEFT)  # menus can be used with the mouse
    return actions
