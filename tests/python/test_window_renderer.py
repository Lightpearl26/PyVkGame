import pytest

import pyvkgame
from pyvkgame import PyVkGameError, WindowMode

from .conftest import render

pytestmark = pytest.mark.gui


def test_window_properties(window):
    assert window.framebuffer_size == (320, 180)
    assert window.mode == WindowMode.WINDOWED
    assert not window.should_close
    window.title = "renamed"
    assert window.title == "renamed"
    window.close()
    assert window.should_close


def test_renders_frames_without_validation_errors(window, renderer):
    assert renderer.validation_enabled
    assert render(window, renderer, 30) == 30
    assert renderer.frame_count == 30
    assert renderer.swapchain_size == (320, 180)
    assert renderer.validation_errors == 0


def test_clear_color(renderer):
    renderer.clear_color = (1.0, 0.5, 0.25)
    assert renderer.clear_color == pytest.approx((1.0, 0.5, 0.25, 1.0))
    with pytest.raises(ValueError):
        renderer.clear_color = (1.0, 0.5)


def test_vsync_toggle_rebuilds_swapchain(window, renderer):
    render(window, renderer, 2)
    before = renderer.swapchain_rebuilds
    renderer.vsync = True
    render(window, renderer, 2)
    assert renderer.present_mode == "fifo"
    assert renderer.swapchain_rebuilds == before + 1
    assert renderer.validation_errors == 0


def test_mode_switch_resizes_swapchain(window, renderer):
    window.mode = WindowMode.BORDERLESS
    render(window, renderer, 5)
    assert renderer.swapchain_size == window.framebuffer_size
    window.mode = WindowMode.WINDOWED
    render(window, renderer, 5)
    assert renderer.swapchain_size == window.framebuffer_size
    assert renderer.validation_errors == 0


def test_frame_misuse_raises(window, renderer):
    window.poll_events()
    with pytest.raises(PyVkGameError):
        renderer.end_frame()
    assert renderer.begin_frame()
    with pytest.raises(PyVkGameError):
        renderer.begin_frame()
    renderer.end_frame()


def test_close_is_idempotent_and_final(window, renderer):
    renderer.close()
    renderer.close()
    with pytest.raises(PyVkGameError):
        renderer.begin_frame()


def test_only_one_renderer_at_a_time(window, renderer):
    with pytest.raises(PyVkGameError):
        pyvkgame.Renderer(window, validation=False)


def test_context_manager_closes(window):
    with pyvkgame.Renderer(window, vsync=False) as r:
        render(window, r, 3)
    # The slot is free again once the first renderer is closed.
    with pyvkgame.Renderer(window, vsync=False) as r2:
        assert render(window, r2, 1) == 1


def test_unknown_device_is_reported(window):
    with pytest.raises(PyVkGameError, match="no-such-gpu"):
        pyvkgame.Renderer(window, device="no-such-gpu")
