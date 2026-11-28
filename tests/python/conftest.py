import os

import pytest

import pyvkgame

GUI_ENV = "PYVKGAME_GUI_TESTS"


def _has_device() -> bool:
    result = pyvkgame.probe_vulkan()
    return result.loader_available and any(d.meets_baseline() for d in result.devices)


def pytest_collection_modifyitems(config, items):
    """Tests marked `gui` open windows: run them only when explicitly enabled.

    Use tools/test_gui.sh (Linux: runs inside Xvfb so the desktop session is never
    touched) or set PYVKGAME_GUI_TESTS=1 yourself.
    """
    reason = None
    if os.environ.get(GUI_ENV) != "1":
        reason = f"window tests disabled (set {GUI_ENV}=1 or use tools/test_gui.sh)"
    elif not _has_device():
        reason = "no Vulkan device meets the baseline"
    if reason:
        skip = pytest.mark.skip(reason=reason)
        for item in items:
            if "gui" in item.keywords:
                item.add_marker(skip)


@pytest.fixture
def window():
    win = pyvkgame.Window("pytest", 320, 180)
    yield win
    del win


@pytest.fixture
def renderer(window):
    r = pyvkgame.Renderer(window, vsync=False, validation=True)
    yield r
    r.close()


def render(window, renderer, frames: int) -> int:
    drawn = 0
    for _ in range(frames):
        window.poll_events()
        if renderer.begin_frame():
            renderer.end_frame()
            drawn += 1
    return drawn
