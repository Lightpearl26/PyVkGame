# Window and input

## Window modes

```python
window = pv.Window("Game", 1280, 720, mode=pv.WindowMode.WINDOWED)
window.mode = pv.WindowMode.BORDERLESS     # switch at any time
```

| Mode | What happens | When to use |
|------|--------------|-------------|
| `WINDOWED` | A normal window of the requested size; returning to it restores the last windowed position and size. | Default, development. |
| `BORDERLESS` | Covers the monitor at the **desktop resolution**, no video mode change. Instant Alt+Tab. | The usual "fullscreen" option of modern games. |
| `FULLSCREEN` | Exclusive fullscreen: the monitor switches to the window's **requested size**. | Lowest latency on some systems; slower Alt+Tab. |

The renderer notices the size change and rebuilds the swapchain by itself. With a fixed
`logical_size`, your game keeps drawing at the same resolution whatever the mode.

Other window options: `resizable` (default `True`), `decorated` (title bar; `False` for
splash screens and tests; Windows won't make a decorated window narrower than ~120 px),
`visible` (create hidden, `show()` later).

### Size, DPI and coordinates

| Property | Unit | Use |
|----------|------|-----|
| `window.size` | screen coordinates | Window geometry, mouse coordinates. |
| `window.framebuffer_size` | pixels | What the GPU draws. Differs from `size` when the OS scales (macOS Retina; on Windows they are equal). |
| `window.content_scale` | factor | The OS DPI setting (1.0, 1.25, 1.5…). Use it to size a UI drawn without a logical canvas. |
| `renderer.viewport` | framebuffer pixels | Where the canvas lands in the window (inside the letterbox bars). |

The mouse position is in window coordinates. Convert it with
`renderer.window_to_logical(*window.mouse.position)`, or use `App.mouse_position` which does
it for you. The result is in canvas pixels, and can be outside the canvas (over the bars).

### Closing

`window.should_close` becomes `True` when the user clicks the close button, presses Alt+F4,
or you call `window.close()`. `window.cancel_close()` clears the request. `App` turns this into
the `on_close()` hook.

### Cursor and clipboard

```python
window.cursor_mode = pv.CursorMode.HIDDEN     # invisible over the window
window.cursor_mode = pv.CursorMode.DISABLED   # hidden + captured: read window.mouse.delta
window.cursor_mode = pv.CursorMode.NORMAL
text = window.clipboard                       # read
window.clipboard = "seed 12345"               # write
```

## Polling input

`window.poll_events()` starts an **input frame**. Everything below describes the state of
that frame until the next call.

### Keyboard

```python
kb = window.keyboard
kb.down(keys.SPACE)        # held now
kb.pressed(keys.SPACE)     # went down this frame
kb.released(keys.SPACE)    # went up this frame
kb.repeated(keys.LEFT)     # pressed, or auto-repeated by the OS (text fields, menus)
kb.mods & pv.MOD_SHIFT     # modifiers: MOD_SHIFT, MOD_CONTROL, MOD_ALT, MOD_SUPER, MOD_CAPS_LOCK, MOD_NUM_LOCK
kb.text                    # characters typed this frame
kb.down_keys               # every key held
```

- A key pressed and released between two polls still reports `pressed` **and** `released`.
- Losing focus releases every held key: nothing stays stuck after Alt+Tab.
- Key codes (`pyvkgame.keys`) name **physical positions** (US layout). `keys.W` is the key
  above `S` on every layout, which is what movement needs. To display a key's label as
  printed on the player's keyboard, use `pv.key_name(code)` (`""` for non-printing keys
  such as Enter or F1: keep your own names for those).
- For **text**, never use key codes: use `kb.text` or `TEXT` events. They apply the layout,
  dead keys (`^` + `e` = `ê`) and IME input.

### Mouse

```python
m = window.mouse
m.position, m.x, m.y       # window coordinates
m.delta                    # movement since the last poll
m.scroll                   # wheel this frame (dx, dy); dy > 0 = wheel pushed away
m.down(pv.MouseButton.LEFT), m.pressed(...), m.released(...)
m.inside                   # cursor over the window
```

### Gamepads

```python
pad = window.gamepad(0)                     # slot 0..15, connected or not
for pad in window.gamepads: ...             # connected ones only
pad.connected, pad.name, pad.guid
pad.down(pv.GamepadButton.A), pad.pressed(...), pad.released(...)
pad.left_stick                              # (x, y), -1..1, y down is positive
pad.axis(pv.GamepadAxis.RIGHT_TRIGGER)      # 0..1
window.gamepad_deadzone = 0.2               # radial dead zone (default 0.15)
```

- Buttons use the **standard layout** with Xbox names: `A` is the bottom face button on
  every controller (Cross on PlayStation, B on Nintendo).
- Mappings come from GLFW's copy of the SDL controller database. Unknown controllers can be
  added at run time with `pv.update_gamepad_mappings(text)` (SDL_GameControllerDB format).
