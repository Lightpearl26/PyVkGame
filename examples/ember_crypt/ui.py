"""User interface: fonts, panels, a typewriter dialog box, menus and input prompts."""

from __future__ import annotations

from dataclasses import dataclass, field
from pathlib import Path

import pyvkgame as pv
from pyvkgame import GamepadButton, Key, Mouse, Pad, Stick, TextAlign

FONT_CANDIDATES = [
    "C:/Windows/Fonts/segoeui.ttf",
    "C:/Windows/Fonts/arial.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
    "/System/Library/Fonts/Supplemental/Arial.ttf",
]

PANEL = (0.06, 0.05, 0.10, 1.0)  # opaque: see "Colours and blending" in docs/guide/drawing-2d.md
BORDER = (0.75, 0.62, 0.40)
TEXT = "#f3ead8"
DIM = "#a89c8a"
GOLD = "#ffcf7a"


def find_font(explicit: str | None) -> Path:
    for candidate in [explicit, *FONT_CANDIDATES]:
        if candidate and Path(candidate).exists():
            return Path(candidate)
    raise SystemExit("No TTF font found: pass --font path/to/font.ttf")


class Fonts:
    def __init__(self, renderer: pv.Renderer, path: Path):
        self.body = renderer.load_font(path, 22)
        self.small = renderer.load_font(path, 16)
        # font_from_bytes() is handy for fonts packed in an archive or downloaded.
        self.title = renderer.font_from_bytes(path.read_bytes(), 64)
        # Rasterise the glyphs we know we'll need now, so no frame hitches on first use.
        common = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 .,:;!?'()-/[]+%"
        for font in (self.body, self.small, self.title):
            font.preload(common + "éèêàçùâîôœ…—·×")


def panel(r: pv.Renderer, x: float, y: float, w: float, h: float) -> None:
    r.draw_rect(x, y, w, h, PANEL)
    r.draw_rect(x, y, w, h, BORDER, thickness=2)


# ---- input prompts --------------------------------------------------------------------
_PAD_LABELS = {GamepadButton.A: "A", GamepadButton.B: "B", GamepadButton.X: "X",
               GamepadButton.Y: "Y", GamepadButton.START: "Start"}  # fmt: skip
_KEY_LABELS = {pv.keys.ENTER: "Enter", pv.keys.ESCAPE: "Esc", pv.keys.SPACE: "Space",
               pv.keys.TAB: "Tab", pv.keys.LEFT_SHIFT: "Shift", pv.keys.BACKSPACE: "Backspace",
               pv.keys.F3: "F3", pv.keys.F11: "F11"}  # fmt: skip


def key_label(code: int) -> str:
    """A printable name for a key code: our own names for special keys, else the layout's."""
    # key_name() follows the keyboard layout ('a' on QWERTY is 'q' on AZERTY) and returns
    # '' for keys that print nothing (Enter, Esc, F-keys...).
    return _KEY_LABELS.get(code) or pv.key_name(code).upper() or f"key {code}"


def binding_label(actions: pv.ActionMap, action: str) -> str:
    """'[E]' on keyboard, '(A)' on gamepad: follows the device the player used last."""
    device = actions.last_device
    for binding in actions.bindings(action):
        if device == "gamepad" and isinstance(binding, Pad):
            return f"({_PAD_LABELS.get(binding.button, binding.button.name)})"
        if device == "gamepad" and isinstance(binding, Stick):
            return f"({binding.axis.name})"
        if device != "gamepad" and isinstance(binding, Key):
            return f"[{key_label(binding.code)}]"
        if device == "mouse" and isinstance(binding, Mouse):
            return f"[{binding.button.name.title()} click]"
    return "[?]"


