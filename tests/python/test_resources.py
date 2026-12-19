import struct

import numpy as np
import pytest

import pyvkgame as pv
from pyvkgame import BlendMode, PyVkGameError, ShaderStage

pytestmark = pytest.mark.gui

TINT_FRAG = """
#version 460
#include "pyvkgame.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o;
layout(push_constant) uniform P { vec4 tint; uint tex; uint samp; } pc;
void main() { o = pc.tint * pvk_sample(pc.tex, pc.samp, v_uv); }
"""

FILL_COMP = """
#version 460
#extension GL_EXT_buffer_reference : require
layout(local_size_x = 64) in;
layout(buffer_reference, std430) buffer Data { uint v[]; };
layout(push_constant) uniform P { Data data; uint count; uint mul; } pc;
void main() { uint i = gl_GlobalInvocationID.x; if (i < pc.count) pc.data.v[i] = i * pc.mul; }
"""

NEAREST = pv.sampler_index(pv.Filter.NEAREST, pv.Wrap.CLAMP)


@pytest.fixture
def window():
    win = pv.Window("pytest-m2", 64, 32, decorated=False)
    yield win


@pytest.fixture
def renderer(window, tmp_path):
    r = pv.Renderer(window, vsync=False, validation=True, cache_dir=tmp_path / "cache")
    yield r
    errors = r.validation_errors
    r.close()  # close first so a failure here cannot leak into the next test
    assert errors == 0


@pytest.fixture
def tint_pipeline(renderer):
    shader = renderer.compile_shader(TINT_FRAG, ShaderStage.FRAGMENT, "tint.frag")
    return renderer.create_pipeline(shader, blend=BlendMode.NONE)


def frame(window, renderer, draw=None, capture=False):
    window.poll_events()
    assert renderer.begin_frame()
    if draw:
        draw()
    return renderer.end_frame(capture=capture)


def split_image():
    img = np.zeros((32, 64, 4), np.uint8)
    img[:, :32] = (255, 0, 0, 255)
    img[:, 32:] = (0, 0, 255, 255)
    return img


def test_builtin_textures_and_limits(renderer):
    assert renderer.texture_count == 3  # white, missing, and the canvas
    assert renderer.max_textures >= 1024
    assert pv.WHITE_TEXTURE == 0 and pv.MISSING_TEXTURE == 1


def test_texture_draw_and_capture(window, renderer, tint_pipeline):
    tex = renderer.create_texture(split_image())
    assert tex.size == (64, 32) and tex.srgb and tex.index >= 2
    push = {"tint": (1, 1, 1, 1), "tex": tex, "samp": NEAREST}
    cap = frame(window, renderer, lambda: renderer.draw(tint_pipeline, push=push), capture=True)
    assert cap.shape == (32, 64, 4) and cap.dtype == np.uint8
    assert tuple(cap[16, 8]) == (255, 0, 0, 255)
    assert tuple(cap[16, 56]) == (0, 0, 255, 255)


def test_white_texture_and_tint_in_linear_space(window, renderer, tint_pipeline):
    push = {"tint": (0.5, 0.5, 0.5, 1), "tex": pv.WHITE_TEXTURE, "samp": NEAREST}
    cap = frame(window, renderer, lambda: renderer.draw(tint_pipeline, push=push), capture=True)
    # 0.5 linear is encoded as ~188 in sRGB.
    assert abs(int(cap[0, 0, 0]) - 188) <= 1


def test_rgb_input_and_update(window, renderer, tint_pipeline):
    tex = renderer.create_texture(np.full((32, 64, 3), (0, 255, 0), np.uint8))
    tex.update(np.full((32, 64, 4), (255, 255, 0, 255), np.uint8))
    push = {"tint": (1, 1, 1, 1), "tex": tex, "samp": NEAREST}
    cap = frame(window, renderer, lambda: renderer.draw(tint_pipeline, push=push), capture=True)
    assert tuple(cap[5, 5]) == (255, 255, 0, 255)
    with pytest.raises(ValueError):
        tex.update(np.zeros((2, 2, 4), np.uint8))


def test_empty_texture_is_transparent(window, renderer, tint_pipeline):
    tex = renderer.create_texture(width=8, height=8)
    renderer.clear_color = (1, 1, 1)
    push = {"tint": (1, 1, 1, 1), "tex": tex, "samp": NEAREST}
    cap = frame(window, renderer, lambda: renderer.draw(tint_pipeline, push=push), capture=True)
    # BlendMode.NONE writes the transparent texel into the canvas; the window shows it opaque.
    assert tuple(cap[0, 0]) == (0, 0, 0, 255)


def test_load_texture_from_file(window, renderer, tint_pipeline, tmp_path):
    # Uncompressed 2x1 TGA: red then blue (stored BGR).
    path = tmp_path / "pixels.tga"
    path.write_bytes(
        bytes([0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 1, 0, 24, 0x20, 0, 0, 255, 255, 0, 0])
    )
    tex = renderer.load_texture(path)
    assert tex.size == (2, 1)
    push = {"tint": (1, 1, 1, 1), "tex": tex, "samp": NEAREST}
    cap = frame(window, renderer, lambda: renderer.draw(tint_pipeline, push=push), capture=True)
    assert tuple(cap[16, 8]) == (255, 0, 0, 255)
    assert tuple(cap[16, 56]) == (0, 0, 255, 255)
    with pytest.raises(PyVkGameError):
        renderer.load_texture(tmp_path / "missing.png")


