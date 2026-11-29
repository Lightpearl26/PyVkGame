import json
import os
import shutil
import stat
import sys
import time
from pathlib import Path

import numpy as np
import pytest

import pyvkgame as pv
from pyvkgame import ShaderStage, TextureFormat

pytestmark = pytest.mark.gui

TINT = """#version 460
#include "pyvkgame.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o;
layout(push_constant) uniform P { uint source; uint sampler_index; vec4 tint; } pc;
void main() { o = pvk_sample(pc.source, pc.sampler_index, v_uv) * pc.tint; }
"""

MAGIC = """#version 460
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o;
layout(push_constant) uniform P {
    uint source; uint sampler_index; vec2 source_size; vec2 resolution; float time; uint frame;
} pc;
void main() {
    // Encode the magic values in the output so the test can read them back.
    o = vec4(pc.source_size.x / 255.0, pc.resolution.x / 255.0, float(pc.source) / 255.0, 1.0);
}
"""

GRADIENT = """#version 460
#include "pyvkgame.glsl"
layout(local_size_x = 8, local_size_y = 8) in;
layout(push_constant) uniform P { uint dst; uint src; } pc;
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    ivec2 size = imageSize(pvk_images[pc.dst]);
    if (p.x >= size.x || p.y >= size.y) return;
    vec4 below = texelFetch(sampler2D(pvk_textures[pc.src], pvk_samplers[0]), p, 0);
    imageStore(pvk_images[pc.dst], p, vec4(p.x < size.x / 2 ? 1.0 : 0.0, below.g, 0.0, 1.0));
}
"""


@pytest.fixture
def window():
    return pv.Window("pytest-effects", 64, 64, decorated=False)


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


def touch(path: Path, text: str) -> None:
    path.write_text(text)
    future = time.time() + 2  # make sure the modification time changes even on coarse clocks
    os.utime(path, (future, future))


# ---------------------------------------------------------------- effects


def test_effect_params_and_post_chain(window, renderer, tmp_path):
    (tmp_path / "tint.frag").write_text(TINT)
    fx = renderer.load_effect(tmp_path / "tint.frag")
    fx["tint"] = (1, 0, 0, 1)
    assert fx["tint"] == (1, 0, 0, 1)
    with pytest.raises(KeyError):
        fx["nope"] = 1
    renderer.post_effects = [fx]
    assert renderer.post_effects == [fx]
    cap = frame(window, renderer, lambda: renderer.draw_rect(0, 0, 64, 64, (1, 1, 1)))
    assert px(cap, 32, 32) == (255, 0, 0, 255)
    assert renderer.frame_stats["passes"] == 3  # canvas, effect, window

    # Two effects ping-pong; params changes are picked up every frame.
    second = renderer.load_effect(tmp_path / "tint.frag")
    second["tint"] = (0.5, 0.5, 0.5, 1)
    renderer.post_effects = [fx, second]
    cap = frame(window, renderer, lambda: renderer.draw_rect(0, 0, 64, 64, (1, 1, 1)))
    assert px(cap, 32, 32)[0] == pytest.approx(188, abs=2) and px(cap, 32, 32)[1] == 0
    renderer.post_effects = None
    cap = frame(window, renderer, lambda: renderer.draw_rect(0, 0, 64, 64, (1, 1, 1)))
    assert px(cap, 32, 32) == (255, 255, 255, 255)


def test_magic_members_are_filled(window, renderer):
    fx = renderer.load_effect(renderer.compile_shader(MAGIC, ShaderStage.FRAGMENT, "magic.frag"))
    src = renderer.create_texture(np.zeros((4, 100, 4), np.uint8))
    rt = renderer.create_render_target(32, 8)

    def draw():
        renderer.set_target(rt)
        renderer.apply(fx, src)
        renderer.set_target(None)
        renderer.draw_sprite(rt, 0, 0, 64, 64, filter=pv.Filter.NEAREST)

    cap = frame(window, renderer, draw)
    # Values went through an sRGB target: compare after re-linearising roughly.
    r, g, b, _ = px(cap, 32, 32)
    assert r > g  # source_size.x (100) > resolution.x (32)
    assert b > 0  # source index is non-zero


def test_apply_errors(window, renderer, tmp_path):
    (tmp_path / "tint.frag").write_text(TINT)
    fx = renderer.load_effect(tmp_path / "tint.frag")
    rt = renderer.create_render_target(8, 8)
    window.poll_events()
    renderer.begin_frame()
    renderer.set_target(rt)
    with pytest.raises(pv.PyVkGameError, match="reads the target|read the target"):
        renderer.apply(fx, rt)
    renderer.set_target(None)
    renderer.end_frame()
    with pytest.raises(TypeError):
        renderer.post_effects = [object()]


