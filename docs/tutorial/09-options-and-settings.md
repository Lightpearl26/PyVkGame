# 9. Options menu, settings and window modes

**Introduces:** changing `scale_mode`, `window.mode` and `vsync` at run time, saving key
bindings with `ActionMap.to_dict` / `load_dict`, rebinding a key, `on_close` and
`window.cancel_close`, `shutdown`.

## Settings saved between runs

[`settings.py`](../../examples/ember_crypt/settings.py) keeps the player's choices in a
dataclass and saves it as JSON:

```python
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
```

Enums are stored by **name** (`pv.ScaleMode["FIT"]` turns it back into the value), which keeps
the file readable and stable. Chapter 1 showed how they become `App` options at start-up;
`create_actions()` (chapter 4) restores the bindings.

A saved file looks like this:

```json
{
  "scale_mode": "INTEGER",
  "window_mode": "BORDERLESS",
  "vsync": true,
  "grading": true,
  "vignette": false,
  "shadow_rays": 6,
  "bindings": {
    "up": [{"key": "UP"}, {"key": "W"}, {"pad": "DPAD_UP"}, {"stick": "LEFT_Y", "direction": -1}],
    "interact": [{"key": "F"}, {"pad": "A"}],
    "run": [{"key": "LEFT_SHIFT"}, {"pad": "RIGHT_BUMPER"},
            {"stick": "RIGHT_TRIGGER", "direction": 1, "threshold": 0.3}],
    ...
  }
}
```

`ActionMap.to_dict()` writes keys by their `pyvkgame.keys` name (`"W"`, `"LEFT_SHIFT"`),
buttons and axes by enum name, and only the non-default fields of a `Stick`.
`load_dict(data)` replaces the bindings of every action present in `data` and leaves the
others alone, so an old settings file still works after you add a new action to the game.

## The options menu

![The options menu, over the paused game](images/options.png)

Pause (Esc / Start) → Options:

```python
    def options_items(self) -> list[str]:
        r, s = self.renderer, self.settings
        rays = str(s.shadow_rays) if self.lighting.ray_queries else "n/a (no ray queries)"
        return [
            f"Scaling: {r.scale_mode.name}",
            f"Window: {self.window.mode.name}",
            f"VSync: {'on' if r.vsync else 'off'}",
            f"Colour grading: {'on' if s.grading else 'off'}",
            f"Vignette: {'on' if s.vignette else 'off'}",
            f"Shadow rays per light: {rays}",
            f"Interact key: {self.key_label('interact')}",
            "Back",
        ]
```

Left/right (or confirm, or a click) changes the selected option:

```python
    def change_option(self, index: int, step: int) -> None:
        r, s = self.renderer, self.settings
        if index == 0:
            modes = [pv.ScaleMode.FIT, pv.ScaleMode.INTEGER, pv.ScaleMode.STRETCH]
            if r.dlss_available:
                modes.append(pv.ScaleMode.DLSS)
            current = modes.index(r.scale_mode) if r.scale_mode in modes else 0
            r.scale_mode = modes[(current + step) % len(modes)]
            s.scale_mode = r.scale_mode.name
        elif index == 1:
            window_modes = list(pv.WindowMode)
            current = window_modes.index(self.window.mode)
            self.window.mode = window_modes[(current + step) % len(window_modes)]
            s.window_mode = self.window.mode.name
        elif index == 2:
            r.vsync = s.vsync = not r.vsync
        elif index == 3:
            s.grading = not s.grading
        elif index == 4:
            s.vignette = not s.vignette
        elif index == 5:
            s.shadow_rays = (s.shadow_rays - 1 + step) % 8 + 1
        elif index == 6 and step == 1:
            self.state = "rebind"  # the next key pressed (on_event) becomes the binding
        self.apply_post_effects()
```

Every one of these takes effect immediately:

