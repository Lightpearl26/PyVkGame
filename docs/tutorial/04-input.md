# 4. Input: actions, events, text and the mouse

**Introduces:** `default_actions`, `ActionMap.bind` with keys, mouse and gamepad buttons,
`Stick` (analog sticks and triggers), `pressed/held/repeated/vector`, `last_device`,
`on_event` (text, clipboard, dropped files, gamepad connection, focus, mouse wheel),
`App.mouse_position`, `key_name`.

## The game's actions

Game code never tests raw keys; it asks for **actions**. `App` calls `create_actions()`
before `setup()`; Ember Crypt overrides it
([`settings.py`](../../examples/ember_crypt/settings.py)):

```python
def create_actions(window: pv.Window) -> pv.ActionMap:
    """The game's actions: the library defaults plus a few of our own.

    ``default_actions`` already binds up/down/left/right (arrows, WASD, d-pad, left stick),
    confirm (Enter, Space, Z, A), cancel (Esc, Backspace, X, B) and menu (Tab, C, Y, Start).
    """
    actions = pv.default_actions(window)
    actions.bind("interact", keys.E, keys.ENTER, GamepadButton.A)
    actions.bind("pause", keys.ESCAPE, keys.P, GamepadButton.START)
    actions.bind("run", keys.LEFT_SHIFT, GamepadButton.RIGHT_BUMPER,
                 Stick(GamepadAxis.RIGHT_TRIGGER, 1, threshold=0.3))
    actions.bind("debug", keys.F3)
    actions.bind("fullscreen", keys.F11)
    actions.bind("click", pv.MouseButton.LEFT)  # menus can be used with the mouse
    return actions
```

and in `main.py`, the player's saved bindings replace the defaults (chapter 9):

```python
    def create_actions(self) -> pv.ActionMap:
        actions = create_actions(self.window)
        if self.settings.bindings:
            actions.load_dict(self.settings.bindings)  # the player's own key bindings
        return actions
```

What can be bound:

| Input | Written as |
|-------|------------|
| Keyboard key | `keys.E` (an int) or `pv.Key(keys.E)` |
| Mouse button | `pv.MouseButton.LEFT` or `pv.Mouse(...)` |
| Gamepad button | `GamepadButton.A`, or `pv.Pad(GamepadButton.A, gamepad=1)` for one pad only |
| Stick or trigger direction | `Stick(axis, direction=±1, threshold=0.5, gamepad=None)` |

`Stick(GamepadAxis.RIGHT_TRIGGER, 1, threshold=0.3)` makes the right trigger a "run" button
that engages at 30 % travel. `Stick(GamepadAxis.LEFT_X, -1)` (in the defaults) is "left
stick pushed left". By default (`gamepad=None`), any connected pad works.

**Key codes are positions.** `keys.W` is the key above `S` whatever the layout: on AZERTY
it's labelled `Z`, which is exactly where a French player expects "up". That's why movement
is bound with codes, and why labels shown to the player come from `pv.key_name()` (below).

## Reading actions in `update`

```python
        dx, dy = a.vector("left", "right", "up", "down")  # analog on sticks, length ≤ 1
        speed = PLAYER_SPEED * (1.7 if a.held("run") else 1.0)
        ...
        if a.pressed("pause"):
            self.open_pause()
        if a.pressed("menu"):
            self.big_map = not self.big_map
        ...
        if math.hypot(sx - x, sy - y) < 56 and a.pressed("interact"):
            self.talk()
```

| Query | Used for |
|-------|----------|
| `vector(l, r, u, d)` | Walking. Keyboard gives 0 or 1 per axis (diagonals normalised to length 1); a stick gives its analog position, so half-tilt walks at half speed. |
| `held("run")` | Running while the button is down. |
| `pressed("interact")` | One-shot actions. Each press is seen by exactly one fixed update (see below). |
| `repeated("down")` | Menu navigation: once on press, then every 0.08 s after 0.35 s (chapter 5). |

### Why actions and not `window.keyboard` in `update`

`App` runs `update` at a fixed 60 Hz, while frames come at any rate. A frame can run zero
updates (a 144 Hz display) or two (a hitch). `ActionMap` **latches** edges: a press stays
`pressed` until an update has run, and is cleared after it. `window.keyboard.pressed(k)`
describes the *frame*: inside `update` it can be missed (no update that frame) or seen
twice. Actions are always right.

## Events: everything that isn't an action

Some input is not a button: typed text, a pasted string, a dropped file, a gamepad being
plugged in. `App` calls `on_event(event)` once per event, in order, before the frame's
updates:

```python
    def on_event(self, event: pv.Event) -> None:
        """Every input/window event, once, in order (before the frame's updates)."""
        t = event.type
        if t == EventType.SCROLL and self.state == "play":
            self.camera.zoom = min(3.0, max(1.0, self.camera.zoom + event.dy * 0.25))
        elif t == EventType.DROP:
            for path in event.paths:
                try:
                    self.portrait = self.renderer.load_texture(path)
                    self.toast(f"New portrait: {Path(path).name}")
                except pv.PyVkGameError as error:
                    self.toast(f"Can't load {Path(path).name}: {error}")
        elif t == EventType.GAMEPAD_CONNECTED:
            self.toast(f"Gamepad connected: {self.window.gamepad(event.gamepad).name}")
        elif t == EventType.GAMEPAD_DISCONNECTED:
            self.toast("Gamepad disconnected")
        elif t == EventType.FOCUS and not event.focused and self.state == "play":
            self.open_pause()  # Alt+Tab pauses the game
        elif self.state == "title":
            self.title_event(event)
        elif self.state == "rebind" and t == EventType.KEY_DOWN:
            self.finish_rebind(event.key)
```

