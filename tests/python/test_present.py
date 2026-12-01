"""The present pass: the UI layer composited after scaling, and ScaleMode.UPSCALE."""

import numpy as np
import pytest

import pyvkgame as pv

pytestmark = pytest.mark.gui


@pytest.fixture
def window():
    win = pv.Window("pytest-present", 320, 180, decorated=False)
    yield win


def make_renderer(window, tmp_path, **kwargs):
    return pv.Renderer(window, vsync=False, validation=True, cache_dir=tmp_path / "cache",
                       **kwargs)


def frame(window, renderer, draw=None, capture=True):
    window.poll_events()
    assert renderer.begin_frame()
    if draw:
        draw()
    return renderer.end_frame(capture=capture)


def test_ui_layer(window, tmp_path):
    r = make_renderer(window, tmp_path, logical_size=(160, 90), scale_mode=pv.ScaleMode.INTEGER,
                      scale_filter=pv.Filter.NEAREST)
    try:
        r.clear_color = (0, 0, 0, 1)
        ui = r.create_render_target(160, 90)
        assert r.ui_layer is None
        r.set_ui_layer(ui)
        assert r.ui_layer is not None

        def draw():
            r.draw_rect(0, 0, 40, 90, (1, 0, 0, 1))
            r.set_target(ui)
            r.clear((0, 0, 0, 0))
            r.draw_rect(120, 0, 40, 90, (0, 1, 0, 1))
            r.draw_rect(60, 0, 20, 90, (0, 0, 1, 0.5))
            r.set_target(None)

        cap = frame(window, r, draw)
        assert tuple(cap[90, 20]) == (255, 0, 0, 255)  # canvas
        assert tuple(cap[90, 300]) == (0, 255, 0, 255)  # UI layer, opaque
        assert tuple(cap[90, 200]) == (0, 0, 0, 255)  # UI layer, transparent
        half = cap[90, 140]
        assert half[2] > 100 and half[0] == 0  # UI layer, half transparent blue over black

        def clear_ui():
            r.set_target(ui)
            r.clear((0, 0, 0, 0))
            r.set_target(None)

        cap = frame(window, r, clear_ui)
        assert tuple(cap[90, 300]) == (0, 0, 0, 255)
        r.set_ui_layer(None)
        assert r.ui_layer is None
        frame(window, r, capture=False)
        ui.release()
        r.set_ui_layer(r.create_render_target(160, 90))
        frame(window, r, capture=False)  # never drawn into: still a valid image to sample
        errors = r.validation_errors
    finally:
        r.close()
    assert errors == 0


def test_ui_layer_rejects_plain_textures(window, tmp_path):
    r = make_renderer(window, tmp_path)
    try:
        with pytest.raises(pv.PyVkGameError):
            r.set_ui_layer(r.create_texture(np.zeros((4, 4, 4), np.uint8)))
    finally:
        r.close()


@pytest.fixture
def big_window():
    win = pv.Window("pytest-upscale", 640, 360, decorated=False, resizable=False)
    yield win


def edge_capture(window, tmp_path, mode, filt=pv.Filter.LINEAR):
    r = make_renderer(window, tmp_path, logical_size=(160, 90), scale_mode=mode, scale_filter=filt)
    try:
        def draw():
            r.draw_rect(0, 0, 81, 90, (64 / 255, 64 / 255, 64 / 255, 1))  # sRGB values
            r.draw_rect(81, 0, 79, 90, (192 / 255, 192 / 255, 192 / 255, 1))
            r.draw_rect(20, 30, 30, 1, (1, 1, 1, 1))  # a thin line
        cap = frame(window, r, draw)
        errors = r.validation_errors
    finally:
        r.close()
    assert errors == 0
    return cap[..., 0].astype(int)


def test_upscale_mode(big_window, tmp_path):
    assert pv.ScaleMode.UPSCALE != pv.ScaleMode.FIT
    up = edge_capture(big_window, tmp_path, pv.ScaleMode.UPSCALE)
    near = edge_capture(big_window, tmp_path, pv.ScaleMode.FIT, pv.Filter.NEAREST)
    lin = edge_capture(big_window, tmp_path, pv.ScaleMode.FIT, pv.Filter.LINEAR)
    row = 300  # far from the thin line
    # no halo: the edge stays between its two levels
    assert up[row].min() >= near[row].min() - 1 and up[row].max() <= near[row].max() + 1
    # sharper than bilinear across the edge, but not a plain copy of the nearest image
    def soft(img):
        return int(np.sum((img[row] > 70) & (img[row] < 186)))
    assert soft(up) < soft(lin)
    assert not np.array_equal(up, near)