| Setting | API | What happens |
|---------|-----|--------------|
| Scaling | `renderer.scale_mode = ...` | The next frame is laid out differently. `DLSS` is offered only when `renderer.dlss_available`. |
| Window | `window.mode = ...` | `WINDOWED` ↔ `BORDERLESS` (desktop resolution, no mode switch) ↔ `FULLSCREEN` (exclusive, the monitor switches to the window's size). The renderer rebuilds its swapchain by itself. |
| VSync | `renderer.vsync = ...` | Swapchain rebuilt with FIFO (on) or MAILBOX/IMMEDIATE (off). `renderer.present_mode` shows the result. |
| Grading, vignette | `renderer.post_effects = [...]` | Chapter 8. |
| Shadow rays | the `samples` parameter of `apply()` | Chapter 6. |

Try `INTEGER` scaling in a 1920×1080 window: the 1280×720 canvas can only be shown at ×1
(1.5 isn't whole), with wide black bars. `INTEGER` suits small canvases; `FIT` suits this one.

F11 is a shortcut for borderless fullscreen, handled in `update` for every state:

```python
        if a.pressed("fullscreen"):
            borderless = self.window.mode == pv.WindowMode.WINDOWED
            self.window.mode = pv.WindowMode.BORDERLESS if borderless else pv.WindowMode.WINDOWED
```

## Rebinding a key

Choosing "Interact key" switches to the `rebind` state. The next `KEY_DOWN` event (chapter
4's `on_event`) becomes the new keyboard binding, keeping the gamepad ones:

```python
    def finish_rebind(self, key: int) -> None:
        if key != keys.ESCAPE:
            others = [b for b in self.actions.bindings("interact") if not isinstance(b, pv.Key)]
            self.actions.unbind("interact")
            self.actions.bind("interact", key, *others)
            self.toast(f"Interact is now {self.key_label('interact')}")
        self.state = "options"
        self.menu.items = self.options_items()
```

- `actions.unbind(name)` removes every input of the action; `unbind(name, input)` only one.
- `actions.bind(name, *inputs)` adds inputs (duplicates are ignored).
- An event is the right tool here: it delivers the key code of whatever key was pressed,
  which no action could.

Leaving the options menu saves everything:

```python
    def save_settings(self) -> None:
        if self.args.fresh:
            return
        self.settings.bindings = self.actions.to_dict()
        self.settings.save(self.settings_file)
```

## Closing the window: "Quit?"

When the player clicks the window's close button (or presses Alt+F4), `App` calls
`on_close()`. Returning `False` keeps the window open (`App` calls
`window.cancel_close()` for you):

```python
    def on_close(self) -> bool:
        """The window's close button / Alt+F4: ask first, unless we're on the title."""
        if self.state in ("title", "quit"):
            return True
        self.state_before_menu = self.state if self.state != "pause" else "play"
        self.state = "quit"
        self.menu = Menu("Quit Ember Crypt?", ["Keep playing", "Quit"])
        return False  # keep the window open
```

Choosing "Quit" calls `self.quit()`, which ends the loop after the current frame. Pressing
the close button a second time while the question is shown closes immediately (the `"quit"`
state returns `True`).

## Shutting down

`shutdown()` runs once after the loop, before the renderer closes, even if the game crashed
out of the loop with an exception:

```python
    def shutdown(self) -> None:
        """Called once when the loop ends, before the renderer closes."""
        r = self.renderer
        if not self.args.fresh:
            self.save_settings()
        print(f"{self.frame} frames, {self.fps:.0f} FPS at the end, validation errors: "
              f"{r.validation_errors}, crystals found: {self.found}")
        ...
```

It's the right place to save, and to read renderer statistics (after `run()` returns, the
renderer is closed).

## Try it

- Add a "Window size" option that cycles through 1280×720, 1600×900 and 1920×1080. (There's
  no setter for the window size yet: recreate the game, or start it with `--window`.)
- Add a "Text speed" option stored in `Settings` and used by `Dialog.speed`.
- Rebind `pause` too, generalising `finish_rebind` with the action name.
- Delete `settings.json` (or run with `--fresh`) to get the defaults back.
