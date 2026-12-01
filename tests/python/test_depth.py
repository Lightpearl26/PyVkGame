import os
import time
from pathlib import Path

import numpy as np
import pytest

import pyvkgame as pv
from pyvkgame import ShaderStage

pytestmark = pytest.mark.gui

# A quad over the middle of the target (NDC -0.5..0.5) at a depth taken from push constants.
QUAD_VERT = """#version 460
layout(push_constant) uniform P { vec4 color; float depth; } pc;
void main() {
    const vec2 corners[6] = vec2[](vec2(-0.5, -0.5), vec2(0.5, -0.5), vec2(0.5, 0.5),
                                   vec2(-0.5, -0.5), vec2(0.5, 0.5), vec2(-0.5, 0.5));
    gl_Position = vec4(corners[gl_VertexIndex], pc.depth, 1.0);
}
"""

QUAD_FRAG = """#version 460
layout(push_constant) uniform P { vec4 color; float depth; } pc;
layout(location = 0) out vec4 o;
void main() { o = pc.color; }
"""

# Writes the depth texture's value so that the captured byte is depth * 255 (the target and
# the window are sRGB: encode first).
SHOW_DEPTH = """#version 460
#include "pyvkgame.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o;
layout(push_constant) uniform P { uint depth_texture; } pc;
float to_linear(float c) {
    return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}
void main() {
    float d = texelFetch(sampler2D(pvk_textures[pc.depth_texture], pvk_samplers[0]),
                         ivec2(gl_FragCoord.xy), 0).r;
    o = vec4(to_linear(d), 0.0, 0.0, 1.0);
}
"""

FONT_CANDIDATES = [
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
    "C:/Windows/Fonts/arial.ttf",
    "/System/Library/Fonts/Supplemental/Arial.ttf",
]
FONT = next((p for p in FONT_CANDIDATES if Path(p).exists()), None)

RED = (1.0, 0.0, 0.0, 1.0)
GREEN = (0.0, 1.0, 0.0, 1.0)


@pytest.fixture
def window():
    return pv.Window("pytest-depth", 64, 64, decorated=False)


@pytest.fixture
def renderer(window):
    r = pv.Renderer(window, vsync=False, validation=True, cache_dir="")
    r.clear_color = (0, 0, 0)
    yield r
    errors = r.validation_errors
    r.close()  # close first so a failure here cannot leak into the next test
    assert errors == 0


def frame(window, renderer, draw=None):
    window.poll_events()
    assert renderer.begin_frame()
    if draw:
        draw()
    return renderer.end_frame(capture=True)


def px(cap, x, y):
    return tuple(int(v) for v in cap[y, x])


def quad_pipeline(renderer):
    return renderer.create_pipeline(
        renderer.compile_shader(QUAD_FRAG, ShaderStage.FRAGMENT, "quad.frag"),
        renderer.compile_shader(QUAD_VERT, ShaderStage.VERTEX, "quad.vert"),
        name="depthquad",
        depth_test=True,
        depth_write=True,
    )


def test_depth_orders_quads(window, renderer):
    pipeline = quad_pipeline(renderer)
    assert pipeline.depth
    first = renderer.create_render_target(64, 64)
    second = renderer.create_render_target(64, 64)
    depth = renderer.create_depth_target(64, 64)
    assert depth.size == (64, 64)

    def draw():
        # Near red first, then far green: green fails the depth test.
        renderer.set_target(first, depth=depth, clear_depth=1.0)
        renderer.clear((0, 0, 0, 1))
        renderer.draw(pipeline, 6, push={"color": RED, "depth": 0.25})
        renderer.draw(pipeline, 6, push={"color": GREEN, "depth": 0.75})
        # Reverse order into a second target (same depth texture, cleared again).
        renderer.set_target(second, depth=depth, clear_depth=1.0)
        renderer.clear((0, 0, 0, 1))
        renderer.draw(pipeline, 6, push={"color": GREEN, "depth": 0.75})
        renderer.draw(pipeline, 6, push={"color": RED, "depth": 0.25})
        renderer.set_target(None)
        renderer.draw_sprite(first, 0, 0, 32, 64, filter=pv.Filter.NEAREST)
        renderer.draw_sprite(second, 32, 0, 32, 64, filter=pv.Filter.NEAREST)

    cap = frame(window, renderer, draw)
    assert px(cap, 16, 32) == (255, 0, 0, 255)
    assert px(cap, 48, 32) == (255, 0, 0, 255)
    assert px(cap, 2, 2) == (0, 0, 0, 255)  # outside the quads


def test_depth_pipeline_without_depth_target_raises(window, renderer):
    pipeline = quad_pipeline(renderer)
    target = renderer.create_render_target(64, 64)
    window.poll_events()
    assert renderer.begin_frame()
    renderer.set_target(target)
    with pytest.raises(pv.PyVkGameError, match=r"'depthquad'.*depth target"):
        renderer.draw(pipeline, 6, push={"color": RED, "depth": 0.25})
    renderer.set_target(None)
    renderer.end_frame()


