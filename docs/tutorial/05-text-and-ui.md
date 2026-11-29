# 5. Text and user interface

**Introduces:** `load_font`, `font_from_bytes`, `Font.preload`, `wrap`, `measure`,
`line_height`, `draw_text` (`max_width`, `align`, colours), shapes (`draw_rect` filled and
outlined, `draw_circle`), `draw_sprite` with `rotation` and `origin`, colours and linear
blending, `ActionMap.repeated` for menus.

The UI lives in [`ui.py`](../../examples/ember_crypt/ui.py) and in the `draw_ui` and
`draw_title` methods of [`main.py`](../../examples/ember_crypt/main.py). It is drawn last,
on the canvas, with `renderer.camera = None`: coordinates are canvas pixels.

## Fonts

```python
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
```

- A `Font` is one face at one **pixel size**. Load one per size you use; don't scale text with
  a camera (it would blur).
- `load_font(path, size)` reads TTF, OTF and anything FreeType supports;
  `font_from_bytes(data, size)` does the same from memory.
- Glyphs are rasterised the first time they are drawn and packed into glyph atlas pages
  (each grows up to 4096², then a new page starts, so even thousands of CJK characters fit).
  `preload(chars)` does it up front: no hitch on first use, and no risk of the atlas growing
  in the middle of a frame (which can show old glyphs for one frame).
- Any Unicode the font contains works: accents, `œ`, `…`, `—`, kerning included.

`find_font()` picks the `--font` argument or a system font. A shipped game would bundle its
font file.

## Drawing text

```python
r.draw_text(f.small, self.player_name, 28, 22, color=GOLD)        # GOLD = "#ffcf7a"
r.draw_text(f.title, "Ember Crypt", 0, 150, color=GOLD, max_width=W,
            align=pv.TextAlign.CENTER)                             # centred on the canvas
```

`draw_text(font, text, x, y, color=None, max_width=0.0, align=LEFT, line_spacing=1.0)`:

| Parameter | Meaning |
|-----------|---------|
| `x, y` | Top-left of the text box. |
| `color` | Any colour form; `None` is white. Its alpha fades the text. |
| `max_width` | When > 0: wrap lines at this width, and define the box `[x, x + max_width]` for alignment. |
| `align` | `LEFT`, `CENTER` or `RIGHT` inside that box. |
| `line_spacing` | Multiplier of `font.line_height` between lines. |
| `\n` in `text` | Starts a new line. |
| returns | `(width, height)` of the box. |

To **centre** a title on the canvas: `x=0, max_width=W, align=CENTER`. To **right-align**
text ending at `right`: `x=right - box, max_width=box, align=RIGHT`, as the dialog's prompt
does:

```python
            box = 400
            r.draw_text(fonts.small, prompt, x + w - 24 - box, y + h - 30, color=DIM,
                        max_width=box, align=TextAlign.RIGHT)
```

### Measuring

`font.measure(text, max_width=0, line_spacing=1)` returns the box size without drawing,
to fit a background around text. The "Talk" prompt and the toasts use it:

```python
                label = f"{binding_label(self.actions, 'interact')} Talk"
                lw, lh = f.small.measure(label)
                x, y = self.world_to_screen(sx, sy - 52)
                r.draw_rect(x - lw / 2 - 8, y - 4, lw + 16, lh + 8, (0, 0, 0, 0.6))
                r.draw_text(f.small, label, x - lw / 2, y, color=TEXT)
```

## A typewriter dialog box

![The dialog box: portrait, speaker, wrapped text and a device-aware prompt](images/dialog.png)

The spirit's lines appear letter by letter. The trick is to **wrap the whole page first**,
then reveal characters line by line. Wrapping the growing string instead would make a word
start on one line and jump to the next once it no longer fits.

```python
@dataclass
class Dialog:
    speaker: str
    pages: list[str]
    page: int = 0
    shown: float = 0.0  # characters revealed on the current page
    lines: list[str] = field(default_factory=list)
    speed: float = 45.0  # characters per second

    def layout(self, font: pv.Font, width: float) -> None:
        self.lines = font.wrap(self.pages[self.page], width)
        self.shown = 0.0

    def update(self, dt: float, fast: bool) -> None:
        self.shown = min(self.total, self.shown + dt * self.speed * (4 if fast else 1))
```

`font.wrap(text, max_width)` returns the lines exactly as `draw_text` would break them.
Drawing then shows `line[:left]` for each line until the budget of characters is spent:

```python
        left = int(self.shown)
        line_y = y + 40
        for line in self.lines:
            if left <= 0:
                break
            r.draw_text(fonts.body, line[:left], text_x, line_y, color=TEXT)
            left -= len(line)
            line_y += fonts.body.line_height
```

In `update`, holding confirm speeds it up ×4 (`held`), and pressing it finishes the page or
turns it (`pressed`):

