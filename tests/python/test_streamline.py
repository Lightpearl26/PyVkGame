"""NVIDIA Streamline (Reflex + DLSS): API shape everywhere, real features only on RTX + SDK."""

import numpy as np
import pytest

import pyvkgame as pv
from pyvkgame import DlssQuality, ReflexMode, ScaleMode, streamline

# ---------------------------------------------------------------- no GPU needed


def test_module_reports_what_it_finds():
    info = streamline.info()
    assert set(info) >= {
        "compiled",
        "sdk_version",
        "runtime_dir",
        "files",
        "core",
        "reflex",
        "dlss",
    }
    assert set(info["files"]) == {
        "sl.interposer.dll",
        "sl.common.dll",
        "sl.reflex.dll",
        "sl.pcl.dll",
        "sl.dlss.dll",
        "nvngx_dlss.dll",
    }
    assert isinstance(streamline.available, bool)
    assert streamline.is_available() == (info["compiled"] and info["core"])
    if not info["compiled"]:
        assert not streamline.available and info["sdk_version"] == ""
    if info["dlss"] or info["reflex"]:
        assert info["core"]
    assert streamline.RUNTIME_DIR.name == "streamline_runtime"


def test_enums_and_dlss_helpers():
    assert ScaleMode.DLSS != ScaleMode.FIT
    assert {m.name for m in ReflexMode} == {"OFF", "LOW_LATENCY", "BOOST"}
    assert streamline.dlss_scale_factor(DlssQuality.QUALITY) == 1.5
    assert streamline.dlss_scale_factor(DlssQuality.DLAA) == 1.0
    assert streamline.dlss_quality_for_ratio(2.0) == DlssQuality.PERFORMANCE
    assert streamline.dlss_quality_for_ratio(1.0) == DlssQuality.DLAA
    assert streamline.dlss_quality_for_ratio(1920 / 1280) == DlssQuality.QUALITY


def test_app_has_streamline_options():
    assert pv.App.streamline is False
    assert pv.App.reflex_mode == ReflexMode.OFF


def test_runtime_dir_env_override(tmp_path, monkeypatch):
    for name in ("sl.interposer.dll", "sl.common.dll", "sl.reflex.dll", "sl.pcl.dll"):
        (tmp_path / name).write_bytes(b"stub")
    monkeypatch.setenv("PYVKGAME_STREAMLINE_DIR", str(tmp_path))
    info = streamline.info()
    assert info["runtime_dir"].replace("\\", "/") == str(tmp_path).replace("\\", "/")
    assert info["core"] and info["reflex"] and not info["dlss"]


# ---------------------------------------------------------------- with a window

gui = pytest.mark.gui


def frames(window, renderer, count, draw=None):
    shot = None
    for i in range(count):
        renderer.begin_simulation()
        window.poll_events()
        if renderer.begin_frame():
            if draw:
                draw(renderer, i)
            shot = renderer.end_frame(capture=(i == count - 1))
    return shot


