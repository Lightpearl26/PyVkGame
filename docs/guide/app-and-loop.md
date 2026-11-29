# The game loop and `App`

`pyvkgame.App` runs a **fixed-timestep** loop: game logic advances in equal steps (1/60 s
by default) while rendering runs as fast as the display allows. This keeps physics,
animations and input handling identical on a 60 Hz laptop and a 240 Hz monitor.

## Writing an app

```python
import pyvkgame as pv


class Game(pv.App):
    title = "My Game"
    logical_size = (1920, 1080)

    def setup(self): ...              # load resources
    def update(self, dt): ...         # advance the game by dt seconds
    def render(self, alpha): ...      # draw the current state


Game().run()
```

`App.__init__` creates, in this order: the `Window`, the `Renderer`, the `ActionMap`
(`create_actions()`), then calls `setup()`. So anything `setup()` needs from your own
`__init__` must be stored **before** calling `super().__init__()`:

```python
class Game(pv.App):
    def __init__(self, level: str, **options):
        self.level = level                 # setup() will read it
        super().__init__(**options)
```

## Options

Options are class attributes, or keyword arguments of `App(...)`:

```python
class Game(pv.App):
    title = "Heritage of Alkya"
    size = (1600, 900)                     # initial window size
    logical_size = (1920, 1080)
    vsync = True

Game(vsync=False, mode=pv.WindowMode.BORDERLESS).run()    # kwargs win
```

