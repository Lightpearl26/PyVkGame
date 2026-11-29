import math
import sys
from pathlib import Path

import numpy as np
import pytest

import pyvkgame as pv
from pyvkgame import Atlas, Camera, PyVkGameError, ScaleMode, TextAlign

pytestmark = pytest.mark.gui

FONT_CANDIDATES = [
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
    "/usr/share/fonts/TTF/DejaVuSans.ttf",
    "C:/Windows/Fonts/arial.ttf",
    "/System/Library/Fonts/Supplemental/Arial.ttf",
]
FONT = next((p for p in FONT_CANDIDATES if Path(p).exists()), None)
needs_font = pytest.mark.skipif(FONT is None, reason="no TrueType font found on this system")

RED, GREEN, BLUE, WHITE = (255, 0, 0, 255), (0, 255, 0, 255), (0, 0, 255, 255), (255, 255, 255, 255)


@pytest.fixture
def window():
    return pv.Window("pytest-2d", 64, 64, decorated=False)


@pytest.fixture
def renderer(window):
    r = pv.Renderer(window, vsync=False, validation=True, cache_dir="")
    r.clear_color = (0, 0, 0)
    yield r
    errors = r.validation_errors
    r.close()  # close first so a failure here cannot leak into the next test
    assert errors == 0


def capture(window, renderer, draw):
    window.poll_events()
    assert renderer.begin_frame()
    draw()
    return renderer.end_frame(capture=True)


def quad_texture(renderer):
    """4x4 texture: red | green on top, blue | white at the bottom."""
    img = np.zeros((4, 4, 4), np.uint8)
    img[:2, :2], img[:2, 2:], img[2:, :2], img[2:, 2:] = RED, GREEN, BLUE, WHITE
    return renderer.create_texture(img)


def px(cap, x, y):
    return tuple(int(v) for v in cap[y, x])


# ---------------------------------------------------------------- logical size and scaling


def test_native_logical_size_follows_window(renderer):
    assert renderer.logical_size == (64, 64)
    assert not renderer.fixed_logical_size
    assert renderer.viewport == (0, 0, 64, 64)


def test_fit_letterboxes_and_scales(window):
    with pv.Renderer(window, vsync=False, cache_dir="", logical_size=(32, 16)) as r:
        assert r.viewport == (0, 16, 64, 32)  # x2, bars top and bottom
        r.letterbox_color = (0, 0, 1)
        r.clear_color = (1, 0, 0)
        cap = capture(window, r, lambda: None)
        assert px(cap, 32, 2) == BLUE  # letterbox bar
        assert px(cap, 32, 32) == RED  # canvas
        assert r.window_to_logical(32, 32) == pytest.approx((16, 8))


def test_integer_and_stretch_modes(window):
    with pv.Renderer(
        window, vsync=False, cache_dir="", logical_size=(24, 24), scale_mode=ScaleMode.INTEGER
    ) as r:
        assert r.viewport == (8, 8, 48, 48)  # 2.67 → 2
        r.scale_mode = ScaleMode.STRETCH
        r.logical_size = (32, 16)
        assert r.viewport == (0, 0, 64, 64)
        r.logical_size = None
        assert r.logical_size == (64, 64)


def test_nearest_scale_filter_keeps_hard_edges(window):
    with pv.Renderer(
        window, vsync=False, cache_dir="", logical_size=(2, 2), scale_filter=pv.Filter.NEAREST
    ) as r:

        def draw():
            r.draw_rect(0, 0, 1, 2, (255, 0, 0))
            r.draw_rect(1, 0, 1, 2, (0, 0, 255))

        cap = capture(window, r, draw)
        assert px(cap, 31, 10) == RED and px(cap, 32, 10) == BLUE


# ---------------------------------------------------------------- sprites


def test_sprite_src_rect_and_scaling(window, renderer):
    tex = quad_texture(renderer)

    def draw():
        renderer.draw_sprite(
            tex, 0, 0, 32, 32, src=(2, 0, 2, 2), filter=pv.Filter.NEAREST
        )  # green cell
        renderer.draw_sprite(tex, 32, 32, 32, 32, filter=pv.Filter.NEAREST)  # whole texture

    cap = capture(window, renderer, draw)
    assert px(cap, 16, 16) == GREEN
    assert px(cap, 40, 40) == RED and px(cap, 56, 40) == GREEN
    assert px(cap, 40, 56) == BLUE and px(cap, 56, 56) == WHITE