def scene(r, i):
    r.camera = pv.Camera(x=float(i), y=0.0)
    for gx in range(0, 480, 20):
        for gy in range(0, 180, 20):
            c = 0.8 if (gx // 20 + gy // 20) % 2 else 0.2
            r.draw_rect(gx, gy, 18, 18, (c, 0.3, 1.0 - c))


@gui
def test_without_streamline_everything_is_a_noop(window, renderer):
    assert not renderer.streamline_active
    assert not renderer.reflex_available and not renderer.dlss_available
    assert "streamline=True" in renderer.streamline_error or renderer.streamline_error
    renderer.begin_simulation()
    renderer.begin_simulation()  # idempotent until the frame is presented
    renderer.reflex_mode = ReflexMode.BOOST
    assert renderer.reflex_mode == ReflexMode.BOOST
    renderer.reflex_frame_limit_us = 16_000
    assert renderer.reflex_frame_limit_us == 16_000
    assert renderer.latency_report()["available"] is False
    assert frames(window, renderer, 3) is not None
    assert renderer.dlss_render_size(DlssQuality.PERFORMANCE)[0] >= 1
    renderer.dlss_reset()
    renderer.close()
    with pytest.raises(pv.PyVkGameError):
        renderer.begin_simulation()
    assert not renderer.streamline_active


@gui
def test_begin_simulation_inside_a_frame_raises(window, renderer):
    assert renderer.begin_frame()
    with pytest.raises(pv.PyVkGameError):
        renderer.begin_simulation()
    renderer.end_frame()


@gui
def test_dlss_mode_falls_back_to_fit(window):
    """Without DLSS, ScaleMode.DLSS draws exactly like ScaleMode.FIT."""
    shots = {}
    for mode in (ScaleMode.FIT, ScaleMode.DLSS):
        with pv.Renderer(
            window, vsync=False, validation=True, logical_size=(160, 90), scale_mode=mode
        ) as r:
            shots[mode] = frames(window, r, 3, scene)
            assert not r.dlss_active
            assert r.dlss_quality is None
            assert r.dlss_status
            assert r.validation_errors == 0
    assert np.array_equal(shots[ScaleMode.FIT], shots[ScaleMode.DLSS])


@gui
def test_motion_camera_property(renderer):
    assert renderer.motion_camera is None
    renderer.motion_camera = pv.Camera(x=3.0, y=4.0)
    assert renderer.motion_camera == pv.Camera(x=3.0, y=4.0)
    renderer.motion_camera = None
    assert renderer.motion_camera is None


# ---------------------------------------------------------------- RTX + Streamline SDK


@pytest.fixture
def sl_window():
    win = pv.Window("pytest streamline", 640, 360, resizable=False)
    yield win
    del win


def streamline_renderer(window, **options):
    if not streamline.is_available():
        pytest.skip("Streamline runtime not available (build with PYVKGAME_STREAMLINE_SDK)")
    return pv.Renderer(window, vsync=False, validation=True, streamline=True, **options)


@gui
def test_reflex_low_latency(sl_window):
    r = streamline_renderer(sl_window, reflex_mode=ReflexMode.LOW_LATENCY)
    try:
        assert r.streamline_active
        if not r.reflex_available:
            pytest.skip(f"Reflex unavailable: {r.streamline_error}")
        assert r.reflex_low_latency_available
        frames(sl_window, r, 40, scene)
        report = r.latency_report()
        assert report["available"]
        assert report["frame_id"] > 0
        assert report["total_ms"] > 0.0
        r.reflex_mode = ReflexMode.BOOST
        frames(sl_window, r, 5)
        assert r.validation_errors == 0
    finally:
        r.close()


@gui
def test_dlss_upscales_the_canvas(sl_window):
    shots = {}
    for mode in (ScaleMode.FIT, ScaleMode.DLSS):
        r = streamline_renderer(sl_window, logical_size=(320, 180), scale_mode=mode)
        try:
            if not r.dlss_available:
                pytest.skip(f"DLSS unavailable: {r.streamline_error}")
            shots[mode] = frames(sl_window, r, 30, scene)
            if mode == ScaleMode.DLSS:
                assert r.dlss_active, r.dlss_status
                assert r.dlss_status == ""
                assert r.dlss_quality == DlssQuality.PERFORMANCE  # 320×180 → 640×360
                w, h = r.dlss_render_size(DlssQuality.PERFORMANCE)
                assert (w, h) == (320, 180)
                assert r.frame_stats["dispatches"] >= 1  # motion vectors
            assert r.validation_errors == 0
        finally:
            r.close()
    dlss, fit = shots[ScaleMode.DLSS].astype(int), shots[ScaleMode.FIT].astype(int)
    assert dlss.shape == fit.shape == (360, 640, 4)
    assert dlss[..., :3].mean() > 20  # not black
    assert np.abs(dlss - fit)[..., :3].mean() < 12  # same picture, upscaled differently


@gui
def test_dlss_follows_window_size_changes(sl_window):
    r = streamline_renderer(sl_window, logical_size=(320, 180), scale_mode=ScaleMode.DLSS)
    try:
        if not r.dlss_available:
            pytest.skip(f"DLSS unavailable: {r.streamline_error}")
        frames(sl_window, r, 5, scene)
        assert r.dlss_quality == DlssQuality.PERFORMANCE
        r.logical_size = (427, 240)  # 640/427 ≈ 1.5
        frames(sl_window, r, 5, scene)
        assert r.dlss_active, r.dlss_status
        assert r.dlss_quality == DlssQuality.QUALITY
        r.logical_size = (640, 360)  # same size as the window: anti-aliasing only
        frames(sl_window, r, 5, scene)
        assert r.dlss_active, r.dlss_status
        assert r.dlss_quality == DlssQuality.DLAA
        r.logical_size = (1280, 720)  # larger than the window: DLSS can't downscale
        frames(sl_window, r, 3, scene)
        assert not r.dlss_active and "smaller" in r.dlss_status
        assert r.validation_errors == 0
    finally:
        r.close()


@gui
def test_motion_view_proj_properties(renderer):
    assert renderer.motion_view_proj is None
    assert renderer.motion_depth is None
    m = np.arange(16, dtype=np.float32).reshape(4, 4)
    renderer.motion_view_proj = m
    np.testing.assert_array_equal(renderer.motion_view_proj, m)
    renderer.motion_view_proj = m.flatten().tolist()  # a flat sequence, row-major
    np.testing.assert_array_equal(renderer.motion_view_proj, m)
    with pytest.raises(ValueError):
        renderer.motion_view_proj = np.zeros((3, 4))
    depth = renderer.create_depth_target(32, 32)
    renderer.motion_depth = depth
    assert renderer.motion_depth is depth
    with pytest.raises(pv.PyVkGameError):
        renderer.motion_depth = renderer.create_render_target(32, 32)
    renderer.motion_view_proj = None
    renderer.motion_depth = None
    assert renderer.motion_view_proj is None and renderer.motion_depth is None
    assert renderer.dlss_motion_source == "camera"


def perspective(t):
    """A camera looking down at a ground plane, sliding east: clip = M @ (x, y, z, 1)."""
    f, near, far = 1.0 / np.tan(np.radians(30) / 2), 1.0, 2000.0
    proj = np.array([[f / (16 / 9), 0, 0, 0], [0, f, 0, 0],
                     [0, 0, far / (far - near), -far * near / (far - near)], [0, 0, 1, 0]])
    eye = np.array([160.0 + t, 400.0, 300.0])
    fwd = np.array([0.0, -0.6, -0.8])
    right = np.array([1.0, 0.0, 0.0])
    down = np.cross(right, fwd)
    view = np.identity(4)
    view[0, :3], view[1, :3], view[2, :3] = right, down, fwd
    view[:3, 3] = -view[:3, :3] @ eye
    return (proj @ view).astype(np.float32)


@gui
def test_dlss_with_a_3d_view_proj(sl_window):
    r = streamline_renderer(sl_window, logical_size=(320, 180), scale_mode=ScaleMode.DLSS)
    try:
        if not r.dlss_available:
            pytest.skip(f"DLSS unavailable: {r.streamline_error}")
        depth = r.create_depth_target(320, 180)

        def draw(rr, i):
            rr.set_target(None, depth=depth, clear_depth=0.5)
            scene(rr, i)
            rr.set_target(None)
            rr.motion_view_proj = perspective(float(i))
            rr.motion_depth = depth

        frames(sl_window, r, 30, draw)
        assert r.dlss_active, r.dlss_status
        assert r.dlss_motion_source == "view_proj"
        small = r.create_depth_target(64, 64)

        def wrong_size(rr, i):
            scene(rr, i)
            rr.motion_view_proj = perspective(float(i))
            rr.motion_depth = small

        frames(sl_window, r, 3, wrong_size)
        assert r.dlss_active
        assert r.dlss_motion_source == "camera"
        assert r.validation_errors == 0
    finally:
        r.close()


@gui
def test_motion_sprites_properties(renderer):
    assert renderer.motion_sprites is None
    buf = renderer.create_buffer(8 * 4 * 4, memory=pv.BufferMemory.DYNAMIC)
    renderer.set_motion_sprites(buf, 4)
    assert renderer.motion_sprites == (buf, 4)
    with pytest.raises(ValueError):
        renderer.set_motion_sprites(buf, 5)  # 5 records do not fit in 128 bytes
    renderer.set_motion_sprites(None, 0)
    assert renderer.motion_sprites is None


@gui
def test_dlss_with_moving_sprites(sl_window):
    r = streamline_renderer(sl_window, logical_size=(320, 180), scale_mode=ScaleMode.DLSS)
    try:
        if not r.dlss_available:
            pytest.skip(f"DLSS unavailable: {r.streamline_error}")
        depth = r.create_depth_target(320, 180)
        sprites = r.create_buffer(8 * 4, memory=pv.BufferMemory.DYNAMIC)

        def draw(rr, i):
            rr.set_target(None, depth=depth, clear_depth=0.5)
            scene(rr, 0)
            rr.set_target(None)
            sprites.write(np.array([100 + i, 60, 132 + i, 124, 0.6, 0, -1.0, 0.0], np.float32).tobytes())
            rr.set_motion_sprites(sprites, 1)
            rr.motion_view_proj = perspective(0.0)
            rr.motion_depth = depth

        frames(sl_window, r, 30, draw)
        assert r.dlss_active, r.dlss_status
        assert r.dlss_motion_source == "view_proj"
        assert r.validation_errors == 0
    finally:
        r.close()