# ---------------------------------------------------------------- compute and storage textures


def test_storage_texture_written_by_compute(window, renderer):
    if not renderer.storage_textures_supported:
        pytest.skip("no storage image support")
    rt = renderer.create_render_target(64, 64)
    st = renderer.create_storage_texture(64, 64, TextureFormat.RGBA8)
    assert st.storage and not st.render_target and st.format == TextureFormat.RGBA8
    comp = renderer.create_compute_pipeline(
        renderer.compile_shader(GRADIENT, ShaderStage.COMPUTE, "g.comp")
    )

    def draw():
        with renderer.debug_group("compute test"):
            renderer.set_target(rt)
            renderer.clear((0, 1, 0, 1))  # drawn BEFORE the dispatch that reads it
            renderer.set_target(None)
            renderer.dispatch_for(comp, 64, 64, push={"dst": st, "src": rt})
        renderer.draw_sprite(st, 0, 0, filter=pv.Filter.NEAREST)

    cap = frame(window, renderer, draw)
    assert px(cap, 10, 10) == (255, 255, 0, 255)  # red from compute + green read from the target
    assert px(cap, 50, 10) == (0, 255, 0, 255)
    assert renderer.frame_stats["dispatches"] == 1


def test_storage_texture_formats_and_errors(renderer):
    if not renderer.storage_textures_supported:
        pytest.skip("no storage image support")
    for fmt in (
        TextureFormat.RGBA8,
        TextureFormat.RGBA16F,
        TextureFormat.RGBA32F,
        TextureFormat.R32F,
    ):
        assert renderer.create_storage_texture(8, 8, fmt).format == fmt
    with pytest.raises(pv.PyVkGameError, match="sRGB"):
        renderer.create_storage_texture(8, 8, TextureFormat.RGBA8_SRGB)
    hdr = renderer.create_storage_texture(4, 4)
    with pytest.raises(pv.PyVkGameError, match="RGBA8"):
        hdr.update(np.zeros((4, 4, 4), np.uint8))


def test_debug_group_balance(window, renderer):
    window.poll_events()
    renderer.begin_frame()
    with renderer.debug_group("outer"), renderer.debug_group("inner"):
        renderer.draw_rect(0, 0, 4, 4, (1, 1, 1))
    renderer.end_frame()
    assert renderer.time > 0


# ---------------------------------------------------------------- hot reload


def test_hot_reload_rebuilds_on_file_and_include_change(window, renderer, tmp_path):
    (tmp_path / "color.glsl").write_text("vec4 color() { return vec4(1, 0, 0, 1); }\n")
    path = tmp_path / "fx.frag"
    path.write_text(
        '#version 460\n#include "color.glsl"\n'
        "layout(location=0) out vec4 o;\nvoid main() { o = color(); }\n"
    )
    pipe = renderer.create_pipeline(path)
    cap = frame(window, renderer, lambda: renderer.draw(pipe))
    assert px(cap, 5, 5) == (255, 0, 0, 255)

    assert renderer.reload_shaders() == 0  # nothing changed
    touch(
        tmp_path / "color.glsl", "vec4 color() { return vec4(0, 0, 1, 1); }\n"
    )  # change the include
    assert renderer.reload_shaders() == 1
    cap = frame(window, renderer, lambda: renderer.draw(pipe))  # same Python object, new pipeline
    assert px(cap, 5, 5) == (0, 0, 255, 255)

    touch(path, "#version 460\nvoid main() { broken }\n")
    assert renderer.reload_shaders() == 0
    assert any("broken" in e for e in renderer.shader_errors)
    cap = frame(window, renderer, lambda: renderer.draw(pipe))
    assert px(cap, 5, 5) == (0, 0, 255, 255)  # the previous pipeline stays in use

    touch(
        path,
        "#version 460\nlayout(location=0) out vec4 o;\nvoid main() { o = vec4(0, 1, 0, 1); }\n",
    )
    assert renderer.reload_shaders() == 1
    assert renderer.shader_errors == []