def test_flip_and_tint(window, renderer):
    tex = quad_texture(renderer)

    def draw():
        renderer.draw_sprite(tex, 0, 0, 64, 64, flip_x=True, flip_y=True, filter=pv.Filter.NEAREST)

    cap = capture(window, renderer, draw)
    assert px(cap, 8, 8) == WHITE and px(cap, 56, 56) == RED

    cap = capture(
        window,
        renderer,
        lambda: renderer.draw_sprite(pv.WHITE_TEXTURE, 0, 0, 64, 64, color="#00ff0080"),
    )
    assert px(cap, 30, 30)[1] == pytest.approx(
        188, abs=2
    )  # 50% green over black, blended in linear


def test_rotation_around_origin(window, renderer):
    # A 40x8 bar centred at (32, 32), rotated 90°: becomes vertical.
    def draw():
        renderer.draw_sprite(
            pv.WHITE_TEXTURE, 12, 28, 40, 8, rotation=math.pi / 2, origin=(0.5, 0.5)
        )

    cap = capture(window, renderer, draw)
    assert px(cap, 32, 16) == WHITE and px(cap, 32, 48) == WHITE
    assert px(cap, 16, 32)[:3] == (0, 0, 0)


def test_camera_scroll_and_zoom(window, renderer):
    def draw():
        renderer.camera = Camera(x=16, y=16)
        renderer.draw_rect(16, 16, 8, 8, (255, 0, 0))  # appears at (0, 0)
        renderer.camera = Camera(zoom=2.0)
        renderer.draw_rect(28, 28, 8, 8, (0, 0, 255))  # zoomed around the centre → (24..40)
        renderer.camera = None
        renderer.draw_rect(56, 56, 8, 8, (0, 255, 0))

    cap = capture(window, renderer, draw)
    assert px(cap, 4, 4) == RED
    assert px(cap, 25, 25) == BLUE and px(cap, 38, 38) == BLUE
    assert px(cap, 60, 60) == GREEN
    assert renderer.camera == Camera()


def test_consecutive_sprites_share_one_draw_call(window, renderer):
    tex = quad_texture(renderer)

    def draw():
        for i in range(50):
            renderer.draw_sprite(tex if i % 2 else pv.WHITE_TEXTURE, i, 0, 4, 4)

    capture(window, renderer, draw)
    stats = renderer.frame_stats
    assert stats["sprites"] == 50
    assert stats["draw_calls"] == 2  # one sprite run (two textures, bindless) + the window pass


def test_numpy_batch(window, renderer):
    sprites = pv.sprite_array(4, color=(0, 255, 0))
    sprites["pos"] = [(0, 0), (32, 0), (0, 32), (32, 32)]
    sprites["size"] = 32
    sprites["color"][3] = pv.pack_color((255, 0, 0))
    cap = capture(window, renderer, lambda: renderer.draw_sprites(sprites))
    assert px(cap, 16, 16) == GREEN and px(cap, 48, 48) == RED
    with pytest.raises(ValueError, match="64 bytes"):
        renderer.begin_frame()
        try:
            renderer.draw_sprites(b"x" * 10)
        finally:
            renderer.end_frame()


def test_atlas_grid_and_regions(window, renderer):
    tex = quad_texture(renderer)
    atlas = Atlas.grid(tex, 2, 2)
    assert len(atlas) == 4 and atlas.columns == 2
    assert atlas[1].rect == (2, 0, 2, 2)
    assert atlas.uvs([3])[0] == pytest.approx((0.5, 0.5, 1.0, 1.0))
    named = Atlas(tex, {"hero": (0, 2, 2, 2)})
    cap = capture(
        window,
        renderer,
        lambda: renderer.draw_sprite(named["hero"], 0, 0, 64, 64, filter=pv.Filter.NEAREST),
    )
    assert px(cap, 32, 32) == BLUE


# ---------------------------------------------------------------- shapes


def test_shapes(window, renderer):
    def draw():
        renderer.draw_rect(0, 0, 32, 32, (255, 0, 0), thickness=4)
        renderer.draw_circle(48, 48, 12, (0, 255, 0))
        renderer.draw_line(0, 60, 30, 60, (0, 0, 255), thickness=3)
        renderer.draw_circle(16, 48, 12, (255, 255, 255), thickness=3)

    cap = capture(window, renderer, draw)
    assert px(cap, 2, 16) == RED and px(cap, 16, 16)[:3] == (0, 0, 0)  # outline only
    assert px(cap, 48, 48) == GREEN and px(cap, 37, 37)[:3] == (0, 0, 0)  # disc, corner empty
    assert px(cap, 15, 60) == BLUE
    assert px(cap, 16, 37) == WHITE and px(cap, 16, 48)[:3] == (0, 0, 0)  # ring with a hole


# ---------------------------------------------------------------- render targets


