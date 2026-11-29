"""Optional shader front ends: Slang (slangc) and HLSL (dxc), run as external tools.

GLSL is built in. For Slang and HLSL, install the Vulkan SDK (it ships slangc and dxc) or
put the tools on PATH, or point PYVKGAME_SLANGC / PYVKGAME_DXC at them, then:

    import pyvkgame.compilers
    enabled = pyvkgame.compilers.enable(renderer)    # {".slang": "/path/slangc", ".hlsl": ...}
    effect = renderer.load_effect("fx/bloom.frag.slang")

Name files ``x.vert.slang`` / ``x.frag.hlsl`` / ``x.comp.slang`` (or pass ``stage=``). The
entry point is ``main``. Include ``pyvkgame.slang`` / ``pyvkgame.hlsl`` for the bindless
textures. Results are not cached on disk, and hot reload watches the file itself (not its
includes).
"""

from __future__ import annotations

import os
import shutil
import subprocess
import tempfile
from collections.abc import Callable, Mapping
from pathlib import Path

from ._core import Renderer, ShaderStage

INCLUDE_DIR = Path(__file__).parent / "shaders"

_STAGE_NAMES = {
    ShaderStage.VERTEX: "vertex",
    ShaderStage.FRAGMENT: "fragment",
    ShaderStage.COMPUTE: "compute",
}
_DXC_PROFILES = {
    ShaderStage.VERTEX: "vs_6_0",
    ShaderStage.FRAGMENT: "ps_6_0",
    ShaderStage.COMPUTE: "cs_6_0",
}


class CompilerError(RuntimeError):
    """The external compiler rejected a shader (the message holds its output)."""


def _find(tool: str, env: str) -> str | None:
    explicit = os.environ.get(env)
    if explicit:
        return explicit if Path(explicit).exists() else None
    found = shutil.which(tool)
    if found:
        return found
    sdk = os.environ.get("VULKAN_SDK")
    if sdk:
        for sub in ("bin", "Bin"):
            candidate = Path(sdk) / sub / (tool + (".exe" if os.name == "nt" else ""))
            if candidate.exists():
                return str(candidate)
    return None


def find_slangc() -> str | None:
    return _find("slangc", "PYVKGAME_SLANGC")


def find_dxc() -> str | None:
    return _find("dxc", "PYVKGAME_DXC")


def _run(args: list[str], output: Path, source: str) -> bytes:
    proc = subprocess.run(args, capture_output=True, text=True, check=False)
    if proc.returncode != 0 or not output.exists():
        message = (proc.stdout + proc.stderr).strip() or f"exit code {proc.returncode}"
        raise CompilerError(f"{Path(args[0]).name} failed for {source}:\n{message}")
    return output.read_bytes()


def _defines(flag: str, defines: Mapping[str, str]) -> list[str]:
    return [f"{flag}{k}={v}" if v != "" else f"{flag}{k}" for k, v in defines.items()]


def slang_compiler(slangc: str) -> Callable[[str, ShaderStage, Mapping[str, str]], bytes]:
    def compile(path: str, stage: ShaderStage, defines: Mapping[str, str]) -> bytes:
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "out.spv"
            args = [
                slangc, path, "-target", "spirv", "-profile", "spirv_1_6",
                "-stage", _STAGE_NAMES[stage], "-entry", "main", "-fvk-use-entrypoint-name",
                "-default-image-format-unknown",
                "-I", str(INCLUDE_DIR), "-I", str(Path(path).parent),
                *_defines("-D", defines), "-o", str(out),
            ]  # fmt: skip
            return _run(args, out, path)

    return compile


def hlsl_compiler(dxc: str) -> Callable[[str, ShaderStage, Mapping[str, str]], bytes]:
    def compile(path: str, stage: ShaderStage, defines: Mapping[str, str]) -> bytes:
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "out.spv"
            args = [
                dxc, "-spirv", "-fspv-target-env=vulkan1.3", "-T", _DXC_PROFILES[stage],
                "-E", "main", "-I", str(INCLUDE_DIR), "-I", str(Path(path).parent),
                *_defines("-D", defines), "-Fo", str(out), path,
            ]  # fmt: skip
            return _run(args, out, path)

    return compile


def enable(
    renderer: Renderer, *, slangc: str | None = None, dxc: str | None = None
) -> dict[str, str]:
    """Register every compiler found. Returns {extension: tool path} for what was enabled."""
    enabled: dict[str, str] = {}
    slang = slangc or find_slangc()
    if slang:
        renderer.register_compiler(".slang", slang_compiler(slang))
        enabled[".slang"] = slang
    hlsl = dxc or find_dxc()
    if hlsl:
        renderer.register_compiler(".hlsl", hlsl_compiler(hlsl))
        enabled[".hlsl"] = hlsl
    return enabled


__all__ = [
    "INCLUDE_DIR",
    "CompilerError",
    "enable",
    "find_dxc",
    "find_slangc",
    "hlsl_compiler",
    "slang_compiler",
]