def test_depth_target_size_mismatch_raises(window, renderer):
    color = renderer.create_render_target(64, 64)
    depth = renderer.create_depth_target(32, 32)
    window.poll_events()
    assert renderer.begin_frame()
    with pytest.raises(pv.PyVkGameError):
        renderer.set_target(color, depth=depth)
    renderer.set_target(None)
    renderer.end_frame()


def test_depth_target_is_sampled(window, renderer):
    pipeline = quad_pipeline(renderer)
    show = renderer.create_pipeline(
        renderer.compile_shader(SHOW_DEPTH, ShaderStage.FRAGMENT, "show_depth.frag")
    )
    assert not show.depth
    scene = renderer.create_render_target(64, 64)
    shown = renderer.create_render_target(64, 64)
    depth = renderer.create_depth_target(64, 64)

    def draw():
        renderer.set_target(scene, depth=depth, clear_depth=1.0)
        renderer.draw(pipeline, 6, push={"color": RED, "depth": 0.25})
        renderer.set_target(shown)
        renderer.draw(show, 3, push={"depth_texture": depth.index})
        renderer.set_target(None)
        renderer.draw_sprite(shown, 0, 0, filter=pv.Filter.NEAREST)

    cap = frame(window, renderer, draw)
    assert px(cap, 32, 32)[0] / 255 == pytest.approx(0.25, abs=1 / 255)  # under the red quad
    assert px(cap, 2, 2)[0] == 255  # cleared to 1.0


def test_depth_pipeline_in_canvas_pass(window, renderer):
    pipeline = quad_pipeline(renderer)
    depth = renderer.create_depth_target(64, 64)  # the canvas is 64x64 (native logical size)

    def draw():
        renderer.set_target(None, depth=depth, clear_depth=1.0)
        renderer.draw(pipeline, 6, push={"color": RED, "depth": 0.25})
        renderer.draw(pipeline, 6, push={"color": GREEN, "depth": 0.75})
        renderer.set_target(None)

    cap = frame(window, renderer, draw)
    assert px(cap, 32, 32) == (255, 0, 0, 255)
    assert px(cap, 2, 2) == (0, 0, 0, 255)


def test_plain_pipeline_in_depth_pass_raises(window, renderer):
    plain = renderer.create_pipeline(
        renderer.compile_shader(QUAD_FRAG, ShaderStage.FRAGMENT, "quad.frag"),
        renderer.compile_shader(QUAD_VERT, ShaderStage.VERTEX, "quad.vert"),
        name="plainquad",
    )
    assert not plain.depth
    target = renderer.create_render_target(64, 64)
    depth = renderer.create_depth_target(64, 64)
    window.poll_events()
    assert renderer.begin_frame()
    renderer.set_target(target, depth=depth)
    with pytest.raises(pv.PyVkGameError, match=r"'plainquad' has no depth state"):
        renderer.draw(plain, 6, push={"color": RED, "depth": 0.25})
    renderer.set_target(None)
    renderer.end_frame()


def test_clear_depth_errors(window, renderer):
    target = renderer.create_render_target(64, 64)
    depth = renderer.create_depth_target(64, 64)
    window.poll_events()
    assert renderer.begin_frame()
    for value in (-0.5, 1.5):
        with pytest.raises(pv.PyVkGameError):
            renderer.set_target(target, depth=depth, clear_depth=value)
    with pytest.raises(pv.PyVkGameError):
        renderer.set_target(target, clear_depth=1.0)  # no depth target to clear
    renderer.set_target(None)
    renderer.end_frame()


def test_reload_keeps_depth_state(window, renderer, tmp_path):
    path = tmp_path / "quad.frag"
    path.write_text(QUAD_FRAG)
    vertex = renderer.compile_shader(QUAD_VERT, ShaderStage.VERTEX, "quad.vert")
    reloaded = renderer.create_pipeline(path, vertex, depth_test=True, depth_write=True)
    near = quad_pipeline(renderer)
    depth = renderer.create_depth_target(64, 64)

    touch(path, QUAD_FRAG.replace("o = pc.color;", "o = vec4(0.0, 0.0, 1.0, 1.0);"))
    assert renderer.reload_shaders() == 1
    assert reloaded.depth

    def draw():
        renderer.set_target(None, depth=depth, clear_depth=1.0)
        renderer.draw(near, 6, push={"color": RED, "depth": 0.25})
        renderer.draw(reloaded, 6, push={"color": GREEN, "depth": 0.75})  # behind: hidden
        renderer.set_target(None)

    cap = frame(window, renderer, draw)
    assert px(cap, 32, 32) == (255, 0, 0, 255)

    def draw_front():
        renderer.set_target(None, depth=depth, clear_depth=1.0)
        renderer.draw(reloaded, 6, push={"color": GREEN, "depth": 0.5})
        renderer.set_target(None)

    cap = frame(window, renderer, draw_front)
    assert px(cap, 32, 32) == (0, 0, 255, 255)  # the reloaded shader