def test_release_is_deferred_until_gpu_is_done(window, renderer):
    baseline = renderer.texture_count
    tex = renderer.create_texture(split_image())
    frame(window, renderer)
    before = renderer.pending_deletions  # staging buffers of this frame's uploads
    tex.release()
    assert not tex.valid
    assert renderer.texture_count == baseline
    assert renderer.pending_deletions == before + 1
    for _ in range(3):
        frame(window, renderer)
    assert renderer.pending_deletions == 0
    with pytest.raises(PyVkGameError):
        _ = tex.width
    tex.release()  # second release is a no-op


def test_garbage_collected_texture_is_freed(window, renderer):
    baseline = renderer.texture_count
    renderer.create_texture(split_image())  # dropped immediately
    for _ in range(3):
        frame(window, renderer)
    assert renderer.texture_count == baseline
    assert renderer.pending_deletions == 0


def test_compute_writes_buffer(window, renderer):
    buf = renderer.create_buffer(256 * 4)
    assert buf.size == 1024 and buf.address != 0
    shader = renderer.compile_shader(FILL_COMP, ShaderStage.COMPUTE, "fill.comp")
    assert shader.workgroup_size == [64, 1, 1] or tuple(shader.workgroup_size) == (64, 1, 1)
    comp = renderer.create_compute_pipeline(shader)
    frame(
        window,
        renderer,
        lambda: renderer.dispatch(comp, 4, push={"data": buf, "count": 256, "mul": 3}),
    )
    renderer.wait_idle()
    assert struct.unpack("256I", buf.read()) == tuple(i * 3 for i in range(256))


def test_buffer_write_read_roundtrip(renderer):
    buf = renderer.create_buffer(16)
    buf.write(b"\x01\x02\x03\x04", offset=4)
    assert buf.read(4, offset=4) == b"\x01\x02\x03\x04"
    with pytest.raises(ValueError):
        buf.write(b"x" * 17)


def test_push_constant_errors(window, renderer, tint_pipeline):
    assert [p["name"] for p in tint_pipeline.push_constants] == ["tint", "tex", "samp"]
    assert len(tint_pipeline.pack({"tex": 3})) == tint_pipeline.push_constant_size
    with pytest.raises(KeyError, match="known: tint, tex, samp"):
        tint_pipeline.pack({"nope": 1})
    with pytest.raises(ValueError, match="needs 4 value"):
        tint_pipeline.pack({"tint": (1, 2)})
    assert tint_pipeline.pack(b"\x00" * 8) == b"\x00" * 8


def test_draw_outside_frame_raises(renderer, tint_pipeline):
    with pytest.raises(PyVkGameError, match="between begin_frame"):
        renderer.draw(tint_pipeline)


def test_wrong_pipeline_kind(window, renderer, tint_pipeline):
    window.poll_events()
    renderer.begin_frame()
    with pytest.raises(PyVkGameError, match="compute pipeline"):
        renderer.dispatch(tint_pipeline, 1)
    renderer.end_frame()


def test_shader_errors_and_layout_checks(renderer, tmp_path):
    with pytest.raises(PyVkGameError, match="bad.frag"):
        renderer.compile_shader(
            "#version 460\nvoid main() { nope(); }", ShaderStage.FRAGMENT, "bad.frag"
        )
    ubo = renderer.compile_shader(
        "#version 460\nlayout(set=1, binding=0) uniform U { vec4 c; } u;\n"
        "layout(location=0) out vec4 o;\nvoid main() { o = u.c; }",
        ShaderStage.FRAGMENT,
        "ubo.frag",
    )
    with pytest.raises(PyVkGameError, match="not part of the PyVkGame layout"):
        renderer.create_pipeline(ubo)
    (tmp_path / "x.frag.slang").write_text("x")
    with pytest.raises(PyVkGameError, match="slangc"):
        renderer.load_shader(tmp_path / "x.frag.slang")


def test_shader_files_defines_and_cache(renderer, tmp_path):
    (tmp_path / "common.glsl").write_text("vec4 base() { return vec4(BRIGHTNESS); }\n")
    path = tmp_path / "fx.frag"
    path.write_text(
        '#version 460\n#include "common.glsl"\nlayout(location=0) out vec4 o;\n'
        "void main() { o = base(); }\n"
    )
    first = renderer.load_shader(path, defines={"BRIGHTNESS": 0.25})
    assert first.stage == ShaderStage.FRAGMENT and not first.from_cache
    again = renderer.load_shader(path, defines={"BRIGHTNESS": 0.25})
    assert again.from_cache
    assert renderer.shader_cache_hits >= 1
    assert len(first.spirv) % 4 == 0
    pipe = renderer.create_pipeline(first)
    assert pipe.name.endswith("fx.frag")
    plain = tmp_path / "plain.frag"
    plain.write_text("#version 460\nlayout(location=0) out vec4 o;\nvoid main() { o = vec4(1); }\n")
    from_path = renderer.create_pipeline(plain)  # file paths work too
    assert from_path.name.endswith("plain.frag")
    with pytest.raises(PyVkGameError, match="BRIGHTNESS"):
        renderer.create_pipeline(path)  # include needs the define: error names the symbol