```python
        elif self.state == "dialog":
            self.dialog.update(dt, fast=a.held("confirm") or a.held("interact"))
            if a.pressed("confirm") or a.pressed("interact"):
                if not self.dialog.advance(self.fonts.body, 820):
                    self.dialog = None
                    self.state = "play"
```

The portrait at the left is any texture: the spirit's sprite by default, or a PNG dropped on
the window (chapter 4). `draw_sprite(portrait, x, y, size, size, filter=NEAREST)` scales it to
the box.

## Panels, shapes and colours

```python
PANEL = (0.06, 0.05, 0.10, 1.0)  # opaque: see "Colours and blending" in docs/guide/drawing-2d.md
BORDER = (0.75, 0.62, 0.40)


def panel(r: pv.Renderer, x: float, y: float, w: float, h: float) -> None:
    r.draw_rect(x, y, w, h, PANEL)                    # filled
    r.draw_rect(x, y, w, h, BORDER, thickness=2)      # 2 px outline
```

Shapes used in the game:

| Call | Where |
|------|-------|
| `draw_rect(x, y, w, h, color)` | Panels, the dim overlay behind menus (`(0, 0, 0, 0.45)`), the selected menu row. |
| `draw_rect(..., thickness=2)` | Panel and minimap borders. |
| `draw_circle(x, y, r, color)` | Minimap markers and the player dot (chapter 7). |

Shapes are sprites, so they batch with text and images.

**Why the panels are opaque.** Colours are given in sRGB but blended in linear light. A panel
at 94 % opacity lets 6 % of the light behind it through; for a bright sprite, 6 % of its
linear intensity is about 25 % after sRGB encoding. An early version of the game had
translucent panels and the hero showed clearly through the options menu. Use alpha 1.0 for
panels that must hide what's behind, and clearly lower values (0.45 for the overlay) when
you want to see through.

## Icons and an animated pickup

The HUD shows five crystal slots from the named UI atlas (chapter 2):

```python
            for i in range(len(self.crystals)):
                icon = self.ui["crystal" if i < self.found else "empty"]
                r.draw_sprite(icon, 28 + i * 40, 44, 24, 24, filter=Filter.NEAREST)
```

When a crystal is picked up, a copy flies from its screen position to its slot, spinning and
shrinking. `origin=(0.5, 0.5)` makes `(x, y)` the **centre** of the sprite and the pivot of
its rotation:

```python
            for flight in self.flying:  # picked crystals fly to their slot, spinning
                k = flight.t                                   # 0 → 1 in 0.8 s
                ease = 1 - (1 - k) ** 3                        # ease-out
                fx, fy = flight.start
                tx, ty = 40 + flight.slot * 40, 56
                r.draw_sprite(self.crystal, fx + (tx - fx) * ease, fy + (ty - fy) * ease,
                              32 * (1 - 0.5 * ease), 48 * (1 - 0.5 * ease),
                              rotation=k * 4 * math.pi, origin=(0.5, 0.5),
                              color=(1, 1, 1, 1 - k * 0.3), filter=Filter.NEAREST)
```

`flight.start` was computed with `world_to_screen` (chapter 3) when the crystal was taken.

## Menus

`Menu` ([`ui.py`](../../examples/ember_crypt/ui.py)) is a list of labels with a selection.
Navigation uses `repeated`, which fires on the press and then repeats while the direction is
held (after `repeat_delay=0.35` s, every `repeat_interval=0.08` s; both are `ActionMap`
constructor arguments):

```python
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
```

The same menu works with the keyboard, a gamepad (d-pad or stick, through the default
`up/down/left/right` actions) and the mouse. `Menu.draw` records each row's rectangle for
the next hit test, and draws the arrow icon from the UI atlas next to the selection.

## Toasts

Short messages ("Gamepad connected", "A door grinds open…") are `[text, seconds_left]` pairs.
`update` counts them down; `draw_ui` fades them in their last second through the alpha of
both the background and the text colour:

```python
        for i, (text, left) in enumerate(self.toasts):
            alpha = min(1.0, left)
            tw, th = f.small.measure(text)
            y = (H - 250 if self.state == "dialog" else H - 60) - i * 34
            r.draw_rect((W - tw) / 2 - 12, y - 6, tw + 24, th + 12, (0, 0, 0, 0.7 * alpha))
            r.draw_text(f.small, text, (W - tw) / 2, y, color=(1.0, 0.92, 0.8, alpha))
```

## Try it

- Add `line_spacing=1.3` to the dialog's `draw_text` calls (and to the `line_y` step).
- Make the title pulse: `color=(1, 0.81, 0.48, 0.75 + 0.25 * math.sin(t * 2))`.
- Give `Menu` a scrolling list for more items than fit, using `repeated` for fast scrolling.
- Replace `PANEL`'s alpha with 0.9 and open the options menu over the hero to see the
  linear-blending effect for yourself.
