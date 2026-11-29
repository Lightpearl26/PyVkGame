"""Check the Slang (slangc) and HLSL (dxc) front ends end to end on this machine.

For each compiler it finds, it compiles a fragment effect and a compute shader written in
that language, runs them on the GPU, checks the pixels, and tests hot reload.

    python tools/check_shader_compilers.py [--slangc PATH] [--dxc PATH] [--keep DIR]

Compilers are found through --slangc/--dxc, then PYVKGAME_SLANGC / PYVKGAME_DXC, then PATH,
then $VULKAN_SDK/bin. Exit code 0 when every check of every compiler found passed.
On Linux in a VM, run it inside Xvfb like the window tests (see tools/test_gui.sh).
"""

from __future__ import annotations

import argparse
import os
import sys
import tempfile
import time
import traceback
from pathlib import Path

import numpy as np

import pyvkgame as pv
from pyvkgame import compilers

SHADERS = {
    ".hlsl": {
        "frag": """#include "pyvkgame.hlsl"
struct Params { uint source; uint sampler_index; float4 tint; };
[[vk::push_constant]] Params pc;
float4 main([[vk::location(0)]] float2 uv : TEXCOORD0) : SV_Target0 {
    return pvk_sample(pc.source, pc.sampler_index, uv) * pc.tint;
}
""",
        "comp": """#include "pyvkgame.hlsl"
struct Params { uint dst; };
[[vk::push_constant]] Params pc;
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint w, h;
    pvk_images[NonUniformResourceIndex(pc.dst)].GetDimensions(w, h);
    if (id.x >= w || id.y >= h) return;
    pvk_images[NonUniformResourceIndex(pc.dst)][id.xy] = float4(id.x < w / 2 ? 1.0 : 0.0, 0.0, 1.0, 1.0);
}
""",
    },
    ".slang": {
        "frag": """#include "pyvkgame.slang"
struct Params { uint source; uint sampler_index; float4 tint; };
[[vk::push_constant]] ConstantBuffer<Params> pc;
[shader("fragment")]
float4 main([[vk::location(0)]] float2 uv : TEXCOORD0) : SV_Target0 {
    return pvk_sample(pc.source, pc.sampler_index, uv) * pc.tint;
}
""",
        "comp": """#include "pyvkgame.slang"
struct Params { uint dst; };
[[vk::push_constant]] ConstantBuffer<Params> pc;
[shader("compute")]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint w, h;
    pvk_images[NonUniformResourceIndex(pc.dst)].GetDimensions(w, h);
    if (id.x >= w || id.y >= h) return;
    pvk_images[NonUniformResourceIndex(pc.dst)][id.xy] = float4(id.x < w / 2 ? 1.0 : 0.0, 0.0, 1.0, 1.0);
}
""",
    },
}


class Checker:
    def __init__(self) -> None:
        self.failures = 0

    def check(self, label: str, fn) -> bool:
        try:
            fn()
        except Exception as exc:  # report and keep going
            self.failures += 1
            print(
                f"  FAIL  {label}\n        {type(exc).__name__}: {exc}".replace("\n", "\n        ")
            )
            if os.environ.get("PYVKGAME_CHECK_TRACEBACK"):
                traceback.print_exc()
            return False
        print(f"  ok    {label}")
        return True


def frame(window, renderer, draw):
    window.poll_events()
    if not renderer.begin_frame():
        raise RuntimeError("could not start a frame (window minimised?)")
    try:
        draw()
    except BaseException:
        renderer.end_frame()  # never leave a frame open: later checks would fail too
        raise
    return renderer.end_frame(capture=True)


def pixel(cap, x, y):
    return tuple(int(v) for v in cap[y, x])


