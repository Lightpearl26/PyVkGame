import pytest

import pyvkgame as pv
from pyvkgame import ActionMap, EventType, GamepadAxis, GamepadButton, MouseButton, Stick, keys

pytestmark = pytest.mark.gui


@pytest.fixture
def window():
    return pv.Window("pytest-input", 64, 64, decorated=False)


IGNORED = {EventType.FOCUS, EventType.RESIZE, EventType.MOUSE_MOVE}  # sent by the X server


GAMEPAD_EVENTS = {EventType.GAMEPAD_CONNECTED, EventType.GAMEPAD_DISCONNECTED}


def event_types(window):
    # A real controller plugged into the test machine sends its own connect event: skip it.
    real = {p.index for p in window.gamepads if not p.virtual}
    return [
        e.type
        for e in window.events
        if e.type not in IGNORED and not (e.type in GAMEPAD_EVENTS and e.gamepad in real)
    ]


def step(window, actions=None, dt=1 / 60):
    window.poll_events()
    if actions is not None:
        actions.end_step()
        actions.update(dt)


# ---------------------------------------------------------------- keyboard and mouse


def test_key_edges(window):
    window.inject_key(keys.A)
    window.poll_events()
    kb = window.keyboard
    assert kb.down(keys.A) and kb.pressed(keys.A) and not kb.released(keys.A)
    window.poll_events()
    assert kb.down(keys.A) and not kb.pressed(keys.A)
    window.inject_key(keys.A, repeat=True)
    window.poll_events()
    assert kb.repeated(keys.A) and not kb.pressed(keys.A)
    window.inject_key(keys.A, down=False)
    window.poll_events()
    assert kb.released(keys.A) and not kb.down(keys.A)
    assert window.is_key_down(keys.A) is False


def test_tap_inside_one_frame_and_mods(window):
    window.inject_key(keys.SPACE, mods=pv.MOD_SHIFT)
    window.inject_key(keys.SPACE, down=False, mods=pv.MOD_SHIFT)
    window.poll_events()
    kb = window.keyboard
    assert kb.pressed(keys.SPACE) and kb.released(keys.SPACE) and not kb.down(keys.SPACE)
    assert kb.mods & pv.MOD_SHIFT
    assert event_types(window) == [EventType.KEY_DOWN, EventType.KEY_UP]


def test_text_input_unicode(window):
    window.inject_text("Élise ")
    window.inject_text("été")
    window.poll_events()
    assert window.keyboard.text == "Élise été"
    texts = [e for e in window.events if e.type == EventType.TEXT]
    assert texts[0].text == "Élise "
    window.poll_events()
    assert window.keyboard.text == ""


def test_focus_loss_releases_keys(window):
    window.inject_key(keys.W)
    window.inject_mouse_button(MouseButton.LEFT)
    window.poll_events()
    window.inject_focus(False)
    window.poll_events()
    assert not window.keyboard.down(keys.W) and window.keyboard.released(keys.W)
    assert not window.mouse.down(MouseButton.LEFT)


def test_mouse(window):
    window.inject_mouse_move(10, 10)
    window.poll_events()
    window.inject_mouse_move(15, 30)
    window.inject_mouse_button(MouseButton.RIGHT)
    window.inject_scroll(0, -2)
    window.poll_events()
    m = window.mouse
    assert m.position == (15, 30) and m.delta == (5, 20)
    assert m.pressed(MouseButton.RIGHT) and m.down(1)
    assert m.scroll == (0, -2)
    window.poll_events()
    assert m.delta == (0, 0) and m.scroll == (0, 0) and m.down(MouseButton.RIGHT)


def test_event_repr_and_injection_limits(window):
    window.inject_key(keys.ENTER)
    window.poll_events()
    assert any("key_down" in repr(e) for e in window.events)
    assert window.cursor_mode == pv.CursorMode.NORMAL
    window.cursor_mode = pv.CursorMode.HIDDEN
    assert window.cursor_mode == pv.CursorMode.HIDDEN


def test_key_name(window):
    assert pv.key_name(keys.A) in ("a", "q")  # depends on the keyboard layout
    assert pv.key_name(keys.ESCAPE) == ""


def test_close_and_cancel(window):
    window.close()
    assert window.should_close
    window.cancel_close()
    assert not window.should_close


# ---------------------------------------------------------------- gamepads