| Event | Fields | Ember Crypt uses it to |
|-------|--------|------------------------|
| `SCROLL` | `dx`, `dy` | Zoom the camera. |
| `DROP` | `paths` | Load a dropped image as the spirit's portrait. `load_texture` raises `PyVkGameError` for a non-image. |
| `GAMEPAD_CONNECTED` / `_DISCONNECTED` | `gamepad` (slot) | Show a toast with the pad's name. A pad already plugged in at start-up also sends `GAMEPAD_CONNECTED` on the first frame. |
| `FOCUS` | `focused` | Pause when the window loses focus. |
| `TEXT`, `KEY_DOWN`, `KEY_REPEAT` | `text`; `key`, `mods` | Type the player's name (below), rebind a key (chapter 9). |
| `MOUSE_DOWN` | `button`, `x`, `y` | Start the game with a click on the title screen. |

Other types: `KEY_UP`, `MOUSE_UP`, `MOUSE_MOVE`, `RESIZE` (new framebuffer size in `x`,
`y`) and `CLOSE` (`App` handles closing through `on_close`, chapter 9).

### Typing a name

![The title screen: a text field fed by TEXT events](images/title.png)

The title screen is a text field. Text must come from `TEXT` events, never from key codes:
they apply the keyboard layout, accents and dead keys (`^` then `e` gives `ê`) and IME input.

```python
    def title_event(self, event: pv.Event) -> None:
        t = event.type
        if t == EventType.TEXT:  # typed characters, with the keyboard layout and accents
            self.player_name = (self.player_name + event.text)[:16]
        elif t in (EventType.KEY_DOWN, EventType.KEY_REPEAT):
            if event.key == keys.BACKSPACE:
                self.player_name = self.player_name[:-1]
            elif event.key == keys.V and event.mods & pv.MOD_CONTROL:
                self.player_name = (self.player_name + self.window.clipboard.strip())[:16]
            elif event.key == keys.ENTER and t == EventType.KEY_DOWN:
                self.start_game()
            elif event.key == keys.ESCAPE:
                self.quit()
        elif t == EventType.MOUSE_DOWN and event.button == pv.MouseButton.LEFT:
            self.start_game()
```

- `KEY_REPEAT` events arrive while a key is held (the OS repeat rate), so holding Backspace
  erases continuously.
- `event.mods & pv.MOD_CONTROL` tests a modifier; `window.clipboard` reads (and, assigned,
  writes) the system clipboard.
- This handler is only called in the title state, so typing `z` or `e` doesn't also trigger
  the `confirm` or `interact` actions there (`update` ignores actions on the title screen).
- Events and actions see the same key press. Enter starts the game here, and is also a
  latched `confirm` for the next update, which would instantly finish the spirit's first
  dialog page. `start_game()` therefore sets `self.swallow_input = True`, and `update()`
  skips one step when it is set:

  ```python
      def update(self, dt: float) -> None:
          a = self.actions
          if self.swallow_input:
              # The Enter press (a TEXT/KEY event) that started the game is also a latched
              # "confirm" action: skip one step so it doesn't skip the first dialog page.
              self.swallow_input = False
              return
  ```

## The mouse in menus

`self.mouse_position` is the cursor in **logical** coordinates (it calls
`renderer.window_to_logical` on the window position), so hit-testing works whatever the
window size, scale mode or letterbox:

```python
    def update_menu(self) -> None:
        clicked = self.actions.pressed("click")  # latched: never lost between fixed steps
        choice = self.menu.navigate(self.actions, self.mouse_position, clicked)
```

`Menu.navigate` ([`ui.py`](../../examples/ember_crypt/ui.py)) compares the position with the
item rectangles it recorded while drawing. The click goes through the `click` action rather
than `window.mouse.pressed`, for the latching reason above.

## Prompts that follow the device

`actions.last_device` is `"keyboard"`, `"mouse"` or `"gamepad"`: the device that last
activated an action. The "Talk" prompt shows `[E]` or `(A)` accordingly:

```python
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
```

`actions.bindings(name)` returns the binding objects (`Key`, `Mouse`, `Pad`, `Stick`), and
`pv.key_name(code)` the label printed on the player's key. Pick up the gamepad and the
prompt changes on the next press; touch the keyboard and it changes back.

## Gamepads in detail

Nothing above is gamepad-specific: actions merge every device. When you need the pad
itself:

```python
pad = self.window.gamepad(0)          # slot 0..15
pad.connected, pad.name
pad.left_stick                        # (x, y) after the radial dead zone
pad.axis(pv.GamepadAxis.LEFT_TRIGGER) # 0..1
self.window.gamepad_deadzone = 0.2    # default 0.15
```

Buttons use the Xbox names of the standard layout: `A` is the bottom face button on every
controller.

## Try it

- Bind `interact` to the right mouse button too: `actions.bind("interact",
  pv.MouseButton.RIGHT)`. The prompt shows `[Right click]` after you use the mouse.
- Make the left stick walk only past half tilt: bind `Stick(GamepadAxis.LEFT_X, -1, 0.5)`
  … then notice that `vector()` stays analog anyway (`value()` is analog; the threshold only
  decides `held`).
- Add a `SCROLL` handler that also changes the zoom in the title screen.
- Print every event (`print(event)`) to see what your keyboard layout sends.