def test_resources_outlive_renderer_safely(window, tmp_path):
    r = pv.Renderer(window, vsync=False, cache_dir="")
    assert r.cache_dir == ""
    tex = r.create_texture(split_image())
    buf = r.create_buffer(16)
    r.close()
    assert not tex.valid
    with pytest.raises(PyVkGameError):
        buf.read()
    tex.release()
    buf.release()


# ---------------------------------------------------------------- buffer memory kinds


@pytest.mark.parametrize(
    "memory, mapped",
    [(pv.BufferMemory.SHARED, True), (pv.BufferMemory.DYNAMIC, True), (pv.BufferMemory.GPU, False)],
)
def test_buffer_memory_kinds_roundtrip(renderer, memory, mapped):
    buf = renderer.create_buffer(64, memory=memory)
    assert buf.memory == memory and buf.mapped == mapped and buf.address != 0
    assert repr(buf).startswith("<Buffer 64 bytes")
    if memory == pv.BufferMemory.GPU:
        assert buf.device_local
        assert buf.read() == bytes(64)  # GPU buffers start zeroed
    buf.write(b"\x01\x02\x03\x04", offset=8)
    buf.write(b"\x09", offset=9)  # overlapping writes apply in order
    assert buf.read(4, offset=8) == b"\x01\x09\x03\x04"
    with pytest.raises(ValueError):
        buf.write(b"x" * 65)
    with pytest.raises(ValueError):
        buf.read(8, offset=60)


def test_default_buffer_memory_is_shared(renderer):
    assert renderer.create_buffer(16).memory == pv.BufferMemory.SHARED


def test_huge_shared_buffers_are_refused(renderer):
    # Host-cached mappings of ~4 GiB break on some drivers: refused before allocating.
    with pytest.raises(PyVkGameError, match="SHARED buffers are limited"):
        renderer.create_buffer(4 << 30)


def test_compute_writes_gpu_buffer(window, renderer):
    buf = renderer.create_buffer(256 * 4, memory=pv.BufferMemory.GPU)
    buf.write(struct.pack("4I", 7, 7, 7, 7), offset=256 * 4 - 16)  # applied before the dispatch
    comp = renderer.create_compute_pipeline(
        renderer.compile_shader(FILL_COMP, ShaderStage.COMPUTE, "fill.comp")
    )
    frame(
        window,
        renderer,
        lambda: renderer.dispatch(comp, 4, push={"data": buf, "count": 252, "mul": 2}),
    )
    values = struct.unpack("256I", buf.read())  # read() waits for the GPU by itself
    assert values[:252] == tuple(i * 2 for i in range(252)) and values[252:] == (7, 7, 7, 7)


def test_released_texture_slots_are_reclaimed(window, renderer):
    """Filling the bindless table right after releasing it waits for the GPU instead of failing."""
    pixel = np.full((1, 1, 4), 255, np.uint8)
    room = renderer.max_textures - renderer.texture_count
    textures = [renderer.create_texture(pixel) for _ in range(room)]
    with pytest.raises(PyVkGameError, match="Too many textures"):
        renderer.create_texture(pixel)

    def release_all():
        for t in textures:
            t.release()

    frame(window, renderer, release_all)  # released inside a frame that then gets submitted
    assert renderer.pending_deletions >= room
    again = [renderer.create_texture(pixel) for _ in range(room)]  # no frame in between
    assert renderer.texture_count == renderer.max_textures
    for t in again:
        t.release()


def test_unicode_paths(window, renderer, tint_pipeline, tmp_path):
    folder = tmp_path / "pokémon ポ"
    folder.mkdir()
    tga = folder / "é.tga"
    tga.write_bytes(
        bytes([0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 1, 0, 24, 0x20, 0, 0, 255, 255, 0, 0])
    )
    assert renderer.load_texture(tga).size == (2, 1)
    assert renderer.load_texture(str(tga)).size == (2, 1)
    frag = folder / "tint.frag"
    frag.write_text(TINT_FRAG, encoding="utf-8")
    assert renderer.load_shader(frag).stage == ShaderStage.FRAGMENT
    assert renderer.create_pipeline(frag, blend=BlendMode.NONE) is not None
    import shutil
    for candidate in ("C:/Windows/Fonts/arial.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"):
        try:
            font = folder / "fonté.ttf"
            shutil.copy(candidate, font)
        except OSError:
            continue
        assert renderer.load_font(font, 12).size == 12
        break
    with pytest.raises(PyVkGameError, match="ポ"):
        renderer.load_texture(folder / "absent.png")