def test_virtual_gamepad(window):
    assert [p for p in window.gamepads if p.virtual] == []
    window.set_virtual_gamepad(2, buttons=[GamepadButton.A], axes=[0.1, 0.0, 1.0, 0.0, 1.0, 0.0])
    window.poll_events()
    assert event_types(window) == [EventType.GAMEPAD_CONNECTED]
    pad = window.gamepad(2)
    assert pad.connected and pad.virtual and pad.name == "Virtual gamepad"
    assert pad.pressed(GamepadButton.A) and pad.down(GamepadButton.A)
    assert pad.axis(GamepadAxis.LEFT_X) == 0.0  # inside the dead zone
    assert pad.right_stick == pytest.approx((1.0, 0.0))
    assert pad.axis(GamepadAxis.LEFT_TRIGGER) == pytest.approx(1.0)
    assert pad.axis(GamepadAxis.RIGHT_TRIGGER) == pytest.approx(0.0)
    assert [p.index for p in window.gamepads if p.virtual] == [2]
    window.poll_events()
    assert not pad.pressed(GamepadButton.A)
    window.clear_virtual_gamepad(2)
    window.poll_events()
    assert event_types(window) == [EventType.GAMEPAD_DISCONNECTED]
    assert not pad.connected
    with pytest.raises(IndexError):
        window.gamepad(16)


# ---------------------------------------------------------------- ActionMap


def test_action_edges_are_latched_until_end_step(window):
    actions = ActionMap(window).bind("confirm", keys.ENTER, GamepadButton.A)
    window.inject_key(keys.ENTER)
    step(window, actions)
    assert actions.pressed("confirm") and actions.held("confirm")
    # A frame with no game update: the edge must survive until end_step().
    window.poll_events()
    actions.update(1 / 60)
    assert actions.pressed("confirm")
    actions.end_step()
    assert not actions.pressed("confirm") and actions.held("confirm")
    window.inject_key(keys.ENTER, down=False)
    step(window, actions)
    assert actions.released("confirm") and not actions.held("confirm")


def test_action_tap_within_a_frame(window):
    actions = ActionMap(window).bind("jump", keys.SPACE)
    window.inject_key(keys.SPACE)
    window.inject_key(keys.SPACE, down=False)
    step(window, actions)
    assert actions.pressed("jump") and actions.released("jump") and not actions.held("jump")


def test_menu_repeat(window):
    actions = ActionMap(window, repeat_delay=0.3, repeat_interval=0.1).bind("down", keys.DOWN)
    window.inject_key(keys.DOWN)
    fired = []
    for i in range(60):  # one second at 60 Hz
        step(window, actions, dt=1 / 60)
        if actions.repeated("down"):
            fired.append(i)
    assert fired[0] == 0  # immediately on press
    assert fired[1] >= 17  # then waits ~0.3 s
    assert 6 <= len(fired) <= 9  # then every ~0.1 s
    assert actions.hold_time("down") == pytest.approx(59 / 60, abs=0.02)


def test_sticks_and_vectors(window):
    actions = (
        ActionMap(window)
        .bind("left", keys.LEFT, Stick(GamepadAxis.LEFT_X, -1))
        .bind("right", keys.RIGHT, Stick(GamepadAxis.LEFT_X, 1))
        .bind("up", keys.UP)
        .bind("down", keys.DOWN)
    )
    window.set_virtual_gamepad(0, axes=[-0.4, 0.0])
    step(window, actions)
    assert 0 < actions.value("left") < 0.5 and not actions.held("left")  # below the threshold
    window.set_virtual_gamepad(0, axes=[-1.0, 0.0])
    step(window, actions)
    assert actions.held("left") and actions.pressed("left")
    assert actions.last_device == "gamepad"
    assert actions.axis("left", "right") == pytest.approx(-1.0)
    window.clear_virtual_gamepad(0)
    window.inject_key(keys.RIGHT)
    window.inject_key(keys.DOWN)
    step(window, actions)
    x, y = actions.vector("left", "right", "up", "down")
    assert x == pytest.approx(0.7071, abs=1e-3) and y == pytest.approx(0.7071, abs=1e-3)
    assert actions.last_device == "keyboard"


def test_mouse_binding_and_errors(window):
    actions = ActionMap(window).bind("shoot", MouseButton.LEFT)
    window.inject_mouse_button(MouseButton.LEFT)
    step(window, actions)
    assert actions.pressed("shoot")
    with pytest.raises(KeyError, match="unknown action"):
        actions.pressed("nope")
    with pytest.raises(TypeError):
        actions.bind("bad", "space")


