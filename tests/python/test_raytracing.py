import numpy as np
import pytest

import pyvkgame as pv
from pyvkgame import PyVkGameError, ShaderStage, TextureFormat
from pyvkgame.raytracing import translation, wall_boxes, wall_segments

# Each pixel: white when it sees the light, black when a wall is in the way.
SHADOW = """#version 460
#include "pyvkgame.glsl"
#include "pyvkgame_rt.glsl"
layout(local_size_x = 8, local_size_y = 8) in;
layout(push_constant) uniform P { uint64_t scene; vec2 light; uint dst; } pc;
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    ivec2 size = imageSize(pvk_images[pc.dst]);
    if (p.x >= size.x || p.y >= size.y) return;
    bool lit = pvk_visible_2d(pc.scene, vec2(p) + 0.5, pc.light);
    imageStore(pvk_images[pc.dst], p, lit ? vec4(1.0) : vec4(0.0, 0.0, 0.0, 1.0));
}
"""

# One ray per x along y = 32, towards +x: writes (custom index, hit distance) per ray.
TRACE = """#version 460
#extension GL_EXT_buffer_reference : require
#include "pyvkgame_rt.glsl"
layout(local_size_x = 64) in;
layout(buffer_reference, std430) buffer Hits { uvec2 hit[]; };
layout(push_constant) uniform P { uint64_t scene; Hits hits; uint mask; } pc;
void main() {
    uint x = gl_GlobalInvocationID.x;
    uint index;
    float t = pvk_trace(pc.scene, vec3(float(x) + 0.5, 32.0, 0.0), vec3(1.0, 0.0, 0.0), 0.0, 64.0,
                        pc.mask, index);
    pc.hits.hit[x] = uvec2(index, floatBitsToUint(t));
}
"""


# ---------------------------------------------------------------- geometry helpers (no GPU)


def test_wall_segments_layout():
    v, i = wall_segments([(0, 0, 10, 0)], depth=2.0)
    assert v.dtype == np.float32 and v.shape == (4, 3)
    assert i.dtype == np.uint32 and i.tolist() == [0, 1, 2, 0, 2, 3]
    assert v[:, 2].min() == -2.0 and v[:, 2].max() == 2.0
    with pytest.raises(ValueError):
        wall_segments([])


def test_wall_boxes_make_four_walls_each():
    v, i = wall_boxes([(0, 0, 4, 2), (10, 10, 1, 1)])
    assert v.shape == (2 * 4 * 4, 3) and len(i) == 2 * 4 * 6
    assert i.max() == len(v) - 1
    xs, ys = v[: 4 * 4, 0], v[: 4 * 4, 1]
    assert (xs.min(), xs.max(), ys.min(), ys.max()) == (0, 4, 0, 2)


def test_translation_matrix():
    t = translation(3, 4)
    assert t.shape == (3, 4) and t[:, 3].tolist() == [3, 4, 0]
    assert np.allclose(t[:, :3], np.eye(3))


# ---------------------------------------------------------------- on the GPU


@pytest.fixture
def window():
    return pv.Window("pytest-rt", 64, 64, decorated=False)


@pytest.fixture
def renderer(window):
    r = pv.Renderer(window, vsync=False, validation=True, cache_dir="")
    r.clear_color = (0, 0, 0)
    if not r.ray_query_supported:
        r.close()
        pytest.skip("no ray query support on this device")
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


def shadow_pass(window, renderer, scene, light):
    target = renderer.create_storage_texture(64, 64, TextureFormat.RGBA8)
    comp = renderer.create_compute_pipeline(
        renderer.compile_shader(SHADOW, ShaderStage.COMPUTE, "shadow.comp")
    )
    assert [m["name"] for m in comp.push_constants] == ["scene", "light", "dst"]
    assert comp.push_constants[0]["type"] == "uint64_t"

    def draw():
        renderer.dispatch_for(comp, 64, 64, push={"scene": scene, "light": light, "dst": target})
        renderer.draw_sprite(target, 0, 0, filter=pv.Filter.NEAREST)

    return frame(window, renderer, draw)