def test_hot_reload_runs_in_begin_frame(window, tmp_path):
    path = tmp_path / "fx.frag"
    path.write_text(
        "#version 460\nlayout(location=0) out vec4 o;\nvoid main() { o = vec4(1, 0, 0, 1); }\n"
    )
    with pv.Renderer(window, vsync=False, cache_dir="", hot_reload=True) as r:
        assert r.hot_reload
        pipe = r.create_pipeline(path)
        touch(
            path,
            "#version 460\nlayout(location=0) out vec4 o;\nvoid main() { o = vec4(0, 1, 0, 1); }\n",
        )
        time.sleep(0.3)
        cap = frame(window, r, lambda: r.draw(pipe))
        assert px(cap, 5, 5) == (0, 255, 0, 255)


# ---------------------------------------------------------------- external compilers


def test_registered_compiler_and_reload(window, renderer, tmp_path):
    calls = []

    def compile_glsl_as_slang(path, stage, defines):
        calls.append((Path(path).name, stage, dict(defines)))
        return renderer.compile_shader(Path(path).read_text(), stage, path, defines=defines).spirv

    renderer.register_compiler(".slang", compile_glsl_as_slang)
    assert ".slang" in renderer.compiler_extensions
    src = tmp_path / "fx.frag.slang"
    src.write_text(
        "#version 460\nlayout(location=0) out vec4 o;\nvoid main() { o = vec4(VALUE, 0, 0, 1); }\n"
    )
    shader = renderer.load_shader(src, defines={"VALUE": "1.0"})
    assert shader.stage == ShaderStage.FRAGMENT and calls == [
        ("fx.frag.slang", ShaderStage.FRAGMENT, {"VALUE": "1.0"})
    ]
    pipe = renderer.create_pipeline(shader)
    touch(
        src,
        "#version 460\nlayout(location=0) out vec4 o;\nvoid main() { o = vec4(0, VALUE, 0, 1); }\n",
    )
    assert renderer.reload_shaders() == 1  # the Python compiler is called again (with the GIL)
    cap = frame(window, renderer, lambda: renderer.draw(pipe))
    assert px(cap, 5, 5) == (0, 255, 0, 255)

    def failing(path, stage, defines):
        raise RuntimeError("compiler exploded")

    renderer.register_compiler(".hlsl", failing)
    (tmp_path / "bad.frag.hlsl").write_text("x")
    with pytest.raises(pv.PyVkGameError, match="compiler exploded"):
        renderer.load_shader(tmp_path / "bad.frag.hlsl")
    renderer.unregister_compiler(".hlsl")
    with pytest.raises(pv.PyVkGameError, match="dxc"):
        renderer.load_shader(tmp_path / "bad.frag.hlsl")


@pytest.mark.skipif(
    shutil.which("glslangValidator") is None, reason="glslangValidator not installed"
)
@pytest.mark.skipif(sys.platform == "win32", reason="uses a shell wrapper")
@pytest.mark.parametrize("tool,ext", [("slangc", ".slang"), ("dxc", ".hlsl")])
def test_compilers_module_with_fake_tools(window, renderer, tmp_path, monkeypatch, tool, ext):
    wrapper = tmp_path / tool
    wrapper.write_text(
        f'#!/bin/sh\nexec "{sys.executable}" "{Path(__file__).parent / "fake_compiler.py"}" "$@"\n'
    )
    wrapper.chmod(wrapper.stat().st_mode | stat.S_IEXEC)
    log = tmp_path / "log.jsonl"
    monkeypatch.setenv("FAKE_COMPILER_LOG", str(log))
    monkeypatch.setenv("PYVKGAME_SLANGC" if tool == "slangc" else "PYVKGAME_DXC", str(wrapper))
    enabled = pv.compilers.enable(renderer)
    assert enabled[ext] == str(wrapper)

    src = tmp_path / f"fx.frag{ext}"
    src.write_text(
        "#version 460\nlayout(location=0) out vec4 o;\nvoid main() { o = vec4(0, 0, VALUE, 1); }\n"
    )
    fx = renderer.load_effect(renderer.load_shader(src, defines={"VALUE": "1.0"}))
    cap = frame(
        window, renderer, lambda: renderer.apply(fx, renderer.create_texture(width=1, height=1))
    )
    assert px(cap, 5, 5) == (0, 0, 255, 255)

    args = json.loads(log.read_text().splitlines()[0])
    assert str(pv.compilers.INCLUDE_DIR) in args and "-DVALUE=1.0" in args
    if tool == "dxc":
        assert "-spirv" in args and "ps_6_0" in args and "-fspv-target-env=vulkan1.3" in args
    else:
        assert (
            args[args.index("-target") + 1] == "spirv"
            and args[args.index("-stage") + 1] == "fragment"
        )

    src.write_text("not a shader")
    with pytest.raises(pv.PyVkGameError, match=f"{tool} failed"):
        renderer.load_shader(src)
