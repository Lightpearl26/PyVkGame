# 1. The skeleton: App, canvas and options

**Introduces:** `pv.App`, its options and hooks, the logical canvas, `ScaleMode`,
the fixed timestep, passing options from the command line.

## A game is an `App` subclass

Ember Crypt starts like every PyVkGame game: a subclass of `pv.App` with class attributes
for its options ([`main.py`](../../examples/ember_crypt/main.py)):

```python
CANVAS = (1280, 720)


class EmberCrypt(pv.App):
    # App options as class attributes (each can also be passed to __init__).
    title = "Ember Crypt — a PyVkGame tutorial"
    size = (1280, 720)
    logical_size = CANVAS  # the game always draws in 1280×720, scaled to the window
    clear_color = (0.0, 0.0, 0.0)
    fixed_dt = 1 / 60
```

| Option | Our value | Why |
|--------|-----------|-----|
| `title` | `"Ember Crypt — …"` | Changed later to include the player's name (`self.window.title = ...`). |
| `size` | `(1280, 720)` | Initial window size; the player can resize it, or go fullscreen. |
| `logical_size` | `(1280, 720)` | The canvas: **all game coordinates are in this space**, whatever the window. |
| `clear_color` | black | The crypt is dark; the lighting pass covers the canvas anyway. |
| `fixed_dt` | `1/60` | The default, written out: the game logic runs 60 times per second. |

The other options keep their defaults: `scale_mode=FIT` (letterboxed scaling),
`scale_filter=LINEAR`, `vsync=True`, `mode=WINDOWED`, `resizable=True`. The full table is in
the [App guide](../guide/app-and-loop.md#options).

### Why 1280×720 for pixel art?

The art uses 32×32 tiles, but the world is drawn with a **camera zoom of 2** (chapter 3).
So the world looks like a 640×360 pixel-art game, while text and UI are drawn at
1280×720 and stay sharp. A pure pixel-art game would rather use `logical_size=(640, 360)`
with `scale_mode=INTEGER` and `scale_filter=NEAREST`.

## Passing options at run time

Some options depend on the command line or on saved settings. `App.__init__` accepts every
option as a keyword argument, and calls `setup()` at its end, so anything `setup()` needs
must be stored **before** `super().__init__()`:

```python
    def __init__(self, args: argparse.Namespace, **options: object) -> None:
        # setup() runs inside App.__init__, so everything it needs is stored first.
        self.args = args
        self.settings_file = settings_path()
        self.settings = Settings() if args.fresh else Settings.load(self.settings_file)
        options.setdefault("scale_mode", pv.ScaleMode[self.settings.scale_mode])
        options.setdefault("mode", pv.WindowMode[self.settings.window_mode])
        options.setdefault("vsync", self.settings.vsync)
        super().__init__(**options)
```

`setdefault` gives priority to the command line: `main()` puts `scale_mode=DLSS` in
`options` for `--dlss`, and only then do the saved settings fill the gaps.

```python
def main() -> None:
    ...
    options: dict[str, object] = {}
    if args.window:
        width, height = (int(v) for v in args.window.lower().split("x"))
        options["size"] = (width, height)
    if args.dlss or args.reflex:
        options["streamline"] = True  # falls back to plain Vulkan when unavailable
        options["reflex_mode"] = pv.ReflexMode[(args.reflex or "off").upper()]
    if args.dlss:
        options["scale_mode"] = pv.ScaleMode.DLSS
        options.setdefault("size", (1920, 1080))
    if args.validation:
        options["validation"] = True
    if args.screenshot or args.frames:
        options["vsync"] = False

    game = EmberCrypt(args, **options)
    if args.screenshot:
        capture(game, args.frames or 240, args.screenshot)
    else:
        game.run(frames=args.frames)
```

An unknown option name raises `TypeError` immediately, so a typo can't go unnoticed.
`game.run(frames=N)` stops after N frames (`None` = until the player quits).

## The hooks

`EmberCrypt` overrides every hook of `App`:

| Hook | What Ember Crypt does there | Chapter |
|------|----------------------------|---------|
| `create_actions()` | Builds its `ActionMap` and loads saved bindings. | 4 |
| `setup()` | Loads textures, fonts, the world, GPU systems and effects. | 2–8 |
| `on_event(event)` | Text input, clipboard, dropped files, gamepads, focus, wheel. | 4 |
| `update(dt)` | Game logic, per state (title, play, dialog, menus). | 3–5, 9 |
| `render(alpha)` | Compute, world, lighting, UI. | 3, 5–8 |
| `on_close()` | Asks "Quit Ember Crypt?" instead of closing. | 9 |
| `shutdown()` | Saves settings and prints a summary. | 9, 10 |

## Game states

The game is a small state machine held in `self.state`:

```
title ──Enter/click──▶ play ◀──▶ dialog          (talk to the spirit)
                        │ ▲
              Esc/Start ▼ │ Resume
                       pause ──▶ options ──▶ rebind (wait for a key)
                        │
 close button ────────▶ quit                       ("Quit Ember Crypt?")
 stairs + 5 crystals ─▶ victory ──▶ play / title
```

`update()` dispatches on it:

```python
    def update(self, dt: float) -> None:
        a = self.actions
        ...
        if self.state == "play":
            self.update_play(dt)
        elif self.state == "dialog":
            ...
        elif self.state in ("pause", "options", "quit", "victory"):
            self.update_menu()
```

While a menu is open, `update_play` doesn't run, so the world is frozen. `render()` still
draws it every frame, with the menu on top.

## The frame, from 10,000 feet

`render(alpha)` draws in four labelled groups (the labels show up in GPU debuggers):

```python
        with r.debug_group("simulation"):  # compute work, in submission order
            self.fireflies.update(min(self.frame_time, 0.05), t)
            self.minimap.update((px, py))
        with r.debug_group("scene"):
            self.draw_scene(px, py, t)      # world sprites → a render target
        with r.debug_group("lighting"):
            self.draw_lit(px, py, t)        # lit scene → canvas, then glows
        with r.debug_group("ui"):
            self.draw_ui(px, py, t)         # HUD, minimap, dialog, menus
```

and at `end_frame()` (called by `App`), the canvas goes through the post effects (colour
grading, vignette) and is scaled into the window.

## Try it

- Run with `--window 1920x1080`: the canvas stays 1280×720, scaled ×1.5.
- Change `logical_size` to `(960, 540)`: the game shows less of the world, but nothing
  breaks, because all coordinates are logical. (Put it back: the UI layout assumes 1280×720.)
- Set `fixed_dt = 1 / 20`: the game logic now runs at 20 Hz, but movement stays smooth
  thanks to interpolation (chapter 3). Remove interpolation and see the difference.