@pytest.mark.gui
def test_wall_casts_a_shadow(window, renderer):
    walls = renderer.create_ray_geometry(*wall_boxes([(28, 0, 8, 40)]))
    assert walls.triangle_count == 8
    scene = renderer.create_ray_scene(max_instances=4)
    scene.set_instances([walls])
    assert scene.instance_count == 1 and scene.max_instances == 4 and scene.address != 0

    cap = shadow_pass(window, renderer, scene, (8.0, 32.0))
    assert px(cap, 16, 10) == (255, 255, 255, 255)  # same side as the light
    assert px(cap, 56, 32) == (0, 0, 0, 255)  # behind the wall
    assert px(cap, 56, 60) == (255, 255, 255, 255)  # the line passes below the wall
    assert px(cap, 32, 20) == (0, 0, 0, 255)  # inside the box: its near edge blocks the light


@pytest.mark.gui
def test_moving_an_instance_moves_the_shadow(window, renderer):
    walls = renderer.create_ray_geometry(*wall_boxes([(28, 0, 8, 40)]))
    scene = renderer.create_ray_scene()
    scene.set_instances([walls])
    assert px(shadow_pass(window, renderer, scene, (8.0, 32.0)), 56, 32) == (0, 0, 0, 255)
    scene.set_instances([(walls, (0, 100))])  # moved out of the window
    assert px(shadow_pass(window, renderer, scene, (8.0, 32.0)), 56, 32) == (255, 255, 255, 255)
    scene.set_instances([(walls, translation(0, 30))])  # a 3×4 matrix works too
    assert px(shadow_pass(window, renderer, scene, (8.0, 32.0)), 56, 50) == (0, 0, 0, 255)
    scene.set_instances([])
    assert px(shadow_pass(window, renderer, scene, (8.0, 32.0)), 56, 50) == (255, 255, 255, 255)


def trace_row(window, renderer, scene, mask=0xFF):
    hits = renderer.create_buffer(64 * 8)
    comp = renderer.create_compute_pipeline(
        renderer.compile_shader(TRACE, ShaderStage.COMPUTE, "trace.comp")
    )
    frame(
        window,
        renderer,
        lambda: renderer.dispatch(comp, 1, push={"scene": scene, "hits": hits, "mask": mask}),
    )
    raw = np.frombuffer(hits.read(), np.uint32).reshape(64, 2)
    return raw[:, 0], raw[:, 1].view(np.float32)


@pytest.mark.gui
def test_trace_reports_custom_index_and_distance(window, renderer):
    wall = renderer.create_ray_geometry(*wall_segments([(40, 0, 40, 64)]))
    scene = renderer.create_ray_scene()
    scene.set_instances([(wall, None, 7), (wall, (-20, 0, 0), 9, 0x02)])
    index, t = trace_row(window, renderer, scene)
    assert index[10] == 9 and t[10] == pytest.approx(9.5)  # the moved wall at x = 20
    assert index[30] == 7 and t[30] == pytest.approx(9.5)  # past it: the wall at x = 40
    assert index[50] == 0 and t[50] == -1.0  # nothing to the right
    index, t = trace_row(window, renderer, scene, mask=0x01)  # the mask skips the moved wall
    assert index[10] == 7 and t[10] == pytest.approx(29.5)


@pytest.mark.gui
def test_released_geometry_leaves_the_scene(window, renderer):
    walls = renderer.create_ray_geometry(*wall_boxes([(28, 0, 8, 40)]))
    scene = renderer.create_ray_scene()
    scene.set_instances([walls, (walls, (0, 10))])
    frame(window, renderer)
    walls.release()
    assert not walls.alive and "released" in repr(walls)
    with pytest.raises(pv.PyVkGameError, match="released"):
        _ = walls.triangle_count
    assert px(shadow_pass(window, renderer, scene, (8.0, 32.0)), 56, 32) == (255, 255, 255, 255)
    assert scene.instance_count == 0