| Option | Default | What it changes |
|--------|---------|-----------------|
| `title` | `"PyVkGame"` | Window title. Change later with `self.window.title = ...`. |
| `size` | `(1280, 720)` | Initial window size (screen coordinates). |
| `mode` | `WindowMode.WINDOWED` | `WINDOWED`, `BORDERLESS` or `FULLSCREEN` ([details](window-and-input.md#window-modes)). |
| `resizable` | `True` | Whether the user can resize the window. |
| `decorated` | `True` | Title bar and borders. |
| `logical_size` | `None` | Canvas size. `None`: the canvas is the window size ([details](drawing-2d.md#the-canvas)). |
| `scale_mode` | `ScaleMode.FIT` | `FIT`, `INTEGER`, `STRETCH`, `DLSS`. |
| `scale_filter` | `Filter.LINEAR` | Filter of the canvas → window scaling. |
| `clear_color` | `(0.08, 0.09, 0.12)` | Canvas background. |
| `vsync` | `True` | Present mode (FIFO or MAILBOX/IMMEDIATE). |
| `validation` | `None` | Vulkan validation layer (`None` = env var / build type). |
| `streamline`, `reflex_mode` | `False`, `ReflexMode.OFF` | NVIDIA Reflex and DLSS ([guide](streamline.md)). |
| `fixed_dt` | `1/60` | Update step. `None`: one `update` per frame with the real `dt` (variable timestep). |
| `max_steps` | `5` | Maximum updates per frame. |
| `max_frame_time` | `0.25` | Longest real frame time counted (seconds). |

An unknown option raises `TypeError`, which catches typos (`logicalsize=`).

## What one frame does

```
renderer.begin_simulation()      Reflex sleep (no-op without Streamline)
window.poll_events()             OS events, gamepads, keyboard/mouse edges
on_event(e) for every event      in order
if window.should_close:          close button / Alt+F4
    on_close() → True: quit()   False: window.cancel_close()
actions.update(frame_dt)         read the ActionMap
repeat while the accumulator ≥ fixed_dt (at most max_steps times):
    update(fixed_dt)
    actions.end_step()           clear pressed/released edges
if renderer.begin_frame():       False while minimised (the loop sleeps 5 ms)
    render(alpha)
    renderer.end_frame()
```

### Fixed timestep and `alpha`

The real frame time is added to an accumulator; `update(fixed_dt)` runs as many times as it
fits. A 144 Hz display therefore gets a frame with **no** update about half the time, and a
30 FPS hitch gets **two** updates in one frame.

`render(alpha)` receives `alpha = accumulator / fixed_dt`, in 0..1: how far the clock is
between the last update and the next. Keep the previous position and interpolate:

```python
def update(self, dt):
    self.prev = self.pos
    self.pos = self.pos + self.velocity * dt

def render(self, alpha):
    x = self.prev[0] + (self.pos[0] - self.prev[0]) * alpha
    y = self.prev[1] + (self.pos[1] - self.prev[1]) * alpha
    self.renderer.draw_sprite(self.hero, x, y)
```

Without interpolation, motion stutters on displays faster than `1/fixed_dt`.

### Hitches: `max_steps` and `max_frame_time`

After a long frame (loading, a breakpoint, a dragged window), the accumulator could ask for
hundreds of updates, which take long, which grows the backlog: the "spiral of death". Two
guards stop it:

- `max_frame_time` (0.25 s): a longer real frame counts as 0.25 s;
- `max_steps` (5): after 5 updates in one frame, the rest of the backlog is dropped.

The game then runs slower than real time for that moment instead of freezing.

### Variable timestep

`fixed_dt = None` calls `update(dt)` exactly once per frame with the real (clamped) `dt`, and
`render(1.0)`. Simpler, but the simulation depends on the frame rate.

## Input and fixed steps

Input is read once per frame, but a frame may run zero, one or several updates. `ActionMap`
**latches** edges so that each press or release is seen by **exactly one** `update`:

- a tap during a frame that runs no update stays `pressed` until the next update;
- a frame that runs two updates reports `pressed` in the first one only (`end_step()` clears it).

So inside `update`, always use `self.actions.pressed(...)`, not `window.keyboard.pressed(...)`:
the raw keyboard state is per **frame** and can be missed or seen twice. For the same
reason, handle typed text and other one-shot events in `on_event`, which sees each event
exactly once. See the [input guide](window-and-input.md#which-api-for-what).

## Hooks in detail

| Hook | Notes |
|------|-------|
| `setup()` | Window, renderer and actions exist. Nothing is drawn yet: you can't call drawing functions (they need a frame), but you can create textures, buffers, pipelines, fonts. |
| `create_actions()` | Return your own `ActionMap` (start from `pv.default_actions(self.window)` to keep the defaults). Called before `setup()`. |
| `update(dt)` | Game logic. Don't draw here. |
| `render(alpha)` | Drawing, compute dispatches, `set_target`, `apply`… everything that records GPU work. |
| `on_event(event)` | Called before the frame's updates. Good for text, clipboard paste, file drops, gamepad (dis)connection, focus loss, mouse wheel. |
| `on_close()` | Return `False` to keep the window open, e.g. to show "Quit without saving?". `self.quit()` later closes it. |
| `shutdown()` | Save settings, print stats. The renderer is still open; it closes right after. |

## Attributes

`self.window`, `self.renderer`, `self.actions`, `self.time` (sum of update `dt`s),
`self.frame` (frames rendered), `self.fps` (measured every 0.5 s), `self.frame_time` (last
real frame duration), `self.mouse_position` (mouse in **logical** coordinates),
`self.running`, `self.quit()`.

## `run()`

```python
app.run()                          # until quit() or the window closes
app.run(frames=600)                # stop after 600 rendered frames (demos, CI)
app.run(frames=10, clock=fake)     # deterministic: clock() returns your own time
```

`run()` always calls `shutdown()` and closes the renderer, even when an exception escapes.

A deterministic test drives the loop with a fake clock:

```python
t = 0.0
def clock():
    global t
    t += 1 / 60
    return t

Game(validation=True).run(frames=120, clock=clock)
```

## Writing your own loop

Everything `App` does is public API. A hand-written loop is useful to capture frames
(`end_frame(capture=True)`), to embed PyVkGame in a tool, or to control timing yourself:

```python
window = pv.Window("Tool", 1280, 720)
renderer = pv.Renderer(window, logical_size=(1280, 720))
actions = pv.default_actions(window)
try:
    while not window.should_close:
        renderer.begin_simulation()
        window.poll_events()
        actions.update(dt)
        update(dt)
        actions.end_step()
        if renderer.begin_frame():
            draw()
            renderer.end_frame()
finally:
    renderer.close()
```

You can also drive an `App` subclass by hand, which is how the tutorial game takes
screenshots: see `capture()` in
[`examples/ember_crypt/main.py`](../../examples/ember_crypt/main.py).