def test_render_target_roundtrip(window, renderer):
    rt = renderer.create_render_target(16, 16)

    def draw():
        renderer.set_target(rt)
        renderer.clear((0, 0, 1))
        renderer.draw_rect(0, 0, 8, 16, (255, 0, 0))
        renderer.set_target(None)
        renderer.draw_sprite(rt, 0, 0, 64, 64, filter=pv.Filter.NEAREST)

    cap = capture(window, renderer, draw)
    assert px(cap, 8, 32) == RED and px(cap, 56, 32) == BLUE
    assert renderer.frame_stats["passes"] == 3  # target, canvas, window


def test_render_target_keeps_content_between_frames(window, renderer):
    rt = renderer.create_render_target(8, 8)
    capture(
        window,
        renderer,
        lambda: (renderer.set_target(rt), renderer.clear((0, 1, 0)), renderer.set_target(None)),
    )
    cap = capture(window, renderer, lambda: renderer.draw_sprite(rt, 0, 0, 64, 64))
    assert px(cap, 32, 32) == GREEN


def test_render_target_misuse(window, renderer):
    plain = quad_texture(renderer)
    rt = renderer.create_render_target(8, 8)
    window.poll_events()
    renderer.begin_frame()
    with pytest.raises(PyVkGameError, match="not a render target"):
        renderer.set_target(plain)
    renderer.set_target(rt)
    with pytest.raises(PyVkGameError, match="into itself"):
        renderer.draw_sprite(rt, 0, 0)
    renderer.set_target(None)
    renderer.end_frame()


def test_custom_pipeline_draws_into_render_target(window, renderer):
    shader = renderer.compile_shader(
        "#version 460\nlayout(location=0) in vec2 v_uv;\nlayout(location=0) out vec4 o;\n"
        "void main() { o = vec4(v_uv.x < 0.5 ? 1.0 : 0.0, 0.0, v_uv.x < 0.5 ? 0.0 : 1.0, 1.0); }",
        pv.ShaderStage.FRAGMENT,
        "split.frag",
    )
    pipe = renderer.create_pipeline(shader, blend=pv.BlendMode.NONE)
    rt = renderer.create_render_target(8, 8)

    def draw():
        renderer.set_target(rt)
        renderer.draw(pipe)
        renderer.set_target(None)
        renderer.draw_sprite(rt, 0, 0, 64, 64, filter=pv.Filter.NEAREST)

    cap = capture(window, renderer, draw)
    assert px(cap, 8, 32) == RED and px(cap, 56, 32) == BLUE


# ---------------------------------------------------------------- colours


def test_colour_formats(window, renderer):
    for color in [(1, 0, 0), (1.0, 0.0, 0.0, 1.0), (255, 0, 0), "#ff0000", "#FF0000FF"]:
        cap = capture(window, renderer, lambda c=color: renderer.draw_rect(0, 0, 64, 64, c))
        assert px(cap, 32, 32) == RED, color
    with pytest.raises(ValueError):
        pv.pack_color("#12345")


# ---------------------------------------------------------------- text


@needs_font
def test_text_measure_wrap_and_draw(window, renderer):
    font = renderer.load_font(FONT, 16)
    assert font.size == 16 and font.line_height >= 16
    assert "Sans" in font.family or font.family
    w, h = font.measure("Héritage")
    assert 40 < w < 120 and h == font.line_height
    lines = font.wrap("un deux trois quatre", 70)
    assert len(lines) >= 2 and " ".join(lines) == "un deux trois quatre"  # words never split
    assert all(font.measure(line)[0] <= 70 for line in lines)
    long_word = font.wrap("ab anticonstitutionnellement", 60)
    assert long_word[0] == "ab"  # the long word starts a new line before being split
    assert "".join(long_word[1:]) == "anticonstitutionnellement"
    w2, h2 = font.measure("un deux trois quatre", max_width=70)
    assert h2 > h

    def draw():
        size = renderer.draw_text(font, "Été", 2, 2, color=(1, 1, 1))
        assert size[0] > 10

    cap = capture(window, renderer, draw)
    assert cap[2:20, 2:40, 0].max() > 200  # some white glyph pixels
    assert font.glyph_count >= 3


@needs_font
def test_text_alignment(window, renderer):
    font = renderer.load_font(FONT, 14)

    def ink_columns(align):
        cap = capture(
            window,
            renderer,
            lambda: renderer.draw_text(font, "ab", 0, 0, max_width=64, align=align),
        )
        cols = np.nonzero(cap[:20, :, 0].max(axis=0) > 128)[0]
        return cols.min(), cols.max()

    left, center, right = (
        ink_columns(a) for a in (TextAlign.LEFT, TextAlign.CENTER, TextAlign.RIGHT)
    )
    assert left[0] < 4
    assert right[1] > 58
    assert left[0] < center[0] < right[0]