def run_language(ext: str, tool: str, window, renderer, folder: Path, c: Checker) -> None:
    print(f"\n{ext} via {tool}")
    frag = folder / f"tint.frag{ext}"
    comp = folder / f"split.comp{ext}"
    frag.write_text(SHADERS[ext]["frag"])
    comp.write_text(SHADERS[ext]["comp"])
    state: dict = {}

    def compile_fragment():
        shader = renderer.load_shader(frag)
        names = [p["name"] for p in shader.push_constants]
        assert names == ["source", "sampler_index", "tint"], f"push constants reflected as {names}"
        state["effect"] = renderer.load_effect(shader)

    def run_fragment():
        fx = state["effect"]
        fx["tint"] = (1.0, 0.0, 0.0, 1.0)
        white = renderer.create_texture(np.full((8, 8, 4), 255, np.uint8))
        cap = frame(window, renderer, lambda: renderer.apply(fx, white))
        assert pixel(cap, 32, 32) == (255, 0, 0, 255), f"expected red, got {pixel(cap, 32, 32)}"

    def compile_compute():
        shader = renderer.load_shader(comp)
        assert tuple(shader.workgroup_size) == (8, 8, 1), f"workgroup {shader.workgroup_size}"
        state["compute"] = renderer.create_compute_pipeline(shader)

    def run_compute():
        if not renderer.storage_textures_supported:
            raise RuntimeError("this GPU has no storage image support")
        target = renderer.create_storage_texture(64, 64, pv.TextureFormat.RGBA8)

        def draw():
            renderer.dispatch_for(state["compute"], 64, 64, push={"dst": target})
            renderer.draw_sprite(target, 0, 0, filter=pv.Filter.NEAREST)

        cap = frame(window, renderer, draw)
        left, right = pixel(cap, 10, 32), pixel(cap, 54, 32)
        assert left == (255, 0, 255, 255) and right == (0, 0, 255, 255), f"got {left} / {right}"

    def hot_reload():
        pipeline = renderer.create_pipeline(frag)
        # Keep sampling pc.source: compilers fold "x * 0.0" and would strip the whole
        # push constant block if the texture read became dead code.
        frag.write_text(SHADERS[ext]["frag"].replace("* pc.tint", "* float4(0, 1, 0, 1)"))
        future = time.time() + 2
        os.utime(frag, (future, future))
        rebuilt = renderer.reload_shaders()
        assert rebuilt >= 1, (
            f"reload_shaders() rebuilt {rebuilt} pipelines; errors: {renderer.shader_errors}"
        )
        white = renderer.create_texture(np.full((8, 8, 4), 255, np.uint8))
        cap = frame(
            window,
            renderer,
            lambda: renderer.draw(pipeline, push={"source": white, "sampler_index": 3}),
        )
        assert pixel(cap, 32, 32) == (0, 255, 0, 255), (
            f"expected green after reload, got {pixel(cap, 32, 32)}"
        )

    def error_reporting():
        bad = folder / f"broken.frag{ext}"
        bad.write_text("this is not a shader\n")
        try:
            renderer.load_shader(bad)
        except pv.PyVkGameError as exc:
            assert tool.split(os.sep)[-1].split(".")[0] in str(exc) or "failed" in str(exc), str(
                exc
            )
            return
        raise AssertionError("a broken shader compiled without error")

    if c.check("fragment shader compiles and reflects its push constants", compile_fragment):
        c.check("fragment effect renders the expected colour", run_fragment)
    if c.check("compute shader compiles", compile_compute):
        c.check("compute shader writes a storage texture", run_compute)
    c.check("hot reload rebuilds the pipeline", hot_reload)
    c.check("compile errors are reported", error_reporting)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--slangc")
    parser.add_argument("--dxc")
    parser.add_argument("--keep", help="write the test shaders here instead of a temp folder")
    args = parser.parse_args()

    window = pv.Window("PyVkGame — shader compiler check", 64, 64)
    renderer = pv.Renderer(window, vsync=False, validation=True, cache_dir="")
    print(
        f"GPU: {renderer.device.name}  |  pyvkgame {pv.__version__}  |  validation: {renderer.validation_enabled}"
    )
    enabled = compilers.enable(renderer, slangc=args.slangc, dxc=args.dxc)
    if not enabled:
        print("No compiler found. Install the Vulkan SDK or pass --slangc / --dxc.")
        renderer.close()
        return 2
    for ext in (".slang", ".hlsl"):
        print(f"{ext}: {enabled.get(ext, 'not found')}")

    c = Checker()
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(args.keep) if args.keep else Path(tmp)
        folder.mkdir(parents=True, exist_ok=True)
        for ext, tool in enabled.items():
            run_language(ext, tool, window, renderer, folder, c)
    errors = renderer.validation_errors
    renderer.close()
    print(f"\nvalidation errors: {errors}")
    if errors:
        c.failures += 1
    print("ALL CHECKS PASSED" if c.failures == 0 else f"{c.failures} CHECK(S) FAILED")
    return 0 if c.failures == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