def test_serialisation_roundtrip(window):
    actions = pv.default_actions(window)
    actions.bind("shoot", MouseButton.RIGHT, pv.Pad(GamepadButton.X, gamepad=1))
    data = actions.to_dict()
    assert {"key": "ENTER"} in data["confirm"] and {"pad": "A"} in data["confirm"]
    assert {"stick": "LEFT_Y", "direction": -1} in data["up"]
    clone = ActionMap.from_dict(window, data)
    assert clone.to_dict() == data
    clone.unbind("confirm", keys.ENTER)
    assert pv.Key(keys.ENTER) not in clone.bindings("confirm")


# ---------------------------------------------------------------- App


class FakeClock:
    def __init__(self, dt):
        self.t, self.dt = 0.0, dt

    def __call__(self):
        self.t += self.dt
        return self.t


class Counter(pv.App):
    size = (64, 64)
    decorated = False  # Windows widens small decorated windows
    vsync = False

    def setup(self):
        self.updates = 0
        self.renders = 0
        self.alphas = []
        self.confirms = 0
        self.events = []

    def update(self, dt):
        assert dt == pytest.approx(1 / 60)
        self.updates += 1
        if self.actions.pressed("confirm"):
            self.confirms += 1

    def render(self, alpha):
        self.renders += 1
        self.alphas.append(alpha)
        self.renderer.draw_rect(0, 0, 8, 8, (1, 0, 0))

    def on_event(self, event):
        self.events.append(event.type)


def test_app_fixed_timestep_at_30_fps():
    app = Counter()
    app.window.inject_key(keys.ENTER)
    app.run(frames=30, clock=FakeClock(1 / 30))  # rendering at 30 Hz, updating at 60 Hz
    assert app.renders == 30
    assert app.updates == pytest.approx(60, abs=2)
    assert app.confirms == 1  # the press is seen by exactly one update
    assert app.time == pytest.approx(app.updates / 60)
    assert all(0.0 <= a < 1.0 for a in app.alphas)
    assert EventType.KEY_DOWN in app.events
    assert app.renderer.closed  # run() closes the renderer


def test_app_high_refresh_sees_taps_without_updates():
    app = Counter()
    app.window.inject_key(keys.ENTER)
    app.window.inject_key(keys.ENTER, down=False)
    app.run(frames=8, clock=FakeClock(1 / 240))  # 4 frames per update
    assert app.updates == 2
    assert app.confirms == 1  # the tap happened in a frame without an update: still seen once


def test_app_drops_backlog_when_too_slow():
    app = Counter(max_steps=3)
    app.run(frames=5, clock=FakeClock(0.2))
    assert app.updates == 15  # 3 per frame, not 12 per frame


def test_app_close_handling():
    class Stubborn(Counter):
        def on_close(self):
            self.asked = getattr(self, "asked", 0) + 1
            return self.asked > 1  # refuse once

    app = Stubborn()
    app.window.close()
    app.run(frames=100, clock=FakeClock(1 / 60))
    assert app.asked == 1 and app.renders == 100
    app2 = Stubborn()
    app2.asked = 1
    app2.window.close()
    app2.run(frames=100, clock=FakeClock(1 / 60))
    assert app2.renders == 0


def test_app_variable_timestep_and_options():
    class Variable(Counter):
        fixed_dt = None

        def update(self, dt):
            self.updates += 1
            self.last_dt = dt

    app = Variable(logical_size=(32, 32), clear_color=(0, 0, 1))
    assert app.renderer.logical_size == (32, 32)
    app.run(frames=3, clock=FakeClock(0.01))
    assert app.updates == 3 and app.last_dt == pytest.approx(0.01)
    with pytest.raises(TypeError, match="unknown App option"):
        Counter(not_an_option=1)


def test_app_mouse_position_is_logical():
    class Probe(Counter):
        def render(self, alpha):
            self.seen = self.mouse_position

    app = Probe(logical_size=(32, 32))
    app.window.inject_mouse_move(32, 32)
    app.run(frames=1, clock=FakeClock(1 / 60))
    assert app.seen == pytest.approx((16, 16))
    with pytest.raises(pv.PyVkGameError, match="closed"):
        _ = app.mouse_position


def test_app_exception_still_closes_renderer():
    class Broken(Counter):
        def update(self, dt):
            raise RuntimeError("boom")

    app = Broken()
    with pytest.raises(RuntimeError, match="boom"):
        app.run(frames=10, clock=FakeClock(1 / 60))
    assert app.renderer.closed