@needs_font
def test_font_atlas_grows_for_many_glyphs(renderer):
    font = renderer.load_font(FONT, 64)
    before = font.atlas_size
    font.preload("".join(chr(c) for c in range(0x20, 0x250)))  # Latin + extensions
    assert font.atlas_size[0] > before[0]
    assert font.glyph_count > 300


def test_font_errors(renderer, tmp_path):
    bad = tmp_path / "bad.ttf"
    bad.write_bytes(b"not a font")
    with pytest.raises(PyVkGameError, match="font"):
        renderer.load_font(bad, 12)
    with pytest.raises(PyVkGameError):
        renderer.load_font(tmp_path / "missing.ttf", 12)


@pytest.mark.skipif(sys.platform == "win32", reason="frame timing differs")
def test_many_sprites_stay_one_draw_call(window, renderer):
    sprites = pv.sprite_array(6000)
    sprites["pos"] = np.random.default_rng(1).random((6000, 2)) * 64
    sprites["size"] = 2
    capture(window, renderer, lambda: renderer.draw_sprites(sprites))
    assert renderer.frame_stats == {"sprites": 6000, "draw_calls": 2, "passes": 2, "dispatches": 0}


# ---------------------------------------------------------------- sprites from a Buffer


@pytest.mark.parametrize("memory", [pv.BufferMemory.DYNAMIC, pv.BufferMemory.GPU])
def test_draw_sprites_from_buffer(window, renderer, memory):
    sprites = pv.sprite_array(4, color=(0, 255, 0))
    sprites["pos"] = [(0, 0), (32, 0), (0, 32), (32, 32)]
    sprites["size"] = 32
    sprites["color"][3] = pv.pack_color((255, 0, 0))
    buf = renderer.create_buffer(sprites.nbytes, memory=memory)
    buf.write(sprites)

    cap = capture(window, renderer, lambda: renderer.draw_sprites(buf))
    assert px(cap, 16, 16) == GREEN and px(cap, 48, 48) == RED
    assert renderer.frame_stats["sprites"] == 4

    cap = capture(window, renderer, lambda: renderer.draw_sprites(buf, count=1, first=3))
    assert px(cap, 16, 16) == (0, 0, 0, 255) and px(cap, 48, 48) == RED

    def errors():
        with pytest.raises(PyVkGameError, match="holds 4 sprites"):
            renderer.draw_sprites(buf, count=2, first=3)
        with pytest.raises(TypeError, match="Buffer"):
            renderer.draw_sprites(sprites, count=1)

    capture(window, renderer, errors)


def test_buffer_sprites_do_not_merge_with_frame_sprites(window, renderer):
    sprites = pv.sprite_array(1, color=(255, 0, 0))
    sprites["size"] = 8
    buf = renderer.create_buffer(sprites.nbytes, memory=pv.BufferMemory.GPU)
    buf.write(sprites)

    def draw():
        renderer.draw_rect(40, 40, 8, 8, (0, 255, 0))
        renderer.draw_sprites(buf)
        renderer.draw_rect(50, 50, 8, 8, (0, 0, 255))

    cap = capture(window, renderer, draw)
    assert px(cap, 4, 4) == RED and px(cap, 44, 44) == GREEN and px(cap, 54, 54) == BLUE
    assert renderer.frame_stats["draw_calls"] == 4  # three runs + the window pass


def test_sprite_buffer_growth_keeps_earlier_sprites(window, renderer):
    def draw():
        renderer.draw_rect(0, 0, 32, 32, (255, 0, 0))  # written before the buffer grows
        many = pv.sprite_array(50_000, color=(0, 0, 0, 0))
        renderer.draw_sprites(many)
        renderer.draw_rect(32, 32, 32, 32, (0, 255, 0))

    cap = capture(window, renderer, draw)
    assert px(cap, 16, 16) == RED and px(cap, 48, 48) == GREEN
    assert renderer.frame_stats["sprites"] == 50_002


@needs_font
def test_font_atlas_spills_onto_new_pages(window, renderer):
    font = renderer.load_font(FONT, 1024)  # a few dozen glyphs fill a 4096x4096 page
    text = "".join(chr(c) for c in range(0x21, 0x7F))
    font.preload(text)
    assert font.page_count >= 2 and font.atlas_size[0] <= 4096
    capture(window, renderer, lambda: renderer.draw_text(font, text, 0, 0))
    assert renderer.frame_stats["draw_calls"] == 2  # every page in one sprite run (bindless)