@pytest.mark.gui
def test_ray_tracing_errors(window, renderer):
    walls = renderer.create_ray_geometry(np.zeros((3, 3), np.float32))  # one (flat) triangle
    assert walls.triangle_count == 1
    with pytest.raises(pv.PyVkGameError, match="whole number of triangles"):
        renderer.create_ray_geometry(np.zeros((4, 3), np.float32))
    with pytest.raises(pv.PyVkGameError, match="out of range"):
        renderer.create_ray_geometry(np.zeros((3, 3), np.float32), [0, 1, 3])
    with pytest.raises(pv.PyVkGameError, match="xyz"):
        renderer.create_ray_geometry(np.zeros(4, np.float32))
    with pytest.raises(pv.PyVkGameError, match="at least one"):
        renderer.create_ray_scene(0)
    scene = renderer.create_ray_scene(max_instances=1)
    with pytest.raises(pv.PyVkGameError, match="at most 1"):
        scene.set_instances([walls, walls])
    with pytest.raises(TypeError):
        scene.set_instances([42])
    with pytest.raises(ValueError, match="transform"):
        scene.set_instances([(walls, (1, 2, 3, 4))])
    with pytest.raises(ValueError, match="8 bits"):
        scene.set_instances([(walls, None, 0, 256)])
    with pytest.raises(pv.PyVkGameError, match="24 bits"):
        scene.set_instances([(walls, None, 1 << 24)])
    assert "0/1" in repr(scene)


@pytest.mark.gui
def test_ray_query_can_be_turned_off(monkeypatch):
    monkeypatch.setenv("PYVKGAME_RAY_QUERY", "0")
    window = pv.Window("pytest-rt-off", 64, 64, decorated=False, visible=False)
    with pv.Renderer(window, vsync=False, cache_dir="") as r:
        assert not r.ray_query_supported
        with pytest.raises(pv.PyVkGameError, match="ray_query_supported"):
            r.create_ray_scene()


@pytest.mark.gui
def test_set_instances_array_matches_tuples(window, renderer):
    wall = renderer.create_ray_geometry(*wall_segments([(40, 0, 40, 64)]))
    other = renderer.create_ray_geometry(*wall_segments([(0, 0, 0, 64)]))
    scene = renderer.create_ray_scene()
    scene.set_instances([(wall, None, 7), (wall, (-20, 0, 0), 9, 0x02)])
    expected = trace_row(window, renderer, scene)
    expected_masked = trace_row(window, renderer, scene, mask=0x01)

    scene.set_instances_array(
        [other, wall],
        np.array([(0, 0, 0), (-20, 0, 0)], np.float32),
        geometry_index=[1, 1],
        custom_index=[7, 9],
        mask=[0xFF, 0x02],
    )
    assert scene.instance_count == 2
    for got, want in zip(trace_row(window, renderer, scene), expected, strict=True):
        np.testing.assert_array_equal(got, want)
    masked = trace_row(window, renderer, scene, mask=0x01)
    for got, want in zip(masked, expected_masked, strict=True):
        np.testing.assert_array_equal(got, want)

    # 3x4 matrices, one geometry for all, and an empty scene.
    scene.set_instances_array(wall, np.stack([translation(-20, 0)] * 3))
    assert scene.instance_count == 3
    scene.set_instances_array(wall, np.zeros((0, 2), np.float32))
    assert scene.instance_count == 0


@pytest.mark.gui
def test_set_instances_array_errors(window, renderer):
    wall = renderer.create_ray_geometry(*wall_segments([(40, 0, 40, 64)]))
    scene = renderer.create_ray_scene(max_instances=2)
    with pytest.raises(ValueError, match="transforms"):
        scene.set_instances_array(wall, np.zeros((2, 5), np.float32))
    with pytest.raises(ValueError, match="geometry_index"):
        scene.set_instances_array(wall, np.zeros((2, 2)), geometry_index=[0, 1])
    with pytest.raises(ValueError, match="one value per instance"):
        scene.set_instances_array(wall, np.zeros((2, 2)), custom_index=[1])
    with pytest.raises(ValueError, match="8 bits"):
        scene.set_instances_array(wall, np.zeros((1, 2)), mask=[256])
    with pytest.raises(TypeError, match="RayGeometry"):
        scene.set_instances_array([42], np.zeros((1, 2)))
    with pytest.raises(PyVkGameError, match="at most 2"):
        scene.set_instances_array(wall, np.zeros((3, 2)))