# ---- dialog box -----------------------------------------------------------------------
@dataclass
class Dialog:
    """Lines of text revealed letter by letter (a typewriter effect)."""

    speaker: str
    pages: list[str]
    page: int = 0
    shown: float = 0.0  # characters revealed on the current page
    lines: list[str] = field(default_factory=list)
    speed: float = 45.0  # characters per second

    def layout(self, font: pv.Font, width: float) -> None:
        # Wrap the *whole* page once, then reveal it: wrapping a growing string would
        # make words jump from one line to the next while they type.
        self.lines = font.wrap(self.pages[self.page], width)
        self.shown = 0.0

    @property
    def total(self) -> int:
        return sum(len(line) for line in self.lines)

    @property
    def finished_page(self) -> bool:
        return self.shown >= self.total

    def update(self, dt: float, fast: bool) -> None:
        self.shown = min(self.total, self.shown + dt * self.speed * (4 if fast else 1))

    def advance(self, font: pv.Font, width: float) -> bool:
        """Confirm pressed: finish the page, or go to the next. False when it's over."""
        if not self.finished_page:
            self.shown = self.total
            return True
        if self.page + 1 < len(self.pages):
            self.page += 1
            self.layout(font, width)
            return True
        return False

    def draw(self, r: pv.Renderer, fonts: Fonts, x: float, y: float, w: float, h: float,
             prompt: str, portrait: pv.Texture | None) -> None:  # fmt: skip
        panel(r, x, y, w, h)
        text_x = x + 24
        if portrait is not None:
            size = h - 32
            r.draw_rect(x + 16, y + 16, size, size, (0, 0, 0, 0.5))
            r.draw_sprite(portrait, x + 16, y + 16, size, size, filter=pv.Filter.NEAREST)
            text_x = x + 32 + size
        r.draw_text(fonts.small, self.speaker, text_x, y + 12, color=GOLD)
        left = int(self.shown)
        line_y = y + 40
        for line in self.lines:
            if left <= 0:
                break
            r.draw_text(fonts.body, line[:left], text_x, line_y, color=TEXT)
            left -= len(line)
            line_y += fonts.body.line_height
        if self.finished_page:
            # With max_width, the text box spans [x, x + max_width] and `align` places each
            # line inside it: RIGHT makes the prompt end at the panel's inner edge.
            box = 400
            r.draw_text(fonts.small, prompt, x + w - 24 - box, y + h - 30, color=DIM,
                        max_width=box, align=TextAlign.RIGHT)  # fmt: skip


# ---- menus ----------------------------------------------------------------------------
@dataclass
class Menu:
    title: str
    items: list[str]
    selected: int = 0
    hovered: int | None = None
    rects: list[tuple[float, float, float, float]] = field(default_factory=list)

    def navigate(self, actions: pv.ActionMap, mouse: tuple[float, float], clicked: bool) -> int:
        """Returns -1 for 'left', +1 for 'right', 2 when chosen, 0 otherwise."""
        if actions.repeated("up"):  # repeats while held, like an OS key repeat
            self.selected = (self.selected - 1) % len(self.items)
        if actions.repeated("down"):
            self.selected = (self.selected + 1) % len(self.items)
        self.hovered = None
        for i, (x, y, w, h) in enumerate(self.rects):
            if x <= mouse[0] < x + w and y <= mouse[1] < y + h:
                self.hovered = i
        if self.hovered is not None and clicked:
            self.selected = self.hovered
            return 2
        if actions.repeated("left"):
            return -1
        if actions.repeated("right"):
            return 1
        if actions.pressed("confirm"):
            return 2
        return 0

    def draw(self, r: pv.Renderer, fonts: Fonts, ui: pv.Atlas, cx: float, top: float) -> None:
        width = 520
        height = 96 + len(self.items) * 40
        x = cx - width / 2
        panel(r, x, top, width, height)
        r.draw_text(fonts.body, self.title, x, top + 18, color=GOLD, max_width=width,
                    align=TextAlign.CENTER)  # fmt: skip
        self.rects = []
        for i, label in enumerate(self.items):
            y = top + 70 + i * 40
            self.rects.append((x + 20, y - 4, width - 40, 36))
            if i == self.selected:
                r.draw_rect(x + 20, y - 4, width - 40, 36, (1.0, 0.8, 0.4, 0.12))
                r.draw_sprite(ui["arrow"], x + 34, y + 6, filter=pv.Filter.NEAREST)
            elif i == self.hovered:
                r.draw_rect(x + 20, y - 4, width - 40, 36, (1.0, 1.0, 1.0, 0.05))
            r.draw_text(fonts.body, label, x + 64, y, color=TEXT if i == self.selected else DIM)