- The dead zone is radial (on the stick's length), and the output is rescaled so that the
  value starts from 0 at the edge of the dead zone.

### Events

`window.events` lists the frame's events in order. Each `Event` has a `type` and the fields
that type fills ([table](../reference.md#event-windowevents)):

```python
for e in window.events:
    if e.type == pv.EventType.TEXT:
        name += e.text
    elif e.type == pv.EventType.KEY_DOWN and e.key == keys.V and e.mods & pv.MOD_CONTROL:
        name += window.clipboard
    elif e.type == pv.EventType.DROP:
        for path in e.paths: load(path)
    elif e.type == pv.EventType.GAMEPAD_CONNECTED:
        print("hello", window.gamepad(e.gamepad).name)
    elif e.type == pv.EventType.FOCUS and not e.focused:
        pause()
    elif e.type == pv.EventType.RESIZE:
        print("framebuffer is now", e.x, e.y)
```

With `App`, override `on_event(event)` instead of looping yourself.

## Actions

Game code should not test raw keys: it should ask "did the player confirm?". `ActionMap`
names inputs and merges keyboard, mouse and gamepads:

```python
actions = pv.ActionMap(window)                 # repeat_delay=0.35, repeat_interval=0.08
actions.bind("jump", keys.SPACE, keys.Z, pv.GamepadButton.A)
actions.bind("left", keys.LEFT, keys.A, pv.GamepadButton.DPAD_LEFT,
             pv.Stick(pv.GamepadAxis.LEFT_X, -1))
actions.bind("shoot", pv.MouseButton.LEFT, pv.Stick(pv.GamepadAxis.RIGHT_TRIGGER, 1, 0.3))
```

What you can bind:

| Input | Write | Notes |
|-------|-------|-------|
| A key | `keys.SPACE` or `pv.Key(keys.SPACE)` | |
| A mouse button | `pv.MouseButton.LEFT` or `pv.Mouse(...)` | |
| A gamepad button | `pv.GamepadButton.A` or `pv.Pad(button, gamepad=None)` | `gamepad=None`: any connected pad; an int: that slot only (local multiplayer). |
| A stick or trigger direction | `pv.Stick(axis, direction=1, threshold=0.5, gamepad=None)` | Held past `threshold`; `value()` gives the analog amount 0..1. |

Querying (inside `update`):

| Query | Meaning | Typical use |
|-------|---------|-------------|
| `pressed(a)` | Became held | Jump, confirm, open menu. |
| `held(a)` | Is held | Run, charge an attack. |
| `released(a)` | Stopped being held | Release a charged attack. |
| `repeated(a)` | On press, then every `repeat_interval` after `repeat_delay` | Menu cursor, list scrolling. |
| `hold_time(a)` | Seconds held | Charge level, "hold to skip". |
| `value(a)` | 0..1 (analog), 1 for buttons | Analog walking speed. |
| `axis(neg, pos)` | `value(pos) - value(neg)` | 1D movement. |
| `vector(l, r, u, d)` | `(x, y)` with length ≤ 1 | 2D movement: diagonals aren't faster, sticks stay analog. |
| `last_device` | `"keyboard"`, `"mouse"`, `"gamepad"` | Show `[E]` or `(A)` in prompts. |

`pv.default_actions(window)` binds `up/down/left/right/confirm/cancel/menu`
([table](../reference.md#default_actionswindow---actionmap)); `App` uses it unless you
override `create_actions()`.

### Rebinding and saving

```python
data = actions.to_dict()           # {"jump": [{"key": "SPACE"}, {"pad": "A"}], ...}
Path("bindings.json").write_text(json.dumps(data))

actions.load_dict(json.loads(Path("bindings.json").read_text()))
# replaces the bindings of the actions present in the file, keeps the others
```

A rebinding screen waits for the next `KEY_DOWN` event, then:

```python
pads = [b for b in actions.bindings("jump") if not isinstance(b, pv.Key)]
actions.unbind("jump")                      # remove everything...
actions.bind("jump", event.key, *pads)      # ...and put the gamepad bindings back
```

### Driving `ActionMap` without `App`

Call `actions.update(dt)` once per frame after `poll_events()`, read the actions, then call
`actions.end_step()`. With a fixed timestep, call `end_step()` after **each** update.

## Which API for what

| Need | Use | Why |
|------|-----|-----|
| Gameplay input in `update()` | `actions.pressed/held/vector` | Latched edges: never lost or doubled by fixed steps. |
| Typed text (names, chat) | `TEXT` events in `on_event` | Layout, accents, IME; each character exactly once. |
| Backspace / Enter in a text field | `KEY_DOWN` and `KEY_REPEAT` events | Repeats while held, once per event. |
| Shortcuts with modifiers (Ctrl+V) | `KEY_DOWN` with `event.mods` | |
| Mouse wheel | `SCROLL` events (`event.dy`) | `mouse.scroll` is per frame. |
| Cursor position | `App.mouse_position` / `window_to_logical` | Logical coordinates. |
| Mouse clicks in menus | an action bound to `MouseButton.LEFT` | Latched like any action. |
| Raw state in a hand-written loop with one update per frame | `window.keyboard`, `window.mouse` | Simple. |

## Testing and automation

Synthetic input goes through the same path as real input, at the next `poll_events()`:

```python
window.inject_key(keys.ENTER, down=True)
window.inject_key(keys.ENTER, down=False)
window.inject_text("Héloïse")
window.inject_mouse_move(640, 360)
window.inject_mouse_button(pv.MouseButton.LEFT, down=True)
window.inject_scroll(0, 1)
window.inject_focus(False)

# A virtual gamepad in slot 3: buttons held and axes (LEFT_X, LEFT_Y, RIGHT_X, RIGHT_Y, LT, RT)
window.set_virtual_gamepad(3, [pv.GamepadButton.A], [1.0, 0.0, 0.0, 0.0, 0.0, 0.0])
window.clear_virtual_gamepad(3)
```

A virtual pad replaces whatever is in its slot. Use a slot your real controller doesn't
occupy (slot 0 is usually the first real pad). Virtual pads appear in `window.gamepads`, so
bindings with `gamepad=None` see them. The tutorial game's `--autoplay` option uses all of
this ([chapter 10](../tutorial/10-debugging-testing-shipping.md)).