# ---------------------------------------------------------------- built-ins in a depth pass

SOLID_EFFECT = """#version 460
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o;
layout(push_constant) uniform P { uint source; vec4 color; } pc;
void main() { o = pc.color; }
"""


def touch(path, text):
    path.write_text(text)
    future = time.time() + 2  # make sure the modification time changes even on coarse clocks
    os.utime(path, (future, future))


def white_texture(renderer):
    return renderer.create_texture(np.full((4, 4, 4), 255, np.uint8))


def test_sprites_in_depth_pass(window, renderer):
    pipeline = quad_pipeline(renderer)
    white = white_texture(renderer)
    scene = renderer.create_render_target(64, 64)
    depth = renderer.create_depth_target(64, 64)

    def draw():
        renderer.set_target(scene, depth=depth, clear_depth=1.0)
        renderer.clear((0, 0, 0, 1))
        renderer.draw(pipeline, 6, push={"color": RED, "depth": 0.25})
        # Drawn after the quad, over its top half: the sprite does not test depth.
        renderer.draw_sprite(white, 0, 0, 64, 32)
        renderer.set_target(None)
        renderer.draw_sprite(scene, 0, 0, filter=pv.Filter.NEAREST)

    cap = frame(window, renderer, draw)
    assert px(cap, 32, 24) == (255, 255, 255, 255)  # sprite over the quad
    assert px(cap, 32, 40) == (255, 0, 0, 255)  # quad below the sprite
    assert px(cap, 2, 60) == (0, 0, 0, 255)


def test_builtins_do_not_write_depth(window, renderer):
    pipeline = quad_pipeline(renderer)
    white = white_texture(renderer)
    effect = renderer.load_effect(
        renderer.compile_shader(SOLID_EFFECT, ShaderStage.FRAGMENT, "solid.frag")
    )
    effect["color"] = (0.0, 0.0, 1.0, 1.0)
    batch = pv.sprite_array(1, color=(255, 255, 255))
    batch["size"] = 64
    sprites = renderer.create_buffer(batch.nbytes)
    sprites.write(batch)
    font = renderer.load_font(FONT, 12) if FONT else None
    targets = [renderer.create_render_target(64, 64) for _ in range(6)]
    depth = renderer.create_depth_target(64, 64)
    builtins = [
        lambda: renderer.draw_sprite(white, 0, 0, 64, 64),
        lambda: renderer.draw_sprites(batch),
        lambda: renderer.draw_sprites(sprites),
        lambda: renderer.draw_rect(0, 0, 64, 64, (255, 255, 255)),
        lambda: renderer.apply(effect, white),
        lambda: font and renderer.draw_text(font, "Depth", 0, 0),
    ]

    window.poll_events()
    assert renderer.begin_frame()
    for target, builtin in zip(targets, builtins, strict=True):
        renderer.set_target(target, depth=depth, clear_depth=1.0)
        renderer.clear((0, 0, 0, 1))
        builtin()
        # Had the built-in written depth (z = 0), this quad would fail the depth test.
        renderer.draw(pipeline, 6, push={"color": GREEN, "depth": 0.5})
    renderer.set_target(None)
    renderer.end_frame()
    for i, target in enumerate(targets):

        def show(t=target):
            renderer.draw_sprite(t, 0, 0, filter=pv.Filter.NEAREST)

        cap = frame(window, renderer, show)
        assert px(cap, 32, 32) == (0, 255, 0, 255), f"built-in {i} wrote depth"
        if i < 4:
            assert px(cap, 2, 2) == (255, 255, 255, 255), f"built-in {i} not drawn"
        elif i == 4:
            assert px(cap, 2, 2) == (0, 0, 255, 255), "effect not drawn"


def test_effect_in_depth_pass_follows_hot_reload(window, renderer, tmp_path):
    path = tmp_path / "solid.frag"
    path.write_text(SOLID_EFFECT)
    effect = renderer.load_effect(path)
    effect["color"] = (1.0, 0.0, 0.0, 1.0)
    source = white_texture(renderer)
    depth = renderer.create_depth_target(64, 64)

    def draw():
        renderer.set_target(None, depth=depth, clear_depth=1.0)
        renderer.apply(effect, source)
        renderer.set_target(None)

    assert px(frame(window, renderer, draw), 32, 32) == (255, 0, 0, 255)
    touch(path, SOLID_EFFECT.replace("o = pc.color;", "o = vec4(0.0, 1.0, 0.0, 1.0);"))
    assert renderer.reload_shaders() == 1
    assert px(frame(window, renderer, draw), 32, 32) == (0, 255, 0, 255)
